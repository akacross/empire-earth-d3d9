#!/usr/bin/env bash
# Screenshot a just-loaded match for comparing renderers (run once plainly, once with D9R_DX7=1, then diff).
#
#   tools/load-save.sh DIR 'AutoSave 2026.12.10 - 22h.35m.20s' && tools/ingame-tour.sh DIR [SUB]
#
# Leaves in DIR[/SUB]: a.png (3 s after loading), m2.png (after two long cursor moves; the camera must not have
# moved) and dip.png (the Alliances & Tributes dialog, opened from the top-left button).
set -euo pipefail
dir="$1"; sub="${2:-.}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
c() { "$ROOT/tools/game-ctl.sh" "$dir" "$@" >/dev/null; }
mkdir -p "$dir/$sub"
c 'wait 3000' "shot $sub/a" 'move 60 700' 'wait 1000' 'move 940 1010' 'wait 1000' "shot $sub/m2"
c 'click 125 15' 'wait 2000' 'move 940 1010' 'wait 800' "shot $sub/dip"
ls "$dir/$sub"/{a,m2,dip}.png
