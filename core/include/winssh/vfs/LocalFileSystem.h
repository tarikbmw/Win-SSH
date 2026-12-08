#pragma once

#include "winssh/vfs/FileSystem.h"

namespace winssh::vfs {

class LocalFileSystem final : public IFileSystem {
public:
    std::vector<FileEntry> list(const std::string& path) override;
    FileEntry stat(const std::string& path) override;
    void makeDirectory(const std::string& path) override;
    void rename(const std::string& from, const std::string& to) override;
    void remove(const std::string& path, bool recursive) override;
    std::unique_ptr<IFileReader> openRead(const std::string& path) override;
    std::unique_ptr<IFileWriter> openWrite(const std::string& path) override;
    std::unique_ptr<IFilePatcher> openPatch(const std::string& path) override;
};

} // namespace winssh::vfs
