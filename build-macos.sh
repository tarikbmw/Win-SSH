#!/usr/bin/env bash
# Builds the macOS version of Bitstore WinSSH as a universal app, which runs
# natively on both Apple silicon (arm64) and Intel (x86_64) Macs.
#
# Run it on a Mac (macOS 12 or newer). It needs the Xcode Command Line Tools
# (xcode-select --install) and CMake 3.24+ (brew install cmake); Ninja is used
# when installed. The first run downloads Qt 6.8.3 (universal, via aqtinstall)
# and builds OpenSSL for both architectures into build-macos-deps/; this takes
# several minutes and later runs reuse it. libssh2, libvterm and Catch2 are
# built from source for both architectures, never taken from Homebrew.
#
# Result:
#   dist/WinSSH-<version>-macos-universal/WinSSH.app   the app, with Qt inside
#   dist/WinSSH-<version>-macos-universal.dmg          disk image to hand out
# The app needs macOS 12 or newer.
#
# Usage: ./build-macos.sh [options]
#   --debug             debug build instead of release
#   --clean             delete the previous build first (build-macos/)
#   --no-tests          do not build and run the unit tests
#   --qt DIR            use this Qt instead of downloading one; it must be a
#                       universal Qt 6.4+ such as ~/Qt/6.8.3/macos from the Qt
#                       installer (Homebrew's Qt has one architecture only)
#   --sign IDENTITY     sign with this certificate, e.g. "Developer ID
#                       Application: Name (TEAMID)"; default is ad-hoc signing
#   --notarize PROFILE  send the signed disk image to Apple for notarization,
#                       with a profile stored by `xcrun notarytool
#                       store-credentials PROFILE`; needs --sign
#   --run               open the app after building
#
# Environment: QT_MIRROR=URL downloads Qt from this mirror only, e.g.
#   QT_MIRROR=https://ftp.fau.de/qtproject/ ./build-macos.sh
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="$ROOT/build-macos"
DEPS="$ROOT/build-macos-deps"
QT_VERSION=6.8.3
OPENSSL_VERSION=3.5.4
MACOS_MIN=12.0 # oldest macOS that Qt 6.8 supports
ARCHS="arm64;x86_64"

TYPE=Release
CLEAN=0
TESTS=ON
QT=""
IDENTITY="-"
NOTARY_PROFILE=""
RUN=0

usage() { awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; }
need_value() { [ $# -ge 2 ] && [ -n "$2" ] || { echo "$1 needs a value (see --help)" >&2; exit 2; }; }

while [ $# -gt 0 ]; do
    case "$1" in
        --debug) TYPE=Debug ;;
        --clean) CLEAN=1 ;;
        --no-tests) TESTS=OFF ;;
        --qt) need_value "$@"; QT="$2"; shift ;;
        --sign) need_value "$@"; IDENTITY="$2"; shift ;;
        --notarize) need_value "$@"; NOTARY_PROFILE="$2"; shift ;;
        --run) RUN=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
    esac
    shift
done

if [ "$(uname -s)" != Darwin ]; then
    echo "This script builds the macOS app and must run on a Mac." >&2
    exit 1
fi
if [ -n "$NOTARY_PROFILE" ] && [ "$IDENTITY" = "-" ]; then
    echo "--notarize needs --sign with a Developer ID certificate." >&2
    exit 2
fi
if ! xcrun --find clang >/dev/null 2>&1; then
    echo "The Xcode Command Line Tools are missing. Install them with: xcode-select --install" >&2
    exit 1
fi
if ! command -v cmake >/dev/null 2>&1; then
    echo "CMake is missing. Install it with: brew install cmake (or from https://cmake.org/download/)" >&2
    exit 1
fi

JOBS="$(sysctl -n hw.ncpu)"
export MACOSX_DEPLOYMENT_TARGET="$MACOS_MIN"

# Prints the architectures of a Mach-O file, e.g. "x86_64 arm64".
archs_of() { lipo -archs "$1" 2>/dev/null || true; }
is_universal() {
    local a
    a=" $(archs_of "$1") "
    [[ "$a" == *" arm64 "* && "$a" == *" x86_64 "* ]]
}

# ---- Qt (universal) ----------------------------------------------------------
if [ -z "$QT" ]; then
    QT="$DEPS/qt/$QT_VERSION/macos"
    if [ ! -f "$QT/lib/cmake/Qt6/Qt6Config.cmake" ]; then
        echo "==> Downloading Qt $QT_VERSION for macOS"
        command -v python3 >/dev/null 2>&1 || { echo "python3 is needed to download Qt." >&2; exit 1; }
        python3 -m venv "$DEPS/aqt"
        "$DEPS/aqt/bin/pip" install --quiet --disable-pip-version-check --upgrade aqtinstall
        # download.qt.io sends each download to a nearby mirror, and aqt gives
        # up as soon as one mirror fails (a dead host or a bad certificate).
        # So try several mirrors in turn; QT_MIRROR=URL picks one yourself.
        if [ -n "${QT_MIRROR:-}" ]; then
            MIRRORS=("$QT_MIRROR")
        else
            MIRRORS=(
                https://download.qt.io/
                https://ftp.fau.de/qtproject/
                https://qt-mirror.dannhauer.de/
                https://mirrors.ocf.berkeley.edu/qt/
                https://master.qt.io/
            )
        fi
        QT_OK=
        for MIRROR in "${MIRRORS[@]}"; do
            echo "==> Trying Qt mirror $MIRROR"
            rm -rf "$DEPS/qt/$QT_VERSION" # drop what a failed attempt left
            if "$DEPS/aqt/bin/aqt" install-qt --base "$MIRROR" \
                mac desktop "$QT_VERSION" clang_64 -O "$DEPS/qt" &&
                [ -f "$QT/lib/cmake/Qt6/Qt6Config.cmake" ]; then
                QT_OK=1
                break
            fi
            echo "==> Qt download from $MIRROR failed" >&2
        done
        if [ -z "$QT_OK" ]; then
            echo "Could not download Qt $QT_VERSION from any mirror." >&2
            echo "Set QT_MIRROR=<url> to use another mirror (see https://download.qt.io/static/mirrorlist/)," >&2
            echo "or install Qt with the Qt online installer and pass --qt ~/Qt/$QT_VERSION/macos." >&2
            exit 1
        fi
    fi
fi
QT="$(cd "$QT" && pwd)"
if [ ! -f "$QT/lib/cmake/Qt6/Qt6Config.cmake" ]; then
    echo "No Qt 6 in $QT (lib/cmake/Qt6 is missing)." >&2
    exit 1
fi
if ! is_universal "$QT/lib/QtCore.framework/QtCore"; then
    echo "The Qt in $QT is not universal (it has: $(archs_of "$QT/lib/QtCore.framework/QtCore"))." >&2
    echo "Use the Qt online installer or omit --qt to download one." >&2
    exit 1
fi

# ---- OpenSSL (universal, static) for libssh2 ---------------------------------
OPENSSL="$DEPS/openssl-$OPENSSL_VERSION-universal"
if [ ! -f "$OPENSSL/lib/libcrypto.a" ]; then
    echo "==> Building OpenSSL $OPENSSL_VERSION for arm64 and x86_64"
    SRC="$DEPS/src"
    mkdir -p "$SRC"
    if [ ! -d "$SRC/openssl-$OPENSSL_VERSION" ]; then
        curl -fsSL "https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION/openssl-$OPENSSL_VERSION.tar.gz" \
            | tar -xzf - -C "$SRC"
    fi
    for arch in arm64 x86_64; do
        out="$DEPS/openssl-$OPENSSL_VERSION-$arch"
        [ -f "$out/lib/libcrypto.a" ] && continue
        work="$SRC/openssl-build-$arch"
        rm -rf "$work" "$out"
        mkdir -p "$work"
        (
            cd "$work"
            "$SRC/openssl-$OPENSSL_VERSION/Configure" "darwin64-$arch-cc" \
                --prefix="$out" --libdir=lib no-shared no-tests no-docs \
                "-mmacosx-version-min=$MACOS_MIN" >/dev/null
            make -j"$JOBS" >/dev/null
            make install_sw >/dev/null
        )
        rm -rf "$work"
    done
    a="$DEPS/openssl-$OPENSSL_VERSION-arm64"
    b="$DEPS/openssl-$OPENSSL_VERSION-x86_64"
    if ! diff -r -q "$a/include" "$b/include" >/dev/null; then
        echo "The OpenSSL headers for arm64 and x86_64 differ; cannot merge them:" >&2
        diff -r -q "$a/include" "$b/include" >&2 || true
        exit 1
    fi
    rm -rf "$OPENSSL"
    mkdir -p "$OPENSSL/lib"
    cp -R "$a/include" "$OPENSSL/"
    for lib in libcrypto.a libssl.a; do
        lipo -create "$a/lib/$lib" "$b/lib/$lib" -output "$OPENSSL/lib/$lib"
    done
fi

# ---- Configure and build -----------------------------------------------------
if [ "$CLEAN" = 1 ]; then
    echo "==> Removing $BUILD"
    rm -rf "$BUILD"
fi

# Homebrew and MacPorts libraries have one architecture and would break the
# universal link, so CMake must not look there. The generator of an existing
# build folder cannot be changed.
CMAKE_ARGS=(
    -DCMAKE_BUILD_TYPE="$TYPE"
    -DCMAKE_OSX_ARCHITECTURES="$ARCHS"
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOS_MIN"
    -DCMAKE_PREFIX_PATH="$QT"
    -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local;/opt/local"
    -DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER
    -DOPENSSL_ROOT_DIR="$OPENSSL"
    -DOPENSSL_USE_STATIC_LIBS=ON
    -DWINSSH_BUILD_APP=ON
    -DWINSSH_BUILD_TESTS="$TESTS"
)
if [ ! -f "$BUILD/CMakeCache.txt" ] && command -v ninja >/dev/null 2>&1; then
    CMAKE_ARGS+=(-G Ninja -DCMAKE_MAKE_PROGRAM="$(command -v ninja)")
fi

echo "==> Configuring ($TYPE, $ARCHS)"
cmake -S "$ROOT" -B "$BUILD" "${CMAKE_ARGS[@]}"

echo "==> Building"
cmake --build "$BUILD" --parallel "$JOBS"

if [ "$TESTS" = ON ]; then
    echo "==> Running tests ($(uname -m))"
    ctest --test-dir "$BUILD" --output-on-failure
    # On Apple silicon with Rosetta, the Intel half of the tests can run too.
    if [ "$(uname -m)" = arm64 ] && arch -x86_64 /usr/bin/true 2>/dev/null; then
        echo "==> Running tests (x86_64, under Rosetta)"
        arch -x86_64 "$BUILD/tests/winssh_tests"
    fi
fi

# ---- App bundle --------------------------------------------------------------
VERSION="$(sed -n 's/^project(winssh VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
NAME="WinSSH-$VERSION-macos-universal"
DIST="$ROOT/dist/$NAME"
APP="$DIST/WinSSH.app"
DMG="$ROOT/dist/$NAME.dmg"

echo "==> Making dist/$NAME/WinSSH.app"
rm -rf "$DIST" "$DMG"
mkdir -p "$DIST"
ditto "$BUILD/app/WinSSH.app" "$APP"
# Copies the Qt frameworks and plugins into the bundle and points the program at them.
"$QT/bin/macdeployqt" "$APP" -verbose=1

# Every binary in the bundle must contain both architectures, and must only
# use libraries that are in the bundle or part of macOS.
bad=0
while IFS= read -r -d '' file; do
    file -b "$file" | grep -q 'Mach-O' || continue
    rel="${file#"$APP"/}"
    if ! is_universal "$file"; then
        echo "not universal: $rel ($(archs_of "$file"))"
        bad=1
    fi
    while IFS= read -r dep; do
        case "$dep" in
            /System/Library/*|/usr/lib/*|@rpath/*|@executable_path/*|@loader_path/*) ;;
            *) echo "outside the bundle: $dep (needed by $rel)"; bad=1 ;;
        esac
    done < <(otool -L "$file" | tail -n +2 | awk '{ print $1 }')
done < <(find "$APP" -type f -print0)
[ "$bad" = 0 ] || exit 1

SIGN_ARGS=(--force --deep --sign "$IDENTITY")
if [ "$IDENTITY" = "-" ]; then
    echo "==> Signing (ad-hoc)"
else
    echo "==> Signing as $IDENTITY"
    SIGN_ARGS+=(--options runtime --timestamp) # hardened runtime, required for notarization
fi
codesign "${SIGN_ARGS[@]}" "$APP"
codesign --verify --deep --strict "$APP"

echo "==> Making dist/$NAME.dmg"
STAGE="$BUILD/dmg"
rm -rf "$STAGE"
mkdir -p "$STAGE"
ditto "$APP" "$STAGE/WinSSH.app"
ln -s /Applications "$STAGE/Applications"
hdiutil create -quiet -volname "WinSSH $VERSION" -srcfolder "$STAGE" -fs HFS+ -format UDZO -ov "$DMG"
rm -rf "$STAGE"
if [ "$IDENTITY" != "-" ]; then
    codesign --sign "$IDENTITY" --timestamp "$DMG"
fi

if [ -n "$NOTARY_PROFILE" ]; then
    echo "==> Notarizing (this waits for Apple, usually a few minutes)"
    xcrun notarytool submit "$DMG" --keychain-profile "$NOTARY_PROFILE" --wait
    xcrun stapler staple "$DMG"
fi

echo "Done: dist/$NAME/WinSSH.app and dist/$NAME.dmg ($(archs_of "$APP/Contents/MacOS/WinSSH"))"

if [ "$RUN" = 1 ]; then
    open "$APP"
fi
