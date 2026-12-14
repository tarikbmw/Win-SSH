#include "MainWindow.h"

#include "AppSettings.h"
#include "FileOperation.h"
#include "FilePanel.h"
#include "Language.h"
#include "OperationDialog.h"
#include "OperationsPanel.h"
#include "ProfileManagerDialog.h"
#include "ProfileStore.h"
#include "RemoteConnection.h"
#include "RemoteEditor.h"
#include "SettingsDialog.h"
#include "TerminalWidget.h"
#include "winssh/transfer/Operation.h"
#include "winssh/vfs/LocalFileSystem.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QtConcurrentRun>

#include <atomic>
#include <map>
#include <utility>

using namespace winssh;

namespace {

QString appTitle()
{
    return Language::text("app.title");
}

// True if the private key file is protected by a passphrase.
bool keyNeedsPassphrase(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false; // connecting will report the real problem
    const QByteArray content = file.read(64 * 1024);

    if (content.contains("ENCRYPTED")) // classic PEM formats
        return true;
    const qsizetype begin = content.indexOf("-----BEGIN OPENSSH PRIVATE KEY-----");
    if (begin < 0)
        return false;
    // OpenSSH format: "openssh-key-v1\0", then the cipher name as a
    // length-prefixed string; "none" means not encrypted.
    const qsizetype bodyStart = content.indexOf('\n', begin) + 1;
    const QByteArray head = QByteArray::fromBase64(content.mid(bodyStart, 120).replace('\n', "").replace('\r', "").left(64));
    return !head.mid(15 + 4).startsWith("none");
}

// The path as one word for a POSIX shell: in single quotes when it holds
// anything but plain characters.
QString shellQuoted(const QString& path)
{
    static const QString plain = QStringLiteral(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._-+,:@%=");
    bool isPlain = !path.isEmpty();
    for (const QChar c : path)
        isPlain = isPlain && plain.contains(c);
    if (isPlain)
        return path;
    QString quoted = path;
    quoted.replace('\'', QStringLiteral("'\\''"));
    return '\'' + quoted + '\'';
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_localFileSystem(std::make_shared<vfs::LocalFileSystem>())
    , m_left(new FilePanel)
    , m_right(new FilePanel)
    , m_console(new TerminalWidget)
    , m_history(new OperationsPanel)
    , m_editor(new RemoteEditor(this))
    , m_panelSplitter(new QSplitter(Qt::Horizontal))
    , m_bottomSplitter(new QSplitter(Qt::Horizontal))
    , m_mainSplitter(new QSplitter(Qt::Vertical))
{
    setWindowTitle(appTitle());
    resize(1200, 760);

    m_panelSplitter->addWidget(m_left);
    m_panelSplitter->addWidget(m_right);
    m_panelSplitter->setChildrenCollapsible(false);

    m_bottomSplitter->addWidget(m_console);
    m_bottomSplitter->addWidget(m_history);
    m_bottomSplitter->setChildrenCollapsible(false);
    m_bottomSplitter->setStretchFactor(0, 3);
    m_bottomSplitter->setStretchFactor(1, 2);

    m_mainSplitter->addWidget(m_panelSplitter);
    m_mainSplitter->addWidget(m_bottomSplitter);
    m_mainSplitter->setStretchFactor(0, 3);
    m_mainSplitter->setStretchFactor(1, 1);

    setCentralWidget(m_mainSplitter);
    createMenus();
    statusBar()->showMessage(Language::text("status.notConnected"));
    loadSettings();
    applyAppearance();

    for (FilePanel* panel : {m_left, m_right}) {
        connect(panel, &FilePanel::errorOccurred, this,
                [this](const QString& message) { statusBar()->showMessage(message, 8000); });
        connect(panel, &FilePanel::copyRequested, this, [this, panel] { copyToOtherPanel(panel); });
        connect(panel, &FilePanel::queueRequested, this, [this, panel] { copyToOtherPanel(panel, true); });
        connect(panel, &FilePanel::pathToConsoleRequested, this, &MainWindow::typePathInConsole);
        connect(panel, &FilePanel::viewRequested, this, [this, panel] { viewFile(panel); });
        connect(panel, &FilePanel::editRequested, this, [this, panel] { editFile(panel); });
        connect(panel, &FilePanel::deleteRequested, this, [this, panel] { deleteSelected(panel); });
        connect(panel, &FilePanel::newFolderRequested, this, [this, panel] { createFolder(panel); });
        connect(panel, &FilePanel::sudoRequested, this, [this, panel] { enableSudo(panel); });
        connect(panel, &FilePanel::panelDropped, this, [this, panel] { copyToOtherPanel(otherPanel(panel)); });
        connect(panel, &FilePanel::filesDropped, this,
                [this, panel](const QStringList& paths) { copyDroppedFiles(panel, paths); });
        panel->setFileSystem(m_localFileSystem, panel == m_left ? m_leftLocalPath : m_rightLocalPath, true,
                             Language::text("panel.local"));
    }

    connect(m_editor, &RemoteEditor::message, this, [this](const QString& text, int timeoutMs) {
        if (text.isEmpty())
            statusBar()->clearMessage();
        else
            statusBar()->showMessage(text, timeoutMs);
    });

    m_console->showMessage(Language::text("console.welcome"));
    // Keys and mouse actions in the terminal go to the remote shell.
    connect(m_console, &TerminalWidget::input, this, [this](const QByteArray& data) {
        if (m_isConnected)
            m_connection->sendToShell(data);
    });
    connect(m_console, &TerminalWidget::sizeChanged, this, [this](int columns, int rows) {
        if (m_isConnected)
            m_connection->resizeShell(columns, rows);
    });
    connect(m_history, &OperationsPanel::showRequested, this,
            [this](FileOperation* op) { showOperationDialog(op, 0); });
    connect(m_console, &TerminalWidget::clicked, this, [this] {
        if (!m_connection) // neither connected nor connecting
            manageProfiles();
    }, Qt::QueuedConnection); // let the click finish before a dialog opens

    m_left->setFocus();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    const QStringList uploading = m_editor->uploading();
    if (!uploading.isEmpty()) {
        const auto answer = QMessageBox::question(this, appTitle(),
                                                  Language::text("edit.confirmExit").arg(uploading.join('\n')));
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }
    if (m_history->hasActive()) {
        const auto answer = QMessageBox::question(this, appTitle(), Language::text("ops.confirmExit"));
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
        m_history->cancelAll(); // the operations wait for their threads when destroyed
    }
    saveSettings();
    QMainWindow::closeEvent(event);
}

// All settings live in one INI file next to the profiles, on every platform
// (so nothing goes to the Windows registry).
void MainWindow::loadSettings()
{
    const QSettings settings(ProfileStore::settingsPath(), QSettings::IniFormat);

    restoreGeometry(settings.value("window/geometry").toByteArray());
    m_panelSplitter->restoreState(settings.value("window/panelSplitter").toByteArray());
    m_mainSplitter->restoreState(settings.value("window/mainSplitter").toByteArray());
    m_bottomSplitter->restoreState(settings.value("window/bottomSplitter").toByteArray());
    {
        const QSignalBlocker blocker(m_fullScreenAction); // the geometry may restore full screen
        m_fullScreenAction->setChecked(isFullScreen());
    }
    m_showConsoleAction->setChecked(settings.value("view/console", true).toBool());
    m_showStatusBarAction->setChecked(settings.value("view/statusBar", true).toBool());
    m_showHistoryAction->setChecked(settings.value("view/history", true).toBool());

    const auto localFolder = [&settings](const char* key) {
        const QString path = settings.value(key).toString();
        return !path.isEmpty() && QDir(path).exists() ? path : QDir::homePath();
    };
    m_leftLocalPath = localFolder("panels/leftPath");
    m_rightLocalPath = localFolder("panels/rightPath");
}

void MainWindow::saveSettings()
{
    if (m_left->isLocal() && !m_left->currentPath().isEmpty())
        m_leftLocalPath = m_left->currentPath();
    if (m_right->isLocal() && !m_right->currentPath().isEmpty())
        m_rightLocalPath = m_right->currentPath();

    QSettings settings(ProfileStore::settingsPath(), QSettings::IniFormat);
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/panelSplitter", m_panelSplitter->saveState());
    settings.setValue("window/mainSplitter", m_mainSplitter->saveState());
    settings.setValue("window/bottomSplitter", m_bottomSplitter->saveState());
    settings.setValue("view/console", m_showConsoleAction->isChecked());
    settings.setValue("view/statusBar", m_showStatusBarAction->isChecked());
    settings.setValue("view/history", m_showHistoryAction->isChecked());
    settings.setValue("panels/leftPath", m_leftLocalPath);
    settings.setValue("panels/rightPath", m_rightLocalPath);
}

void MainWindow::createMenus()
{
    QMenu* profiles = menuBar()->addMenu(Language::text("menu.profiles"));
    QAction* manage = profiles->addAction(Language::text("menu.profiles.manage"), this, &MainWindow::manageProfiles);
    manage->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
    m_disconnectAction = profiles->addAction(Language::text("menu.profiles.disconnect"), this, [this] {
        disconnectFromServer(Language::text("console.disconnected"));
    });
    m_disconnectAction->setEnabled(false);
    profiles->addSeparator();
    QAction* exit = profiles->addAction(Language::text("menu.profiles.exit"), this, &QWidget::close);
    exit->setShortcut(QKeySequence::Quit);

    QMenu* view = menuBar()->addMenu(Language::text("menu.view"));
    m_showConsoleAction = view->addAction(Language::text("menu.view.console"));
    m_showConsoleAction->setCheckable(true);
    m_showConsoleAction->setChecked(true);
    m_showConsoleAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
    connect(m_showConsoleAction, &QAction::toggled, this, [this](bool shown) {
        m_console->setVisible(shown);
        if (!shown)
            m_maximizeConsoleAction->setChecked(false); // bring the panels back
        updateBottomVisibility();
    });

    // The history of copies and deletes, next to the console.
    m_showHistoryAction = view->addAction(Language::text("menu.view.history"));
    m_showHistoryAction->setCheckable(true);
    m_showHistoryAction->setChecked(true);
    m_showHistoryAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
    connect(m_showHistoryAction, &QAction::toggled, this, [this](bool shown) {
        if (shown)
            m_maximizeConsoleAction->setChecked(false);
        m_history->setVisible(shown && !m_maximizeConsoleAction->isChecked());
        updateBottomVisibility();
    });

    // The console takes the whole window; the file panels are hidden meanwhile.
    m_maximizeConsoleAction = view->addAction(Language::text("menu.view.maximizeConsole"));
    m_maximizeConsoleAction->setCheckable(true);
    m_maximizeConsoleAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    connect(m_maximizeConsoleAction, &QAction::toggled, this, [this](bool maximized) {
        if (maximized)
            m_showConsoleAction->setChecked(true);
        m_panelSplitter->setVisible(!maximized);
        m_history->setVisible(!maximized && m_showHistoryAction->isChecked());
        updateBottomVisibility();
        if (maximized)
            m_console->setFocus();
    });

    m_fullScreenAction = view->addAction(Language::text("menu.view.fullScreen"));
    m_fullScreenAction->setCheckable(true);
    m_fullScreenAction->setShortcut(QKeySequence(Qt::Key_F11));
    connect(m_fullScreenAction, &QAction::toggled, this, [this](bool fullScreen) {
        if (fullScreen) {
            m_wasMaximized = isMaximized();
            showFullScreen();
        } else if (m_wasMaximized) {
            showMaximized();
        } else {
            showNormal();
        }
    });
    view->addSeparator();

    m_showStatusBarAction = view->addAction(Language::text("menu.view.statusBar"));
    m_showStatusBarAction->setCheckable(true);
    m_showStatusBarAction->setChecked(true);
    connect(m_showStatusBarAction, &QAction::toggled, statusBar(), &QWidget::setVisible);

    menuBar()->addAction(Language::text("menu.settings"), this, &MainWindow::openSettings);

    QMenu* help = menuBar()->addMenu(Language::text("menu.help"));
    help->addAction(Language::text("menu.help.about"), this, &MainWindow::showAbout);
    help->addAction(Language::text("menu.help.aboutQt"), qApp, &QApplication::aboutQt);
}

// The bottom area is hidden when neither the console nor the history is shown.
void MainWindow::updateBottomVisibility()
{
    m_bottomSplitter->setVisible(!m_console->isHidden() || !m_history->isHidden());
}

void MainWindow::openSettings()
{
    SettingsDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted)
        applyAppearance();
}

void MainWindow::applyAppearance()
{
    const AppSettings::Appearance a = AppSettings::appearance();
    m_left->setAppearance(a.panelFontSize, a.panelText, a.panelBackground);
    m_right->setAppearance(a.panelFontSize, a.panelText, a.panelBackground);
    m_history->setAppearance(a.panelFontSize, a.panelText, a.panelBackground);
    m_console->setAppearance(a.terminalFontSize, a.terminalText, a.terminalBackground);
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, Language::text("about.title"),
                       Language::text("about.text")
                           .arg(QApplication::applicationVersion()));
}

void MainWindow::manageProfiles()
{
    ProfileManagerDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted && dialog.profileToConnect())
        connectToProfile(*dialog.profileToConnect());
}

void MainWindow::connectToProfile(const Profile& profile)
{
    if (m_connection && !m_isConnected) {
        statusBar()->showMessage(Language::text("status.stillConnecting").arg(m_connection->label()), 5000);
        return;
    }
    if (m_connection) {
        const auto answer = QMessageBox::question(
            this, appTitle(), Language::text("connect.confirmSwitch")
                              .arg(m_connection->label(), profile.label()));
        if (answer != QMessageBox::Yes)
            return;
        disconnectFromServer(Language::text("console.disconnected"));
    }

    // Passwords and passphrases are asked for each time and kept only in memory.
    QString secret;
    bool ok = true;
    if (profile.auth == Profile::Auth::Password) {
        secret = QInputDialog::getText(this, Language::text("connect.promptTitle").arg(profile.name),
                                       Language::text("connect.passwordPrompt").arg(profile.label()), QLineEdit::Password, {}, &ok);
    } else if (profile.auth == Profile::Auth::KeyFile && keyNeedsPassphrase(profile.keyPath)) {
        secret = QInputDialog::getText(this, Language::text("connect.promptTitle").arg(profile.name),
                                       Language::text("connect.passphrasePrompt").arg(QDir::toNativeSeparators(profile.keyPath)),
                                       QLineEdit::Password, {}, &ok);
    }
    if (!ok)
        return;
    QString sudoPassword;
    if (profile.sudoFiles) {
        sudoPassword = QInputDialog::getText(this, Language::text("connect.promptTitle").arg(profile.name),
                                             Language::text("connect.sudoPasswordPrompt").arg(profile.user),
                                             QLineEdit::Password, {}, &ok);
        if (!ok)
            return;
    }

    auto* connection = new RemoteConnection(this);
    m_connection = connection;
    statusBar()->showMessage(Language::text("status.connecting").arg(profile.label()));

    connect(connection, &RemoteConnection::failed, this, [this, connection](const QString& message) {
        connection->deleteLater();
        m_connection.clear();
        statusBar()->showMessage(Language::text("status.notConnected"));
        QMessageBox::warning(this, appTitle(), Language::text("connect.failed").arg(connection->label(), message));
    });
    connect(connection, &RemoteConnection::connected, this, [this, connection] {
        m_isConnected = true;
        m_disconnectAction->setEnabled(true);
        if (m_right->isLocal())
            m_rightLocalPath = m_right->currentPath(); // to come back to after disconnecting
        m_right->setFileSystem(connection->fileSystem(), connection->startPath(), false,
                               connection->label() + (connection->sudoFiles() ? Language::text("panel.sudoSuffix") : QString()));
        m_right->setSudoFiles(connection->sudoFiles());
        updateCopyActionTexts();
        m_console->reset();
        // The window may have been resized while the connection was being made.
        connection->resizeShell(m_console->columns(), m_console->rows());
        setWindowTitle(Language::text("window.titleConnected").arg(connection->label(), appTitle()));
        statusBar()->showMessage(Language::text("status.connected").arg(connection->label()));
        m_console->setFocus();
    });
    connect(connection, &RemoteConnection::sudoEnabled, this, [this, connection] {
        if (m_connection != connection)
            return;
        const std::shared_ptr<vfs::IFileSystem> previous = m_right->fileSystem();
        m_editor->replaceFileSystem(previous, connection->fileSystem());
        const QString path = m_right->currentPath().isEmpty() ? connection->startPath() : m_right->currentPath();
        m_right->setFileSystem(connection->fileSystem(), path, false,
                               connection->label() + Language::text("panel.sudoSuffix"));
        m_right->setSudoFiles(true);
        updateCopyActionTexts();
        statusBar()->showMessage(Language::text("status.sudoEnabled").arg(connection->label()), 8000);
    });
    connect(connection, &RemoteConnection::sudoFailed, this, [this, connection](const QString& message) {
        statusBar()->showMessage(Language::text("status.connected").arg(connection->label()));
        QMessageBox::warning(this, appTitle(), Language::text("sudo.failed").arg(message));
    });
    connect(connection, &RemoteConnection::shellOutput, m_console, &TerminalWidget::feed);
    connect(connection, &RemoteConnection::closed, this,
            [this] { disconnectFromServer(Language::text("console.connectionClosed")); });

    connection->open(profile, secret, sudoPassword, m_console->columns(), m_console->rows());
}

void MainWindow::disconnectFromServer(const QString& consoleMessage)
{
    if (!m_connection)
        return;
    const bool wasConnected = m_isConnected;
    m_isConnected = false;
    m_connection->disconnect(this);
    m_connection->disconnect(m_console);
    m_connection->deleteLater();
    m_connection.clear();
    m_disconnectAction->setEnabled(false);

    const QStringList edited = m_editor->stopAll(); // their changes can no longer be uploaded
    if (wasConnected) {
        m_right->setFileSystem(m_localFileSystem, m_rightLocalPath, true, Language::text("panel.local"));
        updateCopyActionTexts();
        m_console->leaveFullScreenModes(); // in case mc, nano or similar was still running
        m_console->showMessage(consoleMessage);
    }
    setWindowTitle(appTitle());
    if (edited.isEmpty())
        statusBar()->showMessage(Language::text("status.notConnected"));
    else
        statusBar()->showMessage(Language::text("edit.stopped").arg(edited.size()));
}

void MainWindow::updateCopyActionTexts()
{
    for (FilePanel* panel : {m_left, m_right}) {
        const FilePanel* other = panel == m_left ? m_right : m_left;
        if (panel->isLocal() && !other->isLocal()) {
            panel->setCopyActionText(Language::text("panel.upload"));
            panel->setQueueActionText(Language::text("panel.queueUpload"));
        } else if (!panel->isLocal() && other->isLocal()) {
            panel->setCopyActionText(Language::text("panel.download"));
            panel->setQueueActionText(Language::text("panel.queueDownload"));
        } else {
            panel->setCopyActionText(Language::text("panel.copyToOther"));
            panel->setQueueActionText(Language::text("panel.queueCopy"));
        }
    }
}

void MainWindow::copyToOtherPanel(FilePanel* source, bool queued)
{
    const std::vector<vfs::FileEntry> entries = source->selectedEntries();
    if (entries.empty()) {
        statusBar()->showMessage(Language::text("status.selectFirst"), 5000);
        return;
    }
    copyIntoPanel(source->fileSystem(), source->currentPath(), entries, otherPanel(source), {}, queued);
}

void MainWindow::typePathInConsole(const QString& path, bool changeDirectory)
{
    if (!m_isConnected || path.isEmpty())
        return;
    // A plain path is followed by a space, ready for the next word.
    const QString text = changeDirectory ? QStringLiteral("cd ") + shellQuoted(path) : shellQuoted(path) + ' ';
    m_connection->sendToShell(text.toUtf8());
    m_showConsoleAction->setChecked(true);
    m_console->setFocus();
}

// Files and folders dragged in from another program. They may come from
// several folders; each folder's items are copied in turn.
void MainWindow::copyDroppedFiles(FilePanel* target, const QStringList& localPaths)
{
    auto groups = std::make_shared<std::map<QString, std::vector<vfs::FileEntry>>>();
    for (const QString& path : localPaths) {
        try {
            (*groups)[QFileInfo(path).path()].push_back(m_localFileSystem->stat(path.toStdString()));
        } catch (const vfs::FileSystemError&) {
            // Gone since the drag started: nothing to copy.
        }
    }

    auto copyNext = std::make_shared<std::function<void()>>();
    *copyNext = [this, groups, target = QPointer<FilePanel>(target), copyNext] {
        if (groups->empty() || !target) {
            *copyNext = nullptr; // releases the reference this function holds to itself
            return;
        }
        const auto first = groups->begin();
        const QString folder = first->first;
        const std::vector<vfs::FileEntry> entries = std::move(first->second);
        groups->erase(first);
        copyIntoPanel(m_localFileSystem, folder, entries, target, *copyNext);
    };
    (*copyNext)();
}

// Copies the entries into the folder shown by the target panel, after asking
// about items that would be overwritten. next, if given, runs afterwards,
// also when this copy was declined or failed.
void MainWindow::copyIntoPanel(std::shared_ptr<vfs::IFileSystem> sourceFs, const QString& sourceFolder,
                               const std::vector<vfs::FileEntry>& entries, FilePanel* target,
                               std::function<void()> next, bool queued)
{
    const auto proceed = [&next] {
        if (next)
            next();
    };
    if (sourceFs == target->fileSystem() && sourceFolder == target->currentPath()) {
        QMessageBox::information(this, appTitle(), Language::text("copy.sameFolder"));
        proceed();
        return;
    }

    QStringList existing;
    for (const vfs::FileEntry& entry : entries) {
        if (target->hasEntry(QString::fromStdString(entry.name)))
            existing << QString::fromStdString(entry.name);
    }
    if (!existing.isEmpty()) {
        const QString names = existing.size() <= 5 ? existing.join('\n')
                                                   : existing.mid(0, 5).join('\n') + Language::text("copy.andMore").arg(existing.size() - 5);
        const auto answer = QMessageBox::question(
            this, appTitle(), Language::text("copy.confirmOverwrite")
                              .arg(target->currentPath(), names));
        if (answer != QMessageBox::Yes) {
            proceed();
            return;
        }
    }

    // next runs after the first run, whatever its result; a retry does not run it again.
    auto pending = std::make_shared<std::function<void()>>(std::move(next));
    runCopy(sourceFs, sourceFolder, entries, target->fileSystem(), target->currentPath(),
            [target = QPointer<FilePanel>(target), pending](bool) {
                if (target)
                    target->refresh(); // also after a failure: some items may have arrived
                if (*pending)
                    std::exchange(*pending, nullptr)();
            },
            queued);
}

void MainWindow::runTask(const QString& busyText, std::function<void()> work,
                         std::function<void(const QString&)> done)
{
    // Appears only if the work takes a while. It has no Cancel button:
    // the operations run through it cannot be stopped half-way safely.
    auto* progress = new QProgressDialog(busyText, QString(), 0, 0, this);
    progress->setWindowTitle(appTitle());
    progress->setWindowModality(Qt::WindowModal);
    progress->setCancelButton(nullptr);
    progress->setMinimumDuration(500);

    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [watcher, progress, done] {
        watcher->deleteLater();
        progress->deleteLater();
        done(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([work] {
        try {
            work();
        } catch (const std::exception& e) {
            return QString::fromUtf8(e.what());
        }
        return QString();
    }));
}

void MainWindow::deleteSelected(FilePanel* panel)
{
    const std::vector<vfs::FileEntry> entries = panel->selectedEntries();
    if (entries.empty())
        return;

    QStringList names;
    bool hasFolder = false;
    for (const vfs::FileEntry& entry : entries) {
        names << QString::fromStdString(entry.name);
        hasFolder = hasFolder || (entry.isDirectory && !entry.isSymlink);
    }
    QString question;
    if (names.size() == 1) {
        question = Language::text("delete.confirmOne").arg(names.first());
    } else {
        const QString list = names.size() <= 8 ? names.join('\n')
                                               : names.mid(0, 8).join('\n') + Language::text("copy.andMore").arg(names.size() - 8);
        question = Language::text("delete.confirmMany").arg(names.size()).arg(list);
    }
    if (hasFolder)
        question += Language::text("delete.foldersNote");
    question += Language::text("delete.permanentNote").arg(panel->isLocal() ? QDir::toNativeSeparators(panel->currentPath())
                                                                               : panel->currentPath());

    QMessageBox box(QMessageBox::Warning, appTitle(), question, QMessageBox::NoButton, this);
    QPushButton* confirm = box.addButton(Language::text("panel.delete"), QMessageBox::DestructiveRole);
    box.setDefaultButton(box.addButton(QMessageBox::Cancel));
    box.exec();
    if (box.clickedButton() != confirm)
        return;

    const QString title = Language::text("ops.deleteTitle")
                              .arg(itemsText(entries), locationText(panel->fileSystem(), panel->currentPath()));
    startOperation(FileOperation::remove(panel->fileSystem(), panel->currentPath(), entries, title),
                   [panel = QPointer<FilePanel>(panel)](FileOperation*) {
                       if (panel)
                           panel->refresh(); // also after a failure: some items may be gone
                   });
}

void MainWindow::createFolder(FilePanel* panel)
{
    if (panel->currentPath().isEmpty())
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, Language::text("newFolder.title"),
                                               Language::text("newFolder.prompt"), QLineEdit::Normal, {}, &ok)
                             .trimmed();
    if (!ok)
        return;
    if (name.isEmpty() || name.contains('/') || name.contains('\\') || name == "." || name == "..") {
        QMessageBox::warning(this, appTitle(), Language::text("newFolder.invalid"));
        return;
    }

    runTask(Language::text("newFolder.title"),
            [fileSystem = panel->fileSystem(), path = (panel->currentPath() + '/' + name).toStdString()] {
                fileSystem->makeDirectory(path);
            },
            [this, panel = QPointer<FilePanel>(panel), name](const QString& error) {
                if (!error.isEmpty()) {
                    QMessageBox::warning(this, appTitle(), Language::text("newFolder.failed").arg(error));
                    return;
                }
                if (panel)
                    panel->navigateTo(panel->currentPath(), name); // reload, with the new folder selected
            });
}

void MainWindow::enableSudo(FilePanel* panel)
{
    if (!m_isConnected || !m_connection || panel->isLocal() || m_connection->sudoFiles())
        return;
    if (m_connection->sudoPending()) {
        statusBar()->showMessage(Language::text("status.sudoEnabling").arg(m_connection->label()), 5000);
        return;
    }

    bool ok = false;
    const QString password = QInputDialog::getText(this, Language::text("connect.promptTitle").arg(m_connection->label()),
                                                   Language::text("connect.sudoPasswordPrompt").arg(m_connection->label()),
                                                   QLineEdit::Password, {}, &ok);
    if (!ok)
        return;
    statusBar()->showMessage(Language::text("status.sudoEnabling").arg(m_connection->label()));
    m_connection->enableSudo(password);
}

// Copies on worker threads, with a progress dialog and an entry in the
// history. Errors and cancelling are reported to the user here; onRunEnded
// then gets true only for a full success. A failed copy can be run again, so
// onRunEnded may be called more than once.
void MainWindow::runCopy(std::shared_ptr<vfs::IFileSystem> sourceFs, const QString& fromFolder,
                         const std::vector<vfs::FileEntry>& entries, std::shared_ptr<vfs::IFileSystem> targetFs,
                         const QString& toFolder, std::function<void(bool)> onRunEnded, bool queued)
{
    const QString title = Language::text("ops.copyTitle")
                              .arg(itemsText(entries), locationText(sourceFs, fromFolder), locationText(targetFs, toFolder));
    FileOperation* op = FileOperation::copy(endpointFor(sourceFs), fromFolder, entries, endpointFor(targetFs),
                                            toFolder, title);
    startOperation(op, [onRunEnded](FileOperation* finished) {
        if (onRunEnded)
            onRunEnded(finished->state() == FileOperation::State::Finished);
    }, queued);
}

void MainWindow::startOperation(FileOperation* op, std::function<void(FileOperation*)> onRunFinished, bool queued)
{
    m_history->add(op);
    connect(op, &FileOperation::runFinished, this, [this, op, onRunFinished] {
        if (onRunFinished)
            onRunFinished(op);
        reportOutcome(op);
    });
    if (queued) {
        // Waits in the history, where it is continued; reported there too.
        op->setInBackground(true);
        op->start(true);
        m_showHistoryAction->setChecked(true);
        statusBar()->showMessage(Language::text("status.queued").arg(op->title()), 5000);
        return;
    }
    op->start();
    showOperationDialog(op, 300); // short operations finish before it appears
}

void MainWindow::showOperationDialog(FileOperation* op, int delayMs)
{
    auto* dialog = new OperationDialog(op, this);
    // Sent to the background: the history is where it can be followed.
    connect(dialog, &QDialog::rejected, this, [this] { m_showHistoryAction->setChecked(true); });
    QTimer::singleShot(delayMs, dialog, [dialog, op = QPointer<FileOperation>(op)] {
        if (op && op->isActive())
            dialog->show();
    });
}

void MainWindow::reportOutcome(FileOperation* op)
{
    const bool isCopy = op->kind() == FileOperation::Kind::Copy;
    switch (op->state()) {
    case FileOperation::State::Finished:
        statusBar()->showMessage(Language::text(isCopy ? "status.copied" : "status.deleted").arg(op->progress().itemsTotal),
                                 5000);
        break;
    case FileOperation::State::Cancelled:
        statusBar()->showMessage(Language::text(isCopy ? "status.copyCancelled" : "status.deleteCancelled"), 5000);
        break;
    case FileOperation::State::Failed: {
        if (op->inBackground()) {
            statusBar()->showMessage(Language::text("ops.failedInBackground").arg(op->title()), 10000);
            break;
        }
        QMessageBox box(QMessageBox::Warning, appTitle(),
                        Language::text(isCopy ? "copy.failed" : "delete.failed").arg(op->error()), QMessageBox::NoButton,
                        this);
        box.setInformativeText(Language::text("ops.retryNote"));
        QPushButton* retry = box.addButton(Language::text("ops.retry"), QMessageBox::AcceptRole);
        box.setDefaultButton(box.addButton(QMessageBox::Close));
        box.exec();
        if (box.clickedButton() == retry && op->canRetry()) {
            op->start();
            showOperationDialog(op, 300);
        }
        break;
    }
    case FileOperation::State::Running:
    case FileOperation::State::Paused:
        break;
    }
}

transfer::Endpoint MainWindow::endpointFor(const std::shared_ptr<vfs::IFileSystem>& fileSystem) const
{
    transfer::Endpoint endpoint{fileSystem, {}};
    if (m_connection && m_isConnected && fileSystem == m_connection->fileSystem())
        endpoint.openExtra = m_connection->extraConnectionOpener();
    return endpoint;
}

QString MainWindow::locationText(const std::shared_ptr<vfs::IFileSystem>& fileSystem, const QString& folder) const
{
    if (fileSystem == m_localFileSystem)
        return QDir::toNativeSeparators(folder);
    if (m_connection && fileSystem == m_connection->fileSystem())
        return m_connection->label() + ':' + folder;
    return folder;
}

QString MainWindow::itemsText(const std::vector<vfs::FileEntry>& entries)
{
    if (entries.size() == 1)
        return Language::text("ops.oneItem").arg(QString::fromStdString(entries.front().name));
    return Language::text("ops.manyItems").arg(entries.size());
}

// Opens the panel's current file in the program the system associates with
// it. A remote file is first downloaded to a temporary folder, which is
// removed when the application closes; changes made there are not uploaded.
void MainWindow::viewFile(FilePanel* panel)
{
    const std::optional<vfs::FileEntry> entry = panel->currentEntry();
    if (!entry || entry->isDirectory)
        return;
    const QString name = QString::fromStdString(entry->name);

    const auto open = [this](const QString& localPath) {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(localPath)))
            QMessageBox::warning(this, appTitle(), Language::text("view.openFailed").arg(QDir::toNativeSeparators(localPath)));
    };

    if (panel->isLocal()) {
        open(panel->currentPath() + '/' + name);
        return;
    }

    const QString folder = newTemporaryFolder();
    if (folder.isEmpty())
        return;
    runCopy(panel->fileSystem(), panel->currentPath(), {*entry}, m_localFileSystem, folder,
            [open, path = folder + '/' + name](bool succeeded) {
                if (succeeded)
                    open(path);
            });
}

// A fresh folder per file, so equal names from different folders do not collide.
QString MainWindow::newTemporaryFolder()
{
    const QString folder = m_viewFolder.filePath(QString::number(++m_viewCounter));
    if (!m_viewFolder.isValid() || !QDir().mkpath(folder)) {
        QMessageBox::warning(this, appTitle(), Language::text("view.noTempFolder").arg(QDir::toNativeSeparators(QDir::tempPath())));
        return {};
    }
    return folder;
}

void MainWindow::editFile(FilePanel* panel)
{
    const std::optional<vfs::FileEntry> entry = panel->currentEntry();
    if (!entry || entry->isDirectory)
        return;
    const QString name = QString::fromStdString(entry->name);
    const QString fromFolder = panel->currentPath();
    const QString path = QDir::cleanPath(fromFolder + '/' + name);

    if (panel->isLocal()) {
        RemoteEditor::openInEditor(this, path); // saved where it is: nothing to upload
        return;
    }

    const std::shared_ptr<vfs::IFileSystem> fileSystem = panel->fileSystem();
    if (m_editor->reopen(fileSystem, path))
        return;
    const QString folder = newTemporaryFolder();
    if (folder.isEmpty())
        return;

    // The server file's state is read before the download: if it changes in
    // between, the first upload finds the difference and asks, rather than
    // applying the changes to content they were not made to.
    auto remoteState = std::make_shared<vfs::FileEntry>();
    runTask(Language::text("edit.opening"),
            [fileSystem, remotePath = path.toStdString(), remoteState] { *remoteState = fileSystem->stat(remotePath); },
            [this, fileSystem, fromFolder, entry = *entry, folder, path, remoteState](const QString& error) {
                if (!error.isEmpty()) {
                    QMessageBox::warning(this, appTitle(), Language::text("edit.openFailed").arg(error));
                    return;
                }
                const QString label = locationText(fileSystem, path);
                runCopy(fileSystem, fromFolder, {entry}, m_localFileSystem, folder,
                        [this, fileSystem, path, localPath = folder + '/' + QString::fromStdString(entry.name),
                         remoteState, label](bool succeeded) {
                            const bool stillConnected = m_isConnected && m_connection->fileSystem() == fileSystem;
                            if (succeeded && stillConnected)
                                m_editor->start(fileSystem, path, localPath, *remoteState, label);
                        });
            });
}
