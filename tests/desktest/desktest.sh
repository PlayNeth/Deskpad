#!/bin/bash
# desktest.sh PLAIN [PART...]: what's by the clock, and Magnifier's Pick Color (desktest.py has what's looked at), after what can
# be checked without a window (with sanitizers). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
D=$WORK/desktest
rm -rf "$D"; mkdir -p "$D" || exit 1
cc -shared -fPIC -O1 -Wall -Wextra -o "$D/shim.so" "$T/shim.c" -ldl 2>&1 || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" -I"$R/daemons/notify" \
	"$T/disks.c" "$R/daemons/notify/disks.c" "$R/common/"{sys,qtlook,config}.c -lX11 -o "$D/disks" 2>&1 || exit 1
mkdir -p "$D/sys" && HOME=$D XDG_CONFIG_HOME= "$D/disks" "$D/sys" 2>&1 | head -30
[ ${PIPESTATUS[0]} = 0 ] || echo "disks: ended with an error"
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" "$T/weeks.c" -o "$D/weeks" 2>&1 && "$D/weeks" > "$D/weeks.txt" || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" "$T/zones.c" "$R/common/zone.c" -o "$D/zones" 2>&1 || exit 1
P=$1; shift
python3 "$T/desktest.py" "$P" "$D" "${XSERVER:-Xvfb}" "$@"
