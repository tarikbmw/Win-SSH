#pragma once

#include "Profile.h"

#include <QMainWindow>
#include <QPointer>
#include <QTemporaryDir>

#include <functional>
#include <memory>
#include <vector>

class FileOperation;
class FilePanel;
class OperationsPanel;
class QAction;
class QSplitter;
class RemoteConnection;
class TerminalWidget;
namespace winssh::vfs {
class IFileSystem;
struct FileEntry;
}
namespace winssh::transfer {
struct Endpoint;
}

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void createMenus();
    void loadSettings();
    void saveSettings();
    void showAbout();
    void openSettings();
    void applyAppearance();
    void manageProfiles();
    void connectToProfile(const Profile& profile);
    void disconnectFromServer(const QString& consoleMessage);
    void copyToOtherPanel(FilePanel* source);
    void copyIntoPanel(std::shared_ptr<winssh::vfs::IFileSystem> sourceFs, const QString& sourceFolder,
                       const std::vector<winssh::vfs::FileEntry>& entries, FilePanel* target,
                       std::function<void()> next = {});
    void copyDroppedFiles(FilePanel* target, const QStringList& localPaths);
    void deleteSelected(FilePanel* panel);
    void createFolder(FilePanel* panel);
    // Adds the operation to the history, starts it and shows its progress.
    // onRunFinished runs each time a run of it ends, before the result is reported.
    void startOperation(FileOperation* operation, std::function<void(FileOperation*)> onRunFinished);
    void showOperationDialog(FileOperation* operation, int delayMs);
    void reportOutcome(FileOperation* operation);
    // The file system for a copy; a server's one can open extra connections.
    winssh::transfer::Endpoint endpointFor(const std::shared_ptr<winssh::vfs::IFileSystem>& fileSystem) const;
    // A folder as shown in operation titles: native for local, "server:path" for remote.
    QString locationText(const std::shared_ptr<winssh::vfs::IFileSystem>& fileSystem, const QString& folder) const;
    static QString itemsText(const std::vector<winssh::vfs::FileEntry>& entries);
    void updateBottomVisibility();
    // Runs work on a worker thread; done gets the error text, empty on success.
    void runTask(const QString& busyText, std::function<void()> work, std::function<void(const QString&)> done);
    FilePanel* otherPanel(FilePanel* panel) const { return panel == m_left ? m_right : m_left; }
    void runCopy(std::shared_ptr<winssh::vfs::IFileSystem> sourceFs, const QString& fromFolder,
                 const std::vector<winssh::vfs::FileEntry>& entries,
                 std::shared_ptr<winssh::vfs::IFileSystem> targetFs, const QString& toFolder,
                 std::function<void(bool)> onRunEnded);
    void viewFile(FilePanel* panel);
    void updateCopyActionTexts();

    std::shared_ptr<winssh::vfs::IFileSystem> m_localFileSystem;
    FilePanel* m_left;
    FilePanel* m_right;
    TerminalWidget* m_console;
    OperationsPanel* m_history;
    QSplitter* m_panelSplitter;
    QSplitter* m_bottomSplitter; // console and operations history
    QSplitter* m_mainSplitter;
    QAction* m_disconnectAction = nullptr;
    QAction* m_showConsoleAction = nullptr;
    QAction* m_showHistoryAction = nullptr;
    QAction* m_showStatusBarAction = nullptr;
    QAction* m_maximizeConsoleAction = nullptr;
    QAction* m_fullScreenAction = nullptr;
    bool m_wasMaximized = false; // window state to return to after full screen
    // Last local folder of each panel; kept while a panel shows a server.
    QString m_leftLocalPath;
    QString m_rightLocalPath;
    QPointer<RemoteConnection> m_connection;
    bool m_isConnected = false;
    // Remote files opened with "View" are downloaded here; removed on exit.
    QTemporaryDir m_viewFolder;
    int m_viewCounter = 0;
};
