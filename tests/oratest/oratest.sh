#!/bin/bash
# common/ora.c checked (oratest.c): built with the address and undefined-behaviour sanitizers against comp.c and
# ora.c; pictures saved and loaded back exactly; the files checked by Python as zips and as OpenRaster (mimetype
# first and stored, stack.xml well formed, every PNG there and readable, the flattened picture right, the
# thumbnail at most 256 pixels); then damaged, cut-short and made-up files loaded, which must not crash or upset
# the sanitizers. One line per problem; nothing (exit 0) when all is well.
#   oratest.sh [REPO]
T=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$T")")}
W=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}
D=$W/oratest-files
EXE=$W/oratest
rm -rf $D && mkdir -p $D/fuzz
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
   -pthread -I"$R/common" $(pkg-config --cflags libpng) -o $EXE "$T/oratest.c" "$R/common/comp.c" "$R/common/ora.c" \
   $(pkg-config --libs libpng) -lz -lm 2>$W/oratest-build.log || { echo "oratest didn't build (see $W/oratest-build.log)"; exit 1; }
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:exitcode=99 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
status=0
$EXE make $D > $W/oratest-make.log 2>&1 || status=1
[ -s $W/oratest-make.log ] && { cat $W/oratest-make.log; status=1; }

python3 -P - "$D" <<'E' || status=1
import io, os, sys, struct, zipfile, xml.etree.ElementTree as ET
d = sys.argv[1]
bad = 0
def fail(m):
    global bad
    print(m); bad = 1
try:
    from PIL import Image
except ImportError:
    Image = None
NS = "urn:x-deskpad:openraster:1"
for name in ("a", "big", "modes", "none"):
    path = os.path.join(d, name + ".ora")
    raw = open(path, "rb").read()
    # the first entry by hand: "mimetype" at the very start, stored, nothing extra, its text at byte 38
    sig, ver, flags, method = struct.unpack("<IHHH", raw[:10])
    nlen, xlen = struct.unpack("<HH", raw[26:30])
    if sig != 0x04034b50 or raw[30:30 + nlen] != b"mimetype" or method != 0 or xlen != 0 or raw[38:54] != b"image/openraster":
        fail(f"{name}: mimetype isn't the first entry, stored, at byte 38")
    try:
        z = zipfile.ZipFile(path)
    except Exception as e:
        fail(f"{name}: not a zip Python can read: {e}"); continue
    if z.testzip() is not None:
        fail(f"{name}: {z.testzip()} has a bad CRC")
    infos = z.infolist()
    if infos[0].filename != "mimetype" or infos[0].compress_type != zipfile.ZIP_STORED:
        fail(f"{name}: the directory doesn't list mimetype first, stored")
    names = set(z.namelist())
    for need in ("stack.xml", "mergedimage.png", "Thumbnails/thumbnail.png"):
        if need not in names:
            fail(f"{name}: no {need}")
    try:
        root = ET.fromstring(z.read("stack.xml"))
    except Exception as e:
        fail(f"{name}: stack.xml isn't well-formed XML: {e}"); continue
    if root.tag != "image" or root.get("version") is None:
        fail(f"{name}: stack.xml's root isn't <image version=...>")
    w, h = int(root.get("w")), int(root.get("h"))
    stack = root.find("stack")
    layers = stack.findall("layer") if stack is not None else []
    want = open(os.path.join(d, name + ".names"), encoding="utf-8").read().split("\n")[:-1]
    got = [l.get("name") for l in layers]
    if got != want:
        fail(f"{name}: layers listed {got}, not top first as {want}")
    for l in layers:
        src = l.get("src")
        if src not in names:
            fail(f"{name}: {src} isn't in the zip"); continue
        op = l.get("composite-op")
        if not (op.startswith("svg:") or op.startswith("deskpad:")):
            fail(f"{name}: composite-op {op}")
        if l.get("visibility") not in ("visible", "hidden"):
            fail(f"{name}: visibility {l.get('visibility')}")
        if not 0 <= float(l.get("opacity")) <= 1:
            fail(f"{name}: opacity {l.get('opacity')}")
        if Image:
            im = Image.open(io.BytesIO(z.read(src)))
            x, y = int(l.get("x")), int(l.get("y"))
            if im.mode != "RGBA" or x < 0 or y < 0 or x + im.width > w or y + im.height > h:
                fail(f"{name}: {src} is {im.mode} {im.width}x{im.height} at {x},{y}, not RGBA inside {w}x{h}")
            if l.get("{%s}kind" % NS) == "adjust" and (im.width, im.height) != (1, 1):
                fail(f"{name}: the adjustment layer's src isn't one pixel")
            ms = l.get("{%s}mask" % NS)
            if ms:
                m = Image.open(io.BytesIO(z.read(ms)))
                if m.mode != "L":
                    fail(f"{name}: mask {ms} is {m.mode}, not grey")
    if Image:
        merged = Image.open(io.BytesIO(z.read("mergedimage.png")))
        if merged.size != (w, h) or merged.mode != "RGBA":
            fail(f"{name}: mergedimage.png is {merged.mode} {merged.size}, not RGBA {w}x{h}")
        elif merged.tobytes() != open(os.path.join(d, name + ".flat"), "rb").read():
            fail(f"{name}: mergedimage.png isn't the picture flattened")
        th = Image.open(io.BytesIO(z.read("Thumbnails/thumbnail.png")))
        if max(th.size) > 256 or (max(w, h) <= 256 and th.size != (w, h)) or (max(w, h) > 256 and max(th.size) != 256):
            fail(f"{name}: thumbnail is {th.size} for {w}x{h}")
    if os.system(f"command -v unzip >/dev/null && ! unzip -tq '{path}' >/dev/null 2>&1") == 0:
        fail(f"{name}: unzip -t finds fault with it")
sys.exit(bad)
E

# files as other programs write them: groups, offsets past the picture's edges, palette and 16-bit PNGs, ops we
# haven't. Loaded, and each layer's settings and pixels compared with what Python expects
python3 -P - "$D" "$EXE" <<'E' || status=1
import io, os, random, struct, subprocess, sys, zipfile
from PIL import Image
d, exe = sys.argv[1], sys.argv[2]
random.seed(3)
bad = 0
def fail(m):
    global bad
    print(m); bad = 1
def png(im):
    b = io.BytesIO(); im.save(b, "PNG"); return b.getvalue()
def noise(w, h):
    return Image.frombytes("RGBA", (w, h), bytes(random.choice((0, 255, random.randrange(256))) if i % 4 == 3 else random.randrange(256)
                                                 for i in range(w * h * 4)))
def premul(r, g, b, a):
    if a == 0: return 0
    if a == 255: return 0xff000000 | r << 16 | g << 8 | b
    f = lambda c: (c * a + 127) // 255
    return a << 24 | f(r) << 16 | f(g) << 8 | f(b)
for cw, ch in ((100, 80), (128, 64)):
    a = noise(130, 100)
    b = noise(20, 10)
    c = Image.new("P", (16, 16)); c.putpalette([random.randrange(256) for _ in range(768)])
    c.putdata([random.randrange(256) for _ in range(256)]); c.info["transparency"] = 5
    cpng = png(c); c_rgba = Image.open(io.BytesIO(cpng)).convert("RGBA")
    g = Image.new("I;16", (12, 9)); g.putdata([random.randrange(65536) for _ in range(108)])
    stack = f"""<?xml version='1.0' encoding='UTF-8'?>
<!-- as another program might -->
<image version="0.0.3" w="{cw}" h="{ch}"><stack>
<layer name="top &amp; &#233;" src="data/a.png" x="-10" y="-7" composite-op="svg:plus" opacity="0.5" selected="true"/>
<stack name="group" visibility="hidden" opacity="0.50"><layer name='in group' src='data/b.png' x='3' y='4' opacity='0.5' composite-op='svg:multiply'/></stack>
<layer name="pal" src="data/c.png" composite-op="krita:weird" visibility="visible"/>
<layer name="gray16" src="data/d.png" x="{cw - 6}" y="{ch - 4}" opacity="1"/>
</stack></image>"""
    path = os.path.join(d, f"foreign{cw}.ora")
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("mimetype", "image/openraster", compress_type=zipfile.ZIP_STORED)
        z.writestr("stack.xml", stack, compress_type=zipfile.ZIP_DEFLATED)
        for nm, data in (("a", png(a)), ("b", png(b)), ("c", cpng), ("d", png(g))):
            z.writestr(f"data/{nm}.png", data, compress_type=zipfile.ZIP_DEFLATED)
    out = os.path.join(d, f"dump{cw}")
    r = subprocess.run([exe, "dump", path, out], capture_output=True, text=True)
    if r.returncode or r.stdout or r.stderr:
        fail(f"foreign{cw}: {r.stdout}{r.stderr}"); continue
    lines = open(out + ".txt", encoding="utf-8").read().split("\n")
    if lines[0] != f"{cw} {ch} 4":
        fail(f"foreign{cw}: {lines[0]}"); continue
    # (bottom first: name, visible, opacity, fill, blend, clip, kind, mask)
    want = [["gray16", "1", "255", "255", "0", "0", "0", "0"], ["pal", "1", "255", "255", "0", "0", "0", "0"],
            ["in group", "0", "64", "255", "3", "0", "0", "0"], ["top & é", "1", "128", "255", "10", "0", "0", "0"]]
    for i in range(4):
        got = lines[1 + i].split("\t")
        if got != want[i]:
            fail(f"foreign{cw}: layer {i} is {got}, not {want[i]}")
        px = struct.unpack(f"<{cw * ch}I", open(f"{out}.{i}.raw", "rb").read())
        src, ox, oy = [(None, cw - 6, ch - 4), (c_rgba, 0, 0), (b, 3, 4), (a, -10, -7)][i]
        wrong = None
        for y in range(ch):
            for x in range(cw):
                v = px[y * cw + x]
                if src is None:   # (16-bit grey: only where it is, and opaque)
                    e = 255 if (x >= cw - 6 and y >= ch - 4) else 0
                    v >>= 24
                else:
                    sx, sy = x - ox, y - oy
                    e = premul(*src.getpixel((sx, sy))) if 0 <= sx < src.width and 0 <= sy < src.height else 0
                if v != e and wrong is None:
                    wrong = f"foreign{cw}: layer {i} at {x},{y}: {v:08x}, not {e:08x}"
        if wrong:
            fail(wrong)
sys.exit(bad)
E

# the damaged and made-up files
python3 -P - "$D" <<'E' || status=1
import os, random, struct, sys, zipfile, zlib, io
d = sys.argv[1]; out = os.path.join(d, "fuzz")
random.seed(7)
src = open(os.path.join(d, "a.ora"), "rb").read()
n = 0
def put(data):
    global n
    open(os.path.join(out, "f%05d.ora" % n), "wb").write(data); n += 1
# cut short, at many places
for cut in sorted(set([0, 1, 4, 21, 22, 29, 30, 37, 38, 54, 100] + [random.randrange(len(src)) for _ in range(150)] + [len(src) - k for k in range(1, 70)])):
    put(src[:cut])
# bytes changed, here and there
for _ in range(250):
    b = bytearray(src)
    for _ in range(random.choice((1, 2, 8, 50))):
        b[random.randrange(len(b))] = random.randrange(256)
    put(bytes(b))
# the end of the directory and the directory itself changed (CRCs still right where the data is)
eocd = src.rfind(b"PK\x05\x06")
cd = struct.unpack("<I", src[eocd + 16:eocd + 20])[0]
for _ in range(200):
    b = bytearray(src)
    lo = random.choice((cd, eocd, cd))
    for _ in range(random.choice((1, 3))):
        i = random.randrange(lo, len(b))
        b[i] = random.choice((0, 0xff, 0x7f, 0x80, random.randrange(256)))
    put(bytes(b))
for patch in ((10, b"\xff\xff"), (12, b"\xff\xff\xff\xff"), (16, b"\xff\xff\xff\xff"), (16, b"\x00\x00\x00\x00"), (4, b"\x01\x00"), (20, b"\xff\xff")):
    b = bytearray(src); b[eocd + patch[0]:eocd + patch[0] + len(patch[1])] = patch[1]; put(bytes(b))
# the entries rewritten with valid CRCs: a changed stack.xml or changed PNGs reach the parsers
z = zipfile.ZipFile(io.BytesIO(src))
entries = [(i.filename, z.read(i.filename)) for i in z.infolist()]
def rezip(ents, method=zipfile.ZIP_DEFLATED):
    bio = io.BytesIO()
    with zipfile.ZipFile(bio, "w") as o:
        for name, data in ents:
            o.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_STORED if name == "mimetype" else method)
    return bio.getvalue()
stack = dict(entries)["stack.xml"]
def with_stack(x):
    return rezip([(nm, x if nm == "stack.xml" else data) for nm, data in entries])
for _ in range(250):
    x = bytearray(stack)
    k = random.random()
    if k < 0.4:
        for _ in range(random.choice((1, 4, 20))):
            x[random.randrange(len(x))] = random.choice(b"<>/\"'=&;# x0123456789-.e\x00\xff" + bytes([random.randrange(256)]))
    elif k < 0.7:
        i = random.randrange(len(x)); x = x[:i]
    else:
        i, j = sorted(random.randrange(len(x)) for _ in range(2)); x = x[:i] + x[j:]
    put(with_stack(bytes(x)))
s = stack.decode()
made = [
    s.replace('w="300"', 'w="40000"'), s.replace('w="300"', 'w="0"'), s.replace('w="300"', 'w="-5"'),
    s.replace('h="200"', 'h="99999999999999999999"'), s.replace('x="0"', 'x="-2147483648"'), s.replace('x="0"', 'x="2147483647"'),
    s.replace('y="0"', 'y="99999999999"'), s.replace('opacity="1.0000"', 'opacity="1e999"'), s.replace('opacity="1.0000"', 'opacity="-1"'),
    s.replace('opacity="1.0000"', 'opacity="nan"'), s.replace('opacity="1.0000"', 'opacity="0.5e-99999"'),
    s.replace("<stack>", "<stack>" + "<stack>" * 100) , s.replace("<stack>", "<stack>" + "<stack>" * 63) + "</stack>" * 63,
    s.replace('src="data/layer0.png"', ''), s.replace('src="data/layer0.png"', 'src="data/nothere.png"'),
    s.replace('src="data/layer0.png"', 'src="stack.xml"'), s.replace('src="data/layer0.png"', 'src="mimetype"'),
    s.replace('src="data/layer0.png"', 'src="data/layer0.png" src="data/layer1.png"'),
    s.replace('name="Background"', 'name="' + "&#x10FFFF;&#xD800;&#0;&#99999999999;&amp&;&#x;&#;&bogus;" * 30 + '"'),
    s.replace('name="Background"', 'name="' + "é" * 400 + '"'),
    s.replace('deskpad:lut="', 'deskpad:lut="zz'), s.replace('deskpad:mask-default="0"', 'deskpad:mask-default="9999"'),
    s.replace('deskpad:mask="data/mask3.png"', 'deskpad:mask="data/layer3.png"'),
    s.replace('deskpad:mask="data/mask3.png"', 'deskpad:mask="data/nothere.png"'),
    s.replace('deskpad:mask-x="0"', 'deskpad:mask-x="-1000000000"'),
    s.replace("<image", "<!-- unclosed comment <image"), s.replace("<image", "<![CDATA[ <image"), s.replace("?>", ""),
    '<image w="10" h="10"><stack>' + '<layer src="data/layer0.png"/>' * 5000 + "</stack></image>",
    '<image w="10" h="10"><stack><layer src="data/layer0.png" ' + 'a="b" ' * 1000 + "/></stack></image>",
    '<image w="10" h="10"><layer src="data/layer0.png"/></image>', '<layer src="data/layer0.png"/>', "", "<", "<image", '<image w="1" h="1"',
    '<image w="1" h="1"><stack><layer src=data/layer0.png/></stack></image>', '<image w="1" h="1"><stack></stack></stack></stack></image>',
    '<image w="32768" h="32768"><stack><layer src="data/layer0.png" x="32700" y="32700"/></stack></image>',
]
for m in made:
    put(with_stack(m.encode("utf-8", "surrogatepass")))
# changed PNGs, with right CRCs in the zip
pngs = [nm for nm, _ in entries if nm.endswith(".png")]
def png_chunk(t, data):
    return struct.pack(">I", len(data)) + t + data + struct.pack(">I", zlib.crc32(t + data) & 0xffffffff)
def tiny_png(w, h, color=6, depth=8, idat=None):
    raw = idat if idat is not None else zlib.compress(b"\x00" * 64)
    return b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, color, 0, 0, 0)) + png_chunk(b"IDAT", raw) + png_chunk(b"IEND", b"")
bomb = zlib.compress(b"\x00" * (20 << 20), 9)
specials = [tiny_png(32768, 32768), tiny_png(100000, 1), tiny_png(0, 5), tiny_png(32768, 8193, idat=bomb), tiny_png(5000, 5000, idat=bomb),
            tiny_png(10, 10, color=3), tiny_png(10, 10, color=0, depth=16), tiny_png(10, 10, color=2, depth=1), b"", b"\x89PNG", b"not a png"]
for _ in range(200):
    victim = random.choice(pngs)
    data = bytearray(dict(entries)[victim])
    if random.random() < 0.3:
        data = bytearray(random.choice(specials))
    else:
        for _ in range(random.choice((1, 3, 10))):
            data[random.randrange(len(data))] = random.randrange(256)
        if random.random() < 0.3:
            data = data[:random.randrange(len(data))]
    put(rezip([(nm, bytes(data) if nm == victim else dt) for nm, dt in entries]))
for sp in specials:
    put(rezip([(nm, sp if nm == "data/layer0.png" else dt) for nm, dt in entries]))
    put(rezip([(nm, sp if nm == "data/mask3.png" else dt) for nm, dt in entries]))
# other ways of storing: an unknown method, encryption's flag, sizes that lie, no mimetype, another mimetype
def lie(raw, field, value, only=(b"stack.xml", b"data/layer0.png")):
    b = bytearray(raw); e = b.rfind(b"PK\x05\x06"); c = struct.unpack("<I", b[e + 16:e + 20])[0]
    p = c
    while b[p:p + 4] == b"PK\x01\x02":
        nl, xl, cl = struct.unpack("<HHH", b[p + 28:p + 34])
        name = bytes(b[p + 46:p + 46 + nl])
        if name in only:
            b[p + field:p + field + len(value)] = value
        p += 46 + nl + xl + cl
    return bytes(b)
# a stored entry whose sizes (both) say more than the file holds, and ones whose data starts near the end
for nm in (b"data/layer0.png", b"data/layer10.png", b"data/mask3.png"):
    put(lie(lie(src, 20, b"\x00\x00\x00\x01", (nm,)), 24, b"\x00\x00\x00\x01", (nm,)))
put(lie(src, 42, struct.pack("<I", len(src) - 40)))
put(lie(src, 42, struct.pack("<I", len(src) - 20)))
for field, value in ((10, b"\x0c\x00"), (8, b"\x01\x00"), (20, b"\xff\xff\xff\x7f"), (24, b"\xff\xff\xff\x7f"), (24, b"\x00\x00\x00\x40"),
                     (24, b"\x01\x00\x00\x00"), (42, b"\xff\xff\xff\x7f"), (20, b"\x00\x00\x00\x00"), (16, b"\x00\x00\x00\x00")):
    put(lie(src, field, value))
put(rezip([(nm, dt) for nm, dt in entries if nm != "mimetype"]))
put(rezip([(nm, b"image/png" if nm == "mimetype" else dt) for nm, dt in entries]))
put(rezip([(nm, dt) for nm, dt in entries if nm != "stack.xml"]))
put(rezip(entries, zipfile.ZIP_STORED))
put(b"PK\x05\x06" + b"\x00" * 18)
put(b"PK\x05\x06" + b"\x00" * 6 + b"\xff\xff\xff\xff\xff\xff\xff\xff" + b"\x00" * 4)
put(src + b"trailing junk" * 10)
put(b"junk before" * 10 + src)
E

# (in batches, so one crash names its file)
ls $D/fuzz/*.ora | xargs -n 40 bash -c '
	out=$('"$EXE"' load "$@" 2>&1); rc=$?
	if [ $rc -ne 0 ] || [ -n "$out" ]; then
		echo "loading damaged files: exit $rc on one of $1 .. ${@: -1}"; echo "$out" | head -30; exit 255
	fi' bash || status=1
# (each loaded file's leaks too: the make step ran with leak detection on)
exit $status
