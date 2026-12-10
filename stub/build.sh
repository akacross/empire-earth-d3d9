#!/bin/sh
# Builds DX7HRTnLLogger.dll (32-bit) with mingw-w64.
set -e
cd "$(dirname "$0")"
python3 gen.py ../catalogue/vtables.txt
i686-w64-mingw32-gcc -O2 -Wall -Wextra -std=c11 -shared -static-libgcc \
    -o DX7HRTnLLogger.dll stub.c crash.c layout_check.c thunks.S stub.def -Wl,--enable-stdcall-fixup -Wl,--kill-at
i686-w64-mingw32-strip DX7HRTnLLogger.dll
echo built DX7HRTnLLogger.dll
