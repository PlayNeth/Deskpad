#!/bin/bash
# calctest.sh PLAIN: Calculator's Unit Conversion: what it works out (with sanitizers), and its window (calctest.py has what's looked
# at). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
D=$WORK/calctest
rm -rf "$D"; mkdir -p "$D" || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" -I"$R/apps/calc" "$T/units.c" "$R/apps/calc/units.c" -lm -o "$D/units" 2>&1 || exit 1
python3 "$T/calctest.py" "$1" "$D" "${XSERVER:-Xvfb}"
