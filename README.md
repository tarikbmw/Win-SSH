# Bitstore WinSSH

![image](https://private-user-images.githubusercontent.com/296711/732148969-fc6c7201-f2c8-4571-9a76-b213a2f626cb.png?jwt=eyJ0eXAiOiJKV1QiLCJhbGciOiJIUzI1NiJ9.eyJpc3MiOiJnaXRodWIuY29tIiwiYXVkIjoicmF3LmdpdGh1YnVzZXJjb250ZW50LmNvbSIsImtleSI6ImtleTUiLCJleHAiOjE3OTY2NDk0ODYsIm5iZiI6MTc5NjY0OTE4NiwicGF0aCI6Ii8yOTY3MTEvNzMyMTQ4OTY5LWZjNmM3MjAxLWYyYzgtNDU3MS05YTc2LWIyMTNhMmY2MjZjYi5wbmc_WC1BbXotQWxnb3JpdGhtPUFXUzQtSE1BQy1TSEEyNTYmWC1BbXotQ3JlZGVudGlhbD1BS0lBVkNPRFlMU0E1M1BRSzRaQSUyRjIwMjYxMjA3JTJGdXMtZWFzdC0xJTJGczMlMkZhd3M0X3JlcXVlc3QmWC1BbXotRGF0ZT0yMDI2MTIwN1QxMzEzMDZaJlgtQW16LUV4cGlyZXM9MzAwJlgtQW16LVNpZ25hdHVyZT00NTAxMDI2ZWVjM2JhYjRjYTRjMmYyMTdmNjU0NGRmYmVmNzM1YmJkNTJmOWVjNzBjYjRiYTMzNmVkMDhiYzMxJlgtQW16LVNpZ25lZEhlYWRlcnM9aG9zdCZyZXNwb25zZS1jb250ZW50LXR5cGU9aW1hZ2UlMkZwbmcifQ.L6blHXe4fGajje1g9sfp9Zq9xgkAz0kzyYaPP83GKu8)

A two-panel file manager for local folders and remote servers over SFTP, with a built-in SSH terminal. Written in C++20 with Qt 6. Windows 11 is the main target; it also runs on Linux and macOS.

> **Status:** early development (version 0.1.0). The features below work; [see what is not built yet](#not-built-yet).

## Features

- **Two file panels.** Each panel shows a local folder or a folder on a remote server over SFTP, side by side.
- **Copying between panels.** Upload and download files and folders with F5, the right-click menu, or drag and drop. Several files are copied at once (2 threads by default, up to 8). The progress window shows speed and time left, and has Pause, Background and Cancel.
- **Operations history.** Every copy and delete is listed with its files and failures. A failed or cancelled operation can be retried, and it skips files that were already copied.
- **SSH terminal.** The terminal is attached to the remote shell and emulates xterm with 256 colours. Full-screen programs such as `mc`, `vim`, `nano` and `htop` work, including function keys and the mouse. It has scrollback, selection, copy and paste, and resizes with the window.
- **Connection profiles.** Profiles are stored locally as JSON. You can log in with a password, a private key file or an SSH agent. The server's host key is checked on every connection.
- **Drag and drop.** Works between the panels and from other programs into a panel.
- **Settings.** Folders, language, fonts and colours are kept in one `settings.ini` file. Nothing is written to the Windows registry.
- **Translatable interface.** All interface text is in JSON language packs in [app/resources/lang/](app/resources/lang/).

### Keyboard shortcuts

| Key | Action |
|---|---|
| F3 | View the file in the program the system associates with it |
| F5 | Copy to the other panel |
| F7 | New folder |
| F8 / Delete | Delete |
| Backspace | Go to the parent folder |
| Ctrl+R | Reload the panel |
| Ctrl+P | Profile manager |
| Ctrl+T | Show or hide the terminal |
| Ctrl+Shift+M | Maximize the terminal |
| Ctrl+Shift+H | Operations history |
| F11 | Full screen |

## Download

Ready-made packages are built by the [build scripts](#building). The macOS disk image can also be downloaded from any CI run on the repository's Actions page, under Artifacts (`WinSSH-macos-universal`).

| Platform | Package | Notes |
|---|---|---|
| Windows 11 | `WinSSH-<version>-win64.zip` | Unzip it and run `winssh.exe`; nothing needs installing. The program is not code-signed, so SmartScreen may warn on first start. |
| macOS 12+ | `WinSSH-<version>-macos-universal.dmg` | Universal app for Apple silicon and Intel. |
| Linux | `WinSSH-<version>-linux-x86_64.tar.gz` | Needs Qt 6 installed on the system. |

## Building

One script per platform does the whole build:

```sh
./build-linux.sh      # on Linux: builds, runs the tests, packages
./build-windows.sh    # on Linux, with Docker only: cross-compiles the Windows version
./build-macos.sh      # on a Mac: universal app and .dmg
```

The results go to `dist/`. Each script accepts `--help`.

To build by hand you need CMake 3.24+, a C++20 compiler (GCC 13+, Visual Studio 2022 or Xcode), and Qt 6.4+ (Widgets only). On Ubuntu 24.04:

```sh
sudo apt install build-essential cmake ninja-build git qt6-base-dev libssl-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/app/winssh
```

The first configure downloads libvterm, and also libssh2 and Catch2 if they are not already installed. On Windows they come from vcpkg ([vcpkg.json](vcpkg.json)).

The full instructions for Linux, Windows 11 (Visual Studio or a cross-build from Linux) and macOS are in **[doc/BUILD.md](doc/BUILD.md)**. That file also covers integration tests against a Docker SSH server, signing and notarization, and troubleshooting.

## Project layout

```
app/        Qt user interface: main window, file panels, terminal, dialogs, language packs
core/       Library without GUI dependencies
  vfs/        File system interface with local and SFTP implementations
  ssh/        SSH session and shell channel (libssh2)
  transfer/   Copy and delete operations: threads, pause, cancel, retry
tests/      Catch2 unit tests and SFTP integration tests
packaging/  Docker environment for the Windows cross-build
cmake/      MinGW-w64 toolchain file
doc/        Design and build documentation
```

The core library does not depend on the Qt GUI, so it can be built and tested on its own with `-DWINSSH_BUILD_APP=OFF`.

## Not built yet

These are not built yet: saving passwords (they are asked for on every connection), rename and move, tabs, bookmarks, editing remote files, resuming a partly copied file, dragging remote files out to other programs, and an installer. The intended design and the roadmap are in **[doc/PROJECT.md](doc/PROJECT.md)**.

## Third-party components

- [Qt 6](https://www.qt.io/): user interface, under the LGPL, linked dynamically
- [libssh2](https://libssh2.org/) with [OpenSSL](https://www.openssl.org/): SSH and SFTP
- [libvterm](https://www.leonerd.org.uk/code/libvterm/): terminal emulation
- [Catch2](https://github.com/catchorg/Catch2): tests
