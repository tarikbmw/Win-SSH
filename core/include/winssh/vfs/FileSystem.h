#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace winssh::vfs {

struct FileEntry {
    std::string name;
    bool isDirectory = false; // follows symlinks: true for a link to a directory
    bool isSymlink = false;
    std::uint64_t size = 0;
    std::chrono::system_clock::time_point modified;
    std::uint32_t permissions = 0; // POSIX mode bits (0777 mask)
};

class FileSystemError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class IFileReader {
public:
    virtual ~IFileReader() = default;
    // Reads up to size bytes. Returns 0 at end of file.
    virtual std::size_t read(char* buffer, std::size_t size) = 0;
};

class IFileWriter {
public:
    virtual ~IFileWriter() = default;
    virtual void write(const char* data, std::size_t size) = 0;
    // Flushes and closes; reports errors that the destructor would have to swallow.
    virtual void close() = 0;
};

// Changes an existing file in place: writes at any offset and shortens it.
// Bytes not written keep their content.
class IFilePatcher {
public:
    virtual ~IFilePatcher() = default;
    virtual void write(std::uint64_t offset, const char* data, std::size_t size) = 0;
    // Cuts the file to size bytes (applied by close() at the latest).
    virtual void truncate(std::uint64_t size) = 0;
    // Flushes and closes; reports errors that the destructor would have to swallow.
    virtual void close() = 0;
};

// Common interface for local and remote (SFTP) file systems.
// All paths and names are UTF-8 and use '/' as separator.
// Operations throw FileSystemError on failure.
// Implementations are safe to call from any thread.
class IFileSystem {
public:
    virtual ~IFileSystem() = default;

    virtual std::vector<FileEntry> list(const std::string& path) = 0;
    virtual FileEntry stat(const std::string& path) = 0;
    virtual void makeDirectory(const std::string& path) = 0;
    virtual void rename(const std::string& from, const std::string& to) = 0;
    virtual void remove(const std::string& path, bool recursive) = 0;

    virtual std::unique_ptr<IFileReader> openRead(const std::string& path) = 0;
    // Creates the file, or truncates an existing one.
    virtual std::unique_ptr<IFileWriter> openWrite(const std::string& path) = 0;
    // Opens an existing file for changes in place; it is neither created nor truncated.
    virtual std::unique_ptr<IFilePatcher> openPatch(const std::string& path) = 0;
};

} // namespace winssh::vfs
