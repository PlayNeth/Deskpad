#!/bin/bash
# Sheet's formulas, formats and files (sheettest.c), under ASan: what's in book.txt, then files as others write them, and
# damaged .xlsx files, which mustn't open as if they were empty. Prints problems only.   sheettest.sh [SOURCE]
D=$(dirname "$(readlink -f "$0")")
R=$(realpath "${1:-$D/../..}")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
S=$R/apps/sheet W=$R/apps/works C=$R/common
r=0
for f in $S/{book,eval,formula,numfmt,files,xlsx,ods,tables,looks,cond,condfile,chartfile,picfile,pivotfile,pivot,pivottree,pivotin,pivotsum,pivotcells,pivotout}.c \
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
# (what a formula we don't know came to, and what goes out of date with it)
def book(name, cells, calc=b""):
    changed("loose.xlsx", name, "xl/worksheets/sheet1.xml", *between("loose.xlsx", "xl/worksheets/sheet1.xml", b"<sheetData>", b"</sheetData>", cells))
    if calc:
        changed(name, "x" + name, "xl/workbook.xml", b'<calcPr calcId="191029"/>', calc)
def between(name, part, a, z, now):
    d = zipfile.ZipFile(name).read(part)
    i, j = d.index(a), d.index(z) + len(z)
    return d[i:j], a + now + z
unknown = b'<row r="1"><c r="A1"><v>1</v></c><c r="B1"><f>MYSTERY(A1:A3)</f><v>6</v></c><c r="C1"><f>B1*2</f><v>12</v></c><c r="D1"><f>SUM(C1:C2)</f><v>12</v></c><c r="E1"><f>A1+1</f><v>2</v></c></row>' \
          b'<row r="2"><c r="A2"><v>2</v></c><c r="B2"><f>RIDDLE(E1)</f><v>4</v></c></row><row r="3"><c r="A3"><v>3</v></c><c r="B3"><f>PUZZLE(B1)</f><v>9</v></c></row>'
book("unknown.xlsx", unknown)
book("again.xlsx", unknown.replace(b"<f>MYSTERY", b'<f ca="1">MYSTERY'), b'<calcPr calcId="1" fullCalcOnLoad="1"/>')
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
# (colours of the theme and by number, patterns, cell styles with a name; the theme elsewhere, with a picture of its own)
sheet = (b'<worksheet %s><sheetData><row r="1"><c r="A1" s="1"><v>1</v></c><c r="B1" s="2"><v>2</v></c><c r="C1" s="3"><v>3</v></c><c r="D1"><v>4</v></c></row></sheetData></worksheet>' % main)
fill = b'<fill><patternFill patternType="%s"><fgColor %s/><bgColor %s/></patternFill></fill>'
gradient = b'<fill><gradientFill degree="90"><stop position="0"><color rgb="FFFF0000"/></stop><stop position="1"><color theme="4"/></stop></gradientFill></fill>'
themed = (b'<styleSheet %s><fonts count="2"><font><sz val="11"/><color theme="1"/><name val="Calibri"/><family val="2"/><scheme val="minor"/></font>'
          b'<font><b/><sz val="18"/><color theme="3" tint="-0.249977111117893"/><name val="Cambria"/><scheme val="major"/></font></fonts>' % main +
          b'<fills count="6"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill>' + fill % (b"solid", b'theme="4" tint="0.5"', b'indexed="64"') +
          fill % (b"solid", b'indexed="20"', b'indexed="64"') + fill % (b"lightTrellis", b'theme="5"', b'rgb="FF00AA00"') + b"%s</fills>"
          b'<borders count="2"><border/><border><left style="thin"><color auto="1"/></left><bottom style="thick"><color theme="6"/></bottom></border></borders>'
          b'<cellStyleXfs count="2"><xf fontId="0"/><xf fontId="1" fillId="2" borderId="1" applyNumberFormat="0" applyProtection="0"/></cellStyleXfs>'
          b'<cellXfs count="4"><xf fontId="0" xfId="0"/><xf fontId="1" fillId="2" borderId="1" xfId="1"/><xf fontId="0" fillId="3" xfId="1"/><xf fontId="0" fillId="%s" xfId="0"/></cellXfs>'
          b'<cellStyles count="2"><cellStyle name="Normal" xfId="0" builtinId="0"/><cellStyle name="My &amp;amp; own" xfId="1" builtinId="16" customBuiltin="1"/></cellStyles>'
          b"<colors><indexedColors>" + b"".join(b'<rgbColor rgb="00%06X"/>' % (i * 1000) for i in range(64)) + b"</indexedColors></colors></styleSheet>")
colors = b"".join(b'<a:%s><a:srgbClr val="%06X"/></a:%s>' % (n, 0x101010 * i, n) for i, n in enumerate((b"dk1", b"lt1", b"dk2", b"lt2", b"accent1", b"accent2", b"accent3")))
look = b'<a:theme xmlns:a="a"><a:clrScheme>' + colors + b'</a:clrScheme><a:blip r:embed="pic"/></a:theme>'
for name, last, other in (("themed.xlsx", b"4", b""), ("gradient.xlsx", b"5", gradient)):
    with zipfile.ZipFile(name, "w") as z:
        for n in src.namelist():
            d = src.read(n)
            if n == "xl/styles.xml":
                d = themed % (other, last)
            elif n == "xl/worksheets/sheet1.xml":
                d = sheet
            elif n == "xl/_rels/workbook.xml.rels":
                d = d.replace(b"</Relationships>", one.replace(b"p1", b"th") % (b"theme", b"/xl/looks/one.xml") + b"</Relationships>")
            z.writestr(n, d)
        z.writestr("xl/looks/one.xml", look)
        z.writestr("xl/looks/_rels/one.xml.rels", R % (one.replace(b"p1", b"pic") % (b"image", b"../media/image1.png")))
        z.writestr("xl/media/image1.png", b"a picture")
# (fills that go from one colour to another: at an angle, with more than two, from a box in the cell, in a style with a name, and
# one that says no colour; and a conditional format's)
def grads(out, *swaps):
    s = now = zipfile.ZipFile("gradient.xlsx").read("xl/styles.xml")
    for a, z in swaps:
        assert a in now, a
        now = now.replace(a, z, 1)
    changed("gradient.xlsx", out, "xl/styles.xml", s, now)
stop = b'<stop position="%s"><color %s/></stop>'
box = b'<fill><gradientFill type="path" left="0.5" right="0.5" top="0.25" bottom="0.75">' + stop % (b"0", b'rgb="FFFFFFFF"') + stop % (b"1", b'rgb="FF204060"') + b"</gradientFill></fill>"
three = b'<fill><gradientFill degree="45">' + stop % (b"0", b'theme="4" tint="0.5"') + stop % (b"0.3", b'indexed="20"') + stop % (b"1", b'rgb="FF000000"') + b"</gradientFill></fill>"
plain = fill % (b"solid", b'theme="4" tint="0.5"', b'indexed="64"'), fill % (b"solid", b'indexed="20"', b'indexed="64"')
grads("grads.xlsx", (plain[0], box), (plain[1], three))
grads("nostop.xlsx", (plain[1], b'<fill><gradientFill degree="1e999" top="nan"/></fill>'))
grads("oddstop.xlsx", (plain[1], b'<fill><gradientFill degree="1e300" type="path" left="7" right="-7">' + stop % (b"9", b'rgb="FF0000FF"') + stop % (b"nan", b"") + stop % (b"-4", b'auto="1"') + b"</gradientFill></fill>"))
grads("condgrad.xlsx", (gradient, plain[0]), (b"</cellStyles>", b'</cellStyles><dxfs count="1"><dxf><font><b/></font>' + box + b"</dxf></dxfs>"))
rule = b'<conditionalFormatting sqref="A1"><cfRule type="cellIs" dxfId="0" priority="1" operator="equal"><formula>1</formula></cfRule></conditionalFormatting></worksheet>'
changed("condgrad.xlsx", "condgrads.xlsx", "xl/worksheets/sheet1.xml", b"</worksheet>", rule)
# (a font said twice, as some write it: for themselves, and for the others)
was = zipfile.ZipFile("styled.xlsx").read("xl/styles.xml")
i = was.index(b"<font>")
j = was.index(b"</font>", i) + 7
twice = b'<mc:AlternateContent xmlns:mc="m"><mc:Choice Requires="hs"><font><sz val="33"/></font></mc:Choice><mc:Fallback>' + was[i:j] + b"</mc:Fallback></mc:AlternateContent>"
changed("styled.xlsx", "choice.xlsx", "xl/styles.xml", was, was[:i] + twice + was[j:])
# (joined cells by the million, some in columns with a look of their own; rows and cells alike by the thousand)
def one_sheet(name, inside):
    with zipfile.ZipFile(name, "w") as z:
        for n in src.namelist():
            z.writestr(n, b"<worksheet %s>%s</worksheet>" % (main, inside) if n == "xl/worksheets/sheet1.xml" else src.read(n))
one_sheet("joined.xlsx", b'<cols><col min="1" max="16384" width="9" style="2"/></cols><sheetData><row r="1"><c r="A1" s="2"><v>1</v></c></row><row r="5"><c r="C5" s="2"><v>7</v></c></row>'
          b'<row r="4005"><c r="A4005"><v>3</v></c></row></sheetData><mergeCells count="2"><mergeCell ref="A1:XFD4000"/><mergeCell ref="B4010:D4011"/></mergeCells>')
one_sheet("alike.xlsx", b"<sheetData>" + b"".join(b'<row r="%d" ht="30" customHeight="1"/>' % i for i in range(2, 6002)) + b'<row r="7000">' + b"".join(b'<c r="%s7000" s="2"/>' % c for c in
          (b"%c%c%c" % (65 + i // 676, 65 + i // 26 % 26, 65 + i % 26) for i in range(3000))) + b"</row></sheetData>")
P
cat > files.txt <<'F'
no|nosheet.xlsx
no|notexts.xlsx
load|twice.ods
is|A1|2.50
load|unknown.xlsx
go|S1
old|B1|no
old|C1|no
old|D1|no
recalc
old|B1|no
put|F9|7
old|B1|no
put|A2|5
is|B1|6
old|A2|no
old|B1|yes
old|C1|reads
old|D1|reads
old|B3|reads
old|E1|no
old|B2|no
save|unknown1.xlsx
save|unknown1.ods
save|unknown2.xlsx
undo
old|B1|no
old|D1|no
old|B3|no
put|A2|5
put|A2|2
old|B1|no
put|A1|9
is|E1|10
old|B1|yes
old|B2|yes
put|A1|1
rows|2|3
old|B1|no
old|C1|no
is|A5|2
has|B1|MYSTERY(A1:A6)
put|A3|1
old|B1|yes
put|B1|6
old|B1|no
old|C1|no
old|B5|no
load|unknown1.xlsx
go|S1
is|B1|6
old|B1|yes
old|C1|reads
old|B3|reads
old|B2|no
put|A2|2
old|B1|yes
put|B1|1
old|C1|no
load|unknown1.ods
go|S1
is|B1|6
old|B1|yes
old|D1|reads
old|B2|no
load|again.xlsx
go|S1
old|B1|no
load|xagain.xlsx
go|S1
old|B1|yes
old|C1|reads
old|B2|no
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
load|gradient.xlsx
lost|
lost|looks|ods
shade|C1|90 0:ff0000 1:404040 (9f2020)
shade|A1|none
paint|C1|90 20 0 0 fa0202
paint|C1|90 20 80 19 453e3e
load|grads.xlsx
lost|
shade|A1|0.5,0.25,0.5,0.75 0:ffffff 1:204060 (8f9faf)
shade|B1|45 0:a0a0a0 0.3:004e20 1:000000 (183f28)
shade|C1|90 0:ff0000 1:404040 (9f2020)
paint|A1|100 40 50 20 fdfdfd
paint|A1|100 40 50 0 2b4a68
paint|A1|100 40 0 20 224262
paint|B1|300 20 0 19 003917
paint|B1|20 300 19 0 003917
save|grads2.xlsx
load|grads2.xlsx
shade|A1|0.5,0.25,0.5,0.75 0:ffffff 1:204060 (8f9faf)
rows|1|2
shade|A1|none
shade|B3|45 0:a0a0a0 0.3:004e20 1:000000 (183f28)
copy|S1|Again
shade|Again!B3|45 0:a0a0a0 0.3:004e20 1:000000 (183f28)
fill|B3|183f28
shade|B3|45 0:a0a0a0 0.3:004e20 1:000000 (183f28)
fill|B3|183f29
shade|B3|none
undo
shade|B3|45 0:a0a0a0 0.3:004e20 1:000000 (183f28)
look|B3|0.00
shade|B3|none
undo
save|grads.ods
load|grads.ods
shade|B3|none
lost||ods
load|nostop.xlsx
lost|looks
shade|B1|none
load|oddstop.xlsx
lost|
shade|B1|1,0,0,0 1:0000ff 0:ffffff 0:ffffff (7f7fff)
paint|B1|10 10 9 9 0d0dff
save|oddstop2.xlsx
load|oddstop2.xlsx
load|condgrads.xlsx
lost|looks
save|condgrads2.xlsx
load|themed.xlsx
lost|
rows|1|1
cols|2|1
copy|S1|S2
fill|S2!A2|123456
put|S1!A5|new
save|themed2.xlsx
load|themed2.xlsx
save|themed3.xlsx
load|choice.xlsx
save|choice2.xlsx
load|joined.xlsx
save|joined.ods
load|joined.ods
is|C5|7.00
joined|A1:XFD4000|yes
joined|B4010:D4011|yes
is|A4005|3
load|alike.xlsx
save|alike.ods
load|alike.ods
save|alike2.xlsx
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
if b'<sz val="33"/>' in zipfile.ZipFile("choice2.xlsx").read("xl/styles.xml"):
    print("a font that's only for others is taken")
import os
if os.path.getsize("joined.ods") > 50000:
    print("joined cells in an .ods:", os.path.getsize("joined.ods"), "bytes")
s = zipfile.ZipFile("alike2.xlsx").read("xl/worksheets/sheet1.xml").decode()
if s.count('ht="30"') != 6000 or s.count(' s="') != 3000:
    print("rows and cells alike, from an .ods:", s.count('ht="30"'), "of 6000", s.count(' s="'), "of 3000")
import re
z = zipfile.ZipFile("grads.xlsx").read("xl/styles.xml").decode(), zipfile.ZipFile("grads2.xlsx").read("xl/styles.xml").decode()
was, now = ([(dict(re.findall(r' (\w+)="(.*?)"', a)), b) for a, b in re.findall("<gradientFill(.*?)>(.*?)</gradientFill>", s)] for s in z)
for g in was:
    if g not in now:
        print("a fill that goes from one colour to another isn't written as it was:", g)
if 'fo:background-color="#183f28"' not in zipfile.ZipFile("grads.ods").read("content.xml").decode():
    print("such a fill, in an .ods: not what it comes to on the whole")
if "<bgColor rgb=\"FF8F9FAF\"/>" not in zipfile.ZipFile("condgrads2.xlsx").read("xl/styles.xml").decode():
    print("a conditional format's: not what it comes to on the whole")
def part(s, name):
    return re.findall("<%s>.*?</%s>|<%s [^>]*>.*?</%s>|<%s/>" % ((name,) * 5), s, re.S)
for f in ("themed2.xlsx", "themed3.xlsx"):
    z = zipfile.ZipFile(f)
    s = z.read("xl/styles.xml").decode()
    fonts, fills, edges = part(s, "font"), part(s, "fill"), part(s, "border")
    xfs = re.findall("<xf ([^>]*)>", s[s.index("<cellXfs"):])
    named = re.findall("<xf ([^>]*)>", s[s.index("<cellStyleXfs"):s.index("</cellStyleXfs")])
    def at(xf, what):
        return int(re.search(what + '="([0-9]+)"', xf).group(1))
    def look(sheet, cell):
        t = z.read("xl/worksheets/sheet%d.xml" % sheet).decode()
        m = re.search('<c r="%s"( s="([0-9]+)")?' % cell, t)
        return xfs[int(m.group(2) or 0)]
    def want(what, text, *has):
        for h in has:
            if h not in text:
                print("%s: %s has no %s: %s" % (f, what, h, text))
    tint = 'theme="3" tint="-0.249977111117893"'
    for sheet in 1, 2:
        a, b, c, d = (look(sheet, p) for p in ("A2", "C2", "D2", "E2"))
        want("A's font", fonts[at(a, "fontId")], tint, '<scheme val="major"/>', "Cambria")
        want("A's fill", fills[at(a, "fillId")], 'theme="4" tint="0.5"' if sheet == 1 else 'rgb="FF123456"')
        want("A's border", edges[at(a, "borderId")], '<left style="thin"><color auto="1"/>', '<bottom style="thick"><color theme="6"/>')
        want("A", a, 'xfId="1"')
        if ("applyFill" in a) != (sheet == 2) or "applyFont" in a:
            print(f, sheet, "what's A's own:", a)
        want("B", b, 'xfId="1"', 'applyFont="1"', 'applyFill="1"')
        want("B's fill", fills[at(b, "fillId")], 'fgColor indexed="20"')
        want("C's fill", fills[at(c, "fillId")], "lightTrellis", '<fgColor theme="5"/><bgColor rgb="FF00AA00"/>')
        want("D's font", fonts[at(d, "fontId")], '<color theme="1"/>', '<scheme val="minor"/>', '<family val="2"/>')
    want("a new cell's font", fonts[at(look(1, "A5"), "fontId")], '<color theme="1"/>')
    want("the named style", named[1], 'applyNumberFormat="0"', 'applyProtection="0"')
    want("its font", fonts[at(named[1], "fontId")], tint)
    want("its fill", fills[at(named[1], "fillId")], 'theme="4" tint="0.5"')
    want("the names", s, '<cellStyle name="Normal" xfId="0" builtinId="0"/><cellStyle name="My &amp;amp; own" xfId="1" builtinId="16" customBuiltin="1"/>', '<rgbColor rgb="FF00F618"/>')
    want("the theme", z.read("xl/theme/theme1.xml").decode(), 'val="606060"')
    want("its picture", z.read("xl/theme/_rels/theme1.xml.rels").decode(), 'Id="pic"', "media/image1.png")
    if z.read("xl/theme/media/image1.png") != b"a picture":
        print(f, "the theme's picture isn't")
P
exit $r
