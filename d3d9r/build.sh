#!/bin/sh
set -e
cd "$(dirname "$0")"
python3 gen.py
# SDL input backends: built in when tools/get-sdl.sh has fetched their headers
SDL=""
T=../third_party/sdl
[ -f $T/SDL3/include/SDL3/SDL.h ] && SDL="$SDL -DD9R_HAVE_SDL3 -I$T/SDL3/include"
[ -f $T/SDL2/include/SDL2/SDL.h ] && SDL="$SDL -DD9R_HAVE_SDL2 -I$T/SDL2/include"
[ -n "$SDL" ] || echo "note: no SDL headers (run tools/get-sdl.sh); input stays on DirectInput"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -fno-strict-aliasing -std=gnu11 \
  $SDL -shared -o D3D9Renderer.dll main.c ras.c screen.c surface.c arrays.c d3d7shim.c com.c terrain.c model.c overlay.c movie.c input.c \
  uiopts.c opts.c gamma.c textblend.c water.c water3.c msaa.c sdlin.c sdlin3.c sdlin2.c dx7pass.c vtables.c slotnames.c defaults.S \
  -ld3d9 -ldxguid -lgdi32 -lm -luser32 -static-libgcc -Wl,--enable-stdcall-fixup -Wl,--kill-at
