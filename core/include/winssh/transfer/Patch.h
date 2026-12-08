#pragma once

#include "winssh/vfs/FileSystem.h"

#include <cstdint>
#include <string>

namespace winssh::transfer {

// Uploading the changes of a file edited locally.

struct PatchStats {
    std::uint64_t bytesWritten = 0; // sent to the target
    std::uint64_t size = 0;         // of the file now
    bool changed = false;           // false when the files were equal
};

// Makes the target file, which must hold the same bytes as the local file
// basePath, equal to the local file editedPath, writing only what differs.
//
// While the size stays the same, only the changed runs of bytes are written.
// A file cannot have bytes inserted or removed in the middle, so when the size
// changed everything from the first changed byte to the end is written, and
// the file is cut when it got shorter. Nothing is written if the files are
// equal. Throws FileSystemError; the target may then be partly changed.
PatchStats patchFile(vfs::IFileSystem& local, const std::string& basePath, const std::string& editedPath,
                     vfs::IFileSystem& target, const std::string& targetPath);

// Replaces the target file's content with the local file, all of it. Creates
// the target if it does not exist. Throws FileSystemError.
PatchStats replaceFile(vfs::IFileSystem& local, const std::string& editedPath, vfs::IFileSystem& target,
                       const std::string& targetPath);

} // namespace winssh::transfer
