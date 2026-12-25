#!/bin/bash
# imtest.sh PROGRAMS [PART...]: typing with an input method, and accents (imtest.py has what's looked at; server.c is the input
# method). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
D=$WORK/imtest
rm -rf "$D"; mkdir -p "$D/bin" || exit 1
cc -O1 -g -Wall -Wextra -o "$D/server" "$T/server.c" -lX11 2>&1 || exit 1
P=$1; shift
python3 "$T/imtest.py" "$P" "$D" "${XSERVER:-Xvfb}" "$@"
