#include "OperationsPanel.h"

#include "FileOperation.h"
#include "Language.h"
#include "OperationText.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

// Rows listed under one operation; a big folder would make the list slow.
constexpr int kMaxItemsPerOperation = 10000;

enum Column { TimeColumn, WhatColumn, StatusColumn };

QIcon stateIcon(const FileOperation& op)
{
    QStyle* style = QApplication::style();
    switch (op.state()) {
    case FileOperation::State::Running:
        return style->standardIcon(QStyle::SP_MediaPlay);
    case FileOperation::State::Paused:
        return style->standardIcon(QStyle::SP_MediaPause);
    case FileOperation::State::Finished:
        return style->standardIcon(QStyle::SP_DialogApplyButton);
    case FileOperation::State::Failed:
        return style->standardIcon(QStyle::SP_MessageBoxCritical);
    case FileOperation::State::Cancelled:
        return style->standardIcon(QStyle::SP_BrowserStop);
    }
    return {};
}

QString timeText(const QDateTime& time)
{
    return time.toString(QStringLiteral("HH:mm:ss"));
}

} // namespace

OperationsPanel::OperationsPanel(QWidget* parent)
    : QWidget(parent)
    , m_tree(new QTreeWidget)
    , m_pause(new QToolButton)
    , m_resume(new QToolButton)
    , m_retry(new QToolButton)
    , m_cancel(new QToolButton)
    , m_clear(new QToolButton)
{
    auto* heading = new QLabel(Language::text("ops.historyTitle"));
    QFont bold = heading->font();
    bold.setBold(true);
    heading->setFont(bold);

    QStyle* s = style();
    const auto setup = [](QToolButton* button, const QIcon& icon, const char* textId, const char* tipId) {
        button->setIcon(icon);
        button->setText(Language::text(textId));
        button->setToolTip(Language::text(tipId));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setAutoRaise(true);
    };
    setup(m_pause, s->standardIcon(QStyle::SP_MediaPause), "ops.pause", "ops.pauseTip");
    setup(m_resume, s->standardIcon(QStyle::SP_MediaPlay), "ops.resume", "ops.resumeTip");
    setup(m_retry, s->standardIcon(QStyle::SP_BrowserReload), "ops.retry", "ops.retryTip");
    setup(m_cancel, s->standardIcon(QStyle::SP_BrowserStop), "ops.cancel", "ops.cancelTip");
    setup(m_clear, s->standardIcon(QStyle::SP_DialogResetButton), "ops.clear", "ops.clearTip");

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(4, 2, 2, 2);
    bar->setSpacing(2);
    bar->addWidget(heading);
    bar->addStretch();
    for (QToolButton* button : {m_pause, m_resume, m_retry, m_cancel, m_clear})
        bar->addWidget(button);

    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({Language::text("ops.column.time"), Language::text("ops.column.what"),
                             Language::text("ops.column.status")});
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setTextElideMode(Qt::ElideMiddle);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(TimeColumn, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(WhatColumn, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(StatusColumn, QHeaderView::Interactive);
    m_tree->header()->resizeSection(StatusColumn, 220);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(bar);
    layout->addWidget(m_tree);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &OperationsPanel::updateButtons);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &OperationsPanel::showContextMenu);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        FileOperation* op = operationOf(item);
        if (op && op->isActive() && !item->parent())
            emit showRequested(op);
    });
    connect(m_pause, &QToolButton::clicked, this, [this] {
        if (FileOperation* op = selectedOperation())
            op->pause();
    });
    connect(m_resume, &QToolButton::clicked, this, [this] {
        if (FileOperation* op = selectedOperation())
            op->resume();
    });
    connect(m_retry, &QToolButton::clicked, this, [this] {
        if (FileOperation* op = selectedOperation()) {
            op->setInBackground(true); // a retry from here stays here
            op->start();
        }
    });
    connect(m_cancel, &QToolButton::clicked, this, [this] {
        if (FileOperation* op = selectedOperation())
            op->cancel();
    });
    connect(m_clear, &QToolButton::clicked, this, &OperationsPanel::clearFinished);
    updateButtons();
}

void OperationsPanel::add(FileOperation* op)
{
    op->setParent(this);
    auto* row = new QTreeWidgetItem(m_tree);
    row->setText(WhatColumn, op->title());
    row->setToolTip(WhatColumn, op->title());
    m_rows.insert(op, row);

    connect(op, &FileOperation::progressChanged, this, [this, op] { updateRow(op); });
    connect(op, &FileOperation::stateChanged, this, [this, op] {
        updateRow(op);
        updateButtons();
    });
    connect(op, &FileOperation::itemsLogged, this,
            [this, op](const std::vector<winssh::transfer::ItemEvent>& items) { logItems(op, items); });
    connect(op, &FileOperation::runFinished, this, [this, op] {
        if (op->state() == FileOperation::State::Failed) {
            // Show what failed.
            QTreeWidgetItem* row = m_rows.value(op);
            if (!row)
                return;
            row->setExpanded(true);
            m_tree->setCurrentItem(row);
            if (row->childCount() > 0)
                m_tree->scrollToItem(row->child(row->childCount() - 1));
        }
    });

    m_tree->setCurrentItem(row);
    m_tree->scrollToItem(row);
}

bool OperationsPanel::hasActive() const
{
    for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it) {
        if (it.key()->isActive())
            return true;
    }
    return false;
}

void OperationsPanel::cancelAll()
{
    for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it)
        it.key()->cancel();
}

void OperationsPanel::setAppearance(int fontSize, const QColor& text, const QColor& background)
{
    QFont font = m_tree->font();
    font.setPointSize(fontSize);
    m_tree->setFont(font);
    QPalette palette = m_tree->palette();
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::Base, background);
    palette.setColor(QPalette::AlternateBase, background);
    m_tree->setPalette(palette);
}

void OperationsPanel::updateRow(FileOperation* op)
{
    QTreeWidgetItem* row = m_rows.value(op);
    if (!row)
        return;
    if (op->startedAt().isValid())
        row->setText(TimeColumn, timeText(op->startedAt()));
    row->setIcon(TimeColumn, stateIcon(*op));
    const QString status = OperationText::status(*op);
    row->setText(StatusColumn, status);
    row->setToolTip(StatusColumn, status);
    row->setForeground(StatusColumn, op->state() == FileOperation::State::Failed ? QBrush(Qt::red) : QBrush());
}

void OperationsPanel::logItems(FileOperation* op, const std::vector<winssh::transfer::ItemEvent>& items)
{
    QTreeWidgetItem* row = m_rows.value(op);
    if (!row)
        return;
    const QString now = timeText(QDateTime::currentDateTime());
    QList<QTreeWidgetItem*> children;
    int& hidden = m_hidden[op];
    for (const winssh::transfer::ItemEvent& e : items) {
        const bool failed = e.kind == winssh::transfer::ItemEvent::Kind::Failed;
        // Failures are always listed; the limit applies to the rest.
        if (!failed && row->childCount() + children.size() >= kMaxItemsPerOperation) {
            ++hidden;
            continue;
        }
        const QString path = QString::fromStdString(e.path);
        QString what;
        QString status;
        switch (e.kind) {
        case winssh::transfer::ItemEvent::Kind::Copied:
            what = Language::text("ops.item.copied").arg(path, QString::fromStdString(e.target));
            status = OperationText::size(e.size);
            break;
        case winssh::transfer::ItemEvent::Kind::Deleted:
            what = Language::text(e.isFolder ? "ops.item.deletedFolder" : "ops.item.deleted").arg(path);
            status = e.isFolder ? QString() : OperationText::size(e.size);
            break;
        case winssh::transfer::ItemEvent::Kind::Failed:
            what = Language::text("ops.item.failed").arg(path);
            status = QString::fromStdString(e.error);
            break;
        }
        auto* child = new QTreeWidgetItem;
        child->setText(TimeColumn, now);
        child->setText(WhatColumn, what);
        child->setToolTip(WhatColumn, what);
        child->setText(StatusColumn, status);
        child->setToolTip(StatusColumn, status);
        if (failed) {
            child->setIcon(TimeColumn, style()->standardIcon(QStyle::SP_MessageBoxCritical));
            child->setForeground(WhatColumn, Qt::red);
            child->setForeground(StatusColumn, Qt::red);
        }
        children << child;
    }
    row->addChildren(children);
    if (hidden > 0) {
        // One last row says how many were left out; kept at the end.
        QTreeWidgetItem* note = nullptr;
        for (int i = row->childCount() - 1; i >= 0 && !note; --i) {
            if (row->child(i)->data(WhatColumn, Qt::UserRole).toBool())
                note = row->takeChild(i);
        }
        if (!note) {
            note = new QTreeWidgetItem;
            note->setData(WhatColumn, Qt::UserRole, true);
        }
        note->setText(WhatColumn, Language::text("ops.item.more").arg(hidden));
        row->addChild(note);
    }
}

FileOperation* OperationsPanel::operationOf(QTreeWidgetItem* item) const
{
    while (item && item->parent())
        item = item->parent();
    for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it) {
        if (it.value() == item)
            return it.key();
    }
    return nullptr;
}

FileOperation* OperationsPanel::selectedOperation() const
{
    return operationOf(m_tree->currentItem());
}

void OperationsPanel::updateButtons()
{
    const FileOperation* op = selectedOperation();
    const bool cancelling = op && op->isCancelling();
    m_pause->setEnabled(op && op->state() == FileOperation::State::Running && !cancelling);
    m_resume->setEnabled(op && op->state() == FileOperation::State::Paused && !cancelling);
    m_retry->setEnabled(op && op->canRetry());
    m_cancel->setEnabled(op && op->isActive() && !cancelling);
    bool anyFinished = false;
    for (auto it = m_rows.cbegin(); it != m_rows.cend() && !anyFinished; ++it)
        anyFinished = !it.key()->isActive();
    m_clear->setEnabled(anyFinished);
}

void OperationsPanel::clearFinished()
{
    const QList<FileOperation*> operations = m_rows.keys();
    for (FileOperation* op : operations) {
        if (op->isActive())
            continue;
        delete m_rows.take(op);
        m_hidden.remove(op);
        op->deleteLater();
    }
    updateButtons();
}

void OperationsPanel::showContextMenu(const QPoint& position)
{
    QTreeWidgetItem* item = m_tree->itemAt(position);
    if (item)
        m_tree->setCurrentItem(item);
    QMenu menu(this);
    for (QToolButton* button : {m_pause, m_resume, m_retry, m_cancel}) {
        if (button->isEnabled())
            menu.addAction(button->icon(), button->text(), button, &QToolButton::click);
    }
    if (!menu.isEmpty())
        menu.addSeparator();
    QAction* clear = menu.addAction(m_clear->icon(), m_clear->text(), m_clear, &QToolButton::click);
    clear->setEnabled(m_clear->isEnabled());
    menu.exec(m_tree->viewport()->mapToGlobal(position));
}
