"""Documents made here, read and saved by Write's own code (writetest.c), and read back: the names, the numbers, the line
after a table and the links as they were, and each file one a strict reader takes. Prints problems only.
  writetest.py PROGRAM FOLDER"""
import os, subprocess, sys, zipfile
import xml.dom.minidom as dom

prog, here = sys.argv[1], sys.argv[2]
os.chdir(here)
bad = 0


def say(*a):
    global bad
    bad = 1
    print(*a)


def run(*args):
    r = subprocess.run([prog, *args], capture_output=True, timeout=120)
    err = r.stderr.decode(errors="replace")
    for line in err.splitlines():
        if "ERROR: Addr" in line or "runtime error" in line:
            say(*args, line[:200])
    if r.returncode:
        say(*args, "exited", r.returncode)
    try:
        return r.stdout.decode()
    except UnicodeDecodeError as e:
        say(*args, "says what isn't UTF-8:", e)
        return r.stdout.decode(errors="replace")


def sound(path):   # (every part of it XML as it should be)
    with zipfile.ZipFile(path) as z:
        for n in z.namelist():
            if n.endswith((".xml", ".rels")):
                try:
                    dom.parseString(z.read(n))
                except Exception as e:
                    say(path, n, e)


def want(what, out, *texts):
    for t in texts:
        if t not in out:
            say(f"{what}: no {t!r} in {out[:300]!r}")


W = ('xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" '
     'xmlns:wps="http://schemas.microsoft.com/office/word/2010/wordprocessingShape" '
     'xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" '
     'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
     'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"')


def docx(path, body, rels=""):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("[Content_Types].xml", '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
                   '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                   '<Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" '
                   'ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>')
        z.writestr("_rels/.rels", '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
                   '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>')
        z.writestr("word/_rels/document.xml.rels", '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">' + rels + '</Relationships>')
        z.writestr("word/document.xml", f'<?xml version="1.0" encoding="UTF-8"?><w:document {W}><w:body>{body}<w:sectPr/></w:body></w:document>')


# a shape whose name is as long as Word's Russian for a rounded rectangle; an address of 900 letters; hidden text
name = "Прямоугольник: скругленные углы " * 3
far = "https://example.com/" + "a" * 900
shape = ('<w:r><w:drawing><wp:inline><wp:extent cx="914400" cy="914400"/><wp:docPr id="1" name="' + name + '"/><a:graphic><a:graphicData '
         'uri="http://schemas.microsoft.com/office/word/2010/wordprocessingShape"><wps:wsp><wps:spPr><a:xfrm><a:off x="0" y="0"/>'
         '<a:ext cx="914400" cy="914400"/></a:xfrm><a:prstGeom prst="roundRect"/><a:solidFill><a:srgbClr val="FF0000"/></a:solidFill></wps:spPr><wps:bodyPr/></wps:wsp>'
         '</a:graphicData></a:graphic></wp:inline></w:drawing></w:r>')
docx("names.docx", f'<w:p>{shape}<w:r><w:t>seen</w:t></w:r><w:r><w:rPr><w:vanish/></w:rPr><w:t>unseen</w:t></w:r></w:p>'
     '<w:p><w:hyperlink r:id="aLongerIdThanThirtyOneLettersAsSomeMake"><w:r><w:t>far</w:t></w:r></w:hyperlink></w:p>',
     f'<Relationship Id="aLongerIdThanThirtyOneLettersAsSomeMake" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" Target="{far}" TargetMode="External"/>')
out = run("names.docx", "names2.docx")
want("a .docx", out, "seen", far, "hidden text lost")
sound("names2.docx")
run("names.docx", "names.odt")
sound("names.odt")
want("a .docx saved as .odt", run("names.odt"), "seen", far, "hidden text none")

# rich text: the line after a table, a table of contents' page numbers, a link to a place in it, half a letter
rtf = (r"{\rtf1\ansi\ansicpg1252\deff0{\fonttbl{\f0 Arial;}}"
       r"\trowd\cellx2000\cellx4000\pard\intbl one\cell two\cell\row\pard \'c9 depois\par "
       r"{\field{\*\fldinst PAGEREF _Toc1 \\h}{\fldrslt 17}}\par "
       r'{\field{\*\fldinst HYPERLINK \\l "_Toc1"}{\fldrslt there}}\par '
       r"half \u-10179 ? of one\par {\v hidden}end\par}")
open("a.rtf", "w").write(rtf)
out = run("a.rtf", "rich.docx")
want("rich text", out, "one", "É depois", "17", "word <#_Toc1>", "end", "tables 1", "hidden text lost")
sound("rich.docx")
want("rich text saved as .docx", run("rich.docx", "rich2.rtf"), "É depois", "17")
want("and as rich text again", run("rich2.rtf"), "É depois", "17", "tables 1")

# a table's rows as they were, once saved as rich text: heights, the heading on every page, where text is in its cells, its place and lines
cell = '<w:tc><w:tcPr><w:tcW w:w="2000" w:type="dxa"/><w:vAlign w:val="%s"/></w:tcPr><w:p><w:r><w:t>%s</w:t></w:r></w:p></w:tc>'
line = "".join(f'<w:{k} w:val="single" w:sz="12" w:space="0" w:color="C00000"/>' for k in ("top", "left", "bottom", "right", "insideH", "insideV"))
docx("rows.docx", f'<w:tbl><w:tblPr><w:jc w:val="center"/><w:tblBorders>{line}</w:tblBorders></w:tblPr><w:tblGrid><w:gridCol w:w="2000"/><w:gridCol w:w="2000"/></w:tblGrid>'
     '<w:tr><w:trPr><w:trHeight w:val="700"/><w:tblHeader/></w:trPr>' + cell % ("center", "a") + cell % ("bottom", "b") + '</w:tr>'
     '<w:tr><w:trPr><w:trHeight w:val="1234"/></w:trPr>' + cell % ("top", "c") + cell % ("center", "d") + '</w:tr></w:tbl><w:p/>')
table = "table 2x2 align 1 head 1 line 12 color c00000 heights 700 1234 places 1201"
want("a table's rows", run("rows.docx", "rows.rtf"), table)
want("a table's rows from rich text", run("rows.rtf", "rows.odt"), table)

# a table in a header, with the body's own begun after it and a note in that
rtf = (r"{\rtf1\ansi{\fonttbl{\f0 Arial;}}{\header \trowd\cellx2000\cellx4000\pard\intbl left\cell right\cell\row\pard under\par}"
       r"\trowd\cellx3000\cellx6000\cellx9000\pard\intbl x{\super\chftn}{\footnote\pard\plain {\super\chftn} said}\cell y\cell z\cell\row\pard after\par}")
open("head.rtf", "w").write(rtf)
for a, b in (("head.rtf", "head2.rtf"), ("head2.rtf", "head.docx"), ("head.docx", "head3.rtf"), ("head3.rtf", "head.odt")):
    out = run(a, b)
    want("a table in a header, " + a, out, "left\tright\nunder", "x\ty\tz\nafter", "table 1x2 ", "table 1x3 ", "tables 2,")

# Japanese and Chinese letters of two bytes, the second written as the ASCII letter it is: "ソート" is 83 5c 81 5b 83 67
open("two.rtf", "wb").write(rb"{\rtf1\ansi\ansicpg1252{\fonttbl{\f0\fcharset128 MS Gothic;}{\f1\fcharset134 SimSun;}{\f2\fcharset0 Arial;}}"
                            rb"\f0 \'83\\\'81[\'83g \'83\'65\'83X\'83g " + rb"\'83e" * 50 + rb"\par \f1 \'b0\'a1\'81@x\par \f2 caf\'e9e\'e9{\'e9}\par}")
want("letters of two bytes", run("two.rtf"), "ソート テスト " + "テ" * 50, "啊丂x", "caféeéé")

# a list numbered "Capítulo 1", and nine levels of a number, through .odt and .docx
lv = "".join(f'<w:lvl w:ilvl="{i}"><w:start w:val="1"/><w:numFmt w:val="decimal"/><w:lvlText w:val="' +
             ("Capítulo %1:" if i == 0 else ".".join(f"%{k + 1}" for k in range(i + 1))) +
             f'"/><w:lvlJc w:val="left"/><w:pPr><w:ind w:left="{360 * i}" w:firstLine="200"/></w:pPr></w:lvl>' for i in range(9))
docx("list.docx", '<w:p><w:pPr><w:numPr><w:ilvl w:val="0"/><w:numId w:val="1"/></w:numPr></w:pPr><w:r><w:t>first</w:t></w:r></w:p>',
     '<Relationship Id="n" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering" Target="numbering.xml"/>')
with zipfile.ZipFile("list.docx", "a") as z:
    z.writestr("word/numbering.xml", f'<?xml version="1.0" encoding="UTF-8"?><w:numbering {W}><w:abstractNum w:abstractNumId="0"><w:multiLevelType w:val="multilevel"/>'
               f'{lv}</w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num></w:numbering>')
whole = ("list <Capítulo %1:>", "%1.%2.%3.%4.%5.%6.%7.%8.%9>")
want("a list", run("list.docx", "list.odt"), *whole)
want("a list from .odt", run("list.odt", "list2.docx"), *whole)
sound("list.odt"), sound("list2.docx")
with zipfile.ZipFile("list2.docx") as z:
    if 'w:hanging="-' in z.read("word/numbering.xml").decode():
        say("a list's first line further in is saved as hanging by less than nothing")
want("a list from .docx again", run("list2.docx"), *whole)

# one cut short between two of its tags: what's there is read, and it's said
def cut(path, part, at):
    with zipfile.ZipFile(path) as z, zipfile.ZipFile("cut" + path[-5:], "w") as o:
        for n in z.namelist():
            t = z.read(n).decode()
            o.writestr(n, t[:t.rindex(at)] if n == part else t)


cut("rows.docx", "word/document.xml", "<w:sectPr")
want("a .docx cut short", run("cut.docx"), "a\tb\nc\td", "damaged")
for f, part, at in (("names.odt", "content.xml", "</office:text"), ("names.odt", "styles.xml", "</office:master-styles")):
    cut(f, part, at)
    want("an .odt cut short", run("cut" + f[-5:]), "seen", "damaged")
if "damaged" in run("rows.docx") + run("names.odt") + run("list.docx") + run("list.odt"):
    say("what's whole is taken for damaged")

# a text file whose lines don't all end alike: each keeps its own
for i, t in enumerate((b"one\r\ntwo\nthree\r\n\n\r\nlast", b"one\ntwo\r\nthree\n", b"one\r\ntwo\r\n")):
    open("ends.txt", "wb").write(t)
    run("ends.txt", "ends2.txt")
    if open("ends2.txt", "rb").read() != t:
        say("line ends:", t, "saved as", open("ends2.txt", "rb").read())

run("chart", "chart.pdf")
sys.exit(bad)
