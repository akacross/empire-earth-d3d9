#!/bin/sh
# builds sound/SDL Sound Mixer.dll (needs the SDL headers from tools/get-sdl.sh)
set -e
cd "$(dirname "$0")"
SDL=""
T=../third_party/sdl
[ -f $T/SDL3/include/SDL3/SDL.h ] && SDL="$SDL -DSND_HAVE_SDL3 -I$T/SDL3/include"
[ -f $T/SDL2/include/SDL2/SDL.h ] && SDL="$SDL -DSND_HAVE_SDL2 -I$T/SDL2/include"
[ -n "$SDL" ] || { echo "no SDL headers: run tools/get-sdl.sh" >&2; exit 1; }
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -std=gnu11 \
  $SDL -shared -o "SDL Sound Mixer.dll" mixer.c out.c out3.c out2.c -static-libgcc -Wl,--kill-at
echo "built sound/SDL Sound Mixer.dll"
