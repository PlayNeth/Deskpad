#!/bin/bash
# Sheet's formulas, formats and files (sheettest.c), under ASan: what's in book.txt, then files as others write them, and
# damaged .xlsx files, which mustn't open as if they were empty. Prints problems only.   sheettest.sh [SOURCE]
D=$(dirname "$(readlink -f "$0")")
R=$(realpath "${1:-$D/../..}")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
S=$R/apps/sheet W=$R/apps/works C=$R/common
r=0
for f in $S/{book,eval,formula,numfmt,files,xlsx,ods,tables,looks,cond,condfile,chartfile,picfile,pivotfile,pivot}.c \
         $W/{put,plotfile,color}.c $C/{zip,xml,i18n,config}.c $D/sheettest.c; do
	echo "$T/$(basename "${f%.c}").o $f"
done | xargs -P "$(nproc)" -n 2 gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter -O1 -g1 \
	-fsanitize=address,undefined -I"$C" -I"$S" -DLOCALEDIR='"/nowhere"' -c -o 2>&1 | grep -E 'error|warning'
gcc -fsanitize=address,undefined -o "$T/sheettest" "$T"/*.o -lz -lm 2>&1 | grep -E 'error|undefined' | head
export ASAN_OPTIONS=detect_leaks=0 LC_ALL=C.UTF-8
cd "$T" || exit 1
timeout 300 ./sheettest < "$D/book.txt" 2>&1 | head -60; [ "${PIPESTATUS[0]}" = 0 ] || r=1
# (saved by the above: one without a sheet's part, one whose texts are cut short)
python3 -I - ok.xlsx <<'P'
import sys, zipfile
src = zipfile.ZipFile(sys.argv[1])
for out, gone in (("nosheet.xlsx", "xl/worksheets/sheet1.xml"), ("notexts.xlsx", "xl/sharedStrings.xml")):
    with zipfile.ZipFile(out, "w") as z:
        for n in src.namelist():
            d = src.read(n)
            if n == gone:
                if "Strings" in n:
                    z.writestr(n, d[:len(d) // 2])
                continue
            z.writestr(n, d)

def changed(name, out, part, was, now):
    src = zipfile.ZipFile(name)
    with zipfile.ZipFile(out, "w") as z:
        for n in src.namelist():
            d = src.read(n)
            if n == part:
                assert was in d, (name, was)
                d = d.replace(was, now, 1)
            z.writestr(n, d)

# (a style of styles.xml called as one of content.xml's own is)
other = b"".join(b'<number:number-style style:name="N%d"><number:text>no</number:text></number:number-style>'
                 b'<style:style style:name="ce%d" style:family="table-cell" style:data-style-name="N%d"/>' % (i, i, i) for i in range(1, 4))
changed("styled.ods", "twice.ods", "styles.xml", b"<office:automatic-styles>", b"<office:automatic-styles>" + other)
# (letters by their numbers)
changed("ok.xlsx", "numbers.xlsx", "xl/sharedStrings.xml", b"some text", b"_x0041__x00e9__xD83D__xDE00__x005F_x0041_ _x12_")
P
cat > files.txt <<'F'
no|nosheet.xlsx
no|notexts.xlsx
load|twice.ods
is|A1|2.50
load|numbers.xlsx
is|A1|Aé😀_x0041_ _x12_
F
timeout 60 ./sheettest < files.txt 2>&1 | sed 's/^line [0-9]*: //' | head; [ "${PIPESTATUS[0]}" = 0 ] || r=1
exit $r
