# Where the game and Proton are. Sourced by the scripts in tools/ and stub/ after they set ROOT (this
# repository's folder). Put your own paths in tools/local.env (not tracked), for example:
#   STEAM_LIB=/games/SteamLibrary/steamapps
#   EE_DIR="$STEAM_LIB/common/Empire Earth Gold Edition/Empire Earth - The Art of Conquest"
#   PROTON_DIR="$STEAM_LIB/common/Proton - Experimental"
# EE_DIR, STEAM_LIB and PROTON_DIR can also come from the environment.
if [ -f "$ROOT/tools/local.env" ]; then . "$ROOT/tools/local.env"; fi
STEAM_LIB="${STEAM_LIB:-$HOME/.local/share/Steam/steamapps}"
EE_DIR="${EE_DIR:-$STEAM_LIB/common/Empire Earth Gold Edition/Empire Earth - The Art of Conquest}"
PROTON_DIR="${PROTON_DIR:-$STEAM_LIB/common/Proton - Experimental}"
