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
# (formulas we can't read: their places are followed all the same)
loose = b"SUM({1;2}*A3:A4,(Two!B5,'Two'!$B$5),INDEX(A3:A4,1):INDEX($A3:$A4,2),A3:OFFSET(A4,1,0),A2#)&amp;&quot;A3&quot;&amp;LOG10(1E5)&amp;TAX"
changed("loose.xlsx", "loose1.xlsx", "xl/worksheets/sheet1.xml", b"SUM(A3:A4)", loose)
changed("loose1.xlsx", "loose2.xlsx", "xl/worksheets/sheet1.xml", b"MAX(A3:A4)", b"{1,2}+[1]Two!A3+S1:Two!A3+'S1:Two'!A3+A3")
changed("loose.ods", "loose1.ods", "content.xml", b"SUM([.A3:.A4])", b"SUM({1;2}*[.A3:.A4];[$Two.B5]~[.A3];[$Three.A3])")
# (looks that aren't shown, but kept)
was = zipfile.ZipFile("styled.xlsx").read("xl/styles.xml")
at = [was.index(t, was.index(t) + 1) for t in (b"<font>", b"<border>")]
xf = was.index(b"<xf ", was.index(b"<xf ", was.index(b"<cellXfs")) + 1)
now = was[:xf] + was[xf:].replace(b"/>", b' applyAlignment="1"><alignment textRotation="90" indent="2" shrinkToFit="1"/></xf>', 1)
now = now[:at[1]] + now[at[1]:].replace(b"<border>", b'<border diagonalUp="1">', 1).replace(b"<diagonal/>", b'<diagonal style="thin"><color rgb="FF112233"/></diagonal>', 1)
now = now[:at[0]] + now[at[0]:].replace(b"<font>", b'<font><u val="double"/>', 1)
changed("styled.xlsx", "kept.xlsx", "xl/styles.xml", was, now)
# (a text box, and nothing else, over the cells: its drawing has no relations)
src = zipfile.ZipFile("styled.xlsx")
rel = b'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/drawing" Target="../drawings/drawing1.xml"/></Relationships>'
with zipfile.ZipFile("box.xlsx", "w") as z:
    for n in src.namelist():
        z.writestr(n, src.read(n).replace(b"</worksheet>", b'<drawing r:id="rId1"/></worksheet>'))
    z.writestr("xl/worksheets/_rels/sheet1.xml.rels", rel)
    z.writestr("xl/drawings/drawing1.xml", b'<xdr:wsDr xmlns:xdr="x"><xdr:twoCellAnchor><xdr:sp/></xdr:twoCellAnchor></xdr:wsDr>')
# (a pivot table that asks for the last of many looks: all of them go back into the file)
R = b'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">%s</Relationships>'
one = b'<Relationship Id="p1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/%s" Target="%s"/>'
main = b'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"'
cache = one % (b"pivotCacheDefinition", b"pivotCache/pivotCacheDefinition1.xml")
with zipfile.ZipFile("pivot.xlsx", "w") as z:
    for n in src.namelist():
        d = src.read(n)
        d = d.replace(b"</workbook>", b'<pivotCaches><pivotCache cacheId="1" r:id="p1"/></pivotCaches></workbook>') if n == "xl/workbook.xml" else d
        if n == "xl/styles.xml":
            i = d.index(b"</cellStyles>") + 13
            d = d[:i] + b'<dxfs count="99">' + b'<dxf><font><b/><color rgb="FF112233"/></font></dxf>' * 99 + b"</dxfs></styleSheet>"
        z.writestr(n, d.replace(b"</Relationships>", cache + b"</Relationships>") if n == "xl/_rels/workbook.xml.rels" else d)
    z.writestr("xl/worksheets/_rels/sheet1.xml.rels", R % (one % (b"pivotTable", b"../pivotTables/pivotTable1.xml")))
    z.writestr("xl/pivotTables/_rels/pivotTable1.xml.rels", R % (one % (b"pivotCacheDefinition", b"../pivotCache/pivotCacheDefinition1.xml")))
    z.writestr("xl/pivotTables/pivotTable1.xml", b'<pivotTableDefinition %s cacheId="1"><location ref="A1:A1"/><formats count="1"><format dxfId="98"/></formats></pivotTableDefinition>' % main)
    z.writestr("xl/pivotCache/pivotCacheDefinition1.xml", b'<pivotCacheDefinition %s><cacheSource type="worksheet"><worksheetSource ref="A1:A1" sheet="S1"/></cacheSource></pivotCacheDefinition>' % main)
P
cat > files.txt <<'F'
no|nosheet.xlsx
no|notexts.xlsx
load|twice.ods
is|A1|2.50
load|loose2.xlsx
go|S1
is|C1|3
rows|3|2
has|C1|SUM({1;2}*A5:A6,(Two!B5,Two!$B$5),INDEX(A5:A6,1):INDEX($A5:$A6,2),A5:OFFSET(A6,1,0),A2#)&"A3"&LOG10(1E5)&TAX
has|C2|{1,2}+[1]Two!A3+S1:Two!A3+'S1:Two'!A3+A5
is|C1|3
save|loose3.xlsx
load|loose3.xlsx
go|S1
rows|1|1
is|C2|3
has|C2|SUM({1;2}*A6:A7,(Two!B5,Two!$B$5),INDEX(A6:A7,1):INDEX($A6:$A7,2),A6:OFFSET(A7,1,0),A3#)&"A3"&LOG10(1E5)&TAX
drop|Two
has|C2|SUM({1;2}*A6:A7,(#REF!,#REF!),INDEX(A6:A7,1):INDEX($A6:$A7,2),A6:OFFSET(A7,1,0),A3#)&"A3"&LOG10(1E5)&TAX
load|loose1.ods
go|S1
rows|3|2
save|loose2.ods
load|loose2.ods
go|S1
is|C1|3
has|C1|SUM({1;2}*A5:A6;Two!B5~A5;[$Three.A3])
load|kept.xlsx
save|kept2.xlsx
load|styled.xlsx
lost|
load|box.xlsx
lost|shapes
load|pivot.xlsx
save|pivot2.xlsx
load|numbers.xlsx
is|A1|Aé😀_x0041_ _x12_
F
timeout 60 ./sheettest < files.txt 2>&1 | sed 's/^line [0-9]*: //' | head; [ "${PIPESTATUS[0]}" = 0 ] || r=1
python3 -I - <<'P'
import zipfile
s = zipfile.ZipFile("kept2.xlsx").read("xl/styles.xml").decode()
for t in ('<u val="double"/>', ' diagonalUp="1"', '<diagonal style="thin"><color rgb="FF112233"/>', ' textRotation="90"', ' indent="2"', ' shrinkToFit="1"'):
    if t not in s:
        print("not kept in an .xlsx:", t)
n = zipfile.ZipFile("pivot2.xlsx").read("xl/styles.xml").count(b"<dxf>")
if n != 99:
    print("a pivot table's looks:", n, "of 99")
P
exit $r
