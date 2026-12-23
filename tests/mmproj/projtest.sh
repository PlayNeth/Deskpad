#!/bin/bash
# Movie Maker's project file and undo (projtest.c) under ASan: prints problems only
D=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$D")")}
T=$(mktemp -d)
gcc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter \
    -I$R/common -I$R/apps/moviemaker $(pkg-config --cflags xft freetype2) $D/projtest.c $R/apps/moviemaker/project.c \
    $R/common/i18n.c $R/common/config.c -o $T/projtest $(pkg-config --libs x11) -lm 2>&1 | grep -E "error|warning"
ASAN_OPTIONS=detect_leaks=1 $T/projtest 2>&1 | grep -v "^$"
r=${PIPESTATUS[0]}
rm -rf $T
exit $r
