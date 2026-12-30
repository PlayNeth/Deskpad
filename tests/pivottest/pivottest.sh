#!/bin/bash
# pivottest.sh SOURCE: Deskpad Sheet's own code for workbooks, without a window (pivottest.c), and pivot tables in .xlsx files
# made by pivottest.py refreshed with it. Prints the problems.
R=$1; T=$(dirname "$(readlink -f "$0")")
W=${WORK:-$(mktemp -d)}/pivottest; mkdir -p "$W"
cd "$R/apps/sheet" || exit 1
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -I"$R/common" -DLOCALEDIR='"/nowhere"' -o "$W/pivottest" "$T/pivottest.c" \
	book.c eval.c formula.c numfmt.c files.c xlsx.c ods.c tables.c looks.c cond.c condfile.c chartfile.c picfile.c pivotfile.c pivot.c pivottree.c pivotin.c pivotsum.c pivotcells.c pivotout.c ../works/put.c ../works/plotfile.c ../works/color.c \
	"$R"/common/{zip,xml,i18n,config}.c -lz -lm || exit 1
BROKEN=300 python3 "$T/pivottest.py" "$W/pivottest" "$W" 300
