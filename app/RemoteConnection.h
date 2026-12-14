#pragma once

#include "Profile.h"

#include <QObject>

#include <functional>
#include <memory>

namespace winssh::ssh {
class SshShell;
}
namespace winssh::vfs {
class IFileSystem;
class SftpFileSystem;
struct SftpOptions;
}

// One connection to a server: an SFTP file system for the panel and a shell
// for the terminal (two SSH connections underneath). Connecting runs on a
// worker thread; all signals arrive on the thread that owns this object.
class RemoteConnection : public QObject {
    Q_OBJECT

public:
    explicit RemoteConnection(QWidget* dialogParent);
    ~RemoteConnection() override;

    // secret is the password or the key passphrase, depending on the profile.
    // sudoPassword is used only when sudoFiles is enabled in the profile.
    // columns and rows give the size of the terminal that will show the shell.
    // Ends with either connected() or failed().
    void open(const Profile& profile, const QString& secret, const QString& sudoPassword, int columns, int rows);

    std::shared_ptr<winssh::vfs::IFileSystem> fileSystem() const;
    // Opens one more SFTP connection to the same server, for an extra copy
    // thread. Blocks; to be called on a worker thread. Throws on failure.
    // Keeps working after this object is gone. Empty until connected.
    std::function<std::shared_ptr<winssh::vfs::IFileSystem>()> extraConnectionOpener() const { return m_openExtra; }
    QString startPath() const { return m_startPath; }
    QString label() const { return m_label; }
    bool sudoFiles() const { return m_sudoFiles; }
    bool sudoPending() const { return m_sudoPending; }

    // Opens a replacement root SFTP connection in the background. The shell
    // and the current connection stay active until sudoEnabled() is emitted.
    void enableSudo(const QString& password);

    void sendToShell(const QByteArray& data);
    void resizeShell(int columns, int rows);

signals:
    void connected();
    void failed(const QString& message);
    void sudoEnabled();
    void sudoFailed(const QString& message);
    // Raw bytes from the shell, for the terminal.
    void shellOutput(const QByteArray& data);
    // The shell ended (the user typed "exit") or the connection was lost.
    void closed();

private:
    bool askHostKey(const QString& host, int port, const QString& fingerprint);

    QWidget* m_dialogParent;
    QString m_label;
    QString m_startPath;
    std::shared_ptr<winssh::vfs::SftpFileSystem> m_fileSystem;
    std::shared_ptr<winssh::ssh::SshShell> m_shell;
    std::function<std::shared_ptr<winssh::vfs::SftpFileSystem>(const winssh::vfs::SftpOptions&)> m_openSftp;
    std::function<std::shared_ptr<winssh::vfs::IFileSystem>()> m_openExtra;
    bool m_sudoFiles = false;
    bool m_sudoPending = false;
};
