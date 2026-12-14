#include "FilePanel.h"

#include "FileListModel.h"
#include "Language.h"

#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QShortcut>
#include <QTimer>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <functional>

using winssh::vfs::FileEntry;

namespace {

struct ListResult {
    std::vector<FileEntry> entries;
    QString error;
};

// The list view, accepting drops according to rules given by the panel.
// (QTreeView's own drop handling expects the model to take the data, which
// does not fit here: a drop starts a copy that the main window runs.)
class PanelView : public QTreeView {
public:
    std::function<bool(const QMimeData*)> canAccept;
    std::function<void(const QMimeData*)> dropped;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override { consider(event); }
    void dragMoveEvent(QDragMoveEvent* event) override { consider(event); }
    void dropEvent(QDropEvent* event) override
    {
        if (!canAccept(event->mimeData())) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
        dropped(event->mimeData());
    }

private:
    void consider(QDragMoveEvent* event)
    {
        if (canAccept(event->mimeData())) {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        } else {
            event->ignore();
        }
    }
};

QStringList localPathsOf(const QMimeData* data)
{
    QStringList paths;
    const QList<QUrl> urls = data->urls();
    for (const QUrl& url : urls) {
        if (url.isLocalFile())
            paths << QDir::cleanPath(url.toLocalFile());
    }
    return paths;
}

} // namespace

FilePanel::FilePanel(QWidget* parent)
    : QWidget(parent)
    , m_copyActionText(Language::text("panel.copyToOther"))
    , m_queueActionText(Language::text("panel.queueCopy"))
    , m_label(new QLabel)
    , m_pathEdit(new QLineEdit)
    , m_view(new PanelView)
    , m_model(new FileListModel(this))
{
    m_view->setModel(m_model);
    m_view->setRootIsDecorated(false);
    m_view->setItemsExpandable(false);
    m_view->setUniformRowHeights(true);
    m_view->setAllColumnsShowFocus(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setDragEnabled(true);
    m_view->setAcceptDrops(true);
    m_view->viewport()->setAcceptDrops(true);
    auto* view = static_cast<PanelView*>(m_view);
    view->canAccept = [this](const QMimeData* data) { return canAcceptDrop(data); };
    view->dropped = [this](const QMimeData* data) { handleDrop(data); };
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(FileListModel::Name, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(FileListModel::Size, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(FileListModel::Modified, QHeaderView::ResizeToContents);

    QFont bold = m_label->font();
    bold.setBold(true);
    m_label->setFont(bold);

    auto* top = new QHBoxLayout;
    top->setContentsMargins(4, 0, 0, 0);
    top->addWidget(m_label);
    top->addWidget(m_pathEdit, 1);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addLayout(top);
    layout->addWidget(m_view);
    setFocusProxy(m_view);

    connect(m_view, &QTreeView::activated, this, &FilePanel::openIndex);
    connect(m_view, &QTreeView::customContextMenuRequested, this, &FilePanel::showContextMenu);
    connect(m_pathEdit, &QLineEdit::returnPressed, this, [this] { navigateTo(m_pathEdit->text()); });

    auto* up = new QShortcut(QKeySequence(Qt::Key_Backspace), m_view);
    up->setContext(Qt::WidgetShortcut);
    connect(up, &QShortcut::activated, this, &FilePanel::goUp);
    auto* copy = new QShortcut(QKeySequence(Qt::Key_F5), m_view);
    copy->setContext(Qt::WidgetShortcut);
    connect(copy, &QShortcut::activated, this, &FilePanel::copyRequested);
    const auto addKey = [this](const QKeySequence& key, void (FilePanel::*signal)()) {
        auto* shortcut = new QShortcut(key, m_view);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, signal);
    };
    addKey(Qt::Key_F3, &FilePanel::viewRequested);
    addKey(Qt::Key_F4, &FilePanel::editRequested);
    addKey(Qt::Key_F7, &FilePanel::newFolderRequested);
    addKey(Qt::Key_F8, &FilePanel::deleteRequested);
    addKey(Qt::Key_Delete, &FilePanel::deleteRequested);
    auto* reload = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), m_view);
    reload->setContext(Qt::WidgetShortcut);
    connect(reload, &QShortcut::activated, this, &FilePanel::refresh);
    auto* sudoShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_U), m_view);
    sudoShortcut->setContext(Qt::WidgetShortcut);
    connect(sudoShortcut, &QShortcut::activated, this, [this] {
        if (!m_isLocal && !m_sudoFiles)
            emit sudoRequested();
    });
}

void FilePanel::setFileSystem(std::shared_ptr<winssh::vfs::IFileSystem> fileSystem, const QString& startPath,
                              bool isLocal, const QString& label)
{
    m_fileSystem = std::move(fileSystem);
    m_isLocal = isLocal;
    m_sudoFiles = false;
    m_label->setText(label);
    m_path.clear();
    m_model->setEntries({}, false);
    updateDragSource();
    m_pathEdit->setText(displayPath(startPath));
    navigateTo(startPath);
}

void FilePanel::setAppearance(int fontSize, const QColor& text, const QColor& background)
{
    QFont font = QApplication::font();
    font.setPointSize(fontSize);
    m_view->setFont(font);

    QPalette palette = QApplication::palette();
    palette.setColor(QPalette::Base, background);
    palette.setColor(QPalette::Text, text);
    m_view->setPalette(palette);
}

std::vector<FileEntry> FilePanel::selectedEntries() const
{
    std::vector<FileEntry> entries;
    const QModelIndexList rows = m_view->selectionModel()->selectedRows();
    for (const QModelIndex& index : rows) {
        if (const FileEntry* entry = m_model->entryAt(index))
            entries.push_back(*entry);
    }
    return entries;
}

std::optional<FileEntry> FilePanel::currentEntry() const
{
    const FileEntry* entry = m_model->entryAt(m_view->currentIndex());
    return entry ? std::optional<FileEntry>(*entry) : std::nullopt;
}

bool FilePanel::hasEntry(const QString& name) const
{
    return m_model->rowOfName(name) >= 0;
}

bool FilePanel::isRoot() const
{
    return m_isLocal ? QDir(m_path).isRoot() : m_path == QLatin1String("/");
}

QString FilePanel::displayPath(const QString& path) const
{
    return m_isLocal ? QDir::toNativeSeparators(path) : path;
}

void FilePanel::navigateTo(const QString& path, const QString& selectName)
{
    if (!m_fileSystem)
        return;

    QString target = path.trimmed();
    if (m_isLocal)
        target = QDir::fromNativeSeparators(target);
    const bool isAbsolute = m_isLocal ? QDir::isAbsolutePath(target) : target.startsWith('/');
    if (!isAbsolute && !m_path.isEmpty())
        target = m_path + '/' + target;
    target = QDir::cleanPath(target);

    const quint64 request = ++m_request;
    auto* watcher = new QFutureWatcher<ListResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, request, target, selectName] {
        watcher->deleteLater();
        if (request != m_request)
            return; // the user has already moved on

        const ListResult result = watcher->result();
        if (!result.error.isEmpty()) {
            m_pathEdit->setText(displayPath(m_path));
            emit errorOccurred(result.error);
            return;
        }

        m_path = target;
        m_model->setEntries(result.entries, !isRoot());
        updateDragSource();
        const int row = selectName.isEmpty() ? -1 : m_model->rowOfName(selectName);
        m_view->setCurrentIndex(m_model->index(std::max(row, 0), 0));
        if (m_pathEdit->hasFocus())
            m_view->setFocus();
        m_pathEdit->setText(displayPath(m_path));
    });

    watcher->setFuture(QtConcurrent::run([fileSystem = m_fileSystem, directory = target.toStdString()] {
        ListResult result;
        try {
            result.entries = fileSystem->list(directory);
        } catch (const std::exception& e) {
            result.error = QString::fromUtf8(e.what());
        }
        return result;
    }));
}

void FilePanel::refresh()
{
    const QModelIndex current = m_view->currentIndex();
    const FileEntry* entry = m_model->entryAt(current);
    navigateTo(m_path, entry ? QString::fromStdString(entry->name) : QString());
}

void FilePanel::goUp()
{
    if (m_path.isEmpty() || isRoot())
        return;
    const QFileInfo info(m_path);
    navigateTo(info.path(), info.fileName());
}

void FilePanel::openIndex(const QModelIndex& index)
{
    if (m_model->isParentRow(index)) {
        goUp();
        return;
    }
    const FileEntry* entry = m_model->entryAt(index);
    if (entry && entry->isDirectory)
        navigateTo(m_path + '/' + QString::fromStdString(entry->name));
}

QString FilePanel::panelId() const
{
    return QString::number(quintptr(this));
}

void FilePanel::updateDragSource()
{
    m_model->setDragSource(panelId(), m_isLocal ? m_path : QString());
}

bool FilePanel::canAcceptDrop(const QMimeData* data) const
{
    if (!m_fileSystem || m_path.isEmpty())
        return false;
    const QString panelFormat = QString::fromLatin1(FileListModel::kPanelMimeType);
    if (data->hasFormat(panelFormat))
        return data->data(panelFormat) != panelId().toUtf8(); // not onto itself
    return !localPathsOf(data).isEmpty();
}

void FilePanel::handleDrop(const QMimeData* data)
{
    // Reported after the drop has returned: the copy may ask questions, and
    // the program the drag came from must not be kept waiting meanwhile.
    if (data->hasFormat(QString::fromLatin1(FileListModel::kPanelMimeType))) {
        QTimer::singleShot(0, this, &FilePanel::panelDropped);
    } else {
        const QStringList paths = localPathsOf(data);
        QTimer::singleShot(0, this, [this, paths] { emit filesDropped(paths); });
    }
}

void FilePanel::showContextMenu(const QPoint& position)
{
    QMenu menu(this);
    const std::optional<FileEntry> current = currentEntry();
    QAction* view = menu.addAction(Language::text("panel.view") + QStringLiteral("\tF3"), this, &FilePanel::viewRequested);
    view->setEnabled(current && !current->isDirectory);
    QAction* edit = menu.addAction(Language::text("panel.edit") + QStringLiteral("\tF4"), this, &FilePanel::editRequested);
    edit->setEnabled(current && !current->isDirectory);
    const bool hasSelection = !selectedEntries().empty();
    QAction* copy = menu.addAction(m_copyActionText + QStringLiteral("\tF5"), this, &FilePanel::copyRequested);
    copy->setEnabled(hasSelection);
    QAction* queue = menu.addAction(m_queueActionText, this, &FilePanel::queueRequested);
    queue->setEnabled(hasSelection);
    menu.addSeparator();
    menu.addAction(Language::text("panel.newFolder") + QStringLiteral("\tF7"), this, &FilePanel::newFolderRequested);
    QAction* remove = menu.addAction(Language::text("panel.delete") + QStringLiteral("\tF8"), this,
                                     &FilePanel::deleteRequested);
    remove->setEnabled(hasSelection);
    menu.addSeparator();
    QAction* sudo = menu.addAction(Language::text("panel.sudoFiles") + QStringLiteral("\tCtrl+Shift+U"), this,
                                   &FilePanel::sudoRequested);
    sudo->setCheckable(true);
    sudo->setChecked(m_sudoFiles);
    sudo->setEnabled(!m_isLocal && !m_path.isEmpty() && !m_sudoFiles);
    menu.addSeparator();
    menu.addAction(Language::text("panel.refresh") + QStringLiteral("\tCtrl+R"), this, &FilePanel::refresh);
    menu.addSeparator();

    // The console is the server's shell, so only server paths mean anything there.
    const bool canUseConsole = !m_isLocal && !m_path.isEmpty();
    const QString itemPath = current ? QDir::cleanPath(m_path + '/' + QString::fromStdString(current->name)) : QString();
    QAction* path = menu.addAction(Language::text("panel.pathToConsole"), this,
                                   [this, itemPath] { emit pathToConsoleRequested(itemPath, false); });
    path->setEnabled(canUseConsole && current);
    // A folder's own path; for a file, or the ".." row, the folder shown.
    const QString folder = current && current->isDirectory ? itemPath : m_path;
    QAction* folderPath = menu.addAction(Language::text("panel.folderToConsole"), this,
                                         [this, folder] { emit pathToConsoleRequested(folder, true); });
    folderPath->setEnabled(canUseConsole);
    menu.exec(m_view->viewport()->mapToGlobal(position));
}
