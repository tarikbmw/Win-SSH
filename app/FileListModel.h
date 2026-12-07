#pragma once

#include "winssh/vfs/FileSystem.h"

#include <QAbstractTableModel>
#include <QIcon>

#include <vector>

// Table model for one directory listing: directories first, then files,
// with an optional ".." row at the top.
class FileListModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column { Name, Size, Modified, ColumnCount };

    explicit FileListModel(QObject* parent = nullptr);

    void setEntries(std::vector<winssh::vfs::FileEntry> entries, bool hasParent);

    bool isParentRow(const QModelIndex& index) const;
    // Returns nullptr for the ".." row and for invalid indexes.
    const winssh::vfs::FileEntry* entryAt(const QModelIndex& index) const;
    // Row of the entry with this name, or -1.
    int rowOfName(const QString& name) const;

    // Dragged rows carry this format, with the panel id as data, so a panel
    // can tell a drag from the other panel from one that came from outside.
    static const char* const kPanelMimeType;
    // localDirectory is the folder shown if it is a local one (the dragged
    // items are then also offered to other programs as files), else empty.
    void setDragSource(const QString& panelId, const QString& localDirectory);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }

private:
    std::vector<winssh::vfs::FileEntry> m_entries;
    bool m_hasParent = false;
    QString m_panelId;
    QString m_localDirectory;
    QIcon m_directoryIcon;
    QIcon m_fileIcon;
};
