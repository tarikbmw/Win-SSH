#include "winssh/vfs/LocalFileSystem.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using winssh::vfs::FileEntry;
using winssh::vfs::FileSystemError;
using winssh::vfs::LocalFileSystem;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() / "winssh_local_fs_test";
    TempDir()
    {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() { fs::remove_all(path); }
    std::string sub(const std::string& name) const { return (path / name).string(); }
};

} // namespace

TEST_CASE("LocalFileSystem lists files and directories")
{
    TempDir dir;
    LocalFileSystem local;

    std::ofstream(dir.path / "file.txt") << "hello";
    local.makeDirectory(dir.sub("folder"));

    std::vector<FileEntry> entries = local.list(dir.path.string());
    std::sort(entries.begin(), entries.end(),
              [](const FileEntry& a, const FileEntry& b) { return a.name < b.name; });

    REQUIRE(entries.size() == 2);
    CHECK(entries[0].name == "file.txt");
    CHECK_FALSE(entries[0].isDirectory);
    CHECK(entries[0].size == 5);
    CHECK(entries[1].name == "folder");
    CHECK(entries[1].isDirectory);
}

TEST_CASE("LocalFileSystem renames and removes")
{
    TempDir dir;
    LocalFileSystem local;

    local.makeDirectory(dir.sub("a"));
    std::ofstream(dir.path / "a" / "inner.txt") << "x";

    local.rename(dir.sub("a"), dir.sub("b"));
    CHECK(local.stat(dir.sub("b")).isDirectory);
    CHECK_THROWS_AS(local.stat(dir.sub("a")), FileSystemError);

    CHECK_THROWS_AS(local.remove(dir.sub("b"), false), FileSystemError); // not empty
    local.remove(dir.sub("b"), true);
    CHECK_THROWS_AS(local.stat(dir.sub("b")), FileSystemError);
}

TEST_CASE("LocalFileSystem reports errors")
{
    TempDir dir;
    LocalFileSystem local;

    CHECK_THROWS_AS(local.list(dir.sub("missing")), FileSystemError);
    CHECK_THROWS_AS(local.remove(dir.sub("missing"), false), FileSystemError);

    local.makeDirectory(dir.sub("dup"));
    CHECK_THROWS_AS(local.makeDirectory(dir.sub("dup")), FileSystemError);
}
