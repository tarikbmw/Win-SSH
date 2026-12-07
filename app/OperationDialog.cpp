#include "OperationDialog.h"

#include "FileOperation.h"
#include "Language.h"
#include "OperationText.h"

#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace {
constexpr int kTextWidth = 520;
}

OperationDialog::OperationDialog(FileOperation* operation, QWidget* parent)
    : QDialog(parent)
    , m_op(operation)
    , m_heading(new QLabel)
    , m_current(new QLabel)
    , m_counts(new QLabel)
    , m_time(new QLabel)
    , m_bar(new QProgressBar)
    , m_pause(new QPushButton)
    , m_background(new QPushButton(Language::text("ops.background")))
    , m_cancel(new QPushButton(Language::text("ops.cancel")))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowModality(Qt::WindowModal);
    setWindowTitle(Language::text(operation->kind() == FileOperation::Kind::Copy ? "copy.title" : "delete.title"));

    m_heading->setText(QFontMetrics(m_heading->font()).elidedText(operation->title(), Qt::ElideMiddle, kTextWidth));
    m_heading->setToolTip(operation->title());
    QFont bold = m_heading->font();
    bold.setBold(true);
    m_heading->setFont(bold);

    // Room for one line per thread, so the dialog does not jump in size.
    m_current->setMinimumWidth(kTextWidth);
    m_current->setMinimumHeight(QFontMetrics(m_current->font()).lineSpacing() * std::max(1, operation->threads()));
    m_current->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_current->setTextFormat(Qt::PlainText);
    m_bar->setRange(0, 1000);
    m_bar->setTextVisible(true);

    auto* buttons = new QDialogButtonBox;
    buttons->addButton(m_pause, QDialogButtonBox::ActionRole);
    buttons->addButton(m_background, QDialogButtonBox::ActionRole);
    buttons->addButton(m_cancel, QDialogButtonBox::RejectRole);
    m_background->setToolTip(Language::text("ops.backgroundTip"));
    m_cancel->setAutoDefault(false);
    m_pause->setAutoDefault(false);
    m_background->setAutoDefault(false);

    connect(m_pause, &QPushButton::clicked, this, [this] {
        if (!m_op)
            return;
        if (m_op->state() == FileOperation::State::Paused)
            m_op->resume();
        else
            m_op->pause();
    });
    connect(m_background, &QPushButton::clicked, this, &OperationDialog::reject);
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        if (m_op)
            m_op->cancel();
    });

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_heading);
    layout->addSpacing(6);
    layout->addWidget(m_current);
    layout->addWidget(m_counts);
    layout->addWidget(m_bar);
    layout->addWidget(m_time);
    layout->addSpacing(6);
    layout->addWidget(buttons);
    layout->setSizeConstraint(QLayout::SetFixedSize);

    operation->setInBackground(false);
    connect(operation, &FileOperation::progressChanged, this, &OperationDialog::updateProgress);
    connect(operation, &FileOperation::stateChanged, this, &OperationDialog::updateState);
    connect(operation, &QObject::destroyed, this, &QDialog::close);
    updateProgress();
    updateState();
}

void OperationDialog::reject()
{
    if (m_op && m_op->isActive())
        m_op->setInBackground(true);
    QDialog::reject();
}

QString OperationDialog::elided(const QString& path) const
{
    return QFontMetrics(m_current->font()).elidedText(path, Qt::ElideMiddle, kTextWidth);
}

void OperationDialog::updateProgress()
{
    if (!m_op)
        return;
    const winssh::transfer::Progress& p = m_op->progress();
    if (p.scanning) {
        m_current->setText(p.current.empty() ? QString() : elided(QString::fromStdString(p.current.front())));
        m_counts->setText(Language::text("ops.scanning").arg(p.itemsTotal));
        m_bar->setRange(0, 0); // amount not known yet: moving bar
        m_time->clear();
        return;
    }

    QStringList lines;
    for (const std::string& path : p.current)
        lines << elided(QString::fromStdString(path));
    m_current->setText(lines.join('\n'));

    QString counts = OperationText::counts(*m_op);
    const QString rate = OperationText::rate(*m_op);
    if (!rate.isEmpty())
        counts += "      " + rate;
    m_counts->setText(counts);
    m_bar->setRange(0, 1000);
    m_bar->setValue(m_op->permille());
    m_bar->setFormat(QString::number(m_op->permille() / 10) + '%');
    if (m_op->state() != FileOperation::State::Paused)
        m_time->setText(OperationText::timeLeft(*m_op));
}

void OperationDialog::updateState()
{
    if (!m_op || !m_op->isActive()) {
        accept(); // done, failed or cancelled: the caller reports the result
        if (!isVisible())
            deleteLater(); // ended before it was ever shown
        return;
    }
    const bool paused = m_op->state() == FileOperation::State::Paused;
    m_pause->setText(Language::text(paused ? "ops.resume" : "ops.pause"));
    if (m_op->isCancelling()) {
        m_time->setText(Language::text("ops.state.cancelling"));
        m_pause->setEnabled(false);
        m_cancel->setEnabled(false);
    } else if (paused) {
        m_time->setText(Language::text("ops.pausedNote"));
    } else {
        m_time->setText(OperationText::timeLeft(*m_op));
    }
}
