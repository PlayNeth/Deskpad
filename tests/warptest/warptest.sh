#!/bin/bash
# Paint's Free Transform under the sanitizers: its engine (common/warp.c), with SSE2 and without, and what drags of its
# handles do to a layer (apps/paint/advxform.c). Prints problems only
D=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$D")")}
T=$(mktemp -d)
for f in "" -U__SSE2__; do
	cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra $f -I"$R/common" "$D/warptest.c" "$R/common/warp.c" -lm -pthread -o "$T/t" 2>&1 | grep -E "error|warning"
	"$T/t" 2>&1 | head -30 || exit 1
done
F=$(pkg-config --cflags x11 xrender xext freetype2 fontconfig harfbuzz fribidi libpng libjpeg)
# (what isn't used of the rest of Paint stays unresolved: no window is made)
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" -I"$R/apps/paint" $F "$D/xformtest.c" "$R/apps/paint/"{advxform,advdoc}.c \
	"$R/common/"{warp,comp,compfx}.c -Wl,--unresolved-symbols=ignore-all -lm -pthread -o "$T/x" 2>&1 | grep -E "error|warning"
"$T/x" 2>&1 | head -30 || exit 1
rm -rf "$T"
