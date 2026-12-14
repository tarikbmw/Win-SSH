#pragma once

#include "winssh/vfs/FileSystem.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QStringList>

#include <memory>
#include <vector>

class QWidget;

// Files of a server being edited on this computer. Each one was downloaded to
// a folder of its own and opened in an editor; each time the editor saves it,
// its changes are uploaded. Only the bytes that differ are sent (see
// winssh::transfer::patchFile), after checking that the file on the server
// has not changed since it was opened or last uploaded; if it has, the user
// decides whether to overwrite it.
class RemoteEditor : public QObject {
    Q_OBJECT

public:
    explicit RemoteEditor(QWidget* dialogParent);
    ~RemoteEditor() override;

    // Opens a local file in the editor chosen in the settings. Tells the user
    // and returns false if the editor could not be started.
    static bool openInEditor(QWidget* dialogParent, const QString& localPath);

    // If the server file is being edited already, opens its local copy in
    // the editor again and returns true.
    bool reopen(const std::shared_ptr<winssh::vfs::IFileSystem>& fileSystem, const QString& remotePath);

    // Starts editing: localPath was just downloaded from remotePath, and
    // remoteState is the server file as it was before the download. The
    // local file must be alone in its folder. label names the file in messages.
    void start(std::shared_ptr<winssh::vfs::IFileSystem> fileSystem, const QString& remotePath,
               const QString& localPath, const winssh::vfs::FileEntry& remoteState, const QString& label);

    // Moves open editing sessions to a replacement connection to the same server.
    void replaceFileSystem(const std::shared_ptr<winssh::vfs::IFileSystem>& previous,
                           const std::shared_ptr<winssh::vfs::IFileSystem>& replacement);

    // Stops watching every file, as the connection ends. Returns their labels.
    QStringList stopAll();
    // Labels of the files whose changes are being uploaded now.
    QStringList uploading() const;

signals:
    void message(const QString& text, int timeoutMs);

private:
    struct Session;
    struct Result;

    std::shared_ptr<Session> sessionFor(const QString& watchedPath) const;
    void checkForChanges(const std::shared_ptr<Session>& session);
    void upload(const std::shared_ptr<Session>& session, bool whole);
    void uploadEnded(const std::shared_ptr<Session>& session, const Result& result);

    QWidget* m_dialogParent;
    QFileSystemWatcher m_watcher;
    std::vector<std::shared_ptr<Session>> m_sessions;
};
