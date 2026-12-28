#!/bin/bash
# gametest.sh SOURCE BUILD: 3D Graphics' shortcuts: what a game's says, started as Explorer starts it, with names and commands full
# of quotes, percent signs and backslashes; and deskpad-run going by its profile, with its name changed too. Prints problems only
D=$(dirname "$(readlink -f "$0")")
R=$(readlink -f "${1:-$D/../..}") P=$(readlink -f "${2:-$1}")
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/bin" "$T/it's" "$T/config/deskpad"
: > "$T/it's/game.exe"
printf '#!/bin/sh\n{ for a; do printf "[%%s]" "$a"; done; } > "%s/new" && mv "%s/new" "%s/ran"\n' "$T" "$T" "$T" > "$T/bin/deskpad-run"
printf '#!/bin/sh\n' > "$T/bin/steam"
chmod +x "$T/bin/"*
printf '[windows]\ncommand = umu-run\nprefix = ~/pre fix\n' > "$T/config/deskpad/explorer.conf"
export HOME=$T XDG_CONFIG_HOME=$T/config LD_LIBRARY_PATH=$P LC_ALL=C.UTF-8
unset DISPLAY SteamAppId SteamGameId STEAM_COMPAT_APP_ID
gcc -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Wno-format-truncation -I"$R/common" "$D/gametest.c" "$R/apps/cpl/gameshort.c" -L"$P" -ldeskpad $(pkg-config --cflags --libs x11 xrender fontconfig freetype2) \
	-o "$T/gametest" 2>&1 | grep -E 'error|warning'
[ -x "$T/gametest" ] || { echo "it didn't build"; exit 1; }
bad=0
PATH=$T/bin:$PATH "$T/gametest" "$T" 2>&1 || bad=1

is() { [ "$2" = "$3" ] || { echo "$1: wanted $2, got $3"; bad=1; }; }
printf '[global]\nfps_limit = 30\n[game1]\nname = One\ncommand = echo it "$DESKPAD_FPS"\nfps_limit = 77\n' > "$T/config/deskpad/games.conf"
run() { "$P/deskpad-run" "$@" 2>/dev/null; }
is "by its name" "it 77" "$(run --profile One -- /bin/sh -c 'echo it "$DESKPAD_FPS"')"
is "given another name since: by its command" "it 77" "$(run --profile Before -- /bin/sh -c 'echo it "$DESKPAD_FPS"')"
printf '[game1]\nname = One\ncommand = \\x20 true x\nfps_limit = 77\n' > "$T/config/deskpad/games.conf"
is "and that written with spaces before it" "# One" "$(run --profile Before --print-env -- /bin/sh -c 'true x' | head -1)"
printf '[global]\nfps_limit = 30\n' > "$T/config/deskpad/games.conf"
is "neither: the global settings" "30" "$(run --profile Before -- /bin/sh -c 'echo "$DESKPAD_FPS"')"
[ $bad = 0 ]
