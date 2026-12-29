#!/bin/bash
# slidetest.sh PLAIN: the desktop's slide show: its list and order (slides.c, with sanitizers), then as it's used
# (slidetest.py). WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
D=$WORK/slidetest
rm -rf "$D"; mkdir -p "$D/files" || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" "$T/slides.c" "$R/common/"{slides,config}.c -lX11 -o "$D/slides" 2>&1 || exit 1
HOME=$D XDG_CONFIG_HOME= "$D/slides" "$D/files" 2>&1 | head -30
[ ${PIPESTATUS[0]} = 0 ] || echo "slides: ended with an error"
cc -shared -fPIC -O1 -o "$D/opened.so" "$R/tests/harness/opened.c" -ldl 2>&1 || exit 1
python3 "$T/slidetest.py" "$1" "$D" "${XSERVER:-Xvfb}"
