#!/usr/bin/env bash
# Runs inside the build container (see build-windows.sh in the project root).
set -euo pipefail

BUILD=/src/build-windows
MINGW_GCC_DIR="$(dirname "$(x86_64-w64-mingw32-g++-posix -print-libgcc-file-name)")"

cmake -S /src -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=/src/cmake/mingw-w64-x86_64.cmake \
    -DCMAKE_FIND_ROOT_PATH="/usr/x86_64-w64-mingw32;$QT_WINDOWS;$OPENSSL_DIR" \
    -DCMAKE_PREFIX_PATH="$QT_WINDOWS" \
    -DQT_HOST_PATH="$QT_HOST" \
    -DOPENSSL_ROOT_DIR="$OPENSSL_DIR" \
    -DOPENSSL_USE_STATIC_LIBS=ON \
    -DWINSSH_BUILD_TESTS=OFF
cmake --build "$BUILD" --parallel

VERSION="$(sed -n 's/^project(winssh VERSION \([0-9.]*\).*/\1/p' /src/CMakeLists.txt)"
DIST=/src/dist/WinSSH-$VERSION-win64
rm -rf "$DIST" "$DIST.zip"
mkdir -p "$DIST/platforms" "$DIST/styles"

x86_64-w64-mingw32-strip -o "$DIST/winssh.exe" "$BUILD/app/winssh.exe"

# Qt libraries and plugins the program loads.
for dll in Qt6Core Qt6Gui Qt6Widgets; do
    cp "$QT_WINDOWS/bin/$dll.dll" "$DIST/"
done
cp "$QT_WINDOWS/plugins/platforms/qwindows.dll" "$DIST/platforms/"
cp "$QT_WINDOWS"/plugins/styles/*.dll "$DIST/styles/"

# C++ runtime of the compiler that built winssh.exe.
cp "$MINGW_GCC_DIR/libstdc++-6.dll" "$MINGW_GCC_DIR/libgcc_s_seh-1.dll" "$DIST/"
cp /usr/x86_64-w64-mingw32/lib/libwinpthread-1.dll "$DIST/"
x86_64-w64-mingw32-strip --strip-unneeded "$DIST"/lib*.dll # drop debug symbols (libstdc++ shrinks from 26 MB)

# Every DLL that a shipped file imports must be either shipped or part of Windows.
missing=0
for file in "$DIST"/*.exe "$DIST"/*.dll "$DIST"/*/*.dll; do
    for dll in $(x86_64-w64-mingw32-objdump -p "$file" | sed -n 's/^\s*DLL Name: //p'); do
        if [ ! -e "$DIST/$dll" ] && [ ! -e "/usr/x86_64-w64-mingw32/lib/lib${dll%.dll}.a" ] \
           && [ ! -e "/usr/x86_64-w64-mingw32/lib/lib$(echo "${dll%.dll}" | tr 'A-Z' 'a-z').a" ] \
           && [[ ! "$dll" =~ ^(api-ms-win-|ext-ms-win-) ]]; then
            echo "missing DLL: $dll (needed by $(basename "$file"))"
            missing=1
        fi
    done
done
[ "$missing" = 0 ] || exit 1

(cd /src/dist && zip -qr "WinSSH-$VERSION-win64.zip" "WinSSH-$VERSION-win64")
echo "Done: dist/WinSSH-$VERSION-win64/winssh.exe and dist/WinSSH-$VERSION-win64.zip"
