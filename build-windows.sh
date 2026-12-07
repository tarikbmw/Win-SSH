#!/usr/bin/env bash
# Builds the Windows 11 version of Bitstore WinSSH on Linux.
#
# Cross compiles with MinGW-w64 inside Docker, so only Docker is needed on
# this machine. The first run builds the container image (about 5 GB,
# several minutes); later runs reuse it.
#
# Result:
#   dist/WinSSH-<version>-win64/       winssh.exe with the DLLs it needs
#   dist/WinSSH-<version>-win64.zip    the same folder, zipped
#
# Usage: ./build-windows.sh [--clean] [--rebuild-image]
#   --clean           delete the previous Windows build first (build-windows/)
#   --rebuild-image   rebuild the container image (e.g. after editing its Dockerfile)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
IMAGE=winssh-mingw-build
CLEAN=0
REBUILD_IMAGE=0

for arg in "$@"; do
    case "$arg" in
        --clean) CLEAN=1 ;;
        --rebuild-image) REBUILD_IMAGE=1 ;;
        -h|--help) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown option: $arg (see --help)" >&2; exit 2 ;;
    esac
done

if ! command -v docker >/dev/null 2>&1; then
    echo "Docker is required: https://docs.docker.com/engine/install/" >&2
    exit 1
fi
if ! docker info >/dev/null 2>&1; then
    echo "Docker is installed but not usable by $(id -un). Start it, or add yourself to the 'docker' group." >&2
    exit 1
fi

if [ "$REBUILD_IMAGE" = 1 ] || ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    echo "==> Building the container image $IMAGE (first time takes several minutes)"
    docker build -t "$IMAGE" "$ROOT/packaging/windows"
fi

if [ "$CLEAN" = 1 ]; then
    echo "==> Removing $ROOT/build-windows"
    rm -rf "$ROOT/build-windows"
fi

echo "==> Building winssh.exe"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$ROOT:/src" -w /src "$IMAGE" \
    bash packaging/windows/build-in-container.sh
