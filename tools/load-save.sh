#!/usr/bin/env bash
# Click from the main menu into a saved game, in a running tools/run-game.sh session (1920x1080).
#
#   tools/load-save.sh DIR [N | NAME]
#
# N: the Nth newest autosave (default 1); NAME: a save's file name without .ees.
# Waits for the main menu first; leaves DIR/loaded.png once the match is on screen.
set -euo pipefail
dir="$1"; pick="${2:-1}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
G="/mnt/data/Games/SteamLibrary/steamapps/common/Empire Earth Gold Edition/Empire Earth - The Art of Conquest"
saves="$G/Data/Saved Games"
if [[ $pick =~ ^[0-9]+$ ]]; then
    name="$(ls -t "$saves"/AutoSave*.ees | sed -n "${pick}p" | xargs -0 basename | sed 's/\.ees$//')"
else
    name="$pick"
fi
[ -f "$saves/$name.ees" ] || { echo "no saved game '$name'" >&2; exit 1; }
# the list is sorted by name, case ignored; rows start at y=160, 28.7 px apart
idx=$(ls "$saves" | grep -i '\.ees$' | sed 's/\.ees$//' | sort -f | grep -nxF "$name" | cut -d: -f1)
y=$(awk -v i="$idx" 'BEGIN { printf "%d", 160 + (i - 1) * 28.7 }')
echo "loading '$name' (row $idx)"
log="$G/d3d9-renderer/log.txt"
for i in $(seq 180); do grep -q "568 vertex accessor" "$log" 2>/dev/null && break; sleep 1; done
# the main menu ignores clicks for a moment after the intro movies
"$ROOT/tools/game-ctl.sh" "$dir" 'wait 4000' 'click 940 360' 'wait 2500' 'click 1400 635' 'wait 2500' \
    "click 500 $y" 'wait 800' 'click 940 1010' 'wait 20000' 'shot loaded'
