#include "OperationText.h"

#include "FileOperation.h"
#include "Language.h"

#include <QLocale>

QString OperationText::duration(qint64 seconds)
{
    if (seconds < 60)
        return Language::text("copy.time.seconds").arg(seconds);
    if (seconds < 3600)
        return Language::text("copy.time.minutes").arg(seconds / 60).arg(seconds % 60);
    return Language::text("copy.time.hours").arg(seconds / 3600).arg(seconds % 3600 / 60);
}

QString OperationText::size(std::uint64_t bytes)
{
    return QLocale().formattedDataSize(qint64(bytes));
}

QString OperationText::counts(const FileOperation& op)
{
    const winssh::transfer::Progress& p = op.progress();
    if (op.kind() == FileOperation::Kind::Copy) {
        // The file being copied counts as the current one.
        const int current = std::min(p.itemsDone + int(std::max<std::size_t>(p.current.size(), 1)), p.itemsTotal);
        return Language::text("ops.copyCounts")
            .arg(current)
            .arg(p.itemsTotal)
            .arg(size(p.bytesDone), size(p.bytesTotal));
    }
    return Language::text("ops.deleteCounts").arg(std::min(p.itemsDone + 1, p.itemsTotal)).arg(p.itemsTotal);
}

QString OperationText::rate(const FileOperation& op)
{
    const double perSecond = op.ratePerSecond();
    if (perSecond <= 0)
        return {};
    if (op.kind() == FileOperation::Kind::Copy)
        return Language::text("ops.bytesPerSecond").arg(size(std::uint64_t(perSecond)));
    return Language::text("ops.itemsPerSecond").arg(qRound(perSecond));
}

QString OperationText::timeLeft(const FileOperation& op)
{
    const qint64 seconds = op.secondsLeft();
    return seconds < 0 ? QString() : Language::text("ops.timeLeft").arg(duration(seconds));
}

QString OperationText::status(const FileOperation& op)
{
    const winssh::transfer::Progress& p = op.progress();
    const QString percent = QString::number(op.permille() / 10) + '%';
    switch (op.state()) {
    case FileOperation::State::Running: {
        if (op.isCancelling())
            return Language::text("ops.state.cancelling");
        if (p.scanning)
            return Language::text("ops.state.scanning").arg(p.itemsTotal);
        QString text = Language::text("ops.state.running").arg(percent);
        const QString speed = rate(op);
        if (!speed.isEmpty())
            text += "  ·  " + speed;
        const qint64 seconds = op.secondsLeft();
        if (seconds >= 0)
            text += "  ·  " + Language::text("ops.left").arg(duration(seconds));
        return text;
    }
    case FileOperation::State::Paused:
        if (op.isCancelling())
            return Language::text("ops.state.cancelling");
        if (p.scanning && p.itemsTotal == 0)
            return Language::text("ops.state.queued"); // not started yet
        return Language::text("ops.state.paused").arg(percent);
    case FileOperation::State::Finished:
        if (op.kind() == FileOperation::Kind::Copy)
            return Language::text("ops.state.copied").arg(p.itemsTotal).arg(size(p.bytesTotal));
        return Language::text("ops.state.deleted").arg(p.itemsTotal);
    case FileOperation::State::Failed:
        return Language::text("ops.state.failed").arg(op.error());
    case FileOperation::State::Cancelled:
        return Language::text("ops.state.cancelled").arg(percent);
    }
    return {};
}
