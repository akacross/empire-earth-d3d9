#!/usr/bin/env bash
# Open the scenario editor (it runs at 1024x768) in a running tools/run-game.sh session, generate a seeded map
# and screenshot it, for comparing renderers (run once plainly, once with D9R_DX7=1, then diff the PNGs).
#
#   tools/editor-tour.sh DIR [SUB]   (SUB: a subfolder of DIR for the PNGs)
#
# Waits for the main menu, then leaves in DIR[/SUB]: e1.png (the empty editor), e3.png (seed 0, tiny continental
# map) and e4.png (the Units tab). Coordinates are 1024x768 back-buffer pixels once the editor is up.
# The editor stays open: stop the game afterwards.
set -euo pipefail
dir="$1"   # the run-game.sh folder (commands go through its ctl.txt)
sub="${2:-.}"
mkdir -p "$dir/$sub"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/tools/paths.sh"
REF="$ROOT/tools/ref/main-menu.png"
log="$EE_DIR/d3d9-renderer/log.txt"
ctl() { "$ROOT/tools/game-ctl.sh" "$dir" "$@" >/dev/null; }
on_main_menu() {
    [ -f "$REF" ] || return 1
    ctl 'shot __menu' || return 1
    local d
    d=$(magick compare -metric AE -fuzz 12% \( "$dir/__menu.png" -crop 720x110+595+605 +repage \) \
        "$REF" null: 2>&1 | awk '{ printf "%d", $1 }' || true)
    rm -f "$dir/__menu.png"
    [ -n "$d" ] && [ "$d" -lt 2000 ]
}
for i in $(seq 180); do grep -q "568 vertex accessor" "$log" 2>/dev/null && break; sleep 1; done
if [ -f "$REF" ]; then
    for i in $(seq 60); do on_main_menu && break; sleep 2; done
    on_main_menu || { echo "the main menu didn't come up" >&2; exit 1; }
else
    sleep 10
fi
park='move 600 740'
ctl 'click 940 663' 'wait 2500' 'click 940 517' 'wait 15000' "$park" 'wait 800' "shot $sub/e1"
ctl 'click 35 666' 'wait 1500' 'click 155 709' 'wait 12000' "$park" 'wait 800' "shot $sub/e3"
ctl 'click 143 750' 'wait 1500' "$park" 'wait 800' "shot $sub/e4"
ls "$dir/$sub"/{e1,e3,e4}.png
