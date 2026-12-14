#include "RemoteEditor.h"

#include "AppSettings.h"
#include "Language.h"
#include "OperationText.h"
#include "winssh/transfer/Patch.h"
#include "winssh/vfs/LocalFileSystem.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QtConcurrentRun>

#include <algorithm>

using namespace winssh;

struct RemoteEditor::Session {
    std::shared_ptr<vfs::IFileSystem> fileSystem;
    QString remotePath;
    QString localPath;
    QString folder;       // holds only the local file
    QString basePath;     // the file as it is on the server, to compare with
    QString snapshotPath; // what is being uploaded, while the editor may save again
    QString label;

    vfs::FileEntry remote;    // the server file as last seen
    bool remoteKnown = true;  // false after a failed upload: the server file may be half written
    QDateTime syncedModified; // the local file as last uploaded or downloaded
    qint64 syncedSize = -1;

    QTimer settle; // editors may write a file in several steps: wait for them to finish
    bool uploading = false;
    bool changedMeanwhile = false;
    bool asking = false;
    bool stopped = false;
};

struct RemoteEditor::Result {
    enum class Kind { Done, Conflict, Failed };
    Kind kind = Kind::Failed;
    QString error;
    vfs::FileEntry remote;
    transfer::PatchStats stats;
    bool whole = false;
    QDateTime localModified; // of the local file when the upload started
    qint64 localSize = 0;
};

RemoteEditor::RemoteEditor(QWidget* dialogParent)
    : QObject(dialogParent)
    , m_dialogParent(dialogParent)
{
    // The folder is watched too: many editors save by writing a new file and
    // renaming it over the old one, after which the file itself is no longer watched.
    const auto changed = [this](const QString& path) {
        if (const std::shared_ptr<Session> session = sessionFor(path))
            session->settle.start();
    };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, changed);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, changed);
}

RemoteEditor::~RemoteEditor() = default;

bool RemoteEditor::openInEditor(QWidget* dialogParent, const QString& localPath)
{
    const QString file = QDir::toNativeSeparators(localPath);
    const QString command = AppSettings::editor();
    bool started = false;
    if (!command.isEmpty()) {
        QStringList arguments = QProcess::splitCommand(command);
        if (!arguments.isEmpty()) {
            const QString program = arguments.takeFirst();
            started = QProcess::startDetached(program, arguments << file);
        }
    } else {
        // A text editor, not the program for the file type: on Windows that
        // would run a .bat or .js file instead of opening it.
#if defined(Q_OS_WIN)
        started = QProcess::startDetached(QStringLiteral("notepad.exe"), {file});
#elif defined(Q_OS_MACOS)
        started = QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-t"), file});
#else
        started = QDesktopServices::openUrl(QUrl::fromLocalFile(localPath));
#endif
    }
    if (!started) {
        QMessageBox::warning(dialogParent, Language::text("app.title"),
                             Language::text("edit.editorFailed")
                                 .arg(command.isEmpty() ? Language::text("settings.editorDefault") : command));
    }
    return started;
}

bool RemoteEditor::reopen(const std::shared_ptr<vfs::IFileSystem>& fileSystem, const QString& remotePath)
{
    for (const std::shared_ptr<Session>& session : m_sessions) {
        if (session->fileSystem == fileSystem && session->remotePath == remotePath && QFile::exists(session->localPath)) {
            openInEditor(m_dialogParent, session->localPath);
            return true;
        }
    }
    return false;
}

void RemoteEditor::start(std::shared_ptr<vfs::IFileSystem> fileSystem, const QString& remotePath,
                         const QString& localPath, const vfs::FileEntry& remoteState, const QString& label)
{
    if (reopen(fileSystem, remotePath)) // downloaded twice meanwhile
        return;

    auto session = std::make_shared<Session>();
    session->fileSystem = std::move(fileSystem);
    session->remotePath = remotePath;
    session->localPath = localPath;
    session->folder = QFileInfo(localPath).path();
    session->basePath = session->folder + QStringLiteral(".base");
    session->snapshotPath = session->folder + QStringLiteral(".upload");
    session->label = label;
    session->remote = remoteState;
    const QFileInfo info(localPath);
    session->syncedModified = info.lastModified();
    session->syncedSize = info.size();

    QFile::remove(session->basePath);
    if (!QFile::copy(localPath, session->basePath)) {
        QMessageBox::warning(m_dialogParent, Language::text("app.title"),
                             Language::text("edit.openFailed").arg(QDir::toNativeSeparators(session->basePath)));
        return;
    }

    session->settle.setSingleShot(true);
    session->settle.setInterval(700);
    connect(&session->settle, &QTimer::timeout, this,
            [this, weak = std::weak_ptr<Session>(session)] {
                if (const std::shared_ptr<Session> s = weak.lock())
                    checkForChanges(s);
            });
    m_watcher.addPath(session->localPath);
    m_watcher.addPath(session->folder);
    m_sessions.push_back(session);

    openInEditor(m_dialogParent, localPath);
    emit message(Language::text("edit.started").arg(label), 8000);
}

std::shared_ptr<RemoteEditor::Session> RemoteEditor::sessionFor(const QString& watchedPath) const
{
    for (const std::shared_ptr<Session>& session : m_sessions) {
        if (session->localPath == watchedPath || session->folder == watchedPath)
            return session;
    }
    return nullptr;
}

void RemoteEditor::replaceFileSystem(const std::shared_ptr<vfs::IFileSystem>& previous,
                                     const std::shared_ptr<vfs::IFileSystem>& replacement)
{
    for (const std::shared_ptr<Session>& session : m_sessions) {
        if (session->fileSystem == previous)
            session->fileSystem = replacement;
    }
}

QStringList RemoteEditor::stopAll()
{
    QStringList labels;
    for (const std::shared_ptr<Session>& session : m_sessions) {
        session->stopped = true;
        session->settle.stop();
        labels << session->label;
    }
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    m_sessions.clear(); // an upload still running keeps its session until it ends
    return labels;
}

QStringList RemoteEditor::uploading() const
{
    QStringList labels;
    for (const std::shared_ptr<Session>& session : m_sessions) {
        if (session->uploading)
            labels << session->label;
    }
    return labels;
}

void RemoteEditor::checkForChanges(const std::shared_ptr<Session>& session)
{
    if (session->stopped)
        return;
    if (session->uploading || session->asking) {
        session->changedMeanwhile = true; // looked at again when the upload ends
        return;
    }
    const QFileInfo info(session->localPath);
    if (!info.exists())
        return; // being replaced: the folder will change again when the new file is in place
    if (!m_watcher.files().contains(session->localPath))
        m_watcher.addPath(session->localPath);
    if (info.lastModified() == session->syncedModified && info.size() == session->syncedSize)
        return; // something else in the folder changed, such as an editor's backup file
    upload(session, !session->remoteKnown);
}

// whole sends the entire file, without checking the server's copy first.
void RemoteEditor::upload(const std::shared_ptr<Session>& session, bool whole)
{
    session->uploading = true;
    session->changedMeanwhile = false;
    emit message(Language::text("edit.uploading").arg(session->label), 0);

    Result prepared;
    prepared.whole = whole;
    const QFileInfo info(session->localPath);
    prepared.localModified = info.lastModified();
    prepared.localSize = info.size();

    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, session] {
        watcher->deleteLater();
        uploadEnded(session, watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([prepared, fileSystem = session->fileSystem,
                                          remotePath = session->remotePath.toStdString(),
                                          localPath = session->localPath, basePath = session->basePath,
                                          snapshotPath = session->snapshotPath, expected = session->remote] {
        Result result = prepared;
        try {
            // The editor may save again meanwhile: the upload works on a copy.
            QFile::remove(snapshotPath);
            if (!QFile::copy(localPath, snapshotPath))
                throw vfs::FileSystemError("Cannot read " + QDir::toNativeSeparators(localPath).toStdString());

            vfs::LocalFileSystem local;
            if (prepared.whole) {
                result.stats = transfer::replaceFile(local, snapshotPath.toStdString(), *fileSystem, remotePath);
            } else {
                // The changes apply only to the content they were made to.
                vfs::FileEntry now;
                try {
                    now = fileSystem->stat(remotePath);
                } catch (const vfs::FileSystemError&) {
                    result.kind = Result::Kind::Conflict; // removed, or out of reach: the user decides
                    return result;
                }
                if (now.size != expected.size || now.modified != expected.modified) {
                    result.kind = Result::Kind::Conflict;
                    return result;
                }
                result.stats = transfer::patchFile(local, basePath.toStdString(), snapshotPath.toStdString(),
                                                   *fileSystem, remotePath);
            }
            result.remote = fileSystem->stat(remotePath);

            // What was sent is what the server has now: the base of the next changes.
            QFile::remove(basePath);
            if (!QFile::rename(snapshotPath, basePath))
                throw vfs::FileSystemError("Cannot write " + QDir::toNativeSeparators(basePath).toStdString());
            result.kind = Result::Kind::Done;
        } catch (const std::exception& e) {
            result.kind = Result::Kind::Failed;
            result.error = QString::fromUtf8(e.what());
        }
        return result;
    }));
}

void RemoteEditor::uploadEnded(const std::shared_ptr<Session>& session, const Result& result)
{
    session->uploading = false;
    if (session->stopped) {
        emit message(Language::text(result.kind == Result::Kind::Done ? "edit.uploadedLast" : "edit.notUploaded")
                         .arg(session->label),
                     10000);
        return;
    }
    const QString title = Language::text("app.title");

    switch (result.kind) {
    case Result::Kind::Done:
        session->remote = result.remote;
        session->remoteKnown = true;
        session->syncedModified = result.localModified;
        session->syncedSize = result.localSize;
        if (!result.stats.changed)
            emit message(Language::text("edit.noChanges").arg(session->label), 5000);
        else
            emit message(Language::text("edit.uploaded")
                             .arg(session->label, OperationText::size(result.stats.bytesWritten),
                                  OperationText::size(result.stats.size)),
                         10000);
        break;

    case Result::Kind::Conflict: {
        emit message(QString(), 0);
        QMessageBox box(QMessageBox::Warning, title, Language::text("edit.conflict").arg(session->label),
                        QMessageBox::NoButton, m_dialogParent);
        QPushButton* overwrite = box.addButton(Language::text("edit.overwrite"), QMessageBox::DestructiveRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        session->asking = true;
        box.exec();
        session->asking = false;
        if (session->stopped)
            return;
        if (box.clickedButton() == overwrite) {
            upload(session, true);
            return;
        }
        // Not asked again until the file is saved again.
        session->syncedModified = result.localModified;
        session->syncedSize = result.localSize;
        emit message(Language::text("edit.notUploaded").arg(session->label), 10000);
        break;
    }

    case Result::Kind::Failed: {
        // The server's copy may be half written now: the next upload sends everything.
        session->remoteKnown = false;
        emit message(QString(), 0);
        QMessageBox box(QMessageBox::Warning, title,
                        Language::text("edit.failed").arg(session->label, result.error), QMessageBox::NoButton,
                        m_dialogParent);
        QPushButton* retry = box.addButton(Language::text("ops.retry"), QMessageBox::AcceptRole);
        box.setDefaultButton(box.addButton(QMessageBox::Close));
        session->asking = true;
        box.exec();
        session->asking = false;
        if (session->stopped)
            return;
        if (box.clickedButton() == retry) {
            upload(session, true);
            return;
        }
        // Tried again when the file is saved again.
        session->syncedModified = result.localModified;
        session->syncedSize = result.localSize;
        emit message(Language::text("edit.notUploaded").arg(session->label), 10000);
        break;
    }
    }

    if (session->changedMeanwhile) {
        session->changedMeanwhile = false;
        checkForChanges(session);
    }
}
