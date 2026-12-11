#!/usr/bin/env bash
# Send commands to a running tools/run-game.sh session (the renderer's D9R_CTL hook).
#
#   tools/game-ctl.sh DIR 'click 958 375' 'wait 1500' 'shot menu2'
#
# One argument per command line: click X Y | rclick X Y | move X Y | key DIK | char CODE | wait MS | shot NAME
# (back-buffer pixels; VK as a number, e.g. 0x0d for Enter). "shot NAME" writes DIR/NAME.png.
# Returns once the game has taken the commands and any shots are written (gives up after 60 s).
set -euo pipefail
dir="$(cd "$1" && pwd)"; shift
shots=()
tmp="$dir/ctl.tmp"; : > "$tmp"
for c in "$@"; do
    if [[ $c == shot\ * ]]; then
        name="${c#shot }"; shots+=("$name"); rm -f "$dir/$name.bmp" "$dir/$name.png"
        p="$dir/$name.bmp"; echo "shot Z:${p//\//\\}" >> "$tmp"
    else
        echo "$c" >> "$tmp"
    fi
done
mv "$tmp" "$dir/ctl.txt"
for i in $(seq 600); do [ -e "$dir/ctl.txt" ] || break; sleep 0.1; done
[ -e "$dir/ctl.txt" ] && { echo "the game didn't pick up the commands (is it running with this folder?)" >&2; exit 1; }
for n in "${shots[@]}"; do
    for i in $(seq 600); do [ -s "$dir/$n.bmp" ] && break; sleep 0.1; done
    sleep 0.3
    magick "$dir/$n.bmp" -alpha off "$dir/$n.png" && rm -f "$dir/$n.bmp" && echo "$dir/$n.png"
done
