#pragma once

#include "winssh/transfer/Operation.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QObject>
#include <QTimer>

#include <memory>
#include <vector>

// One copy or delete, run on worker threads. It can be paused, continued and
// cancelled, and run again after it failed or was cancelled; running again
// continues where it stopped. All signals arrive on the thread that owns the
// object, at most ten times a second.
class FileOperation : public QObject {
    Q_OBJECT

public:
    enum class Kind { Copy, Delete };
    enum class State { Running, Paused, Finished, Failed, Cancelled };

    // title describes the operation for the history and the progress dialog.
    static FileOperation* copy(winssh::transfer::Endpoint source, const QString& fromFolder,
                               const std::vector<winssh::vfs::FileEntry>& entries,
                               winssh::transfer::Endpoint target, const QString& toFolder, const QString& title,
                               QObject* parent = nullptr);
    static FileOperation* remove(std::shared_ptr<winssh::vfs::IFileSystem> fileSystem, const QString& folder,
                                 const std::vector<winssh::vfs::FileEntry>& entries, const QString& title,
                                 QObject* parent = nullptr);
    // Cancels a run that is still going and waits for it to stop.
    ~FileOperation() override;

    Kind kind() const { return m_kind; }
    State state() const { return m_state; }
    bool isActive() const { return m_state == State::Running || m_state == State::Paused; }
    bool canRetry() const { return m_state == State::Failed || m_state == State::Cancelled; }
    bool isCancelling() const { return isActive() && m_control->isCancelled(); }
    QString title() const { return m_title; }
    QString error() const { return m_error; }
    QDateTime startedAt() const { return m_startedAt; }
    // Number of files copied at a time in the current run (1 for a delete).
    int threads() const { return m_threads; }

    // As of the last update.
    const winssh::transfer::Progress& progress() const { return m_progress; }
    // 0 to 1000; by bytes for a copy, by items for a delete.
    int permille() const;
    // Bytes (copy) or items (delete) per second over this run, pauses not
    // counted; 0 while not known yet.
    double ratePerSecond() const;
    // Estimated seconds left; -1 while not known.
    qint64 secondsLeft() const;

    // Shown only in the history, not in a progress dialog.
    bool inBackground() const { return m_inBackground; }
    void setInBackground(bool background) { m_inBackground = background; }

    // Starts the operation; after Failed or Cancelled, runs it again.
    // paused starts it in the Paused state: nothing is done, not even
    // counting the files, until resume() is called.
    void start(bool paused = false);
    void pause();
    void resume();
    void cancel();

signals:
    void progressChanged();
    // Files copied or deleted, and failures, since the last time.
    void itemsLogged(const std::vector<winssh::transfer::ItemEvent>& items);
    void stateChanged();
    // A run ended: finished, failed or cancelled.
    void runFinished();

private:
    struct Shared;

    FileOperation(Kind kind, const QString& title, QObject* parent);
    void flush();
    void onRunEnded();
    void setState(State state);
    std::uint64_t unitsDone() const;
    std::uint64_t unitsTotal() const;
    qint64 activeMs() const;

    Kind m_kind;
    QString m_title;
    State m_state = State::Cancelled; // until started
    QString m_error;
    QDateTime m_startedAt;
    int m_threads = 1;
    bool m_inBackground = false;
    bool m_started = false;

    // Copy
    std::shared_ptr<winssh::transfer::CopyOperation> m_copy;
    winssh::transfer::Endpoint m_source;
    winssh::transfer::Endpoint m_target;
    // Delete
    std::shared_ptr<winssh::transfer::DeleteOperation> m_delete;
    std::shared_ptr<winssh::vfs::IFileSystem> m_deleteFs;

    std::shared_ptr<winssh::transfer::Control> m_control;
    std::shared_ptr<Shared> m_shared;
    QFutureWatcher<winssh::transfer::Outcome> m_watcher;
    QTimer m_timer;
    winssh::transfer::Progress m_progress;

    // Speed and time left: measured from the end of the scan, pauses excluded.
    bool m_timing = false;
    QElapsedTimer m_clock; // runs while timing and not paused
    qint64 m_activeMsBefore = 0;
    std::uint64_t m_unitsAtStart = 0;
};
