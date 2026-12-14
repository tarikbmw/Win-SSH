# Bitstore WinSSH — Project Description

Bitstore WinSSH is a Windows 11 desktop application written in C++. It is a two-panel file manager that works with local folders and with remote servers over SFTP, and it includes a built-in SSH terminal. Connection profiles for remote servers are stored locally on the user's machine.

Status: early development. Working today:

- Two file panels with navigation, on local folders and on a remote server over SFTP.
- Profile manager (create, edit, delete, connect), with profiles saved as JSON.
- Connecting with password, private key file or SSH agent, with host key checking.
- Optional root file access per profile: the SFTP server runs through `sudo -i`, with a separate sudo password prompt. It can also be enabled after connecting from the remote panel's context menu or with Ctrl+Shift+U, without restarting the terminal. This also applies to parallel transfers, open remote editors and reconnection.
- A terminal attached to the remote shell. You type directly on the screen, as in any terminal. Full-screen programs such as `mc`, `nano`, `vim` and `htop` work, including function keys, colours and the mouse. It has scrollback, text selection with copy and paste, and it follows the window size. When `sudo`, `su` or similar asks for a password, each typed character is shown as `*`.
- Upload and download of files and folders between the panels (F5, the right-click menu, or drag and drop). Several files are copied at the same time (2 threads by default, set in the settings form); for a server, each thread after the first opens its own connection. The progress window shows the file each thread is copying, the file count, total size, speed and the estimated time left, with Pause/Continue, Background and Cancel.
- Operations history next to the console (View > Operations History, Ctrl+Shift+H): every copy and delete, with each file copied or deleted and each failure. An operation can be paused, continued and cancelled there. A failed or cancelled one can be retried: it continues where it stopped, without copying finished files again.
- Drag and drop: between the two panels, and from other programs (for example the system file manager) into a panel. Items of a local panel can also be dragged out to other programs.
- New folder (F7) and delete (F8 or Delete, after confirmation) in both panels, local and remote. Deleting shows the current item, the total progress and the estimated time left.
- The terminal can take the whole window (View > Maximize Console, Ctrl+Shift+M), and the window can go full screen (F11).
- A settings form (Settings in the menu bar): profiles folder, SSH keys folder, language, and the font size and colours of the file panels and of the terminal.
- View (F3 or the right-click menu): opens a file in the program the system associates with it. A remote file is first downloaded to a temporary folder, which is removed when the application closes; changes made there are not uploaded back.

Not built yet: saving passwords (they are asked for on every connection), resuming a large file from its partial copy, skipping a file that keeps failing, rename, tabs, bookmarks, dragging remote files out to other programs, remote editing, the installer. The rest of this document describes the intended design.

## 1. Goals

- Browse and manage files on the local machine and on remote servers in the same way, side by side.
- Transfer files between local and remote locations, and between two remote servers, with a visible queue.
- Open an SSH terminal on the connected server without leaving the application.
- Keep server profiles on the local machine, with passwords and passphrases in protected storage.

### Out of scope for version 1

- Jump hosts (ProxyJump) and port forwarding.
- Protocols other than SFTP (FTP, FTPS, SCP, WebDAV, cloud storage).
- Synchronising profiles between machines.
- Folder comparison and synchronisation.

## 2. Features

### 2.1 File manager

- Two panels. Each panel shows either a local folder or a remote folder, independently of the other.
- Tabs in each panel, a path bar, back/forward history and bookmarks.
- File list with name, size, modification time and permissions; sorting by any column; show or hide hidden files.
- Operations: copy, move, rename, delete, create folder, and change permissions (chmod) on remote files.
- Drag and drop between the panels, and to and from Windows Explorer.
- Keyboard-driven work in the style of classic two-panel managers (F5 copy, F6 move, F7 new folder, F8 delete, Tab to switch panels).
- Edit a remote file: the file is downloaded to a temporary folder, opened in the local editor, and uploaded again when it is saved.

### 2.2 Transfers

- All copy and move operations go through a transfer queue shown at the bottom of the window.
- Each job shows progress, speed and estimated time, and can be paused, cancelled or retried.
- Interrupted transfers of large files can be resumed from the partial file.
- When the target exists, the user chooses overwrite, skip or rename, for one file or for all remaining files.
- Transfers run on their own connections, so a large copy does not block browsing or the terminal.

### 2.3 SSH terminal

- Terminal panel docked under the file panels, or opened as a separate tab. Several terminals per connection are possible.
- Emulates `xterm-256color` with true colour, so programs such as `vim`, `htop` and `mc` work.
- Scrollback, text selection, copy and paste, and resize that is reported to the server.
- Configurable font and colour scheme.
- "Open terminal here" changes directory to the remote folder shown in the active panel.

### 2.4 Server profiles

A profile stores:

| Field | Notes |
|---|---|
| Name, group, colour label | For organising the list |
| Host, port, user name | Port defaults to 22 |
| Authentication method | Password, private key file, or SSH agent |
| Private key path | Only for key authentication |
| Start folder | Remote folder opened after connecting |
| Sudo for files | Runs every SFTP server through `sudo -i`; the sudo password is asked on connection and is never saved |
| Keepalive interval | Seconds; 0 disables |

Profiles are saved in a JSON file at `%APPDATA%\Bitstore\WinSSH\profiles.json`. The file can be read and backed up by hand. It never contains passwords or key passphrases. Importing hosts from `~/.ssh/config` is planned.

### 2.5 Settings

All application settings are kept in one configuration file, `settings.ini`, in the same folder as `profiles.json` (`%APPDATA%\Bitstore\WinSSH` on Windows, `~/.local/share/Bitstore/WinSSH` on Linux). Nothing is written to the Windows registry. The file holds the interface language (`language=en`), the profiles folder and SSH keys folder, the font sizes and colours of the file panels and the terminal, the window size and position, the splitter positions, which parts are shown (console, operations history, status bar), the last local folder of each panel, and the number of copy threads (`transfers/threads`, 1 to 8, default 2). Every new setting goes into this file. Most of them are edited in the settings form; a value left at its default is not written, so it keeps following the system.

### 2.6 Languages

No user-visible text is written in the application's source code. Every text has an id and lives in a language pack: a JSON file in `app/resources/lang/`, embedded into the program. The `Language` class loads a pack and returns the text for an id (`Language::text("menu.profiles")`).

- `en.json` (English) is the base pack and the default. The `language` setting in `settings.ini` selects the pack; English is written there on the first start.
- To add a language, copy `en.json` to `<code>.json` (for example `ru.json`), translate the texts, set `code` and `name`, and add the file to the resource list in `app/CMakeLists.txt`. Ids missing from a pack fall back to English.
- Texts may contain `%1`, `%2` placeholders for values such as a host name.
- Not covered yet: error messages produced by the core library (connection and file errors) and Qt's own standard buttons are still English.

### 2.7 Security

- Passwords and passphrases are stored in the Windows Credential Manager, one entry per profile. The user can also choose not to save them and to be asked each time.
- The server's host key is checked against a `known_hosts` file. On the first connection the user sees the key fingerprint and confirms it. If a known key changes, the connection is refused with a clear warning and is not continued by default.
- Authentication through the Windows OpenSSH agent and Pageant is supported, so private keys can stay outside the application.
- Temporary files from remote editing are removed when the connection or the application closes.

## 3. Technology

| Area | Choice | Reason |
|---|---|---|
| Language | C++20 | |
| Build | CMake, vcpkg in manifest mode, MSVC 2022 | Standard Windows toolchain, reproducible dependencies |
| User interface | Qt 6 Widgets (6.4 or newer) | Mature list and tree views, drag and drop, docking; also builds on Linux for development |
| SSH and SFTP | libssh2 with OpenSSL | Permissive licence; shell channels, SFTP, key and agent authentication |
| Terminal emulation | libvterm with a custom Qt widget | libvterm handles escape sequences and screen state; the project writes rendering and input only |
| Profile storage | JSON | Human-readable |
| Secret storage | Windows Credential Manager | Protected by the user's Windows account |
| Tests | Catch2; OpenSSH server in Docker for integration tests | Real SFTP behaviour instead of mocks |
| Installer | `windeployqt` and Inno Setup | Simple; MSIX can follow later |

Qt is used under the LGPL and is linked dynamically.

## 4. Architecture

The code is split into three parts. The core does not depend on the Qt GUI, so it can be tested without a window.

```
app/        Qt user interface: main window, file panels, dialogs
core/       Logic without GUI dependencies
  vfs/        IFileSystem interface, LocalFileSystem, SftpFileSystem
  ssh/        SshSession, SshChannel, SftpClient, HostKeyVerifier, Authenticator
  transfer/   TransferQueue, TransferJob, conflict policy
  profiles/   ProfileStore (JSON), SecretStore (Credential Manager)
terminal/   libvterm wrapper, screen model, TerminalWidget
tests/      Unit and integration tests
doc/        Project documentation
```

Today `core/` has `vfs/`, `ssh/` and `transfer/` (`CopyOperation` and `DeleteOperation`: pause, cancel, retry, several copy threads). The profile store and the terminal widget (`TerminalWidget`, built on libvterm) currently live in `app/`.

### 4.1 File system abstraction

`IFileSystem` (`core/include/winssh/vfs/FileSystem.h`) is the central interface. Both panels and the transfer queue work only through it, so local and remote folders behave the same way in the user interface.

- All paths and names are UTF-8 strings.
- Operations throw `FileSystemError` on failure.
- Current operations: `list`, `stat`, `makeDirectory`, `rename`, `remove`. Reading, writing and `chmod` will be added with the transfer queue.

`LocalFileSystem` implements it with `std::filesystem`. `SftpFileSystem` will implement it on top of libssh2.

### 4.2 Connections and threading

- A libssh2 session is not safe to use from several threads. Each connection therefore has its own worker thread that owns the session.
- The user interface thread never performs network or disk operations. It sends requests to worker threads and receives results through Qt signals.
- One connection per connected profile serves browsing and the terminal (SFTP and the shell channel share the session, in non-blocking mode).
- One to three additional connections serve the transfer queue.
- Lost connections are detected by keepalive and re-established automatically; the user is asked again for credentials only if they are not saved.

### 4.3 Terminal

The shell channel delivers bytes to libvterm, which maintains the screen contents. `TerminalWidget` draws the screen, keeps the scrollback buffer, and converts key presses and mouse events back into bytes for the channel.

## 5. Building

The application builds on Windows 11 (the target platform) and on Linux (used for development). Step-by-step instructions for both are in [BUILD.md](BUILD.md).

Features tied to Windows — Credential Manager, drag and drop with Explorer, the installer — can only be built and tested on Windows.

## 6. Roadmap

| # | Milestone | Result | Estimate |
|---|---|---|---|
| 0 | Skeleton | CMake and vcpkg setup, CI, empty window | Done |
| 1 | SSH session | Connect, host key check, password and key authentication | 1 week |
| 2 | File systems | Local (done) and SFTP implementations of `IFileSystem` with tests | 1 week |
| 3 | File panels | Two panels with navigation and basic operations | 2 weeks |
| 4 | Transfers | Queue with progress, conflict handling and resume | 1.5 weeks |
| 5 | Terminal | libvterm integration, rendering, input, resize, scrollback | 2–3 weeks |
| 6 | Profiles | Profile manager, Credential Manager storage, connect dialog | 1 week |
| 7 | Integration | Drag and drop with Explorer, remote edit, bookmarks, settings | 1.5 weeks |
| 8 | Release | Themes, high-DPI, error handling, installer | 1–2 weeks |

A usable version — browsing, transfers and a basic terminal — exists after milestone 5. The estimates assume one developer.

## 7. Risks

- **Terminal quality.** Unicode character width, input methods, performance on fast output and mouse reporting are the most time-consuming part of the project. The terminal is tested against `vim`, `htop` and `mc` from the start.
- **SFTP speed.** libssh2 is not fast with default settings. Larger buffers and parallel connections are measured early in milestone 4.
- **Development on Linux, target on Windows.** Windows-only features need a Windows machine or virtual machine; CI catches build problems but not behaviour.
