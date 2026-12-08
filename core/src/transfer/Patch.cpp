#include "winssh/transfer/Patch.h"

#include <memory>
#include <vector>

namespace winssh::transfer {

namespace {

constexpr std::size_t kChunk = 256 * 1024;
// Changed runs closer than this are sent as one write: a few equal bytes cost
// less than another request.
constexpr std::size_t kJoinGap = 256;

// Reads until the buffer is full or the file ends.
std::size_t readFull(vfs::IFileReader& reader, char* buffer, std::size_t size)
{
    std::size_t total = 0;
    while (total < size) {
        const std::size_t count = reader.read(buffer + total, size - total);
        if (count == 0)
            break;
        total += count;
    }
    return total;
}

} // namespace

PatchStats patchFile(vfs::IFileSystem& local, const std::string& basePath, const std::string& editedPath,
                     vfs::IFileSystem& target, const std::string& targetPath)
{
    const std::uint64_t baseSize = local.stat(basePath).size;
    const std::uint64_t editedSize = local.stat(editedPath).size;
    const bool sameSize = baseSize == editedSize;

    const std::unique_ptr<vfs::IFileReader> base = local.openRead(basePath);
    const std::unique_ptr<vfs::IFileReader> edited = local.openRead(editedPath);
    std::unique_ptr<vfs::IFilePatcher> out; // opened at the first change
    PatchStats stats;
    stats.size = editedSize;
    const auto write = [&](std::uint64_t offset, const char* data, std::size_t size) {
        if (!out)
            out = target.openPatch(targetPath);
        out->write(offset, data, size);
        stats.bytesWritten += size;
    };

    std::vector<char> oldBytes(kChunk);
    std::vector<char> newBytes(kChunk);
    std::uint64_t offset = 0;
    bool restChanged = false; // the size changed and a difference was found: the rest is written
    for (;;) {
        const std::size_t count = readFull(*edited, newBytes.data(), kChunk);
        if (count == 0)
            break;
        if (restChanged) {
            write(offset, newBytes.data(), count);
            offset += count;
            continue;
        }
        const std::size_t oldCount = readFull(*base, oldBytes.data(), count);
        if (sameSize && oldCount != count)
            throw vfs::FileSystemError("The file changed while its changes were being uploaded: " + editedPath);

        std::size_t i = 0;
        while (i < count) {
            while (i < oldCount && oldBytes[i] == newBytes[i])
                ++i;
            if (i >= count)
                break;
            if (!sameSize) {
                write(offset + i, newBytes.data() + i, count - i);
                restChanged = true;
                break;
            }
            // From the first changed byte to the last one before a long enough equal stretch.
            std::size_t last = i;
            for (std::size_t j = i + 1; j < count && j - last <= kJoinGap; ++j) {
                if (oldBytes[j] != newBytes[j])
                    last = j;
            }
            write(offset + i, newBytes.data() + i, last + 1 - i);
            i = last + 1;
        }
        offset += count;
    }

    if (editedSize < baseSize) {
        if (!out)
            out = target.openPatch(targetPath);
        out->truncate(editedSize);
    }
    if (out)
        out->close();
    stats.changed = out != nullptr;
    return stats;
}

PatchStats replaceFile(vfs::IFileSystem& local, const std::string& editedPath, vfs::IFileSystem& target,
                       const std::string& targetPath)
{
    const std::unique_ptr<vfs::IFileReader> in = local.openRead(editedPath);
    const std::unique_ptr<vfs::IFileWriter> out = target.openWrite(targetPath);
    std::vector<char> buffer(kChunk);
    PatchStats stats;
    while (const std::size_t count = in->read(buffer.data(), buffer.size())) {
        out->write(buffer.data(), count);
        stats.bytesWritten += count;
    }
    out->close();
    stats.size = stats.bytesWritten;
    stats.changed = true;
    return stats;
}

} // namespace winssh::transfer
