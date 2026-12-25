#!/bin/bash
# exptest.sh PROGRAMS: Explorer, as it's used (exptest.py). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
D=$WORK/exptest
rm -rf "$D"; mkdir -p "$D" || exit 1
python3 "$T/exptest.py" "$1" "$D" "${XSERVER:-Xvfb}"
