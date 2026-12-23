#!/bin/bash
# Notepad's syntax colouring (syntest.c) under ASan: prints problems only
#   run.sh [REPO]
D=$(dirname "$(readlink -f "$0")"); R=${1:-$(dirname "$(dirname "$D")")}; T=$(mktemp -d)
gcc -g -O1 -w -fsanitize=address,undefined -I$R/common -I$R/apps/notepad $(pkg-config --cflags freetype2 harfbuzz fribidi x11 xrender) -c $D/syntest.c -o $T/t.o && gcc -g -O1 -fsanitize=address,undefined -I$R/common -I$R/apps/notepad $(pkg-config --cflags freetype2 harfbuzz fribidi x11 xrender) $T/t.o $R/apps/notepad/syntax.c $R/apps/notepad/text.c $R/common/i18n.c $R/common/config.c -o $T/t 2>&1 | grep -v warning | head -5; $T/t 2>&1 | head -40; rc=${PIPESTATUS[0]}; rm -rf $T; exit $rc
