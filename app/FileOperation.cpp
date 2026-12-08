#include "FileOperation.h"

#include "AppSettings.h"

#include <QtConcurrentRun>

#include <mutex>

using namespace winssh;

// Filled by the worker threads, emptied by the timer on the owner's thread.
struct FileOperation::Shared {
    std::mutex mutex;
    transfer::Progress progress;
    bool progressChanged = false;
    std::vector<transfer::ItemEvent> items;
};

FileOperation::FileOperation(Kind kind, const QString& title, QObject* parent)
    : QObject(parent)
    , m_kind(kind)
    , m_title(title)
    , m_control(std::make_shared<transfer::Control>())
    , m_shared(std::make_shared<Shared>())
{
    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &FileOperation::flush);
    connect(&m_watcher, &QFutureWatcherBase::finished, this, &FileOperation::onRunEnded);
}

FileOperation* FileOperation::copy(transfer::Endpoint source, const QString& fromFolder,
                                   const std::vector<vfs::FileEntry>& entries, transfer::Endpoint target,
                                   const QString& toFolder, const QString& title, QObject* parent)
{
    auto* op = new FileOperation(Kind::Copy, title, parent);
    op->m_copy = std::make_shared<transfer::CopyOperation>(fromFolder.toStdString(), entries, toFolder.toStdString());
    op->m_source = std::move(source);
    op->m_target = std::move(target);
    return op;
}

FileOperation* FileOperation::remove(std::shared_ptr<vfs::IFileSystem> fileSystem, const QString& folder,
                                     const std::vector<vfs::FileEntry>& entries, const QString& title,
                                     QObject* parent)
{
    auto* op = new FileOperation(Kind::Delete, title, parent);
    op->m_delete = std::make_shared<transfer::DeleteOperation>(folder.toStdString(), entries);
    op->m_deleteFs = std::move(fileSystem);
    return op;
}

FileOperation::~FileOperation()
{
    m_watcher.disconnect(this);
    if (m_watcher.isRunning()) {
        m_control->cancel();
        m_watcher.waitForFinished();
    }
}

void FileOperation::start(bool paused)
{
    if (isActive())
        return;
    if (!m_started) {
        m_started = true;
        m_startedAt = QDateTime::currentDateTime();
    }
    m_control->reset();
    if (paused)
        m_control->pause(); // before the workers start, so they wait at once
    m_error.clear();
    m_progress = transfer::Progress{};
    m_progress.scanning = true; // until the workers say otherwise
    m_timing = false;
    m_clock.invalidate();
    m_activeMsBefore = 0;
    m_unitsAtStart = 0;
    {
        const std::lock_guard lock(m_shared->mutex);
        m_shared->progressChanged = false;
        m_shared->items.clear();
    }

    transfer::Listener listener;
    listener.progress = [shared = m_shared](const transfer::Progress& p) {
        const std::lock_guard lock(shared->mutex);
        shared->progress = p;
        shared->progressChanged = true;
    };
    listener.item = [shared = m_shared](const transfer::ItemEvent& e) {
        const std::lock_guard lock(shared->mutex);
        shared->items.push_back(e);
    };

    if (m_kind == Kind::Copy) {
        m_threads = AppSettings::copyThreads();
        m_watcher.setFuture(QtConcurrent::run([op = m_copy, source = m_source, target = m_target,
                                               threads = m_threads, control = m_control, listener] {
            return op->run(source, target, threads, *control, listener);
        }));
    } else {
        m_threads = 1;
        m_watcher.setFuture(QtConcurrent::run([op = m_delete, fs = m_deleteFs, control = m_control, listener] {
            return op->run(*fs, *control, listener);
        }));
    }
    m_timer.start();
    setState(paused ? State::Paused : State::Running);
}

void FileOperation::pause()
{
    if (m_state != State::Running)
        return;
    m_control->pause();
    if (m_clock.isValid()) {
        m_activeMsBefore += m_clock.elapsed();
        m_clock.invalidate();
    }
    setState(State::Paused);
}

void FileOperation::resume()
{
    if (m_state != State::Paused)
        return;
    m_control->resume();
    if (m_timing)
        m_clock.start();
    setState(State::Running);
}

void FileOperation::cancel()
{
    if (!isActive())
        return;
    m_control->cancel(); // ends a pause too; the state changes when the run ends
    emit stateChanged();
}

void FileOperation::setState(State state)
{
    m_state = state;
    emit stateChanged();
}

void FileOperation::flush()
{
    bool changed = false;
    std::vector<transfer::ItemEvent> items;
    {
        const std::lock_guard lock(m_shared->mutex);
        if (m_shared->progressChanged) {
            m_progress = m_shared->progress;
            m_shared->progressChanged = false;
            changed = true;
        }
        items.swap(m_shared->items);
    }
    if (changed && !m_timing && !m_progress.scanning) {
        // The scan is over: the speed is measured from here.
        m_timing = true;
        m_unitsAtStart = unitsDone();
        if (m_state == State::Running)
            m_clock.start();
    }
    if (!items.empty())
        emit itemsLogged(items);
    if (changed)
        emit progressChanged();
}

void FileOperation::onRunEnded()
{
    m_timer.stop();
    flush();
    if (m_clock.isValid()) {
        m_activeMsBefore += m_clock.elapsed();
        m_clock.invalidate();
    }
    const transfer::Outcome outcome = m_watcher.result();
    switch (outcome) {
    case transfer::Outcome::Finished:
        m_state = State::Finished;
        break;
    case transfer::Outcome::Cancelled:
        m_state = State::Cancelled;
        break;
    case transfer::Outcome::Failed:
        m_state = State::Failed;
        m_error = QString::fromStdString(m_kind == Kind::Copy ? m_copy->error() : m_delete->error());
        break;
    }
    emit stateChanged();
    emit runFinished();
}

std::uint64_t FileOperation::unitsDone() const
{
    return m_kind == Kind::Copy ? m_progress.bytesDone : std::uint64_t(m_progress.itemsDone);
}

std::uint64_t FileOperation::unitsTotal() const
{
    return m_kind == Kind::Copy ? m_progress.bytesTotal : std::uint64_t(m_progress.itemsTotal);
}

qint64 FileOperation::activeMs() const
{
    return m_activeMsBefore + (m_clock.isValid() ? m_clock.elapsed() : 0);
}

int FileOperation::permille() const
{
    if (m_state == State::Finished)
        return 1000;
    if (m_kind == Kind::Copy && m_progress.bytesTotal == 0) // only empty files
        return m_progress.itemsTotal ? int(qint64(m_progress.itemsDone) * 1000 / m_progress.itemsTotal) : 0;
    const std::uint64_t total = unitsTotal();
    return total ? int(unitsDone() * 1000 / total) : 0;
}

double FileOperation::ratePerSecond() const
{
    // The average over the run keeps the estimate steady; it is given once
    // there is a second of data to judge by.
    const qint64 ms = activeMs();
    const std::uint64_t done = unitsDone();
    if (!m_timing || ms < 1000 || done <= m_unitsAtStart)
        return 0;
    return double(done - m_unitsAtStart) * 1000.0 / double(ms);
}

qint64 FileOperation::secondsLeft() const
{
    const double rate = ratePerSecond();
    const std::uint64_t done = unitsDone();
    const std::uint64_t total = unitsTotal();
    if (rate <= 0 || done >= total)
        return -1;
    return qint64(double(total - done) / rate) + 1;
}
