# Building Bitstore WinSSH

This document explains how to build and run the application on Linux, Windows 11 and macOS.

## Quick start: build scripts

Three scripts in the project root do everything. The first two run on Linux, the third on a Mac:

| Script | Builds | Needs | Result |
|---|---|---|---|
| `./build-linux.sh` | Linux version, runs the tests | the Linux requirements below | `build/app/winssh`, `dist/WinSSH-<version>-linux-x86_64/` and `.tar.gz` |
| `./build-windows.sh` | Windows 11 version | Docker only | `dist/WinSSH-<version>-win64/` and `.zip` |
| `./build-macos.sh` | macOS universal version (Apple silicon and Intel), runs the tests | a Mac with the Xcode Command Line Tools and CMake | `dist/WinSSH-<version>-macos-universal/WinSSH.app` and `.dmg` |

Options of `build-linux.sh`: `--debug`, `--clean` (fresh build folder), `--no-tests`, `--run` (start the program afterwards). Options of `build-windows.sh`: `--clean`, `--rebuild-image`. Options of `build-macos.sh`: `--debug`, `--clean`, `--no-tests`, `--run`, `--qt DIR`, `--sign IDENTITY`, `--notarize PROFILE` (see [macOS](#macos)). All accept `--help`.

The Linux package uses the Qt libraries installed on the system, so it runs on machines that have Qt 6 installed. The Windows and macOS packages carry everything they need.

The rest of this document describes the manual steps.

The project uses CMake. It has three build targets:

| Target | What it is | Needs Qt |
|---|---|---|
| `winssh_core` | Core library (file systems, later SSH and transfers) | No |
| `winssh_tests` | Unit tests for the core | No |
| `winssh` | The desktop application | Yes |

Two CMake options control what is built. Both are `ON` by default.

| Option | Effect when `OFF` |
|---|---|
| `WINSSH_BUILD_APP` | Skips the application, so Qt is not required |
| `WINSSH_BUILD_TESTS` | Skips the tests |

CMake remembers option values in the build folder. If you once configured with `-DWINSSH_BUILD_APP=OFF`, pass `-DWINSSH_BUILD_APP=ON` explicitly to switch it back, or delete the build folder.

## Requirements on both platforms

- CMake 3.24 or newer
- A C++20 compiler: GCC 13 or newer on Linux, Visual Studio 2022 on Windows
- Qt 6.4 or newer (only the Widgets module)
- Git
- Internet access during the first configure, to download libvterm (terminal emulation), Catch2 (tests) and libssh2 (SSH and SFTP). libssh2 is built from source with the project's SFTP exec-channel extension and needs the OpenSSL development files.

---

## Linux

These steps are verified on Ubuntu 24.04.

### 1. Install the tools and Qt

Ubuntu 24.04 or newer, Debian 13 or newer:

```
sudo apt update
sudo apt install build-essential cmake ninja-build git qt6-base-dev libssl-dev
```

Fedora:

```
sudo dnf install gcc-c++ cmake ninja-build git qt6-qtbase-devel openssl-devel
```

Arch Linux:

```
sudo pacman -S base-devel cmake ninja git qt6-base openssl
```

Ubuntu 22.04 is too old: its compiler, CMake and Qt are all below the required versions.

### 2. Configure

Run from the project folder:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DWINSSH_BUILD_APP=ON
```

Use `-DCMAKE_BUILD_TYPE=Debug` for a build with debug information.

### 3. Build

```
cmake --build build
```

### 4. Run the tests

```
ctest --test-dir build --output-on-failure
```

### 5. Run the application

```
./build/app/winssh
```

### Building only the core (no Qt needed)

```
cmake -S . -B build -G Ninja -DWINSSH_BUILD_APP=OFF
cmake --build build
ctest --test-dir build --output-on-failure
```

---

## Windows 11

### 1. Install Visual Studio 2022

Install Visual Studio 2022 (the free Community edition is enough) or "Build Tools for Visual Studio 2022". In the installer select the workload **Desktop development with C++**. It includes the MSVC compiler, CMake and the Windows SDK.

### 2. Install Qt 6

Choose one of the two ways.

**Qt Online Installer** (needs a free Qt account): download it from https://www.qt.io/download-qt-installer, and under a Qt 6 version (for example 6.8.3) select the component **MSVC 2022 64-bit**. No other component is needed.

**aqtinstall** (no account, needs Python):

```
pip install aqtinstall
aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O C:\Qt
```

Either way, Qt ends up in a folder such as `C:\Qt\6.8.3\msvc2022_64`. The steps below call this the Qt folder.

### 3. Install vcpkg

vcpkg provides the third-party libraries: libssh2 (with OpenSSL, which it needs) and Catch2. The first configure builds them, which takes several minutes.

```
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat
setx VCPKG_ROOT C:\vcpkg
```

Open a new terminal after `setx` so the variable is visible.

### 4. Configure

Open **Developer PowerShell for VS 2022** from the Start menu (it puts CMake on the path) and go to the project folder.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.8.3\msvc2022_64" `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake"
```

Replace the Qt path with your Qt folder. `-A x64` selects a 64-bit build, which must match the 64-bit Qt.

### 5. Build

```
cmake --build build --config Release --parallel
```

Use `--config Debug` for a debug build.

### 6. Run the tests

```
ctest --test-dir build -C Release --output-on-failure
```

### 7. Run the application

The program is `build\app\Release\winssh.exe`. It needs the Qt DLLs next to it. Copy them once with Qt's deployment tool:

```
C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe --release build\app\Release\winssh.exe
build\app\Release\winssh.exe
```

For a debug build use `--debug` and the `Debug` folder.

The folder `build\app\Release` is then self-contained and can be copied to another Windows 11 machine. That machine also needs the Microsoft Visual C++ Redistributable.

### Working in an IDE

- **Visual Studio**: File → Open → Folder, and select the project folder. Set `CMAKE_PREFIX_PATH` to the Qt folder in the CMake settings.
- **Qt Creator**: open `CMakeLists.txt` and choose the "Desktop Qt 6 MSVC2022 64bit" kit.

---

## Windows 11 build from Linux

The Windows version can also be built on Linux, without Visual Studio, by cross compiling with MinGW-w64 inside Docker. Only Docker is needed on the machine:

```
./build-windows.sh
```

The first run builds the container image (MinGW-w64, Qt 6.8.3 for Windows, OpenSSL), which takes several minutes and about 5 GB of disk space; later runs reuse it. The result is:

- `dist/WinSSH-<version>-win64/` — `winssh.exe` with the Qt and C++ runtime DLLs next to it. Copy the folder to a Windows 11 machine and run `winssh.exe`; nothing needs installing.
- `dist/WinSSH-<version>-win64.zip` — the same folder as a zip.

Files involved: `build-windows.sh` (entry point), `packaging/windows/Dockerfile` (build environment), `packaging/windows/build-in-container.sh` (configure, build, collect DLLs, zip) and `cmake/mingw-w64-x86_64.cmake` (CMake toolchain file). The script checks that every DLL the program needs is either in the folder or part of Windows.

This build does not include the tests. The program is not code-signed, so Windows SmartScreen may warn on first start ("More info" → "Run anyway").

## macOS

The macOS version is a universal app: one `WinSSH.app` that runs natively on Apple silicon (arm64) and Intel (x86_64) Macs with macOS 12 or newer. It is built on a Mac; building it on Linux is not supported.

### 1. Install the tools

```
xcode-select --install
brew install cmake ninja
```

Ninja is optional. CMake can also come from https://cmake.org/download/. Nothing else is needed: Qt and OpenSSL are provided by the script.

### 2. Build

```
./build-macos.sh
```

The first run takes several minutes. It downloads Qt 6.8.3 for macOS (the official Qt build, which is universal) with aqtinstall, and builds OpenSSL 3.5 as a static library for both architectures, merged with `lipo`. Both go to `build-macos-deps/` and are reused by later runs. libssh2, libvterm and Catch2 are built from source for both architectures, as on the other platforms. The script tells CMake to ignore Homebrew and MacPorts, because their libraries have only one architecture and would break the universal link.

The script then builds the app and runs the tests natively. On an Apple silicon Mac with Rosetta it also runs the Intel half of the tests. After that it copies Qt into the bundle with `macdeployqt` and checks that every binary in it holds both architectures and uses only libraries from the bundle or from macOS. Last, it signs the app and packs it into a disk image:

- `dist/WinSSH-<version>-macos-universal/WinSSH.app` — the app
- `dist/WinSSH-<version>-macos-universal.dmg` — disk image with the app and a link to Applications

To use a Qt that is already installed, pass `--qt ~/Qt/6.8.3/macos` (from the Qt online installer). Homebrew's Qt cannot be used, because it is not universal.

### 3. Signing and Gatekeeper

By default the app gets an ad-hoc signature. That is enough on the Mac that built it. On other Macs, Gatekeeper blocks a downloaded copy the first time: right-click the app → Open, or allow it under System Settings → Privacy & Security.

To hand the app out without that warning, sign it with a Developer ID certificate (Apple Developer Program) and have Apple notarize it:

```
xcrun notarytool store-credentials winssh-notary --apple-id <apple id> --team-id <team id>
./build-macos.sh --sign "Developer ID Application: <name> (<team id>)" --notarize winssh-notary
```

### Keyboard in the terminal on macOS

The terminal follows the Mac convention: Control+C, Control+D and so on go to the remote program, Command+C and Command+V copy and paste, and other Command shortcuts (such as Command+Q) go to the application.

## Integration tests

The tests for SSH, SFTP and the remote shell need a real SSH server and are skipped unless one is configured. A throwaway server in Docker is enough:

```
docker run -d --rm --name winssh-test-sshd -p 127.0.0.1:2222:2222 \
  -e PASSWORD_ACCESS=true -e USER_NAME=test -e USER_PASSWORD=testpass \
  lscr.io/linuxserver/openssh-server:latest
```

Then run the tests with these variables set (Linux shell shown):

```
WINSSH_TEST_HOST=127.0.0.1 WINSSH_TEST_PORT=2222 WINSSH_TEST_USER=test WINSSH_TEST_PASSWORD=testpass \
  ctest --test-dir build --output-on-failure
```

Stop the server with `docker stop winssh-test-sshd`. The same server is handy for trying the application by hand: create a profile for `test@127.0.0.1`, port 2222, password `testpass`.

The sudo integration test also needs `WINSSH_TEST_SUDO_PASSWORD`. Set it to a password that lets the SSH user run `sudo -i`; the test creates, reads, changes and removes a folder under `/root`, and checks a wrong password and reconnection.

## Continuous integration

`.github/workflows/build.yml` builds the whole project and runs the tests for every push and pull request:

- on a Windows runner, with Qt 6.8.3 and the same commands as the Windows section above;
- on a macOS runner, with `./build-macos.sh`. The resulting disk image can be downloaded from the run's page under Artifacts (`WinSSH-macos-universal`), so a Mac is not needed to get the macOS version. Qt and OpenSSL are cached between runs.

## Troubleshooting

| Message or symptom | Cause and fix |
|---|---|
| `Could not find a configuration file for package "Qt6"` | Qt is not installed or CMake cannot see it. On Linux install the Qt package from step 1. On Windows check the path in `CMAKE_PREFIX_PATH`. |
| `... compatible with requested version "6.4"` and a lower version listed | The installed Qt is older than 6.4. Install a newer Qt. |
| The application is not built, only the tests | The build folder remembers `WINSSH_BUILD_APP=OFF`. Configure again with `-DWINSSH_BUILD_APP=ON`. |
| `Could NOT find XKB` during configure on Linux | Harmless message from Qt. Ignore it. |
| Configure fails while downloading Catch2 | No internet access. Install Catch2 3 (`catch2` package on Linux, or use vcpkg on Windows), or configure with `-DWINSSH_BUILD_TESTS=OFF`. |
| Windows: "Qt6Widgets.dll was not found" when starting | Run `windeployqt` as in step 7. |
| Windows: linker errors about `x86` and `x64` mismatch | The build is 32-bit but Qt is 64-bit. Delete the build folder and configure with `-A x64`. |
| macOS: `not universal: ...` at the end of `build-macos.sh` | A library with one architecture got into the build, usually from Homebrew. Run `./build-macos.sh --clean`; if `--qt` is used, check that this Qt is universal. |
| macOS: "WinSSH is damaged" or "cannot be opened" on another Mac | Gatekeeper blocks the ad-hoc signed download. Right-click → Open, or run `xattr -dr com.apple.quarantine /Applications/WinSSH.app`; to avoid it, sign and notarize as in the macOS section. |
| Strange errors after changing compiler, generator or Qt version | Delete the `build` folder and configure again. |
