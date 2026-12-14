#pragma once

#include "winssh/vfs/FileSystem.h"

#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

class FileListModel;
class QColor;
class QLabel;
class QLineEdit;
class QMimeData;
class QModelIndex;
class QTreeView;

// One file panel: a path bar and the listing of the current directory.
// Works on any IFileSystem, so the same panel serves local and remote folders.
// Listings are read on a worker thread.
class FilePanel : public QWidget {
    Q_OBJECT

public:
    explicit FilePanel(QWidget* parent = nullptr);

    // Switches the panel to another file system and shows startPath.
    // isLocal selects local path rules (drive letters, native separators).
    void setFileSystem(std::shared_ptr<winssh::vfs::IFileSystem> fileSystem, const QString& startPath, bool isLocal,
                       const QString& label);

    std::shared_ptr<winssh::vfs::IFileSystem> fileSystem() const { return m_fileSystem; }
    bool isLocal() const { return m_isLocal; }
    QString currentPath() const { return m_path; }
    std::vector<winssh::vfs::FileEntry> selectedEntries() const;
    bool hasEntry(const QString& name) const;
    // The entry under the cursor; empty on the ".." row or in an empty list.
    std::optional<winssh::vfs::FileEntry> currentEntry() const;

    // Shows the given directory. On failure the panel stays where it was and
    // errorOccurred is emitted. selectName, if given, becomes the current row.
    void navigateTo(const QString& path, const QString& selectName = {});
    void refresh();
    void goUp();

    // Font size in points and colours of the file list.
    void setAppearance(int fontSize, const QColor& text, const QColor& background);

    // Text of the "copy to the other panel" command, e.g. "Upload".
    void setCopyActionText(const QString& text) { m_copyActionText = text; }
    // Text of the "add to the queue, paused" command, e.g. "Add to Download Queue".
    void setQueueActionText(const QString& text) { m_queueActionText = text; }
    void setSudoFiles(bool enabled) { m_sudoFiles = enabled; }

signals:
    void errorOccurred(const QString& message);
    // The user asked to copy the selection to the other panel (F5).
    void copyRequested();
    // The user asked to queue a copy of the selection to the other panel,
    // paused until continued in the operations history.
    void queueRequested();
    // The user asked to view the current file (F3).
    void viewRequested();
    // The user asked to edit the current file (F4).
    void editRequested();
    // The user asked to delete the selection (F8 or Delete).
    void deleteRequested();
    // The user asked for a new folder here (F7).
    void newFolderRequested();
    // The selection of the other panel was dragged onto this one.
    void panelDropped();
    // Files or folders were dragged here from another program.
    void filesDropped(const QStringList& localPaths);
    // The user asked to type a path into the console; with changeDirectory,
    // as a "cd" command.
    void pathToConsoleRequested(const QString& path, bool changeDirectory);
    void sudoRequested();

private:
    void openIndex(const QModelIndex& index);
    void showContextMenu(const QPoint& position);
    QString panelId() const;
    bool canAcceptDrop(const QMimeData* data) const;
    void handleDrop(const QMimeData* data);
    void updateDragSource();
    bool isRoot() const;
    QString displayPath(const QString& path) const;

    std::shared_ptr<winssh::vfs::IFileSystem> m_fileSystem;
    bool m_isLocal = true;
    bool m_sudoFiles = false;
    QString m_path;
    quint64 m_request = 0; // identifies the newest listing request
    QString m_copyActionText;
    QString m_queueActionText;
    QLabel* m_label;
    QLineEdit* m_pathEdit;
    QTreeView* m_view;
    FileListModel* m_model;
};
