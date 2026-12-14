#pragma once

#include "winssh/ssh/SshSession.h"
#include "winssh/vfs/FileSystem.h"

#include <memory>

namespace winssh::vfs {

struct SftpOptions {
    bool useSudo = false;
    std::string sudoPassword;
};

// Remote file system over SFTP, on its own SSH connection.
// Calls are serialised internally, so it can be used from any thread.
class SftpFileSystem final : public IFileSystem {
public:
    // Takes a connected session and starts the SFTP subsystem. Keeps the
    // connection alive and reconnects with the same parameters after a drop.
    // With useSudo, starts the SFTP server through sudo -i instead.
    // Throws FileSystemError.
    SftpFileSystem(std::unique_ptr<ssh::SshSession> session, ssh::ConnectionParams params,
                   ssh::HostKeyPrompt hostKeyPrompt = {}, SftpOptions options = {});
    ~SftpFileSystem() override;

    // Resolves a path on the server; "." gives the start (home) folder.
    std::string realPath(const std::string& path);

    std::vector<FileEntry> list(const std::string& path) override;
    FileEntry stat(const std::string& path) override;
    void makeDirectory(const std::string& path) override;
    void rename(const std::string& from, const std::string& to) override;
    void remove(const std::string& path, bool recursive) override;
    std::unique_ptr<IFileReader> openRead(const std::string& path) override;
    std::unique_ptr<IFileWriter> openWrite(const std::string& path) override;
    std::unique_ptr<IFilePatcher> openPatch(const std::string& path) override;

    struct Connection;

private:
    std::shared_ptr<Connection> m_connection;
};

} // namespace winssh::vfs
