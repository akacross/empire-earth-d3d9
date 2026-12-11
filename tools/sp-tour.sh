#!/usr/bin/env bash
# Screenshot the single-player sub-screens in a running tools/run-game.sh session (1920x1080), for renderer A/B
# like tools/menu-tour.sh: camp.png (Play Campaign), roman.png (Roman Campaign), random.png (Game Setup for a
# random map) and learn.png (Learning Scenarios) in DIR[/SUB], then back to the main menu.
#
#   tools/sp-tour.sh DIR [SUB]
set -euo pipefail
dir="$1"
sub="${2:-.}"
mkdir -p "$dir/$sub"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# menu-tour.sh waits for the main menu (and leaves its own shots in __wait)
"$ROOT/tools/menu-tour.sh" "$dir" __wait >/dev/null
ctl() { "$ROOT/tools/game-ctl.sh" "$dir" "$@" >/dev/null; }
park='move 60 1040'
shot() { ctl "$park" 'wait 1000' "shot $sub/$1"; }
ctl 'click 940 371' 'wait 2500'                              # Single Player
ctl 'click 1400 346' 'wait 4000'; shot camp                 # Play Campaign
ctl 'click 1400 202' 'wait 4000'; shot roman                # Roman Campaign
ctl 'click 1446 1010' 'wait 3000' 'click 1400 1010' 'wait 3000'   # Back, Back
ctl 'click 1400 202' 'wait 5000'; shot random               # Play Random Map
ctl 'click 1668 1026' 'wait 3000'                            # Cancel
ctl 'click 1400 782' 'wait 4000'; shot learn                # Learning Scenarios
ctl 'click 1446 1010' 'wait 3000' 'click 1400 928' 'wait 3000'    # Back, Main Menu
ls "$dir/$sub"/{camp,roman,random,learn}.png
