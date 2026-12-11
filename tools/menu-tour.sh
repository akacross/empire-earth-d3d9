#!/usr/bin/env bash
# Screenshot the main menu and its first-level screens in a running tools/run-game.sh session (1920x1080),
# for comparing renderers (run once plainly, once with D9R_DX7=1, then diff the PNGs).
#
#   tools/menu-tour.sh DIR [SUB]   (SUB: a subfolder of DIR for the PNGs)
#
# Waits for the main menu (see tools/load-save.sh for tools/ref/main-menu.png), then leaves menu.png, sp.png
# (Single Player Options), settings.png (Video Settings) and tools.png (Game Tools) in DIR[/SUB] and returns to the
# main menu. The cursor is parked at the same spot for every shot, so hover highlights match.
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
park='move 60 1040'
ctl "$park" 'wait 1000' "shot $sub/menu"
# the first click on a freshly shown main menu sometimes doesn't take (also seen by load-save.sh): retry it
for i in 1 2 3; do ctl 'click 940 371' 'wait 2500'; on_main_menu || break; echo "Single Player click didn't take (try $i)" >&2; done
ctl "$park" 'wait 1000' "shot $sub/sp" 'click 1400 928' 'wait 2500'
ctl 'click 940 809' 'wait 2500' "$park" 'wait 1000' "shot $sub/settings" 'click 1663 1047' 'wait 2500'
ctl 'click 940 663' 'wait 2500' "$park" 'wait 1000' "shot $sub/tools" 'click 960 957' 'wait 2500'
on_main_menu || echo "warning: not back on the main menu" >&2
ls "$dir/$sub"/{menu,sp,settings,tools}.png
