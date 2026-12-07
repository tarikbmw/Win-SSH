#include "winssh/vfs/LocalFileSystem.h"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace winssh::vfs {

namespace {

fs::path toPath(const std::string& utf8)
{
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string toUtf8(const fs::path& path)
{
    const std::u8string s = path.u8string();
    return std::string(s.begin(), s.end());
}

std::chrono::system_clock::time_point toSystemTime(fs::file_time_type time)
{
#ifdef _LIBCPP_VERSION
    // libc++ (macOS) has file_clock::to_sys but not clock_cast for it.
    const auto system = fs::file_time_type::clock::to_sys(time);
#else
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#endif
    return std::chrono::time_point_cast<std::chrono::system_clock::duration>(system);
}

FileEntry makeEntry(const fs::path& path)
{
    FileEntry entry;
    entry.name = toUtf8(path.filename());
    entry.isSymlink = fs::is_symlink(fs::symlink_status(path));

    // Follows symlinks, so a link to a directory is browsable. A dangling
    // link yields "not found" here and is reported as a plain zero-size entry.
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (ec)
        return entry;

    entry.isDirectory = fs::is_directory(status);
    entry.permissions = static_cast<std::uint32_t>(status.permissions() & fs::perms::mask) & 0777u;
    if (fs::is_regular_file(status))
        entry.size = fs::file_size(path);
    entry.modified = toSystemTime(fs::last_write_time(path));
    return entry;
}

template <typename Fn>
auto guarded(Fn&& fn)
{
    try {
        return fn();
    } catch (const fs::filesystem_error& e) {
        throw FileSystemError(e.what());
    }
}

class LocalReader final : public IFileReader {
public:
    explicit LocalReader(const std::string& path)
        : m_path(path)
        , m_stream(toPath(path), std::ios::binary)
    {
        if (!m_stream)
            throw FileSystemError("Cannot open file for reading: " + path);
    }

    std::size_t read(char* buffer, std::size_t size) override
    {
        m_stream.read(buffer, static_cast<std::streamsize>(size));
        if (m_stream.bad())
            throw FileSystemError("Read error: " + m_path);
        return static_cast<std::size_t>(m_stream.gcount());
    }

private:
    std::string m_path;
    std::ifstream m_stream;
};

class LocalWriter final : public IFileWriter {
public:
    explicit LocalWriter(const std::string& path)
        : m_path(path)
        , m_stream(toPath(path), std::ios::binary | std::ios::trunc)
    {
        if (!m_stream)
            throw FileSystemError("Cannot open file for writing: " + path);
    }

    void write(const char* data, std::size_t size) override
    {
        m_stream.write(data, static_cast<std::streamsize>(size));
        if (!m_stream)
            throw FileSystemError("Write error: " + m_path);
    }

    void close() override
    {
        m_stream.close();
        if (m_stream.fail())
            throw FileSystemError("Write error: " + m_path);
    }

private:
    std::string m_path;
    std::ofstream m_stream;
};

} // namespace

std::vector<FileEntry> LocalFileSystem::list(const std::string& path)
{
    return guarded([&] {
        std::vector<FileEntry> entries;
        for (const fs::directory_entry& item : fs::directory_iterator(toPath(path)))
            entries.push_back(makeEntry(item.path()));
        return entries;
    });
}

FileEntry LocalFileSystem::stat(const std::string& path)
{
    return guarded([&] {
        const fs::path p = toPath(path);
        if (!fs::exists(fs::symlink_status(p)))
            throw FileSystemError("No such file or directory: " + path);
        return makeEntry(p);
    });
}

void LocalFileSystem::makeDirectory(const std::string& path)
{
    guarded([&] {
        if (!fs::create_directory(toPath(path)))
            throw FileSystemError("Already exists: " + path);
    });
}

void LocalFileSystem::rename(const std::string& from, const std::string& to)
{
    guarded([&] { fs::rename(toPath(from), toPath(to)); });
}

void LocalFileSystem::remove(const std::string& path, bool recursive)
{
    guarded([&] {
        const fs::path p = toPath(path);
        const bool removed = recursive ? fs::remove_all(p) > 0 : fs::remove(p);
        if (!removed)
            throw FileSystemError("No such file or directory: " + path);
    });
}

std::unique_ptr<IFileReader> LocalFileSystem::openRead(const std::string& path)
{
    return std::make_unique<LocalReader>(path);
}

std::unique_ptr<IFileWriter> LocalFileSystem::openWrite(const std::string& path)
{
    return std::make_unique<LocalWriter>(path);
}

} // namespace winssh::vfs
