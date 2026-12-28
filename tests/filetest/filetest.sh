#!/bin/bash
# The user's files: kept safely by the shared functions (keep.c), and in Explorer's hands (explorer.c), under ASan.
#   filetest.sh SOURCE BUILD    (BUILD: a plain build of it, for libdeskpad.so)
D=$(dirname "$(readlink -f "$0")")
R=$(realpath "${1:-$D/../..}") B=$(realpath "${2:-$R}")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
F="-std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation"
P="-I$R/common -I$R/apps/explorer $(pkg-config --cflags freetype2 x11)"
L="-L$B -ldeskpad -Wl,-rpath,$B -lX11"
r=0
mkdir -p "$T/home" "$T/work"
export HOME=$T/home; unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_STATE_HOME XDG_CACHE_HOME
export ASAN_OPTIONS=detect_leaks=0
gcc $F $P "$D/keep.c" "$R/common/games.c" "$R/common/drvopts.c" "$R/common/xml.c" -o "$T/keep" $L 2>&1 | grep -E 'error|warning|undefined'
"$T/keep" 2>&1 | head -40; [ "${PIPESTATUS[0]}" = 0 ] || r=1
gcc $F $P "$D/explorer.c" "$R/apps/explorer/rename.c" -o "$T/fs" $L -Wl,--wrap=readdir 2>&1 | grep -E 'error|warning|undefined'
"$T/fs" "$T/work" 2>&1 | head -40; [ "${PIPESTATUS[0]}" = 0 ] || r=1
exit $r
