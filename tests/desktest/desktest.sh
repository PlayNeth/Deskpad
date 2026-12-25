#!/bin/bash
# desktest.sh PLAIN [PART...]: what's by the clock, and Magnifier's Pick Color (desktest.py has what's looked at), after what can
# be checked without a window (with sanitizers). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
D=$WORK/desktest
rm -rf "$D"; mkdir -p "$D" || exit 1
cc -shared -fPIC -O1 -Wall -Wextra -o "$D/shim.so" "$T/shim.c" -ldl 2>&1 || exit 1
P=$1; shift
python3 "$T/desktest.py" "$P" "$D" "${XSERVER:-Xvfb}" "$@"
