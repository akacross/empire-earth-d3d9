#!/bin/sh
# Restores the original renderer and removes the stub.
set -e
GAME="${1:-/mnt/data/Games/SteamLibrary/steamapps/common/Empire Earth Gold Edition/Empire Earth - The Art of Conquest}"
if [ -f "$GAME/rasterizer-stub/DX7HRTnLDisplay.dll" ]; then
    mv "$GAME/rasterizer-stub/DX7HRTnLDisplay.dll" "$GAME/DX7HRTnLDisplay.dll"
fi
rm -f "$GAME/DX7HRTnLLogger.dll"
echo "uninstalled (log kept in $GAME/rasterizer-stub/)"
