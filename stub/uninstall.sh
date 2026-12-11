#!/bin/sh
# Restores the original renderer and removes the stub.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/tools/paths.sh"   # EE_DIR (tools/local.env)
GAME="${1:-$EE_DIR}"
if [ -f "$GAME/rasterizer-stub/DX7HRTnLDisplay.dll" ]; then
    mv "$GAME/rasterizer-stub/DX7HRTnLDisplay.dll" "$GAME/DX7HRTnLDisplay.dll"
fi
rm -f "$GAME/DX7HRTnLLogger.dll"
echo "uninstalled (log kept in $GAME/rasterizer-stub/)"
