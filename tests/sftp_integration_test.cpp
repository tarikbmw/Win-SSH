// Runs against a real SSH server. Skipped unless these variables are set:
//   WINSSH_TEST_HOST, WINSSH_TEST_PORT, WINSSH_TEST_USER, WINSSH_TEST_PASSWORD
// See doc/BUILD.md for a Docker command that starts a suitable server.

#include "winssh/ssh/SshSession.h"
#include "winssh/ssh/SshShell.h"
#include "winssh/transfer/Operation.h"
#include "winssh/transfer/Patch.h"
#include "winssh/vfs/LocalFileSystem.h"
#include "winssh/vfs/SftpFileSystem.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using namespace winssh;

namespace {

struct Server {
    ssh::ConnectionParams params;
    fs::path work = fs::temp_directory_path() / "winssh_sftp_test";

    Server()
    {
        const char* host = std::getenv("WINSSH_TEST_HOST");
        if (!host)
            SKIP("WINSSH_TEST_HOST is not set");
        fs::remove_all(work);
        fs::create_directories(work);
        params.host = host;
        params.port = std::atoi(std::getenv("WINSSH_TEST_PORT") ? std::getenv("WINSSH_TEST_PORT") : "22");
        params.user = std::getenv("WINSSH_TEST_USER") ? std::getenv("WINSSH_TEST_USER") : "";
        params.password = std::getenv("WINSSH_TEST_PASSWORD") ? std::getenv("WINSSH_TEST_PASSWORD") : "";
        params.knownHostsPath = (work / "known_hosts").string();
    }
    ~Server() { fs::remove_all(work); }

    std::unique_ptr<ssh::SshSession> connect(bool acceptNewKey = true) const
    {
        auto session = std::make_unique<ssh::SshSession>();
        session->connect(params, [acceptNewKey](const ssh::HostKeyInfo&) { return acceptNewKey; });
        return session;
    }
};

std::string readAll(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

} // namespace

TEST_CASE("SSH: host key and authentication checks", "[integration]")
{
    Server server;

    SECTION("an unknown host key that is not accepted stops the connection")
    {
        CHECK_THROWS_AS(server.connect(false), ssh::SshError);
        CHECK_FALSE(fs::exists(server.params.knownHostsPath));
    }

    SECTION("an accepted key is remembered and not asked for again")
    {
        server.connect(true);
        REQUIRE(fs::exists(server.params.knownHostsPath));
        CHECK_NOTHROW(server.connect(false)); // prompt would refuse; it must not be called
    }

    SECTION("a changed host key is refused")
    {
        server.connect(true);
        // Replace the remembered key with a different valid one.
        std::string line = readAll(server.params.knownHostsPath);
        const std::string host = line.substr(0, line.find(' '));
        std::ofstream(server.params.knownHostsPath)
            << host << " ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIJ1ZqVvUoiJm8H4eKkS8yWcS0K0N6E7i4rmXv5m0l0aB\n"
            << host << " ecdsa-sha2-nistp256 AAAAE2VjZHNhLXNoYTItbmlzdHAyNTYAAAAIbmlzdHAyNTYAAABBBEmKSENjQEezOmxkZMy7opKgwFB9nkt5YRrYMjNuG5N87uRgg6CLrbo5wAdT/y6v0mKV0U2w0WZ2YB/++Tpockg=\n"
            << host << " ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAgQDHxvxNO8Eqb2kGoF1WdtIMlbPGm1DF6l+ck0HAdT5fLbDYBSJxmpD8mvkKM0rqT9AxyOIeEnm8iBEcCEDFbDVhfTs9SoXZpQ1ybIUfhZMZuIl8PQy6FR1ZVCX2sKrQxqpxK0yYAhJ6lAOi0tuR+bQ4UHy7nTMLuHnVpLQhPYNBaw==\n";
        CHECK_THROWS_AS(server.connect(true), ssh::SshError);
    }

    SECTION("a wrong password is rejected")
    {
        server.params.password += "-wrong";
        CHECK_THROWS_AS(server.connect(true), ssh::SshError);
    }
}

TEST_CASE("SFTP: file operations and transfers", "[integration]")
{
    Server server;
    vfs::SftpFileSystem remote(server.connect(), server.params);
    vfs::LocalFileSystem local;

    const std::string home = remote.realPath(".");
    REQUIRE(home.front() == '/');
    const std::string base = home + "/winssh_test";
    try {
        remote.remove(base, true);
    } catch (const vfs::FileSystemError&) {
    }

    remote.makeDirectory(base);
    CHECK(remote.stat(base).isDirectory);
    CHECK_THROWS_AS(remote.makeDirectory(base), vfs::FileSystemError);
    CHECK_THROWS_AS(remote.list(base + "/missing"), vfs::FileSystemError);

    // Upload a tree.
    const std::string big(3 * 1024 * 1024 + 123, 'z');
    fs::create_directories(server.work / "up" / "folder");
    std::ofstream(server.work / "up" / "hello.txt") << "hello";
    std::ofstream(server.work / "up" / "folder" / "big.bin", std::ios::binary) << big;
    // Two threads, the second on its own connection.
    transfer::Control control;
    const transfer::Listener noListener;
    const transfer::Endpoint localEnd{std::shared_ptr<vfs::IFileSystem>(&local, [](vfs::IFileSystem*) {}), {}};
    const transfer::Endpoint remoteEnd{std::shared_ptr<vfs::IFileSystem>(&remote, [](vfs::IFileSystem*) {}),
                                       [&server] { return std::make_shared<vfs::SftpFileSystem>(server.connect(), server.params); }};
    transfer::CopyOperation upload((server.work / "up").string(), local.list((server.work / "up").string()), base);
    REQUIRE(upload.run(localEnd, remoteEnd, 2, control, noListener) == transfer::Outcome::Finished);

    std::vector<vfs::FileEntry> listing = remote.list(base);
    REQUIRE(listing.size() == 2);
    const vfs::FileEntry uploaded = remote.stat(base + "/folder/big.bin");
    CHECK(uploaded.size == big.size());
    CHECK_FALSE(uploaded.isDirectory);
    CHECK(uploaded.name == "big.bin");

    // Rename, then download everything and compare.
    remote.rename(base + "/hello.txt", base + "/renamed.txt");
    fs::create_directories(server.work / "down");
    transfer::CopyOperation download(base, remote.list(base), (server.work / "down").string());
    REQUIRE(download.run(remoteEnd, localEnd, 2, control, noListener) == transfer::Outcome::Finished);
    CHECK(readAll(server.work / "down" / "renamed.txt") == "hello");
    CHECK(readAll(server.work / "down" / "folder" / "big.bin") == big);

    // Upload the changes of an edited file: in place, then longer, then shorter.
    const std::string remoteFile = base + "/renamed.txt";
    const std::string baseCopy = (server.work / "base.txt").string();
    const std::string edited = (server.work / "edited.txt").string();
    const auto patchTo = [&](const std::string& content) {
        std::ofstream(edited, std::ios::binary | std::ios::trunc) << content;
        const transfer::PatchStats stats = transfer::patchFile(local, baseCopy, edited, remote, remoteFile);
        fs::copy_file(edited, baseCopy, fs::copy_options::overwrite_existing);
        fs::remove(server.work / "check.txt");
        transfer::CopyOperation check(base, {remote.stat(remoteFile)}, server.work.string());
        REQUIRE(check.run(remoteEnd, localEnd, 1, control, noListener) == transfer::Outcome::Finished);
        CHECK(readAll(server.work / "renamed.txt") == content);
        fs::remove(server.work / "renamed.txt");
        return stats.bytesWritten;
    };
    std::ofstream(baseCopy, std::ios::binary) << "hello";
    CHECK(patchTo("jello") == 1);
    CHECK(patchTo("jello, world") == 7);
    CHECK(patchTo("jel") == 0);

    // Remove.
    CHECK_THROWS_AS(remote.remove(base, false), vfs::FileSystemError); // not empty
    remote.remove(base, true);
    CHECK_THROWS_AS(remote.stat(base), vfs::FileSystemError);
}

TEST_CASE("SFTP: reconnects after the server drops the connection", "[integration]")
{
    Server server;
    auto session = server.connect();
    ssh::SshSession* dropped = session.get();
    vfs::SftpFileSystem remote(std::move(session), server.params);
    const std::string home = remote.realPath(".");

    dropped->disconnect();

    CHECK(remote.realPath(".") == home);
    CHECK(remote.stat(home).isDirectory);
}

TEST_CASE("SFTP: sudo runs file operations as root", "[integration]")
{
    const char* sudoPassword = std::getenv("WINSSH_TEST_SUDO_PASSWORD");
    if (!sudoPassword)
        SKIP("WINSSH_TEST_SUDO_PASSWORD is not set");

    Server server;
    vfs::SftpOptions options;
    options.useSudo = true;
    options.sudoPassword = sudoPassword;

    SECTION("read, write and reconnect use the root SFTP server")
    {
        auto session = server.connect();
        ssh::SshSession* dropped = session.get();
        vfs::SftpFileSystem remote(std::move(session), server.params, {}, options);
        CHECK(remote.realPath(".") == "/root");

        const std::string base = "/root/winssh_sudo_test";
        try {
            remote.remove(base, true);
        } catch (const vfs::FileSystemError&) {
        }
        remote.makeDirectory(base);
        auto writer = remote.openWrite(base + "/file.txt");
        writer->write("root data", 9);
        writer->close();
        writer.reset();

        auto reader = remote.openRead(base + "/file.txt");
        char buffer[32];
        const std::size_t count = reader->read(buffer, sizeof(buffer));
        REQUIRE(count == 9);
        CHECK(std::string(buffer, count) == "root data");
        reader.reset();

        vfs::SftpFileSystem extra(server.connect(), server.params, {}, options);
        CHECK(extra.stat(base + "/file.txt").size == 9);

        dropped->disconnect();
        CHECK(remote.stat(base).isDirectory);
        remote.remove(base, true);
    }

    SECTION("a wrong sudo password is rejected")
    {
        options.sudoPassword += "-wrong";
        CHECK_THROWS_AS(vfs::SftpFileSystem(server.connect(), server.params, {}, options), vfs::FileSystemError);
    }
}

TEST_CASE("Shell: runs a command and reports the end of the session", "[integration]")
{
    Server server;
    ssh::SshShell shell(server.connect(), "xterm-256color", 120, 40);
    shell.resize(100, 30);

    std::mutex mutex;
    std::string output;
    std::atomic<bool> closed{false};
    shell.start(
        [&](std::string_view data) {
            const std::lock_guard lock(mutex);
            output.append(data);
        },
        [&] { closed = true; });

    const auto waitFor = [&](const auto& condition) {
        for (int i = 0; i < 500 && !condition(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return condition();
    };

    shell.write("echo winssh-$((20+22))\n");
    CHECK(waitFor([&] {
        const std::lock_guard lock(mutex);
        return output.find("winssh-42") != std::string::npos;
    }));

    shell.write("exit\n");
    CHECK(waitFor([&] { return closed.load(); }));
}
