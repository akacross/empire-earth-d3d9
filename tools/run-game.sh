#!/usr/bin/env bash
# Launch Empire Earth: AoC under Proton with the D3D9 test renderer and take screenshots.
#
#   tools/run-game.sh [-t SECONDS] [-e EVERY] [-o DIR] [-s backbuffer|desktop|both|none]
#                     [-m MOVIE.bik] [--no-deploy] [--keep] [--fullscreen]
#
#   -t  run time before the game is closed (default 90; 0 = until you quit it)
#   -e  seconds between screenshots (default 15)
#   -o  output folder (default re-work/shots/run-YYYYmmdd-HHMMSS)
#   -s  backbuffer: the renderer writes the back buffer itself (D9R_SHOTDIR), works when the game
#                   isn't in front; desktop: spectacle grabs the screen; both (default); none
#   -m  play this movie over the first frames (D9R_TESTMOVIE), path inside the game folder or absolute
#   --no-deploy  don't copy d3d9r/D3D9Renderer.dll into the game folder first
#   --keep       keep the back-buffer BMPs next to the PNGs
#   --fullscreen the game's own borderless full-screen window. By default it runs in a normal window
#                (D9R_WINDOWED=1) that keeps running and taking commands while you use other windows.
#
# The renderer also reads commands from DIR/ctl.txt (D9R_CTL): send them with tools/game-ctl.sh DIR,
# e.g. to click through the menus into a saved game.
# D9R_SURFTRACE=1 in the environment logs GDI, fill and copy writes into icon-sized textures with the
# calling module ("dctrace"/"surftrace" in log.txt); ctl "probe" also dumps the textures bitmaps use.
#
# Afterwards the folder holds the screenshots (PNG), log.txt from this run, the crash-log entries
# written during the run, and summary.txt (perf lines, read-backs, unimplemented slots, exceptions).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/tools/paths.sh"     # EE_DIR, PROTON_DIR, STEAM_LIB (tools/local.env)
G="$EE_DIR"
PX="$PROTON_DIR"
LIB="$STEAM_LIB"
APPID=254760

secs=90 every=15 out="" mode=both movie="" deploy=1 keep=0 windowed=1
while [ $# -gt 0 ]; do
    case "$1" in
        -t) secs="$2"; shift 2 ;;
        -e) every="$2"; shift 2 ;;
        -o) out="$2"; shift 2 ;;
        -s) mode="$2"; shift 2 ;;
        -m) movie="$2"; shift 2 ;;
        --no-deploy) deploy=0; shift ;;
        --keep) keep=1; shift ;;
        --fullscreen) windowed=0; shift ;;
        -h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option: $1 (see --help)" >&2; exit 2 ;;
    esac
done
case "$mode" in backbuffer|desktop|both|none) ;; *) echo "-s must be backbuffer, desktop, both or none" >&2; exit 2 ;; esac

if pgrep -x 'EE-AOC.exe' >/dev/null; then
    echo "The game is already running; close it first." >&2
    exit 1
fi

out="${out:-$ROOT/re-work/shots/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"

if [ "$deploy" = 1 ]; then
    cp "$ROOT/d3d9r/D3D9Renderer.dll" "$G/"
    mkdir -p "$G/d3d9-renderer"
    for s in SDL3 SDL2; do                        # the SDL input backends load these (tools/get-sdl.sh)
        if [ -f "$ROOT/third_party/sdl/$s/bin/$s.dll" ]; then cp "$ROOT/third_party/sdl/$s/bin/$s.dll" "$G/d3d9-renderer/"; fi
    done
    # the SDL sound mixer (sound/build.sh); D9R_AUDIO=miles keeps the Miles mixer
    if [ -f "$ROOT/sound/SDL Sound Mixer.dll" ]; then cp "$ROOT/sound/SDL Sound Mixer.dll" "$G/"; fi
    echo "deployed d3d9r/D3D9Renderer.dll ($(git -C "$ROOT" log -1 --format=%h 2>/dev/null || echo '?'))"
fi

export STEAM_COMPAT_CLIENT_INSTALL_PATH="$HOME/.local/share/Steam"
export STEAM_COMPAT_DATA_PATH="$LIB/compatdata/$APPID"
export SteamAppId=$APPID SteamGameId=$APPID
export STEAM_COMPAT_TRANSCODED_MEDIA_PATH="$LIB/shadercache/$APPID"
export STEAM_COMPAT_INSTALL_PATH="$G"
export STEAM_COMPAT_LIBRARY_PATHS="$LIB:$HOME/.local/share/Steam/steamapps"
export WINEDLLOVERRIDES="ddraw=n,b"
WINEPREFIX="$STEAM_COMPAT_DATA_PATH/pfx"

bmpdir="$out/bmp"
if [ "$mode" = backbuffer ] || [ "$mode" = both ]; then
    mkdir -p "$bmpdir"
    export D9R_SHOTDIR="Z:${bmpdir//\//\\}"      # Wine maps Z: to /
    export D9R_SHOTEVERY="$every"
fi
if [ -n "$movie" ]; then
    case "$movie" in /*) export D9R_TESTMOVIE="Z:${movie//\//\\}" ;; *) export D9R_TESTMOVIE="$movie" ;; esac
fi

rm -f "$out/ctl.txt"
export D9R_CTL="Z:${out//\//\\}\\ctl.txt"
[ "$windowed" = 1 ] && export D9R_WINDOWED=1

crash="$G/rasterizer-stub/crash_log.txt"
crash_lines=$( [ -f "$crash" ] && wc -l < "$crash" || echo 0 )

echo "running for ${secs}s, screenshots every ${every}s ($mode) -> $out"
cd "$G"
start=$(date +%s)
if [ "$secs" -gt 0 ]; then
    timeout "$secs" "$PX/proton" waitforexitandrun ./EE-AOC.exe > "$out/proton.out" 2>&1 &
else
    "$PX/proton" waitforexitandrun ./EE-AOC.exe > "$out/proton.out" 2>&1 &
fi
game=$!

shooter=""
if [ "$mode" = desktop ] || [ "$mode" = both ]; then
    (
        n=0
        while kill -0 "$game" 2>/dev/null; do
            sleep "$every"
            kill -0 "$game" 2>/dev/null || break
            n=$((n + every))
            spectacle -b -n -f -o "$out/desktop-$(printf %03d $n).png" >/dev/null 2>&1 || true
        done
    ) &
    shooter=$!
fi

trap 'kill "$game" 2>/dev/null || true' INT TERM
wait "$game" || true
WINEPREFIX="$WINEPREFIX" "$PX/files/bin/wineserver" -k 2>/dev/null || true
[ -n "$shooter" ] && { kill "$shooter" 2>/dev/null || true; wait "$shooter" 2>/dev/null || true; }
echo "game closed after $(( $(date +%s) - start ))s"

# back-buffer BMPs -> PNG
if [ -d "$bmpdir" ]; then
    for b in "$bmpdir"/*.bmp; do
        [ -e "$b" ] || continue
        magick "$b" -alpha off "$out/backbuffer-$(basename "${b%.bmp}" | sed 's/^shot//').png"
    done
    [ "$keep" = 1 ] || rm -rf "$bmpdir"
fi

# logs from this run
log="$G/d3d9-renderer/log.txt"
[ -f "$log" ] && cp "$log" "$out/log.txt"
[ -f "$crash" ] && tail -n +"$((crash_lines + 1))" "$crash" > "$out/crash_log.txt"

{
    echo "== exceptions"
    grep -E "^=== exception|^code |access violation" "$out/crash_log.txt" 2>/dev/null || echo "none"
    echo "== perf (last 5)"
    grep "perf:" "$out/log.txt" 2>/dev/null | tail -5 | cut -c1-240 || true
    echo "== read-backs"
    grep "read-back" "$out/log.txt" 2>/dev/null || echo "none"
    echo "== unimplemented"
    grep -E "UNIMPLEMENTED" "$out/log.txt" 2>/dev/null | cut -c1-200 || echo "none"
} > "$out/summary.txt"
cat "$out/summary.txt"
echo
echo "screenshots: $(ls "$out"/*.png 2>/dev/null | wc -l) in $out"
