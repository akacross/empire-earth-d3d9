#!/usr/bin/env bash
# Click from the main menu into a saved game, in a running tools/run-game.sh session (1920x1080).
#
#   tools/load-save.sh DIR [N | NAME]
#
# N: the Nth newest autosave (default 1); NAME: a save's file name without .ees.
# The main menu is recognised by tools/ref/main-menu.png, a crop of your own game's main menu (not in the
# repository): make it once with  tools/load-save.sh DIR --make-ref  while the main menu is up. Without
# it the clicks are sent blind after a fixed wait.
# Waits for the main menu first; leaves DIR/loaded.png once the match is on screen.
set -euo pipefail
dir="$1"; pick="${2:-1}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/tools/paths.sh"
G="$EE_DIR"
REF="$ROOT/tools/ref/main-menu.png"
ctl() { "$ROOT/tools/game-ctl.sh" "$dir" "$@"; }
if [ "$pick" = "--make-ref" ]; then         # run while the main menu is on screen
    mkdir -p "$(dirname "$REF")"
    ctl 'shot __ref' >/dev/null
    magick "$dir/__ref.png" -crop 720x110+595+605 +repage "$REF"
    rm -f "$dir/__ref.png"
    echo "saved $REF"
    exit 0
fi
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
# Is the main menu on screen? Compares the "Game Tools" button (tools/ref/main-menu.png, cut from a
# 1920x1080 main menu) with a fresh back-buffer shot: the menu itself differs by ~0%, the closest other
# screen (the Game Tools submenu) by ~6%, intro frames by 15%+.
on_main_menu() {
    [ -f "$REF" ] || return 1
    ctl 'shot __menu' >/dev/null || return 1
    local d
    d=$(magick compare -metric AE -fuzz 12% \( "$dir/__menu.png" -crop 720x110+595+605 +repage \) \
        "$ROOT/tools/ref/main-menu.png" null: 2>&1 | awk '{ printf "%d", $1 }' || true)
    rm -f "$dir/__menu.png"
    [ -n "$d" ] && [ "$d" -lt 2000 ]
}
for i in $(seq 180); do grep -q "568 vertex accessor" "$log" 2>/dev/null && break; sleep 1; done
if [ ! -f "$REF" ]; then
    echo "no $REF: clicking blind (make it with: $0 DIR --make-ref, on the main menu)" >&2
    sleep 8
    ctl 'click 940 360' 'wait 2500' 'click 1400 635' 'wait 2500' "click 500 $y" 'wait 800' \
        'click 940 1010' 'wait 20000' 'shot loaded'
    exit 0
fi
for i in $(seq 60); do on_main_menu && break; sleep 2; done
on_main_menu || { echo "the main menu didn't come up" >&2; exit 1; }
# A click can get lost (the menu ignores clicks for a moment after the intro, or the window isn't in
# front), so Single Player is clicked until the main menu is gone. If it stays, stop: the last click of
# the sequence (940,1010) lands on Exit Game on the main menu.
for t in 1 2 3 4; do
    ctl 'click 940 360' 'wait 2500' >/dev/null
    on_main_menu || break
    echo "Single Player click didn't take (try $t)" >&2
done
on_main_menu && { echo "still on the main menu; giving up" >&2; exit 1; }
ctl 'click 1400 635' 'wait 2500' "click 500 $y" 'wait 800' >/dev/null
on_main_menu && { echo "back on the main menu; giving up" >&2; exit 1; }
ctl 'click 940 1010' 'wait 20000' 'shot loaded'
