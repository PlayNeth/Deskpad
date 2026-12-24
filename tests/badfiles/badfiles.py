#!/usr/bin/env python3
"""badfiles.py PROGRAMS DIR: files that brought a program down once, or could have, each opened in the sanitized build: its window
comes, it's still there a while after, and the sanitizers have nothing to say. Prints problems only."""
import os, subprocess, sys, time, zipfile

PROGS, DIR = sys.argv[1:3]
OD = ' '.join('xmlns:%s="urn:oasis:names:tc:opendocument:xmlns:%s:1.0"' % p for p in
              (('office', 'office'), ('text', 'text'), ('table', 'table'), ('style', 'style'), ('draw', 'drawing'), ('svg', 'svg-compatible')))


def ooxml(name, main, kind, body, more=()):
    with zipfile.ZipFile(DIR + '/' + name, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                   '<Default Extension="xml" ContentType="application/xml"/><Override PartName="/%s" ContentType="application/vnd.openxmlformats-officedocument.%s.main+xml"/></Types>' % (main, kind))
        z.writestr('_rels/.rels', '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" '
                   'Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="%s"/></Relationships>' % main)
        z.writestr(main, body)
        for n, b in more:
            z.writestr(n, b)
    return name


def odf(name, kind, body):
    with zipfile.ZipFile(DIR + '/' + name, 'w') as z:
        z.writestr('mimetype', 'application/vnd.oasis.opendocument.' + kind)
        z.writestr('META-INF/manifest.xml', '<manifest:manifest xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0"><manifest:file-entry manifest:full-path="/" '
                   'manifest:media-type="application/vnd.oasis.opendocument.%s"/><manifest:file-entry manifest:full-path="content.xml" manifest:media-type="text/xml"/></manifest:manifest>' % kind)
        z.writestr('content.xml', '<office:document-content %s office:version="1.2"><office:body><office:%s>%s</office:%s></office:body></office:document-content>' % (OD, kind, body, kind))
    return name


def docx(name, body):
    return ooxml(name, 'word/document.xml', 'wordprocessingml.document', '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" '
                 'xmlns:v="urn:schemas-microsoft-com:vml" xmlns:o="urn:schemas-microsoft-com:office:office"><w:body>%s</w:body></w:document>' % body)


para = '<w:p><w:r><w:t>Some words after it, and more of them.</w:t></w:r></w:p>'
mark = ('<w:p><w:r><w:pict><v:shape type="#_x0000_t136" style="position:absolute;width:400pt;height:100pt;rotation:315" fillcolor="silver" stroked="f">'
        '<v:textpath style="font-family:&quot;Calibri&quot;;font-size:1pt" string="DRAFT"/></v:shape></w:pict></w:r></w:p>')
deep = '<text:p>in it</text:p>'
for _ in range(14):
    deep = '<text:list><text:list-item>%s</text:list-item><text:list-item><text:p>after</text:p></text:list-item></text:list>' % deep
P = 'xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
star = ('<p:sld %s><p:cSld><p:spTree><p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/><p:sp><p:nvSpPr><p:cNvPr id="2" name="s"/><p:cNvSpPr/><p:nvPr/></p:nvSpPr>'
        '<p:spPr><a:xfrm><a:off x="900000" y="900000"/><a:ext cx="3000000" cy="3000000"/></a:xfrm><a:prstGeom prst="star99999999"><a:avLst/></a:prstGeom><a:solidFill><a:srgbClr val="FF0000"/></a:solidFill></p:spPr>'
        '</p:sp></p:spTree></p:cSld></p:sld>' % P)

FILES = [
    ('write', docx('watermark.docx', (mark + para) * 12)),   # (a watermark's words moved the document's own from under the reader)
    ('write', docx('height.docx', '<w:tbl><w:trHeight w:val="400"/><w:tr><w:tc>%s</w:tc></w:tr></w:tbl>' % para + para)),   # (a row's height before any row)
    ('write', odf('nothing.odt', 'text', '<text:p>a<draw:frame svg:width="5cm" svg:height="3cm"><draw:text-box><text:list/></draw:text-box></draw:frame></text:p>')),   # (a box with a list with nothing in it)
    ('write', odf('deep.odt', 'text', deep + '<text:p>out</text:p>' + deep)),
    ('sheet', odf('spans.ods', 'spreadsheet', '<table:table table:name="A"><table:table-row><table:table-cell table:number-rows-spanned="99999999999" table:number-columns-spanned="2" office:value-type="float" '
                  'office:value="1"><text:p>1</text:p></table:table-cell></table:table-row><table:table-row><table:table-cell table:number-rows-spanned="2147483647" office:value-type="float" office:value="2"/></table:table-row></table:table>')),
    ('show', ooxml('star.pptx', 'ppt/presentation.xml', 'presentationml.presentation', '<p:presentation %s><p:sldIdLst><p:sldId id="256" r:id="rId1"/></p:sldIdLst><p:sldSz cx="9144000" cy="6858000"/></p:presentation>' % P,
                   [('ppt/slides/slide1.xml', star), ('ppt/_rels/presentation.xml.rels', '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" '
                     'Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide" Target="slides/slide1.xml"/></Relationships>')])),
    ('notepad', 'odd.txt'),   # (UTF-16 with half a character at its end)
]
with open(DIR + '/odd.txt', 'wb') as f:
    f.write(b'\xff\xfe' + 'half'.encode('utf-16-le') + b'x')

for prog, name in FILES:
    log = DIR + '/' + name + '.log'
    p = subprocess.Popen([PROGS + '/deskpad-' + prog, DIR + '/' + name], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=open(log, 'wb'), cwd=DIR,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:max_allocation_size_mb=1500', UBSAN_OPTIONS='print_stacktrace=1'))
    seen, t = 0, time.time() + 40
    while time.time() < t and p.poll() is None and not seen:
        seen = subprocess.run(['xdotool', 'search', '--onlyvisible', '--pid', str(p.pid)], capture_output=True).stdout.strip() != b''
        time.sleep(0.2)
    if seen:
        time.sleep(3)
    if p.poll() is not None:
        print('%s: %s ended (%d)' % (name, prog, p.returncode))
    elif not seen:
        print('%s: %s has no window' % (name, prog))
    p.kill(), p.wait()
    for l in open(log, errors='replace'):
        if 'ERROR: AddressSanitizer' in l or 'runtime error' in l:
            print('%s: %s' % (name, l.strip()[:200]))
