#include "winssh/vfs/SftpFileSystem.h"

#include <libssh2.h>
#include <libssh2_sftp.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace winssh::vfs {

namespace {

constexpr auto kKeepaliveInterval = std::chrono::seconds(30);
constexpr auto kSudoTimeout = std::chrono::seconds(30);
constexpr std::string_view kSudoReady = "WINSSH_SUDO_READY";
constexpr std::string_view kSudoPassword = "WINSSH_SUDO_PASSWORD";
constexpr std::string_view kSudoNoPassword = "WINSSH_SUDO_NOPASSWORD";

struct ConnectionLost : FileSystemError {
    using FileSystemError::FileSystemError;
};

struct ChannelCloser {
    LIBSSH2_CHANNEL* channel = nullptr;
    ~ChannelCloser()
    {
        if (channel)
            libssh2_channel_free(channel);
    }
};

struct RestoreBlocking {
    LIBSSH2_SESSION* session;
    bool active = true;
    ~RestoreBlocking()
    {
        if (active)
            libssh2_session_set_blocking(session, 1);
    }
};

[[noreturn]] void sudoError(LIBSSH2_SESSION* session, const std::string& details)
{
    std::string message = "Cannot start SFTP through sudo";
    if (!details.empty())
        message += ": " + details;
    else if (char* text = nullptr; libssh2_session_last_error(session, &text, nullptr, 0) == 0 && text)
        message += ": " + std::string(text);
    throw FileSystemError(message);
}

void writeAll(LIBSSH2_SESSION* session, LIBSSH2_CHANNEL* channel, const std::string& data,
              std::chrono::steady_clock::time_point deadline)
{
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t count = libssh2_channel_write(channel, data.data() + sent, data.size() - sent);
        if (count > 0)
            sent += static_cast<std::size_t>(count);
        else if (count < 0 && count != LIBSSH2_ERROR_EAGAIN)
            sudoError(session, {});
        if (std::chrono::steady_clock::now() >= deadline)
            sudoError(session, "timed out while sending the password");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

LIBSSH2_CHANNEL* openSudoChannel(ssh::SshSession& session, const std::string& password)
{
    LIBSSH2_SESSION* handle = session.handle();
    ChannelCloser channel{libssh2_channel_open_session(handle)};
    if (!channel.channel)
        sudoError(handle, {});

    const std::string command = "if sudo -n true 2>/dev/null; then printf " + std::string(kSudoNoPassword)
        + "; exec sudo -n -i; else exec sudo -S -p " + std::string(kSudoPassword) + " -i; fi";
    const std::string server = "printf " + std::string(kSudoReady)
        + "; for server in /usr/lib/openssh/sftp-server /usr/libexec/openssh/sftp-server "
          "/usr/lib/ssh/sftp-server /usr/libexec/sftp-server; do "
          "if [ -x \"$server\" ]; then exec \"$server\"; fi; done; exec sftp-server\n";
    if (libssh2_channel_exec(channel.channel, command.c_str()) != 0)
        sudoError(handle, {});

    libssh2_session_set_blocking(handle, 0);
    RestoreBlocking restore{handle};
    const auto deadline = std::chrono::steady_clock::now() + kSudoTimeout;
    std::string output;
    std::string errors;
    bool passwordSent = false;
    bool commandSent = false;

    while (std::chrono::steady_clock::now() < deadline) {
        bool progressed = false;
        for (const int stream : {0, SSH_EXTENDED_DATA_STDERR}) {
            char buffer[1024];
            const ssize_t count = libssh2_channel_read_ex(channel.channel, stream, buffer, sizeof(buffer));
            if (count > 0) {
                (stream == 0 ? output : errors).append(buffer, static_cast<std::size_t>(count));
                progressed = true;
            } else if (count < 0 && count != LIBSSH2_ERROR_EAGAIN) {
                sudoError(handle, errors);
            }
        }

        if (!commandSent) {
            const std::size_t noPassword = output.find(kSudoNoPassword);
            const std::size_t prompt = errors.find(kSudoPassword);
            if (noPassword != std::string::npos) {
                output.erase(0, noPassword + kSudoNoPassword.size());
                commandSent = true;
            } else if (prompt != std::string::npos) {
                errors.clear();
                writeAll(handle, channel.channel, password + '\n', deadline);
                passwordSent = true;
                commandSent = true;
            }
            if (commandSent)
                writeAll(handle, channel.channel, server, deadline);
        }

        const std::size_t ready = output.find(kSudoReady);
        if (ready != std::string::npos) {
            output.erase(0, ready + kSudoReady.size());
            if (!output.empty())
                sudoError(handle, "unexpected output from the SFTP server");
            libssh2_session_set_blocking(handle, 1);
            restore.active = false;
            return std::exchange(channel.channel, nullptr);
        }

        if (passwordSent && errors.find(kSudoPassword) != std::string::npos)
            sudoError(handle, "sudo authentication failed");
        if (libssh2_channel_eof(channel.channel))
            sudoError(handle, errors.empty() ? "sudo or the SFTP server exited" : errors);
        if (!progressed)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    sudoError(handle, errors.empty() ? "timed out waiting for sudo" : errors);
}

LIBSSH2_SFTP* openSftp(ssh::SshSession& session, const SftpOptions& options)
{
    if (!options.useSudo)
        return libssh2_sftp_init(session.handle());
    LIBSSH2_CHANNEL* channel = openSudoChannel(session, options.sudoPassword);
    return libssh2_sftp_init_channel(session.handle(), channel);
}

} // namespace

// Shared by the file system and its open readers and writers, so the
// connection outlives every open file handle.
struct SftpFileSystem::Connection {
    std::recursive_mutex mutex;
    std::condition_variable_any keepaliveWake;
    std::unique_ptr<ssh::SshSession> session;
    LIBSSH2_SFTP* sftp = nullptr;
    ssh::ConnectionParams params;
    ssh::HostKeyPrompt hostKeyPrompt;
    SftpOptions options;
    std::thread keepaliveThread;
    bool stopping = false;
    bool reconnectPending = false;
    int openFiles = 0;

    ~Connection()
    {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        keepaliveWake.notify_one();
        if (keepaliveThread.joinable())
            keepaliveThread.join();
        if (sftp)
            libssh2_sftp_shutdown(sftp);
    }

    void startKeepalive()
    {
        libssh2_keepalive_config(session->handle(), 1, static_cast<unsigned>(kKeepaliveInterval.count()));
        keepaliveThread = std::thread([this] { keepaliveLoop(); });
    }

    bool connectionError() const
    {
        const int error = libssh2_session_last_errno(session->handle());
        return error == LIBSSH2_ERROR_SOCKET_DISCONNECT || error == LIBSSH2_ERROR_SOCKET_SEND
            || error == LIBSSH2_ERROR_SOCKET_RECV || error == LIBSSH2_ERROR_SOCKET_TIMEOUT
            || error == LIBSSH2_ERROR_TIMEOUT || error == LIBSSH2_ERROR_CHANNEL_CLOSED;
    }

    void reconnect()
    {
        auto replacement = std::make_unique<ssh::SshSession>();
        replacement->connect(params, hostKeyPrompt);
        LIBSSH2_SFTP* newSftp = openSftp(*replacement, options);
        if (!newSftp)
            throw FileSystemError("Cannot start SFTP after reconnecting: " + replacement->lastError());
        libssh2_keepalive_config(replacement->handle(), 1, static_cast<unsigned>(kKeepaliveInterval.count()));

        if (sftp)
            libssh2_sftp_shutdown(sftp);
        session = std::move(replacement);
        sftp = newSftp;
        reconnectPending = false;
    }

    void restore()
    {
        if (!reconnectPending || openFiles != 0)
            return;
        try {
            reconnect();
        } catch (const std::exception& e) {
            throw FileSystemError(std::string("Cannot reconnect to the server: ") + e.what());
        }
    }

    void keepaliveLoop()
    {
        std::unique_lock lock(mutex);
        while (!stopping) {
            if (keepaliveWake.wait_for(lock, kKeepaliveInterval, [this] { return stopping; }))
                break;

            int secondsToNext = static_cast<int>(kKeepaliveInterval.count());
            if (libssh2_keepalive_send(session->handle(), &secondsToNext) == 0)
                continue;

            reconnectPending = true;
            try {
                restore();
            } catch (const std::exception&) {
                // A foreground operation reports the error and tries again.
            }
        }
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

    [[noreturn]] void fail(const std::string& action, const std::string& path)
    {
        const std::string message = action + " " + path + ": " + errorText();
        if (connectionError()) {
            reconnectPending = true;
            throw ConnectionLost(message);
        }
        throw FileSystemError(message);
    }
};

namespace {

using Connection = SftpFileSystem::Connection;
using Lock = std::lock_guard<std::recursive_mutex>;

template<typename F>
decltype(auto) run(Connection& c, F&& operation, bool retry = false)
{
    const Lock lock(c.mutex);
    c.restore();
    try {
        return operation();
    } catch (const ConnectionLost&) {
        if (c.openFiles != 0)
            throw;
        c.restore();
        if (retry)
            return operation();
        throw;
    }
}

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
        if (statPath(c, fullPath, LIBSSH2_SFTP_STAT, &target) != 0) {
            if (c.connectionError())
                c.fail("Cannot access", fullPath);
            return entry; // dangling link
        }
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
        ++m_connection->openFiles;
    }

    ~SftpFile()
    {
        if (m_handle) {
            const Lock lock(m_connection->mutex);
            libssh2_sftp_close(m_handle);
            --m_connection->openFiles;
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
        --m_connection->openFiles;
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
        --m_connection->openFiles;
        if (result != 0)
            m_connection->fail("Cannot write", m_path);
    }
};

} // namespace

SftpFileSystem::SftpFileSystem(std::unique_ptr<ssh::SshSession> session, ssh::ConnectionParams params,
                               ssh::HostKeyPrompt hostKeyPrompt, SftpOptions options)
    : m_connection(std::make_shared<Connection>())
{
    m_connection->session = std::move(session);
    m_connection->params = std::move(params);
    m_connection->hostKeyPrompt = std::move(hostKeyPrompt);
    m_connection->options = std::move(options);
    m_connection->sftp = openSftp(*m_connection->session, m_connection->options);
    if (!m_connection->sftp)
        throw FileSystemError("Cannot start SFTP on the server: " + m_connection->session->lastError());
    m_connection->startKeepalive();
}

SftpFileSystem::~SftpFileSystem() = default;

std::string SftpFileSystem::realPath(const std::string& path)
{
    Connection& c = *m_connection;
    return run(c, [&] {
        char buffer[4096];
        const int length = libssh2_sftp_symlink_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size()), buffer,
                                                   sizeof(buffer) - 1, LIBSSH2_SFTP_REALPATH);
        if (length < 0)
            c.fail("Cannot resolve", path);
        return std::string(buffer, static_cast<std::size_t>(length));
    }, true);
}

std::vector<FileEntry> SftpFileSystem::list(const std::string& path)
{
    Connection& c = *m_connection;
    return run(c, [&] {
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
    }, true);
}

FileEntry SftpFileSystem::stat(const std::string& path)
{
    Connection& c = *m_connection;
    return run(c, [&] {
        LIBSSH2_SFTP_ATTRIBUTES attributes{};
        if (statPath(c, path, LIBSSH2_SFTP_LSTAT, &attributes) != 0)
            c.fail("Cannot access", path);
        return makeEntry(c, baseName(path), path, attributes);
    }, true);
}

void SftpFileSystem::makeDirectory(const std::string& path)
{
    Connection& c = *m_connection;
    run(c, [&] {
        if (libssh2_sftp_mkdir_ex(c.sftp, path.c_str(), static_cast<unsigned int>(path.size()), 0755) != 0)
            c.fail("Cannot create folder", path);
    });
}

void SftpFileSystem::rename(const std::string& from, const std::string& to)
{
    Connection& c = *m_connection;
    run(c, [&] {
        if (libssh2_sftp_rename_ex(c.sftp, from.c_str(), static_cast<unsigned int>(from.size()), to.c_str(),
                                   static_cast<unsigned int>(to.size()),
                                   LIBSSH2_SFTP_RENAME_OVERWRITE | LIBSSH2_SFTP_RENAME_ATOMIC | LIBSSH2_SFTP_RENAME_NATIVE)
            != 0)
            c.fail("Cannot rename", from);
    });
}

void SftpFileSystem::remove(const std::string& path, bool recursive)
{
    Connection& c = *m_connection;
    run(c, [&] {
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
    });
}

std::unique_ptr<IFileReader> SftpFileSystem::openRead(const std::string& path)
{
    Connection& c = *m_connection;
    return run(c, [&]() -> std::unique_ptr<IFileReader> {
        return std::make_unique<SftpReader>(m_connection, path);
    }, true);
}

std::unique_ptr<IFileWriter> SftpFileSystem::openWrite(const std::string& path)
{
    Connection& c = *m_connection;
    return run(c, [&]() -> std::unique_ptr<IFileWriter> {
        return std::make_unique<SftpWriter>(m_connection, path);
    });
}

std::unique_ptr<IFilePatcher> SftpFileSystem::openPatch(const std::string& path)
{
    Connection& c = *m_connection;
    return run(c, [&]() -> std::unique_ptr<IFilePatcher> {
        return std::make_unique<SftpPatcher>(m_connection, path);
    }, true);
}

} // namespace winssh::vfs
