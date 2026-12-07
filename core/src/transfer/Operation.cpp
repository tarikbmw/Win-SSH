#include "winssh/transfer/Operation.h"

#include <algorithm>
#include <thread>

namespace winssh::transfer {

namespace {

using vfs::FileEntry;
using vfs::FileSystemError;
using vfs::IFileSystem;

constexpr std::size_t kBufferSize = 256 * 1024;

std::string joinPath(const std::string& directory, const std::string& name)
{
    return !directory.empty() && directory.back() == '/' ? directory + name : directory + "/" + name;
}

bool isDirectory(IFileSystem& fs, const std::string& path)
{
    try {
        return fs.stat(path).isDirectory;
    } catch (const FileSystemError&) {
        return false; // does not exist
    }
}

// One thing to do: create (or delete) a folder, or copy (or delete) a file.
struct Item {
    std::string from; // delete: the path to delete
    std::string to;   // copy only
    std::uint64_t size = 0;
    bool isFolder = false;
    bool done = false;
};

void removeCurrent(Progress& progress, const std::string& path)
{
    const auto it = std::find(progress.current.begin(), progress.current.end(), path);
    if (it != progress.current.end())
        progress.current.erase(it);
}

} // namespace

// --- Control ----------------------------------------------------------------

void Control::pause()
{
    const std::lock_guard lock(m_mutex);
    m_paused = true;
}

void Control::resume()
{
    {
        const std::lock_guard lock(m_mutex);
        m_paused = false;
    }
    m_changed.notify_all();
}

void Control::cancel()
{
    {
        const std::lock_guard lock(m_mutex);
        m_cancelled = true;
    }
    m_changed.notify_all();
}

void Control::reset()
{
    {
        const std::lock_guard lock(m_mutex);
        m_paused = false;
        m_cancelled = false;
    }
    m_changed.notify_all();
}

bool Control::isPaused() const
{
    const std::lock_guard lock(m_mutex);
    return m_paused;
}

bool Control::proceed() const
{
    std::unique_lock lock(m_mutex);
    m_changed.wait(lock, [this] { return !m_paused || m_cancelled; });
    return !m_cancelled;
}

// --- CopyOperation ----------------------------------------------------------

struct CopyOperation::State {
    std::string sourceDirectory;
    std::vector<FileEntry> entries;
    std::string targetDirectory;

    bool scanned = false;
    std::vector<Item> items; // a folder always comes before its contents
    std::string error;

    // While a run is going on. The mutex guards progress, error and the
    // done flags, and makes the listener calls one at a time.
    std::mutex mutex;
    Progress progress;
    const Listener* listener = nullptr;
    Control* control = nullptr;

    void report() const
    {
        if (listener->progress)
            listener->progress(progress);
    }

    void notify(const ItemEvent& event) const
    {
        if (listener->item)
            listener->item(event);
    }

    void fail(const Item& item, const std::string& message)
    {
        if (error.empty())
            error = message;
        notify(ItemEvent{ItemEvent::Kind::Failed, item.from, item.to, item.size, item.isFolder, message});
    }

    // Lists everything first, so that totals are known before copying starts.
    // Runs before the worker threads start, so it needs no lock.
    bool scan(IFileSystem& source, const std::string& fromDirectory, const std::vector<FileEntry>& list,
              const std::string& toDirectory)
    {
        for (const FileEntry& entry : list) {
            if (!control->proceed())
                return false;
            const std::string from = joinPath(fromDirectory, entry.name);
            const std::string to = joinPath(toDirectory, entry.name);

            if (!entry.isDirectory) {
                items.push_back(Item{from, to, entry.size, false});
                ++progress.itemsTotal;
                progress.bytesTotal += entry.size;
            } else if (!entry.isSymlink) { // a link to a folder could loop forever
                items.push_back(Item{from, to, 0, true});
                progress.current = {from};
                report();
                if (!scan(source, from, source.list(from), to))
                    return false;
            }
        }
        return true;
    }

    void countTotals()
    {
        progress = Progress{};
        for (const Item& item : items) {
            if (item.isFolder)
                continue;
            ++progress.itemsTotal;
            progress.bytesTotal += item.size;
            if (item.done) {
                ++progress.itemsDone;
                progress.bytesDone += item.size;
            }
        }
    }

    static void removePartial(IFileSystem& target, std::unique_ptr<vfs::IFileWriter>& writer, const std::string& path)
    {
        try {
            writer.reset();
            target.remove(path, false);
        } catch (const FileSystemError&) {
            // Best effort: the original error is the one worth reporting.
        }
    }

    // Copies one file on a worker thread. Returns false if it failed.
    bool copyFile(IFileSystem& source, IFileSystem& target, Item& item, std::vector<char>& buffer)
    {
        {
            const std::lock_guard lock(mutex);
            progress.current.push_back(item.from);
            report();
        }

        std::uint64_t written = 0;
        std::uint64_t expected = item.size; // grows if the file grew since the scan
        bool completed = false;
        std::string failure;
        try {
            auto reader = source.openRead(item.from);
            auto writer = target.openWrite(item.to);
            try {
                while (control->proceed()) {
                    const std::size_t count = reader->read(buffer.data(), buffer.size());
                    if (count == 0) {
                        writer->close();
                        completed = true;
                        break;
                    }
                    writer->write(buffer.data(), count);
                    written += count;

                    const std::lock_guard lock(mutex);
                    progress.bytesDone += count;
                    // A file that grew since the scan must not push the totals past 100%.
                    if (written > expected) {
                        progress.bytesTotal += written - expected;
                        expected = written;
                    }
                    report();
                }
            } catch (...) {
                removePartial(target, writer, item.to);
                throw;
            }
            if (!completed)
                removePartial(target, writer, item.to); // cancelled
        } catch (const std::exception& e) {
            failure = e.what();
        }

        const std::lock_guard lock(mutex);
        removeCurrent(progress, item.from);
        if (completed) {
            // A file that turned out shorter than expected: the total shrinks.
            progress.bytesTotal -= expected - written;
            item.size = written;
            item.done = true;
            ++progress.itemsDone;
            notify(ItemEvent{ItemEvent::Kind::Copied, item.from, item.to, written, false, {}});
        } else {
            // Not copied: take back what was counted, so a later run starts clean.
            progress.bytesDone -= written;
            progress.bytesTotal -= expected - item.size;
            if (!failure.empty())
                fail(item, failure);
        }
        report();
        return completed || failure.empty();
    }
};

CopyOperation::CopyOperation(std::string sourceDirectory, std::vector<FileEntry> entries, std::string targetDirectory)
    : m(std::make_unique<State>())
{
    m->sourceDirectory = std::move(sourceDirectory);
    m->entries = std::move(entries);
    m->targetDirectory = std::move(targetDirectory);
}

CopyOperation::~CopyOperation() = default;

std::string CopyOperation::error() const
{
    return m->error;
}

Outcome CopyOperation::run(const Endpoint& source, const Endpoint& target, int threads, Control& control,
                           const Listener& listener)
{
    State& s = *m;
    s.error.clear();
    s.listener = &listener;
    s.control = &control;

    if (!s.scanned) {
        s.items.clear();
        s.progress = Progress{};
        s.progress.scanning = true;
        s.report();
        try {
            if (!s.scan(*source.fileSystem, s.sourceDirectory, s.entries, s.targetDirectory))
                return Outcome::Cancelled;
        } catch (const std::exception& e) {
            s.error = e.what();
            return Outcome::Failed;
        }
        s.scanned = true;
    }
    s.countTotals();
    s.report();

    // Folders first, in order, so every file has its folder when copied.
    for (Item& item : s.items) {
        if (!item.isFolder || item.done)
            continue;
        if (!control.proceed())
            return Outcome::Cancelled;
        try {
            if (!isDirectory(*target.fileSystem, item.to))
                target.fileSystem->makeDirectory(item.to);
            item.done = true;
        } catch (const std::exception& e) {
            s.fail(item, e.what());
            return Outcome::Failed;
        }
    }

    std::vector<Item*> pending;
    for (Item& item : s.items) {
        if (!item.isFolder && !item.done)
            pending.push_back(&item);
    }

    std::atomic<std::size_t> next{0};
    std::atomic<bool> stop{false}; // a file failed: start no new ones
    const auto work = [&](int worker) {
        std::shared_ptr<IFileSystem> from = source.fileSystem;
        std::shared_ptr<IFileSystem> to = target.fileSystem;
        try {
            if (worker > 0 && source.openExtra)
                from = source.openExtra();
        } catch (const std::exception&) {
            // Shares the first connection instead.
        }
        try {
            if (worker > 0 && target.openExtra)
                to = target.openExtra();
        } catch (const std::exception&) {
        }

        std::vector<char> buffer(kBufferSize);
        while (!stop && control.proceed()) {
            const std::size_t index = next++;
            if (index >= pending.size())
                break;
            if (!s.copyFile(*from, *to, *pending[index], buffer))
                stop = true;
        }
    };

    // No more threads than files; an extra connection costs time to open.
    const std::size_t wanted = std::size_t(std::max(threads, 1));
    const int workers = int(std::min(wanted, std::max<std::size_t>(pending.size(), 1)));
    std::vector<std::thread> extra;
    for (int i = 1; i < workers; ++i)
        extra.emplace_back(work, i);
    work(0);
    for (std::thread& thread : extra)
        thread.join();

    const std::lock_guard lock(s.mutex);
    s.progress.current.clear();
    s.report();
    if (!s.error.empty())
        return Outcome::Failed;
    if (s.progress.itemsDone < s.progress.itemsTotal)
        return Outcome::Cancelled;
    return Outcome::Finished;
}

// --- DeleteOperation --------------------------------------------------------

struct DeleteOperation::State {
    std::string directory;
    std::vector<FileEntry> entries;

    bool scanned = false;
    std::vector<Item> items; // a folder always comes after its contents
    std::string error;

    Progress progress;
    const Listener* listener = nullptr;
    Control* control = nullptr;

    void report() const
    {
        if (listener->progress)
            listener->progress(progress);
    }

    bool scan(IFileSystem& fs, const std::string& directory, const std::vector<FileEntry>& list)
    {
        for (const FileEntry& entry : list) {
            if (!control->proceed())
                return false;
            const std::string path = joinPath(directory, entry.name);
            if (entry.isDirectory && !entry.isSymlink) {
                progress.current = {path};
                report();
                if (!scan(fs, path, fs.list(path)))
                    return false;
                items.push_back(Item{path, {}, 0, true});
            } else {
                items.push_back(Item{path, {}, entry.size, false});
                progress.bytesTotal += entry.size;
            }
            ++progress.itemsTotal;
        }
        return true;
    }
};

DeleteOperation::DeleteOperation(std::string directory, std::vector<FileEntry> entries)
    : m(std::make_unique<State>())
{
    m->directory = std::move(directory);
    m->entries = std::move(entries);
}

DeleteOperation::~DeleteOperation() = default;

std::string DeleteOperation::error() const
{
    return m->error;
}

Outcome DeleteOperation::run(IFileSystem& fs, Control& control, const Listener& listener)
{
    State& s = *m;
    s.error.clear();
    s.listener = &listener;
    s.control = &control;

    if (!s.scanned) {
        s.items.clear();
        s.progress = Progress{};
        s.progress.scanning = true;
        s.report();
        try {
            if (!s.scan(fs, s.directory, s.entries))
                return Outcome::Cancelled;
        } catch (const std::exception& e) {
            s.error = e.what();
            return Outcome::Failed;
        }
        s.scanned = true;
    }

    s.progress = Progress{};
    for (const Item& item : s.items) {
        ++s.progress.itemsTotal;
        s.progress.bytesTotal += item.size;
        if (item.done) {
            ++s.progress.itemsDone;
            s.progress.bytesDone += item.size;
        }
    }
    s.report();

    for (Item& item : s.items) {
        if (item.done)
            continue;
        if (!control.proceed()) {
            s.progress.current.clear();
            s.report();
            return Outcome::Cancelled;
        }
        s.progress.current = {item.from};
        s.report();
        try {
            // Folders are empty by now: their contents come first.
            fs.remove(item.from, false);
        } catch (const std::exception& e) {
            s.error = e.what();
            if (listener.item)
                listener.item(ItemEvent{ItemEvent::Kind::Failed, item.from, {}, item.size, item.isFolder, s.error});
            s.progress.current.clear();
            s.report();
            return Outcome::Failed;
        }
        item.done = true;
        ++s.progress.itemsDone;
        s.progress.bytesDone += item.size;
        if (listener.item)
            listener.item(ItemEvent{ItemEvent::Kind::Deleted, item.from, {}, item.size, item.isFolder, {}});
    }
    s.progress.current.clear();
    s.report();
    return Outcome::Finished;
}

} // namespace winssh::transfer
