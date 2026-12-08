#include "winssh/transfer/Operation.h"
#include "winssh/vfs/LocalFileSystem.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using namespace winssh;
using transfer::Control;
using transfer::CopyOperation;
using transfer::DeleteOperation;
using transfer::ItemEvent;
using transfer::Listener;
using transfer::Outcome;
using transfer::Progress;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() / "winssh_copy_test";
    TempDir()
    {
        fs::remove_all(path);
        fs::create_directories(path / "src" / "folder" / "deep");
        fs::create_directories(path / "dst");
    }
    ~TempDir() { fs::remove_all(path); }
    std::string src() const { return (path / "src").string(); }
    std::string dst() const { return (path / "dst").string(); }
};

std::string readAll(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

transfer::Endpoint localEndpoint()
{
    return {std::make_shared<vfs::LocalFileSystem>(), {}};
}

// A local file system that fails to open one file for reading until told otherwise.
class FlakyFileSystem final : public vfs::IFileSystem {
public:
    explicit FlakyFileSystem(std::string brokenName)
        : m_brokenName(std::move(brokenName))
    {
    }
    std::atomic<bool> broken{true};

    std::vector<vfs::FileEntry> list(const std::string& path) override { return m_local.list(path); }
    vfs::FileEntry stat(const std::string& path) override { return m_local.stat(path); }
    void makeDirectory(const std::string& path) override { m_local.makeDirectory(path); }
    void rename(const std::string& from, const std::string& to) override { m_local.rename(from, to); }
    void remove(const std::string& path, bool recursive) override { m_local.remove(path, recursive); }
    std::unique_ptr<vfs::IFileWriter> openWrite(const std::string& path) override { return m_local.openWrite(path); }
    std::unique_ptr<vfs::IFilePatcher> openPatch(const std::string& path) override { return m_local.openPatch(path); }
    std::unique_ptr<vfs::IFileReader> openRead(const std::string& path) override
    {
        if (broken && path.ends_with("/" + m_brokenName))
            throw vfs::FileSystemError("Cannot open " + path + ": simulated failure");
        return m_local.openRead(path);
    }

private:
    vfs::LocalFileSystem m_local;
    std::string m_brokenName;
};

} // namespace

TEST_CASE("CopyOperation copies files and folders recursively, in parallel")
{
    TempDir dir;
    vfs::LocalFileSystem local;
    const std::string big(700 * 1024, 'x'); // larger than one buffer
    std::ofstream(dir.path / "src" / "a.txt") << "hello";
    std::ofstream(dir.path / "src" / "folder" / "big.bin", std::ios::binary) << big;
    std::ofstream(dir.path / "src" / "folder" / "deep" / "empty.txt");
    std::ofstream(dir.path / "dst" / "a.txt") << "old content that is longer";

    std::mutex mutex; // listener calls are serialised already; this guards the test's own reads
    Progress last;
    bool totalsKnownFromFirstFile = true;
    bool neverPastTotal = true;
    std::set<std::string> copied;
    Listener listener;
    listener.progress = [&](const Progress& p) {
        const std::lock_guard lock(mutex);
        if (!p.scanning) {
            totalsKnownFromFirstFile = totalsKnownFromFirstFile && p.itemsTotal == 3 && p.bytesTotal == big.size() + 5;
            neverPastTotal = neverPastTotal && p.bytesDone <= p.bytesTotal && p.itemsDone <= p.itemsTotal;
        }
        last = p;
    };
    listener.item = [&](const ItemEvent& e) {
        const std::lock_guard lock(mutex);
        CHECK(e.kind == ItemEvent::Kind::Copied);
        copied.insert(fs::path(e.path).filename().string());
    };

    Control control;
    CopyOperation copy(dir.src(), local.list(dir.src()), dir.dst());
    CHECK(copy.run(localEndpoint(), localEndpoint(), 3, control, listener) == Outcome::Finished);

    CHECK(readAll(dir.path / "dst" / "a.txt") == "hello"); // overwritten
    CHECK(readAll(dir.path / "dst" / "folder" / "big.bin") == big);
    CHECK(fs::exists(dir.path / "dst" / "folder" / "deep" / "empty.txt"));
    CHECK(totalsKnownFromFirstFile);
    CHECK(neverPastTotal);
    CHECK(last.itemsDone == 3);
    CHECK(last.bytesDone == big.size() + 5);
    CHECK(last.current.empty());
    CHECK(copied == std::set<std::string>{"a.txt", "big.bin", "empty.txt"});
}

TEST_CASE("CopyOperation stops when cancelled and removes the partial file")
{
    TempDir dir;
    vfs::LocalFileSystem local;
    std::ofstream(dir.path / "src" / "big.bin", std::ios::binary) << std::string(2 * 1024 * 1024, 'x');

    Control control;
    Listener listener;
    listener.progress = [&](const Progress& p) {
        if (p.bytesDone > 0)
            control.cancel();
    };
    CopyOperation copy(dir.src(), {local.stat((dir.path / "src" / "big.bin").string())}, dir.dst());
    CHECK(copy.run(localEndpoint(), localEndpoint(), 2, control, listener) == Outcome::Cancelled);
    CHECK_FALSE(fs::exists(dir.path / "dst" / "big.bin"));

    // Run again: copies what is left.
    control.reset();
    CHECK(copy.run(localEndpoint(), localEndpoint(), 2, control, Listener{}) == Outcome::Finished);
    CHECK(fs::file_size(dir.path / "dst" / "big.bin") == 2 * 1024 * 1024);
}

TEST_CASE("CopyOperation can be retried after a failure, without copying finished files again")
{
    TempDir dir;
    for (const char* name : {"1.txt", "2.txt", "3.txt", "4.txt"})
        std::ofstream(dir.path / "src" / name) << name;

    auto flaky = std::make_shared<FlakyFileSystem>("3.txt");
    std::vector<ItemEvent> events;
    Listener listener;
    listener.item = [&](const ItemEvent& e) { events.push_back(e); };

    Control control;
    std::vector<vfs::FileEntry> entries;
    for (const char* name : {"1.txt", "2.txt", "3.txt", "4.txt"})
        entries.push_back(flaky->stat((dir.path / "src" / name).string()));
    CopyOperation copy(dir.src(), entries, dir.dst());
    CHECK(copy.run({flaky, {}}, localEndpoint(), 1, control, listener) == Outcome::Failed);
    CHECK(copy.error().find("simulated failure") != std::string::npos);
    REQUIRE(events.size() == 3);
    CHECK(events[2].kind == ItemEvent::Kind::Failed);
    CHECK(fs::exists(dir.path / "dst" / "2.txt"));
    CHECK_FALSE(fs::exists(dir.path / "dst" / "4.txt")); // nothing new starts after a failure

    // The copied files are not copied again: their new content would show it.
    std::ofstream(dir.path / "src" / "1.txt") << "changed";
    flaky->broken = false;
    events.clear();
    CHECK(copy.run({flaky, {}}, localEndpoint(), 1, control, listener) == Outcome::Finished);
    REQUIRE(events.size() == 2);
    CHECK(readAll(dir.path / "dst" / "1.txt") == "1.txt");
    CHECK(readAll(dir.path / "dst" / "3.txt") == "3.txt");
    CHECK(readAll(dir.path / "dst" / "4.txt") == "4.txt");
}

TEST_CASE("CopyOperation waits while paused")
{
    TempDir dir;
    vfs::LocalFileSystem local;
    std::ofstream(dir.path / "src" / "a.txt") << "hello";

    Control control;
    control.pause();
    CopyOperation copy(dir.src(), local.list(dir.src()), dir.dst());
    std::atomic<bool> done{false};
    std::thread worker([&] {
        copy.run(localEndpoint(), localEndpoint(), 2, control, Listener{});
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK_FALSE(done);
    CHECK_FALSE(fs::exists(dir.path / "dst" / "a.txt"));
    control.resume();
    worker.join();
    CHECK(readAll(dir.path / "dst" / "a.txt") == "hello");
}

TEST_CASE("DeleteOperation deletes folders with their contents and reports every item")
{
    TempDir dir;
    vfs::LocalFileSystem local;
    std::ofstream(dir.path / "src" / "a.txt") << "hello";
    std::ofstream(dir.path / "src" / "folder" / "b.txt") << "abc";
    std::ofstream(dir.path / "src" / "folder" / "deep" / "c.txt") << "x";

    std::vector<ItemEvent> events;
    Progress last;
    Listener listener;
    listener.progress = [&](const Progress& p) { last = p; };
    listener.item = [&](const ItemEvent& e) { events.push_back(e); };

    Control control;
    DeleteOperation remove(dir.src(), local.list(dir.src()));
    CHECK(remove.run(local, control, listener) == Outcome::Finished);
    CHECK(fs::is_empty(dir.path / "src"));
    CHECK(events.size() == 5); // 3 files, 2 folders
    CHECK(last.itemsDone == 5);
    CHECK(last.itemsTotal == 5);
    CHECK(last.bytesDone == 9);
    for (const ItemEvent& e : events)
        CHECK(e.kind == ItemEvent::Kind::Deleted);
}
