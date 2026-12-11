#!/bin/sh
set -e
cd "$(dirname "$0")"
python3 gen.py
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -fno-strict-aliasing -std=gnu11 \
  -shared -o D3D9Renderer.dll main.c ras.c screen.c surface.c arrays.c d3d7shim.c com.c terrain.c model.c overlay.c movie.c input.c dx7pass.c vtables.c slotnames.c defaults.S \
  -ld3d9 -lgdi32 -luser32 -static-libgcc -Wl,--enable-stdcall-fixup -Wl,--kill-at
