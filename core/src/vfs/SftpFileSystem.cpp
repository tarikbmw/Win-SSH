#include "winssh/vfs/SftpFileSystem.h"

#include <libssh2.h>
#include <libssh2_sftp.h>

#include <mutex>

namespace winssh::vfs {

// Shared by the file system and its open readers and writers, so the
// connection outlives every open file handle.
struct SftpFileSystem::Connection {
    std::recursive_mutex mutex;
    std::unique_ptr<ssh::SshSession> session;
    LIBSSH2_SFTP* sftp = nullptr;

    ~Connection()
    {
        if (sftp)
            libssh2_sftp_shutdown(sftp);
    }

    // Describes the last failed call.
    std::string errorText() const
    {
        if (libssh2_session_last_errno(session->handle()) != LIBSSH2_ERROR_SFTP_PROTOCOL)
            return session->lastError();
        switch (libssh2_sftp_last_error(sftp)) {
        case LIBSSH2_FX_NO_SUCH_FILE:
        case LIBSSH2_FX_NO_SUCH_PATH:
            return "No such file or directory";
        case LIBSSH2_FX_PERMISSION_DENIED:
            return "Permission denied";
        case LIBSSH2_FX_FILE_ALREADY_EXISTS:
            return "Already exists";
        case LIBSSH2_FX_DIR_NOT_EMPTY:
            return "Directory is not empty";
        case LIBSSH2_FX_NO_SPACE_ON_FILESYSTEM:
        case LIBSSH2_FX_QUOTA_EXCEEDED:
            return "No space left on the server";
        case LIBSSH2_FX_OP_UNSUPPORTED:
            return "Operation not supported by the server";
        default:
            return "The server reported a failure";
        }
    }

    [[noreturn]] void fail(const std::string& action, const std::string& path) const
    {
        throw FileSystemError(action + " " + path + ": " + errorText());
    }
};

namespace {

using Connection = SftpFileSystem::Connection;
using Lock = std::lock_guard<std::recursive_mutex>;

std::string joinPath(const std::string& directory, const std::string& name)
{
    return !directory.empty() && directory.back() == '/' ? directory + name : directory + "/" + name;
}

std::string baseName(const std::string& path)
{
    const std::size_t end = path.find_last_not_of('/');
    if (end == std::string::npos)
        return "/";
    const std::size_t slash = path.find_last_of('/', end);
    return path.substr(slash == std::string::npos ? 0 : slash + 1, end - (slash == std::string::npos ? 0 : slash + 1) + 1);
}

int statPath(Connection& c, const std::string& path, int type, LIBSSH2_SFTP_ATTRIBUTES* attributes)
{
    return libssh2_sftp_stat_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size()), type, attributes);
}

// attributes must describe the entry itself (lstat), not a link's target.
FileEntry makeEntry(Connection& c, const std::string& name, const std::string& fullPath,
                    LIBSSH2_SFTP_ATTRIBUTES attributes)
{
    FileEntry entry;
    entry.name = name;

    const bool hasMode = attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS;
    if (hasMode && LIBSSH2_SFTP_S_ISLNK(attributes.permissions)) {
        entry.isSymlink = true;
        LIBSSH2_SFTP_ATTRIBUTES target{};
        if (statPath(c, fullPath, LIBSSH2_SFTP_STAT, &target) != 0)
            return entry; // dangling link
        attributes = target;
    }

    if (attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) {
        entry.isDirectory = LIBSSH2_SFTP_S_ISDIR(attributes.permissions);
        entry.permissions = static_cast<std::uint32_t>(attributes.permissions & 0777);
    }
    if (attributes.flags & LIBSSH2_SFTP_ATTR_SIZE)
        entry.size = attributes.filesize;
    if (attributes.flags & LIBSSH2_SFTP_ATTR_ACMODTIME)
        entry.modified = std::chrono::system_clock::from_time_t(static_cast<std::time_t>(attributes.mtime));
    return entry;
}

class SftpFile {
public:
    SftpFile(std::shared_ptr<Connection> connection, const std::string& path, unsigned long flags, long mode,
             const char* action)
        : m_connection(std::move(connection))
        , m_path(path)
    {
        const Lock lock(m_connection->mutex);
        m_handle = libssh2_sftp_open_ex(m_connection->sftp, path.c_str(), static_cast<unsigned int>(path.size()),
                                        flags, mode, LIBSSH2_SFTP_OPENFILE);
        if (!m_handle)
            m_connection->fail(action, path);
    }

    ~SftpFile()
    {
        if (m_handle) {
            const Lock lock(m_connection->mutex);
            libssh2_sftp_close(m_handle);
        }
    }

protected:
    std::shared_ptr<Connection> m_connection;
    std::string m_path;
    LIBSSH2_SFTP_HANDLE* m_handle = nullptr;
};

class SftpReader final : public IFileReader, private SftpFile {
public:
    SftpReader(std::shared_ptr<Connection> connection, const std::string& path)
        : SftpFile(std::move(connection), path, LIBSSH2_FXF_READ, 0, "Cannot open")
    {
    }

    std::size_t read(char* buffer, std::size_t size) override
    {
        const Lock lock(m_connection->mutex);
        const ssize_t count = libssh2_sftp_read(m_handle, buffer, size);
        if (count < 0)
            m_connection->fail("Cannot read", m_path);
        return static_cast<std::size_t>(count);
    }
};

class SftpPatcher final : public IFilePatcher, private SftpFile {
public:
    SftpPatcher(std::shared_ptr<Connection> connection, const std::string& path)
        : SftpFile(std::move(connection), path, LIBSSH2_FXF_WRITE, 0, "Cannot open") // no CREAT, no TRUNC
    {
    }

    void write(std::uint64_t offset, const char* data, std::size_t size) override
    {
        const Lock lock(m_connection->mutex);
        libssh2_sftp_seek64(m_handle, offset);
        while (size > 0) {
            const ssize_t count = libssh2_sftp_write(m_handle, data, size);
            if (count < 0)
                m_connection->fail("Cannot write", m_path);
            data += count;
            size -= static_cast<std::size_t>(count);
        }
    }

    void truncate(std::uint64_t size) override
    {
        const Lock lock(m_connection->mutex);
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        attributes.flags = LIBSSH2_SFTP_ATTR_SIZE;
        attributes.filesize = size;
        if (libssh2_sftp_fsetstat(m_handle, &attributes) != 0)
            m_connection->fail("Cannot shorten", m_path);
    }

    void close() override
    {
        if (!m_handle)
            return;
        const Lock lock(m_connection->mutex);
        const int result = libssh2_sftp_close(m_handle);
        m_handle = nullptr;
        if (result != 0)
            m_connection->fail("Cannot write", m_path);
    }
};

class SftpWriter final : public IFileWriter, private SftpFile {
public:
    SftpWriter(std::shared_ptr<Connection> connection, const std::string& path)
        : SftpFile(std::move(connection), path, LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC, 0644,
                   "Cannot create")
    {
    }

    void write(const char* data, std::size_t size) override
    {
        while (size > 0) {
            const Lock lock(m_connection->mutex);
            const ssize_t count = libssh2_sftp_write(m_handle, data, size);
            if (count < 0)
                m_connection->fail("Cannot write", m_path);
            data += count;
            size -= static_cast<std::size_t>(count);
        }
    }

    void close() override
    {
        if (!m_handle)
            return;
        const Lock lock(m_connection->mutex);
        const int result = libssh2_sftp_close(m_handle);
        m_handle = nullptr;
        if (result != 0)
            m_connection->fail("Cannot write", m_path);
    }
};

} // namespace

SftpFileSystem::SftpFileSystem(std::unique_ptr<ssh::SshSession> session)
    : m_connection(std::make_shared<Connection>())
{
    m_connection->session = std::move(session);
    m_connection->sftp = libssh2_sftp_init(m_connection->session->handle());
    if (!m_connection->sftp)
        throw FileSystemError("Cannot start SFTP on the server: " + m_connection->session->lastError());
}

SftpFileSystem::~SftpFileSystem() = default;

std::string SftpFileSystem::realPath(const std::string& path)
{
    Connection& c = *m_connection;
    const Lock lock(c.mutex);
    char buffer[4096];
    const int length = libssh2_sftp_symlink_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size()), buffer,
                                               sizeof(buffer) - 1, LIBSSH2_SFTP_REALPATH);
    if (length < 0)
        c.fail("Cannot resolve", path);
    return std::string(buffer, static_cast<std::size_t>(length));
}

std::vector<FileEntry> SftpFileSystem::list(const std::string& path)
{
    Connection& c = *m_connection;
    const Lock lock(c.mutex);

    LIBSSH2_SFTP_HANDLE* directory = libssh2_sftp_open_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size()),
                                                          0, 0, LIBSSH2_SFTP_OPENDIR);
    if (!directory)
        c.fail("Cannot open folder", path);
    struct Close {
        LIBSSH2_SFTP_HANDLE* handle;
        ~Close() { libssh2_sftp_close_handle(handle); }
    } closeDirectory{directory};

    // Names first: resolving links needs further requests, which must not
    // be mixed into the middle of the directory read.
    std::vector<std::pair<std::string, LIBSSH2_SFTP_ATTRIBUTES>> raw;
    char name[2048];
    for (;;) {
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        const int length = libssh2_sftp_readdir_ex(directory, name, sizeof(name), nullptr, 0, &attributes);
        if (length == 0)
            break;
        if (length < 0)
            c.fail("Cannot read folder", path);
        const std::string entryName(name, static_cast<std::size_t>(length));
        if (entryName != "." && entryName != "..")
            raw.emplace_back(entryName, attributes);
    }

    std::vector<FileEntry> entries;
    entries.reserve(raw.size());
    for (const auto& [entryName, attributes] : raw)
        entries.push_back(makeEntry(c, entryName, joinPath(path, entryName), attributes));
    return entries;
}

FileEntry SftpFileSystem::stat(const std::string& path)
{
    Connection& c = *m_connection;
    const Lock lock(c.mutex);
    LIBSSH2_SFTP_ATTRIBUTES attributes{};
    if (statPath(c, path, LIBSSH2_SFTP_LSTAT, &attributes) != 0)
        c.fail("Cannot access", path);
    return makeEntry(c, baseName(path), path, attributes);
}

void SftpFileSystem::makeDirectory(const std::string& path)
{
    Connection& c = *m_connection;
    const Lock lock(c.mutex);
    if (libssh2_sftp_mkdir_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size()), 0755) != 0)
        c.fail("Cannot create folder", path);
}

void SftpFileSystem::rename(const std::string& from, const std::string& to)
{
    Connection& c = *m_connection;
    const Lock lock(c.mutex);
    if (libssh2_sftp_rename_ex(c.sftp, from.c_str(), static_cast<unsigned int>(from.size()), to.c_str(),
                               static_cast<unsigned int>(to.size()),
                               LIBSSH2_SFTP_RENAME_OVERWRITE | LIBSSH2_SFTP_RENAME_ATOMIC | LIBSSH2_SFTP_RENAME_NATIVE)
        != 0)
        c.fail("Cannot rename", from);
}

void SftpFileSystem::remove(const std::string& path, bool recursive)
{
    Connection& c = *m_connection;
    const Lock lock(c.mutex);

    LIBSSH2_SFTP_ATTRIBUTES attributes{};
    if (statPath(c, path, LIBSSH2_SFTP_LSTAT, &attributes) != 0)
        c.fail("Cannot access", path);

    // A link to a folder is removed as a link; its target is left alone.
    const bool isRealDirectory = (attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS)
        && LIBSSH2_SFTP_S_ISDIR(attributes.permissions);
    if (!isRealDirectory) {
        if (libssh2_sftp_unlink_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size())) != 0)
            c.fail("Cannot delete", path);
        return;
    }

    if (recursive) {
        for (const FileEntry& entry : list(path))
            remove(joinPath(path, entry.name), true);
    }
    if (libssh2_sftp_rmdir_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size())) != 0)
        c.fail("Cannot delete folder", path);
}

std::unique_ptr<IFileReader> SftpFileSystem::openRead(const std::string& path)
{
    return std::make_unique<SftpReader>(m_connection, path);
}

std::unique_ptr<IFileWriter> SftpFileSystem::openWrite(const std::string& path)
{
    return std::make_unique<SftpWriter>(m_connection, path);
}

std::unique_ptr<IFilePatcher> SftpFileSystem::openPatch(const std::string& path)
{
    return std::make_unique<SftpPatcher>(m_connection, path);
}

} // namespace winssh::vfs
