#!/usr/bin/env bash
# Fetch the SDL3 and SDL2 MinGW development packages (headers and 32-bit DLLs) into third_party/sdl/ for the
# SDL input backends (d3d9r/sdlin*.c). Pinned versions, checked against their SHA-256. Re-running reuses the
# archives in third_party/sdl/dl. d3d9r/build.sh builds each backend only if its headers are there.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
T="$ROOT/third_party/sdl"
mkdir -p "$T/dl"
fetch() { # name version sha256
    local f="$1-devel-$2-mingw.tar.gz"
    if [ ! -f "$T/dl/$f" ]; then
        curl -fL --retry 3 -o "$T/dl/$f.part" "https://github.com/libsdl-org/SDL/releases/download/release-$2/$f"
        mv "$T/dl/$f.part" "$T/dl/$f"
    fi
    echo "$3  $T/dl/$f" | sha256sum -c --quiet || { echo "checksum mismatch: $f" >&2; exit 1; }
    rm -rf "$T/$1" "$T/x"; mkdir -p "$T/x"
    tar -xzf "$T/dl/$f" -C "$T/x"
    mv "$T/x/$1-$2/i686-w64-mingw32" "$T/$1"
    cp "$T/x/$1-$2/LICENSE.txt" "$T/$1/" 2>/dev/null || true
    rm -rf "$T/x"
    echo "$1 $2: $T/$1/bin/$1.dll"
}
fetch SDL3 3.4.22 ae41d22d9ce52214e9d691415caaa1205d9e3eedd0a903a87b0202dba73975c0
fetch SDL2 2.32.10 83a5d74012311edc3c0d40ea6faecbe57ad692aa033fa5dc273cc937e3938ff2
