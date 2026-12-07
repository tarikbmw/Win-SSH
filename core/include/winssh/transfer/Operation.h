#pragma once

#include "winssh/vfs/FileSystem.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Copy and delete operations that can be paused, cancelled and run again
// after a failure. Running again continues where the operation stopped:
// what is already copied or deleted is not done a second time.
namespace winssh::transfer {

// Pause, continue and cancel. Shared between the user interface and the
// threads that do the work; all functions are safe to call from any thread.
class Control {
public:
    void pause();
    void resume();
    void cancel(); // also ends a pause
    // Clears pause and cancel, before an operation is run again.
    void reset();

    bool isPaused() const;
    bool isCancelled() const { return m_cancelled; }

    // Called by the workers between steps: waits while paused.
    // Returns false once cancelled.
    bool proceed() const;

private:
    mutable std::mutex m_mutex;
    mutable std::condition_variable m_changed;
    bool m_paused = false;
    std::atomic<bool> m_cancelled{false};
};

enum class Outcome { Finished, Cancelled, Failed };

struct Progress {
    // First phase: the folders are read to learn how much there is to do.
    // Only itemsTotal (found so far) and current (the folder being read)
    // are meaningful then.
    bool scanning = false;

    // Copy: files. Delete: files and folders.
    int itemsDone = 0;
    int itemsTotal = 0;
    std::uint64_t bytesDone = 0;
    std::uint64_t bytesTotal = 0;

    // Source paths being worked on now, one per busy worker thread.
    std::vector<std::string> current;
};

// One file copied or deleted, or one that failed.
struct ItemEvent {
    enum class Kind { Copied, Deleted, Failed };
    Kind kind = Kind::Copied;
    std::string path;   // in the source (copy) or the deleted path
    std::string target; // copy only: the path written
    std::uint64_t size = 0;
    bool isFolder = false;
    std::string error; // Kind::Failed only
};

// Called on the worker threads, one call at a time; keep them short.
struct Listener {
    std::function<void(const Progress&)> progress;
    std::function<void(const ItemEvent&)> item;
};

// One side of a copy.
struct Endpoint {
    std::shared_ptr<vfs::IFileSystem> fileSystem;
    // Opens another connection to the same file system, so an extra worker
    // thread does not wait for the others. Empty when the file system can be
    // shared without waiting (local disks). If it throws, the worker uses
    // fileSystem.
    std::function<std::shared_ptr<vfs::IFileSystem>()> openExtra;
};

// Copies entries of sourceDirectory into targetDirectory, folders recursively.
// Works between any two file systems, so the same class does uploads,
// downloads and local copies. Existing files are overwritten. Symbolic links
// to folders are skipped.
class CopyOperation {
public:
    CopyOperation(std::string sourceDirectory, std::vector<vfs::FileEntry> entries, std::string targetDirectory);
    ~CopyOperation();
    CopyOperation(const CopyOperation&) = delete;
    CopyOperation& operator=(const CopyOperation&) = delete;

    // Copies with up to `threads` files at a time. After Failed or
    // Cancelled it can be called again: files already copied are skipped,
    // and the file that failed is copied again from its start.
    // When one file fails, the files other threads are copying are
    // finished, but no new ones are started. A file left unfinished (by an
    // error or by cancelling) is removed from the target.
    // Not to be called from two threads at once.
    Outcome run(const Endpoint& source, const Endpoint& target, int threads, Control& control,
                const Listener& listener);

    // Why the last run failed.
    std::string error() const;

private:
    struct State;
    std::unique_ptr<State> m;
};

// Deletes entries of a directory, folders with everything inside them. A
// symbolic link to a folder is removed as a link; its target is left alone.
class DeleteOperation {
public:
    DeleteOperation(std::string directory, std::vector<vfs::FileEntry> entries);
    ~DeleteOperation();
    DeleteOperation(const DeleteOperation&) = delete;
    DeleteOperation& operator=(const DeleteOperation&) = delete;

    // Stops at the first error. Can be called again after Failed or
    // Cancelled to delete what is left.
    Outcome run(vfs::IFileSystem& fileSystem, Control& control, const Listener& listener);

    std::string error() const;

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace winssh::transfer
