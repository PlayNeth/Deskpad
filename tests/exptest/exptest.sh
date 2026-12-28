#!/bin/bash
# exptest.sh PROGRAMS: how Explorer renames several files at once, and checksums (with sanitizers), then Explorer as it's used
# (exptest.py). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
D=$WORK/exptest
rm -rf "$D"; mkdir -p "$D/renamed" "$D/sums.d" || exit 1
unit() {   # unit NAME ARGUMENT SOURCE...: built and run
	local n=$1 a=$2; shift 2
	cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" -I"$R/apps/explorer" $(pkg-config --cflags x11 xrender freetype2) \
		"$T/$n.c" "$@" -o "$D/$n" 2>&1 || exit 1
	"$D/$n" "$a" 2>&1 | head -30
	[ ${PIPESTATUS[0]} = 0 ] || echo "$n: ended with an error"
}
unit rename "$D/renamed" "$R/apps/explorer/rename.c"
unit sums "$D/sums.d" "$R/common/checksum.c"
cc -shared -fPIC -O1 -Wall -Wextra -o "$D/slow.so" "$T/slow.c" -ldl 2>&1 || exit 1
python3 "$T/exptest.py" "$1" "$D" "${XSERVER:-Xvfb}"
python3 "$T/sessions.py" "$1" "$D" "${XSERVER:-Xvfb}"
