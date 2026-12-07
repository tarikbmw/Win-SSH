#pragma once

#include "winssh/transfer/Operation.h"

#include <QHash>
#include <QWidget>

#include <vector>

class FileOperation;
class QColor;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

// History of file operations, shown next to the console. Each operation is a
// row with its state; under it, every file copied or deleted and every
// failure. The buttons pause, continue, retry and cancel the selected
// operation, and clear the finished ones.
class OperationsPanel : public QWidget {
    Q_OBJECT

public:
    explicit OperationsPanel(QWidget* parent = nullptr);

    // Takes ownership. Call before starting the operation.
    void add(FileOperation* operation);
    bool hasActive() const;
    void cancelAll();

    void setAppearance(int fontSize, const QColor& text, const QColor& background);

signals:
    // The user asked to see the progress dialog of an operation (double click).
    void showRequested(FileOperation* operation);

private:
    void updateRow(FileOperation* op);
    void logItems(FileOperation* op, const std::vector<winssh::transfer::ItemEvent>& items);
    FileOperation* selectedOperation() const;
    FileOperation* operationOf(QTreeWidgetItem* item) const;
    void updateButtons();
    void clearFinished();
    void showContextMenu(const QPoint& position);

    QTreeWidget* m_tree;
    QToolButton* m_pause;
    QToolButton* m_resume;
    QToolButton* m_retry;
    QToolButton* m_cancel;
    QToolButton* m_clear;
    QHash<FileOperation*, QTreeWidgetItem*> m_rows;
    QHash<FileOperation*, int> m_hidden; // items not listed because of the limit
};
