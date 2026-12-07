#!/usr/bin/env bash
# Builds the Linux version of Bitstore WinSSH on this machine.
#
# Needs CMake 3.24+, a C++20 compiler, Qt 6.4+ (Widgets) and the OpenSSL
# development files; see doc/BUILD.md. libssh2, libvterm and Catch2 are
# downloaded by CMake on the first build.
#
# Result:
#   build/app/winssh                          the program, to run from here
#   dist/WinSSH-<version>-linux-x86_64/       program, icon and .desktop file
#   dist/WinSSH-<version>-linux-x86_64.tar.gz the same folder, packed
# The program uses the Qt libraries installed on the system.
#
# Usage: ./build-linux.sh [--debug] [--clean] [--no-tests] [--run]
#   --debug      debug build instead of release
#   --clean      delete the previous build first (build/)
#   --no-tests   do not build and run the unit tests
#   --run        start the program after building
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="$ROOT/build"
TYPE=Release
CLEAN=0
TESTS=ON
RUN=0

for arg in "$@"; do
    case "$arg" in
        --debug) TYPE=Debug ;;
        --clean) CLEAN=1 ;;
        --no-tests) TESTS=OFF ;;
        --run) RUN=1 ;;
        -h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown option: $arg (see --help)" >&2; exit 2 ;;
    esac
done

missing=()
command -v cmake >/dev/null 2>&1 || missing+=(cmake)
command -v c++ >/dev/null 2>&1 || command -v g++ >/dev/null 2>&1 || missing+=("C++ compiler")
if [ ${#missing[@]} -gt 0 ]; then
    echo "Missing: ${missing[*]}. On Ubuntu/Debian:" >&2
    echo "  sudo apt install build-essential cmake ninja-build git qt6-base-dev libssl-dev" >&2
    exit 1
fi

GENERATOR=()
command -v ninja >/dev/null 2>&1 && GENERATOR=(-G Ninja)

if [ "$CLEAN" = 1 ]; then
    echo "==> Removing $BUILD"
    rm -rf "$BUILD"
fi
# The generator of an existing build folder cannot be changed.
if [ -f "$BUILD/CMakeCache.txt" ]; then
    GENERATOR=()
fi

echo "==> Configuring ($TYPE)"
if ! cmake -S "$ROOT" -B "$BUILD" "${GENERATOR[@]}" -DCMAKE_BUILD_TYPE="$TYPE" \
        -DWINSSH_BUILD_APP=ON -DWINSSH_BUILD_TESTS="$TESTS"; then
    echo >&2
    echo "Configuring failed. If Qt 6 or OpenSSL was not found, install them, e.g. on Ubuntu/Debian:" >&2
    echo "  sudo apt install qt6-base-dev libssl-dev" >&2
    exit 1
fi

echo "==> Building"
cmake --build "$BUILD" --parallel

if [ "$TESTS" = ON ]; then
    echo "==> Running tests"
    ctest --test-dir "$BUILD" --output-on-failure
fi

VERSION="$(sed -n 's/^project(winssh VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
NAME="WinSSH-$VERSION-linux-$(uname -m)"
DIST="$ROOT/dist/$NAME"
echo "==> Packing dist/$NAME"
rm -rf "$DIST" "$DIST.tar.gz"
mkdir -p "$DIST"
cp "$BUILD/app/winssh" "$DIST/"
[ "$TYPE" = Release ] && strip "$DIST/winssh"
cp "$ROOT/app/resources/winssh.png" "$DIST/"
cat > "$DIST/winssh.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Bitstore WinSSH
Comment=File manager for local folders and SFTP servers, with an SSH terminal
Exec=winssh
Icon=winssh
Terminal=false
Categories=Network;FileTransfer;Utility;
DESKTOP
tar -C "$ROOT/dist" -czf "$DIST.tar.gz" "$NAME"

echo "Done: build/app/winssh, dist/$NAME/ and dist/$NAME.tar.gz"

if [ "$RUN" = 1 ]; then
    exec "$BUILD/app/winssh"
fi
