#!/bin/sh
# Installs the logging stub into the AoC folder. Reversible with uninstall.sh.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/tools/paths.sh"   # EE_DIR (tools/local.env)
GAME="${1:-$EE_DIR}"
cd "$(dirname "$0")"
mkdir -p "$GAME/rasterizer-stub"
if [ -f "$GAME/DX7HRTnLDisplay.dll" ]; then
    mv "$GAME/DX7HRTnLDisplay.dll" "$GAME/rasterizer-stub/DX7HRTnLDisplay.dll"
fi
[ -f "$GAME/rasterizer-stub/DX7HRTnLDisplay.dll" ] || { echo "original DX7HRTnLDisplay.dll not found"; exit 1; }
cp DX7HRTnLLogger.dll "$GAME/DX7HRTnLLogger.dll"
echo "installed; log: $GAME/rasterizer-stub/rasterizer_log.txt"
