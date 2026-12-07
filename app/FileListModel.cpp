#include "FileListModel.h"

#include "Language.h"

#include <QApplication>
#include <QDateTime>
#include <QLocale>
#include <QMimeData>
#include <QStyle>
#include <QUrl>

#include <algorithm>

using winssh::vfs::FileEntry;

FileListModel::FileListModel(QObject* parent)
    : QAbstractTableModel(parent)
    , m_directoryIcon(QApplication::style()->standardIcon(QStyle::SP_DirIcon))
    , m_fileIcon(QApplication::style()->standardIcon(QStyle::SP_FileIcon))
{
}

const char* const FileListModel::kPanelMimeType = "application/x-bitstore-winssh-panel";

void FileListModel::setDragSource(const QString& panelId, const QString& localDirectory)
{
    m_panelId = panelId;
    m_localDirectory = localDirectory;
}

Qt::ItemFlags FileListModel::flags(const QModelIndex& index) const
{
    Qt::ItemFlags result = QAbstractTableModel::flags(index);
    if (entryAt(index))
        result |= Qt::ItemIsDragEnabled; // everything except the ".." row
    return result;
}

QStringList FileListModel::mimeTypes() const
{
    return {QString::fromLatin1(kPanelMimeType), QStringLiteral("text/uri-list")};
}

QMimeData* FileListModel::mimeData(const QModelIndexList& indexes) const
{
    auto* data = new QMimeData;
    data->setData(QString::fromLatin1(kPanelMimeType), m_panelId.toUtf8());
    if (!m_localDirectory.isEmpty()) {
        QList<QUrl> urls;
        for (const QModelIndex& index : indexes) {
            const FileEntry* entry = index.column() == Name ? entryAt(index) : nullptr;
            if (entry)
                urls << QUrl::fromLocalFile(m_localDirectory + '/' + QString::fromStdString(entry->name));
        }
        data->setUrls(urls);
    }
    return data;
}

void FileListModel::setEntries(std::vector<FileEntry> entries, bool hasParent)
{
    std::sort(entries.begin(), entries.end(), [](const FileEntry& a, const FileEntry& b) {
        if (a.isDirectory != b.isDirectory)
            return a.isDirectory;
        return QString::fromStdString(a.name).compare(QString::fromStdString(b.name), Qt::CaseInsensitive) < 0;
    });

    beginResetModel();
    m_entries = std::move(entries);
    m_hasParent = hasParent;
    endResetModel();
}

bool FileListModel::isParentRow(const QModelIndex& index) const
{
    return index.isValid() && m_hasParent && index.row() == 0;
}

const FileEntry* FileListModel::entryAt(const QModelIndex& index) const
{
    if (!index.isValid() || isParentRow(index))
        return nullptr;
    return &m_entries[static_cast<std::size_t>(index.row() - (m_hasParent ? 1 : 0))];
}

int FileListModel::rowOfName(const QString& name) const
{
    const std::string utf8 = name.toStdString();
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].name == utf8)
            return static_cast<int>(i) + (m_hasParent ? 1 : 0);
    }
    return -1;
}

int FileListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size()) + (m_hasParent ? 1 : 0);
}

int FileListModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant FileListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid())
        return {};

    if (role == Qt::TextAlignmentRole && index.column() == Size)
        return int(Qt::AlignRight | Qt::AlignVCenter);

    const FileEntry* entry = entryAt(index);
    if (!entry) { // the ".." row
        if (index.column() != Name)
            return {};
        if (role == Qt::DisplayRole)
            return QStringLiteral("..");
        if (role == Qt::DecorationRole)
            return m_directoryIcon;
        return {};
    }

    if (role == Qt::DecorationRole && index.column() == Name)
        return entry->isDirectory ? m_directoryIcon : m_fileIcon;

    if (role != Qt::DisplayRole)
        return {};

    switch (index.column()) {
    case Name:
        return QString::fromStdString(entry->name);
    case Size:
        if (entry->isDirectory)
            return Language::text("panel.directoryMark");
        return QLocale().formattedDataSize(static_cast<qint64>(entry->size));
    case Modified: {
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(entry->modified.time_since_epoch());
        return QLocale().toString(QDateTime::fromSecsSinceEpoch(seconds.count()), QLocale::ShortFormat);
    }
    default:
        return {};
    }
}

QVariant FileListModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Name:
        return Language::text("panel.column.name");
    case Size:
        return Language::text("panel.column.size");
    case Modified:
        return Language::text("panel.column.modified");
    default:
        return {};
    }
}
