#include "winssh/transfer/Patch.h"
#include "winssh/vfs/LocalFileSystem.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using namespace winssh;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() / "winssh_patch_test";
    TempDir()
    {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() { fs::remove_all(path); }
    std::string sub(const std::string& name) const { return (path / name).string(); }
};

void writeFile(const std::string& path, const std::string& content)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << content;
}

std::string readFile(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// The base and the target start equal; the edited file is changed from base.
transfer::PatchStats patch(const TempDir& dir, const std::string& base, const std::string& edited)
{
    vfs::LocalFileSystem local;
    writeFile(dir.sub("base"), base);
    writeFile(dir.sub("target"), base);
    writeFile(dir.sub("edited"), edited);
    const transfer::PatchStats stats = transfer::patchFile(local, dir.sub("base"), dir.sub("edited"), local, dir.sub("target"));
    CHECK(readFile(dir.sub("target")) == edited);
    CHECK(stats.size == edited.size());
    return stats;
}

} // namespace

TEST_CASE("patchFile writes nothing for an unchanged file")
{
    TempDir dir;
    const transfer::PatchStats stats = patch(dir, "same content", "same content");
    CHECK(stats.bytesWritten == 0);
    CHECK_FALSE(stats.changed);
}

TEST_CASE("patchFile writes only the changed bytes when the size is unchanged")
{
    TempDir dir;
    std::string base(2 * 1024 * 1024, 'a'); // spans several chunks
    std::string edited = base;
    edited[10] = 'X';
    edited[1500 * 1024] = 'Y';
    edited.replace(edited.size() - 3, 3, "end");
    CHECK(patch(dir, base, edited).bytesWritten == 5);
}

TEST_CASE("patchFile joins changes that are close together")
{
    TempDir dir;
    const std::string base(1000, 'a');
    std::string edited = base;
    edited[100] = 'X';
    edited[110] = 'Y';
    CHECK(patch(dir, base, edited).bytesWritten == 11);
}

TEST_CASE("patchFile sends only the appended bytes")
{
    TempDir dir;
    const std::string base(500 * 1024, 'a');
    CHECK(patch(dir, base, base + "appended line\n").bytesWritten == 14);
}

TEST_CASE("patchFile rewrites from an insertion to the end")
{
    TempDir dir;
    const std::string base = "line one\nline two\nline three\n";
    std::string edited = base;
    edited.insert(9, "new line\n");
    CHECK(patch(dir, base, edited).bytesWritten == edited.size() - 9);
}

TEST_CASE("patchFile shortens a file")
{
    TempDir dir;
    const std::string base = "keep this, remove this";
    const transfer::PatchStats cut = patch(dir, base, "keep this");
    CHECK(cut.bytesWritten == 0);
    CHECK(cut.changed);
    std::string edited = base;
    edited.erase(5, 5);
    CHECK(patch(dir, base, edited).bytesWritten == edited.size() - 5);
    CHECK(patch(dir, base, "").bytesWritten == 0);
}

TEST_CASE("replaceFile writes the whole file")
{
    TempDir dir;
    vfs::LocalFileSystem local;
    writeFile(dir.sub("edited"), "new content");
    writeFile(dir.sub("target"), "old and longer content");
    const transfer::PatchStats stats = transfer::replaceFile(local, dir.sub("edited"), local, dir.sub("target"));
    CHECK(stats.bytesWritten == 11);
    CHECK(readFile(dir.sub("target")) == "new content");
}
