#include "RemoteConnection.h"

#include "Language.h"
#include "ProfileStore.h"
#include "winssh/ssh/SshSession.h"
#include "winssh/ssh/SshShell.h"
#include "winssh/vfs/SftpFileSystem.h"

#include <QDir>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QtConcurrentRun>

using namespace winssh;

namespace {

struct OpenResult {
    std::shared_ptr<vfs::SftpFileSystem> fileSystem;
    std::shared_ptr<ssh::SshShell> shell;
    QString startPath;
    QString error;
};

struct SudoResult {
    std::shared_ptr<vfs::SftpFileSystem> fileSystem;
    QString error;
};

// What the terminal widget emulates; the server picks key codes and colours by it.
const char kTerminalType[] = "xterm-256color";

} // namespace

RemoteConnection::RemoteConnection(QWidget* dialogParent)
    : QObject(dialogParent)
    , m_dialogParent(dialogParent)
{
}

RemoteConnection::~RemoteConnection()
{
    // Stops the reader thread before the rest of this object goes away.
    m_shell.reset();
}

std::shared_ptr<vfs::IFileSystem> RemoteConnection::fileSystem() const
{
    return m_fileSystem;
}

void RemoteConnection::open(const Profile& profile, const QString& secret, const QString& sudoPassword,
                            int columns, int rows)
{
    m_label = profile.label();

    ssh::ConnectionParams params;
    params.host = profile.host.toStdString();
    params.port = profile.port;
    params.user = profile.user.toStdString();
    params.knownHostsPath = QDir::toNativeSeparators(ProfileStore::knownHostsPath()).toStdString();
    switch (profile.auth) {
    case Profile::Auth::Password:
        params.auth = ssh::AuthMethod::Password;
        params.password = secret.toStdString();
        break;
    case Profile::Auth::KeyFile:
        params.auth = ssh::AuthMethod::KeyFile;
        params.keyPath = QDir::toNativeSeparators(profile.keyPath).toStdString();
        params.passphrase = secret.toStdString();
        break;
    case Profile::Auth::Agent:
        params.auth = ssh::AuthMethod::Agent;
        break;
    }
    vfs::SftpOptions options;
    options.useSudo = profile.sudoFiles;
    options.sudoPassword = sudoPassword.toStdString();

    // Runs on the worker thread; the question itself is shown on our thread.
    const ssh::HostKeyPrompt hostKeyPrompt = [self = QPointer<RemoteConnection>(this)](const ssh::HostKeyInfo& info) {
        bool accepted = false;
        if (!self)
            return false; // the window was closed while connecting
        QMetaObject::invokeMethod(
            self.data(),
            [&] {
                accepted = self->askHostKey(QString::fromStdString(info.host), info.port,
                                      QString::fromStdString(info.fingerprint));
            },
            Qt::BlockingQueuedConnection);
        return accepted;
    };
    m_openSftp = [params, hostKeyPrompt](const vfs::SftpOptions& options) {
        auto session = std::make_unique<ssh::SshSession>();
        session->connect(params, hostKeyPrompt);
        return std::make_shared<vfs::SftpFileSystem>(std::move(session), params, hostKeyPrompt, options);
    };

    auto* watcher = new QFutureWatcher<OpenResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, options] {
        watcher->deleteLater();
        const OpenResult result = watcher->result();
        if (!result.error.isEmpty()) {
            emit failed(result.error);
            return;
        }
        m_fileSystem = result.fileSystem;
        m_shell = result.shell;
        m_startPath = result.startPath;
        m_sudoFiles = options.useSudo;
        // The server's key is known by now, so the extra connections never
        // ask about it; a different key is refused as always.
        m_openExtra = [openSftp = m_openSftp, options]() -> std::shared_ptr<vfs::IFileSystem> {
            return openSftp(options);
        };

        m_shell->start(
            [this](std::string_view data) {
                QMetaObject::invokeMethod(
                    this,
                    [this, bytes = QByteArray(data.data(), qsizetype(data.size()))] { emit shellOutput(bytes); },
                    Qt::QueuedConnection);
            },
            [this] { QMetaObject::invokeMethod(this, &RemoteConnection::closed, Qt::QueuedConnection); });
        emit connected();
    });

    const std::string startFolder = profile.startFolder.toStdString();
    watcher->setFuture(QtConcurrent::run([params, options, hostKeyPrompt, startFolder, columns, rows] {
        OpenResult result;
        try {
            auto fileSession = std::make_unique<ssh::SshSession>();
            fileSession->connect(params, hostKeyPrompt);
            result.fileSystem = std::make_shared<vfs::SftpFileSystem>(std::move(fileSession), params, hostKeyPrompt, options);
            result.startPath = QString::fromStdString(result.fileSystem->realPath(startFolder.empty() ? "." : startFolder));

            auto shellSession = std::make_unique<ssh::SshSession>();
            shellSession->connect(params, hostKeyPrompt);
            result.shell = std::make_shared<ssh::SshShell>(std::move(shellSession), kTerminalType, columns, rows);
        } catch (const std::exception& e) {
            result = OpenResult{};
            result.error = QString::fromUtf8(e.what());
        }
        return result;
    }));
}

void RemoteConnection::enableSudo(const QString& password)
{
    if (m_sudoFiles || m_sudoPending || !m_openSftp)
        return;
    m_sudoPending = true;

    vfs::SftpOptions options;
    options.useSudo = true;
    options.sudoPassword = password.toStdString();
    const auto openSftp = m_openSftp;

    auto* watcher = new QFutureWatcher<SudoResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, options, openSftp] {
        watcher->deleteLater();
        m_sudoPending = false;
        const SudoResult result = watcher->result();
        if (!result.error.isEmpty()) {
            emit sudoFailed(result.error);
            return;
        }
        m_fileSystem = result.fileSystem;
        m_sudoFiles = true;
        m_openExtra = [openSftp, options]() -> std::shared_ptr<vfs::IFileSystem> {
            return openSftp(options);
        };
        emit sudoEnabled();
    });
    watcher->setFuture(QtConcurrent::run([openSftp, options] {
        SudoResult result;
        try {
            result.fileSystem = openSftp(options);
            result.fileSystem->realPath(".");
        } catch (const std::exception& e) {
            result.fileSystem.reset();
            result.error = QString::fromUtf8(e.what());
        }
        return result;
    }));
}

bool RemoteConnection::askHostKey(const QString& host, int port, const QString& fingerprint)
{
    QMessageBox box(QMessageBox::Question, Language::text("hostKey.title"),
                    Language::text("hostKey.text")
                        .arg(host)
                        .arg(port),
                    QMessageBox::NoButton, m_dialogParent);
    box.setInformativeText(Language::text("hostKey.details")
                               .arg(fingerprint));
    QPushButton* trust = box.addButton(Language::text("hostKey.trust"), QMessageBox::AcceptRole);
    box.setDefaultButton(box.addButton(QMessageBox::Cancel));
    box.exec();
    return box.clickedButton() == trust;
}

void RemoteConnection::resizeShell(int columns, int rows)
{
    if (m_shell)
        m_shell->resize(columns, rows);
}

void RemoteConnection::sendToShell(const QByteArray& data)
{
    if (m_shell)
        m_shell->write(std::string_view(data.constData(), std::size_t(data.size())));
}
