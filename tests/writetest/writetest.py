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


def sound(path, all_=True):   # (every part of it XML as it should be; not all_: but those that are only carried)
    with zipfile.ZipFile(path) as z:
        for n in z.namelist():
            if n.endswith((".xml", ".rels")) and (all_ or n.endswith(".rels") or "/kept/" not in n):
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

# a chart with its workbook, a diagram that's drawn by a part its data names, an equation, another program's object: as they came, however
# many times it's saved; in the same place in the text; and said to be lost where they are
REL = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
A = "http://schemas.openxmlformats.org/drawingml/2006/main"
C = "http://schemas.openxmlformats.org/drawingml/2006/chart"
DGM = "http://schemas.openxmlformats.org/drawingml/2006/diagram"
MATH = "http://schemas.openxmlformats.org/officeDocument/2006/math"
PNG = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d49444154789c6360606060000000050001a5f645400000000049454e44ae426082")


def frame(data):
    return ('<w:r><w:drawing><wp:inline><wp:extent cx="2540000" cy="1270000"/><wp:docPr id="1" name="It"/>'
            f'<a:graphic xmlns:a="{A}">{data}</a:graphic></wp:inline></w:drawing></w:r>')


chart = (f'<c:chartSpace xmlns:c="{C}" xmlns:r="{REL}"><c:chart><c:plotArea><c:barChart><c:barDir val="col"/><c:ser><c:idx val="0"/><c:order val="0"/><c:val><c:numRef>'
         '<c:numCache><c:ptCount val="2"/><c:pt idx="0"><c:v>1</c:v></c:pt><c:pt idx="1"><c:v>2</c:v></c:pt></c:numCache></c:numRef></c:val></c:ser></c:barChart></c:plotArea></c:chart>'
         '<c:externalData r:id="rId1"/></c:chartSpace>').encode()
names = f'<?xml version="1.0"?><d:m xmlns:d="{DGM}"><x relId="rId14" minVer="1"/></d:m>'.encode()
drawn = f'<?xml version="1.0"?><d:drawing xmlns:d="http://schemas.microsoft.com/office/drawing/2008/diagram" xmlns:a="{A}"><d:spTree/></d:drawing>'.encode()
book, inside = b"a workbook & all", b"an object"
extra = {"word/charts/chart1.xml": chart, "word/charts/_rels/chart1.xml.rels": f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" '
         f'Type="{REL}/package" Target="../embeddings/b.xlsx"/><Relationship Id="rId2" Type="{REL}/hyperlink" Target="https://example.com/?a=1&amp;b=2" TargetMode="External"/></Relationships>'.encode(),
         "word/embeddings/b.xlsx": book, "word/diagrams/data1.xml": names, "word/diagrams/drawing1.xml": drawn, "word/embeddings/o.bin": inside, "word/media/i.png": PNG}
rel = lambda i, kind, to: f'<Relationship Id="{i}" Type="{kind if "://" in kind else REL + "/" + kind}" Target="{to}"/>'
rels = (rel("rId10", "chart", "charts/chart1.xml") + rel("rId11", "diagramData", "/word/diagrams/data1.xml") + rel("rId14", "http://schemas.microsoft.com/office/2007/relationships/diagramDrawing", "diagrams/drawing1.xml")
        + rel("rId16", "image", "media/i.png") + rel("rId17", "oleObject", "embeddings/o.bin") + rel("rId99", "chart", "charts/none.xml"))
m = lambda t: f"<m:r><m:t>{t}</m:t></m:r>"
eq = (f'<m:oMath xmlns:m="{MATH}"><m:f><m:num>{m("a+1")}</m:num><m:den><m:sSup><m:e>{m("b")}</m:e><m:sup>{m("2")}</m:sup></m:sSup></m:den></m:f>{m(" &lt; ")}'
      f'<m:rad><m:radPr><m:degHide m:val="1"/></m:radPr><m:deg/><m:e>{m("x")}</m:e></m:rad></m:oMath>')
ole = ('<w:r><w:object xmlns:v="urn:schemas-microsoft-com:vml" xmlns:o="urn:schemas-microsoft-com:office:office"><v:shape id="s1" style="width:20pt;height:10pt"><v:imagedata r:id="rId16"/></v:shape>'
       '<o:OLEObject Type="Embed" ProgID="Thing.1" ShapeID="s1" r:id="rId17"/></w:object></w:r>')
of = lambda part, i: frame(f'<a:graphicData uri="{C}"><c:chart xmlns:c="{C}" r:id="{i}"/></a:graphicData>') if part == "c" else frame(f'<a:graphicData uri="{DGM}"><d:relIds xmlns:d="{DGM}" r:dm="{i}"/></a:graphicData>')
word = lambda t: f"<w:r><w:t>{t}</w:t></w:r>"


def kept_docx(path, body):
    docx(path, body, rels)
    with zipfile.ZipFile(path, "a") as z:
        for n, d in extra.items():
            z.writestr(n, d)


def there(path):   # (what it has, by what leads to it from the document)
    with zipfile.ZipFile(path) as z:
        text, r = z.read("word/document.xml").decode(), dom.parseString(z.read("word/_rels/document.xml.rels"))
        to = {e.getAttribute("Id"): "word/" + e.getAttribute("Target") for e in r.getElementsByTagName("Relationship")}
        types = z.read("[Content_Types].xml").decode()
        led = {}
        for n in dom.parseString(text).getElementsByTagName("*"):
            for k, v in n.attributes.items():
                if k in ("r:id", "r:dm") and n.tagName in ("c:chart", "d:relIds", "o:OLEObject"):
                    if v not in to or to[v] not in z.namelist():
                        say(path, n.tagName, v, "leads nowhere")
                        continue
                    if f'"/{to[v]}"' not in types:
                        say(path, to[v], "isn't said what it is")
                    led.setdefault(n.tagName, []).append((to[v], z.read(to[v])))
        for part, data in led.get("c:chart", []):
            d, b = part.rsplit("/", 1)
            more = dom.parseString(z.read(f"{d}/_rels/{b}.rels")).getElementsByTagName("Relationship")
            led["book"] = [z.read(f"{d}/{e.getAttribute('Target')}") for e in more if not e.getAttribute("TargetMode")]
            led["out"] = [e.getAttribute("Target") for e in more if e.getAttribute("TargetMode")]
        for part, data in led.get("d:relIds", []):
            i = data.split(b'relId="')[1].split(b'"')[0].decode()
            led["drawn"] = [z.read(to[i])] if i in to else say(path, "the diagram's data names", i, "which isn't there") or []
        return text, led


kept_docx("kept.docx", f'<w:p>{word("one ")}{of("c", "rId10")}{word(" two ")}{eq}{word(" three")}</w:p><w:p>{of("d", "rId11")}{ole}</w:p>')
out = run("kept.docx", "kept2.docx")
want("a chart and an equation", out, "one  two (a+1)/b² < √x three", "kept 4, charts and equations all there, as an .odt lost")
if run("kept2.docx", "kept3.docx") != out:
    say("a chart and an equation: another document once it's saved")
for f in ("kept2.docx", "kept3.docx"):
    sound(f)
    text, led = there(f)
    if [d for _, d in led.get("c:chart", [])] != [chart] or led.get("book") != [book] or led.get("out") != ["https://example.com/?a=1&b=2"]:
        say(f, "its chart isn't as it was:", led)
    if led.get("drawn") != [drawn] or [d for _, d in led.get("o:OLEObject", [])] != [inside]:
        say(f, "its diagram, or its object, isn't as it was:", led)
    if text.count("<m:oMath") != 1 or "<m:t> &lt; </m:t>" not in text or not text.index("one ") < text.index("<c:chart") < text.index(" two ") < text.index("<m:oMath") < text.index(" three"):
        say(f, "what's kept isn't where it was")
run("kept.docx", "kept.odt")
run("kept.docx", "kept.rtf")
run("kept.docx", "kept.txt")
sound("kept.odt")
for f in ("kept.odt", "kept.rtf"):
    want("an equation in " + f, run(f), "one  two (a+1)/b² < √x three", "kept 0")
want("an equation as text", open("kept.txt", encoding="utf-8").read(), "(a+1)/b² < √x")
# (a part that isn't there: said to be lost, the rest as it is; and in a deleted change, in a box, in a cell)
kept_docx("gone.docx", f'<w:p>{word("one")}{of("c", "rId99")}{of("c", "rId98")}{word("two")}</w:p><w:tbl><w:tr><w:tc><w:p>{of("c", "rId10")}<w:del w:author="a" w:date="2026-01-01T00:00:00Z">{eq}</w:del></w:p></w:tc></w:tr></w:tbl><w:p/>')
want("a chart that isn't there", run("gone.docx", "gone2.docx"), "onetwo", "kept 2, charts and equations lost")
sound("gone2.docx")
there("gone2.docx")
# (damaged: whatever comes of it, not a crash; and what's saved is sound)
import random
rnd = random.Random(4)
with zipfile.ZipFile("kept.docx") as z:
    parts = {n: z.read(n) for n in z.namelist()}
for i in range(60):
    p = dict(parts)
    n = rnd.choice(["word/document.xml", "word/_rels/document.xml.rels", "word/charts/chart1.xml", "word/charts/_rels/chart1.xml.rels", "word/diagrams/data1.xml", "word/diagrams/drawing1.xml"])
    d = bytearray(p[n])
    for _ in range(rnd.randint(1, 4)):
        at = rnd.randrange(len(d))
        d[at:at + rnd.choice((1, 1, 5, 40))] = rnd.choice((b"", b"<", b'"', b"&#1;", b":", b"\xff", bytes(d[:60])))
    p[n] = bytes(d)
    with zipfile.ZipFile("bad.docx", "w") as z:
        for k, v in p.items():
            z.writestr(k, v)
    r = subprocess.run([prog, "bad.docx", "bad2.docx"], capture_output=True, timeout=60)
    if r.returncode not in (0, 1) or b"ERROR: Addr" in r.stderr or b"runtime error" in r.stderr:
        say("damaged", i, n, r.returncode, r.stderr[:300])
    elif r.returncode == 0:
        sound("bad2.docx", False)

sys.exit(bad)
