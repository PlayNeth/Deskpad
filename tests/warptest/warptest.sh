#!/bin/bash
# Paint's Free Transform's engine (common/warp.c) under the sanitizers, with SSE2 and without: prints problems only
D=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$D")")}
T=$(mktemp -d)
for f in "" -U__SSE2__; do
	cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra $f -I"$R/common" "$D/warptest.c" "$R/common/warp.c" -lm -pthread -o "$T/t" 2>&1 | grep -E "error|warning"
	"$T/t" 2>&1 | head -30 || exit 1
done
rm -rf "$T"
