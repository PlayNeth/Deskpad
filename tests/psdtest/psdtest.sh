#!/bin/bash
# Photoshop files (common/psd.c) checked: psdtest.c built with ASan and UBSan against psd.c and comp.c, then
#  (1) a picture of many layers saved and read back, compared exactly (psdtest roundtrip);
#  (2) that file read by psd-tools, an independent reader: layers, names, blend modes, opacity, fill, visibility,
#      clipping, masks, each layer's pixels, and the composite within 2;
#  (3) files written by psd-tools (8-bit with groups, masks and each compression; 16-bit with ZIP and prediction;
#      grayscale; a layerless one with transparency) and one made here byte by byte (adjustment layers, a group,
#      a name with no Unicode copy, raw data, a layer partly off the canvas) read by psd_load and compared;
#  (4) damaged copies of each (cut short, bytes changed, lengths made huge) read: no crash, no ASan report;
#  (5) things that aren't Photoshop files refused with a message.
# One line per problem; nothing (exit 0) when all is well.
#   psdtest.sh [REPO] [FUZZ_ITERATIONS]
T=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$T")")}
N=${2:-1500}
W=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}
D=$W/psdtest-files
rm -rf $D && mkdir -p $D
EXE=$W/psdtest-bin
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -pthread -I"$R/common" \
   -o $EXE "$T/psdtest.c" "$R/common/psd.c" "$R/common/comp.c" -lz -lm 2>$W/psdtest-build.log \
   || { echo "psdtest didn't build (see $W/psdtest-build.log)"; exit 1; }
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:exitcode=99 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98
fail=0
run() {   # (a run of psdtest: its own problems printed; a sanitizer's report, or a crash, too)
	"$EXE" "$@" > $D/out.txt 2> $D/err.txt
	local e=$?
	cat $D/out.txt
	if [ $e -ge 90 ] || [ $e -gt 1 ] || grep -q "runtime error\|ERROR: AddressSanitizer\|LeakSanitizer" $D/err.txt; then
		echo "psdtest $1 $2: exit $e"; grep -m5 "runtime error\|ERROR\|SUMMARY\|#[0-9] " $D/err.txt | head -12; fail=1
	elif [ $e -ne 0 ]; then fail=1; fi
}
run roundtrip $D
run bad
python3 -P - "$D" "$EXE" <<'E' || fail=1
import os, struct, subprocess, sys, zlib, warnings
import numpy as np
from PIL import Image
warnings.filterwarnings("ignore")
import logging; logging.disable(logging.CRITICAL)
from psd_tools import PSDImage
from psd_tools.constants import Compression, BlendMode

d, exe = sys.argv[1], sys.argv[2]
KEYS = ["norm", "diss", "dark", "mul ", "idiv", "lbrn", "dkCl", "lite", "scrn", "div ", "lddg", "lgCl", "over", "sLit",
        "hLit", "vLit", "lLit", "pLit", "hMix", "diff", "smud", "fsub", "fdiv", "hue ", "sat ", "colr", "lum "]
bad = 0
def problem(*a):
    global bad
    bad += 1
    print(*a)

def read_dump(prefix):
    lines = open(prefix + ".txt", encoding="utf-8").read().split("\n")
    w, h, n = map(int, lines[0].split())
    layers = []
    for i in range(n):
        f = lines[1 + i].split("\t")
        L = dict(kind=f[0], name=f[1], blend=int(f[2]), opacity=int(f[3]), fill=int(f[4]), visible=int(f[5]),
                 clip=int(f[6]), mask=int(f[7]), mdef=int(f[8]), mon=int(f[9]), lock=int(f[10]), index=i)
        L["px"] = np.fromfile(f"{prefix}.L{i}", np.uint8).reshape(h, w, 4).astype(int)
        if L["mask"]:
            L["m"] = np.fromfile(f"{prefix}.M{i}", np.uint8).reshape(h, w).astype(int)
        layers.append(L)
    flat = np.fromfile(prefix + ".flat", np.uint8).reshape(h, w, 4).astype(int)
    return w, h, layers, flat

def premul(a):   # (RGBA ints, as comp.c premultiplies)
    out = a.copy()
    for c in range(3):
        out[..., c] = (a[..., c] * a[..., 3] + 127) // 255
    return out

def canvas_layer(layer, w, h, img=None):
    """a psd-tools layer's RGBA over the canvas (transparent elsewhere)"""
    out = np.zeros((h, w, 4), int)
    im = img if img is not None else layer.topil()
    if im is None:
        return out
    im = np.asarray(im.convert("RGBA")).astype(int)
    x0, y0 = layer.left, layer.top
    for yy in range(im.shape[0]):
        y = y0 + yy
        if 0 <= y < h:
            xs = slice(max(0, x0), min(w, x0 + im.shape[1]))
            if xs.start < xs.stop:
                out[y, xs] = im[yy, xs.start - x0:xs.stop - x0]
    return out

def canvas_mask(layer, w, h):
    m = layer.mask
    out = np.full((h, w), m.background_color, int)
    im = m.topil()
    if im is not None:
        im = np.asarray(im.convert("L")).astype(int)
        for yy in range(im.shape[0]):
            y = m.top + yy
            if 0 <= y < h:
                xs = slice(max(0, m.left), min(w, m.left + im.shape[1]))
                if xs.start < xs.stop:
                    out[y, xs] = im[yy, xs.start - m.left:xs.stop - m.left]
    return out

def check_layers(tag, w, h, ours, theirs, tol=0):
    """ours: our dump's layers; theirs: (psd-tools layer, effective visible, effective opacity, expected pixels or None)"""
    if len(ours) != len(theirs):
        problem(f"{tag}: {len(ours)} layers read, psd-tools has {len(theirs)}: {[o['name'] for o in ours]} / {[t[0].name for t in theirs]}")
        return
    for o, (t, vis, op, exp) in zip(ours, theirs):
        name = t.name
        key = t.blend_mode.value.decode("latin-1")
        want = dict(name=name, blend=KEYS.index(key) if key in KEYS else 0, opacity=op, fill=t.fill_opacity,
                    visible=int(vis), clip=int(t.clipping), mask=int(t.has_mask()))
        for k, v in want.items():
            if o[k] != v:
                problem(f"{tag}: layer '{name}': {k} {o[k]!r}, psd-tools says {v!r}")
        if t.has_mask() and o["mask"]:
            if o["mdef"] != t.mask.background_color or o["mon"] != int(not t.mask.disabled):
                problem(f"{tag}: layer '{name}': mask default/on {o['mdef']}/{o['mon']}, psd-tools {t.mask.background_color}/{int(not t.mask.disabled)}")
            m = canvas_mask(t, w, h)
            if (np.abs(m - o["m"]) > tol).any():
                problem(f"{tag}: layer '{name}': mask differs at {np.argwhere(np.abs(m - o['m']) > tol)[:3].tolist()}")
        exp = canvas_layer(t, w, h) if exp is None else exp
        a, b = premul(exp), premul(o["px"])
        diff = np.abs(a - b).max(axis=2)
        if (diff > tol).any():
            yx = np.argwhere(diff > tol)[0]
            problem(f"{tag}: layer '{name}': {int((diff > tol).sum())} pixels differ, first {yx.tolist()}: "
                    f"{exp[tuple(yx)].tolist()} vs ours {o['px'][tuple(yx)].tolist()}")

def flat_layers(psd):
    """psd-tools' layers as we flatten them: groups gone, a group's visibility and opacity passed down"""
    out = []
    def walk(group, vis, op):
        for layer in group:
            v = vis and layer.visible
            o = layer.opacity * op // 255
            if layer.is_group():
                walk(layer, v, o)
            else:
                out.append((layer, v, o, None))
    walk(psd, True, 255)
    return out

def load(path, prefix):
    r = subprocess.run([exe, "load", path, prefix], capture_output=True, text=True)
    if r.returncode or "runtime error" in r.stderr or "AddressSanitizer" in r.stderr:
        problem(f"psd_load {os.path.basename(path)}: exit {r.returncode}: {r.stdout.strip()} {r.stderr.strip()[:600]}")
        return None
    return read_dump(prefix)

# ---- (2) our file through psd-tools ----
w, h, layers, flat = read_dump(os.path.join(d, "rt"))
psd = PSDImage.open(os.path.join(d, "rt.psd"))
if (psd.width, psd.height, psd.depth, psd.channels) != (w, h, 8, 4):
    problem(f"rt.psd: psd-tools reads {psd.width}x{psd.height} depth {psd.depth} channels {psd.channels}")
saved = [L for L in layers if L["kind"] == "pixels"]
theirs = [(t, t.visible, t.opacity, None) for t in psd.descendants()]
check_layers("rt.psd", w, h, saved, theirs)
merged = np.asarray(psd.topil().convert("RGBA")).astype(int)
if (merged[..., 3] != flat[..., 3]).any():
    problem(f"rt.psd: composite's transparency differs at {np.argwhere(merged[..., 3] != flat[..., 3])[:3].tolist()}")
seen = flat[..., 3] > 0
cd = np.abs(merged[..., :3] - flat[..., :3]).max(axis=2)
if (cd[seen] > 2).any():
    problem(f"rt.psd: composite's colour differs by up to {cd[seen].max()} (at {np.argwhere((cd > 2) & seen)[:3].tolist()})")
if open(os.path.join(d, "rt2.psd"), "rb").read() != open(os.path.join(d, "rt3.psd"), "rb").read():
    problem("rt2.psd read and saved again isn't the same file")

# ---- (3) files psd-tools writes ----
rng = np.random.default_rng(7)
W, H = 120, 90
def rgba(w, h, holes=True):
    a = rng.integers(0, 256, (h, w, 4), dtype=np.uint8)
    a[..., 3] = rng.integers(30, 256, (h, w))
    if holes:
        a[::5, ::3, 3] = 0
    return Image.fromarray(a, "RGBA")

p = PSDImage.new("RGB", (W, H), depth=8)
base = p.create_pixel_layer(Image.fromarray(rng.integers(0, 256, (H, W, 3), dtype=np.uint8), "RGB"), name="Base",
                            compression=Compression.RAW)
half = p.create_pixel_layer(rgba(50, 40), name="Half multiply", top=20, left=30, compression=Compression.RLE,
                            opacity=128, blend_mode=BlendMode.MULTIPLY)
half.fill_opacity = 200
clip = p.create_pixel_layer(rgba(40, 30, False), name="Clipped zip", top=25, left=35, compression=Compression.ZIP,
                            blend_mode=BlendMode.SCREEN)
clip.clipping = True
g = p.create_group(name="Group", opacity=128)
g.create_pixel_layer(rgba(30, 30), name="Inside Ünïcode ß", top=50, left=60, compression=Compression.ZIP_WITH_PREDICTION,
                     opacity=200, blend_mode=BlendMode.DIFFERENCE)
inner = g.create_group(name="Inner hidden")
inner.visible = False
inner.create_pixel_layer(rgba(20, 20), name="In hidden", top=5, left=5, blend_mode=BlendMode.LINEAR_DODGE)
off = p.create_pixel_layer(rgba(40, 30), name="Off canvas", top=-10, left=100, blend_mode=BlendMode.HARD_MIX)
off.visible = False
mk = p.create_pixel_layer(Image.fromarray(rng.integers(0, 256, (60, 60, 3), dtype=np.uint8), "RGB"), name="Masked",
                          top=10, left=10, blend_mode=BlendMode.LUMINOSITY)
mk.create_mask(Image.fromarray(rng.integers(0, 256, (30, 40), dtype=np.uint8), "L"), top=20, left=15)
for i, mode in enumerate([BlendMode.DISSOLVE, BlendMode.COLOR_BURN, BlendMode.DARKER_COLOR, BlendMode.VIVID_LIGHT,
                          BlendMode.EXCLUSION, BlendMode.DIVIDE, BlendMode.HUE, BlendMode.SUBTRACT]):
    p.create_pixel_layer(rgba(8, 8), name=f"mode {mode.name}", top=80, left=i * 10, blend_mode=mode)
p.save(os.path.join(d, "gen8.psd"))
p = PSDImage.open(os.path.join(d, "gen8.psd"))
r = load(os.path.join(d, "gen8.psd"), os.path.join(d, "gen8"))
if r:
    check_layers("gen8.psd", r[0], r[1], r[2], flat_layers(p))

# 16 bits: ZIP with prediction, ZIP, RLE; brought down to 8
p = PSDImage.new("RGB", (W, H), depth=16)
arrays = []
for i, comp in enumerate([Compression.ZIP_WITH_PREDICTION, Compression.ZIP, Compression.RLE, Compression.RAW]):
    a = rng.integers(0, 65536, (30 + i, 40, 4), dtype=np.uint16)
    a[..., 3] = rng.integers(8000, 65536, (30 + i, 40))
    p.create_pixel_layer_from_array(a, name=f"deep {comp.name}", top=i * 15, left=i * 20, compression=comp)
    arrays.append((a, i * 15, i * 20))
p.save(os.path.join(d, "gen16.psd"))
p = PSDImage.open(os.path.join(d, "gen16.psd"))
r = load(os.path.join(d, "gen16.psd"), os.path.join(d, "gen16"))
if r:
    exp = []
    for (a, top, left), t in zip(arrays, p.descendants()):
        e = np.zeros((H, W, 4), int)
        a8 = (a.astype(np.int64) * 255 + 32767) // 65535
        hh, ww = min(H - top, a.shape[0]), min(W - left, a.shape[1])
        e[top:top + hh, left:left + ww] = a8[:hh, :ww]
        exp.append((t, t.visible, t.opacity, e))
    check_layers("gen16.psd", r[0], r[1], r[2], exp)

# grayscale with layers, and layerless grayscale
p = PSDImage.new("L", (W, H))
ga = rng.integers(0, 256, (40, 50), dtype=np.uint8)
p.create_pixel_layer(Image.fromarray(ga, "L"), name="gray layer", top=7, left=9)
p.save(os.path.join(d, "gray.psd"))
r = load(os.path.join(d, "gray.psd"), os.path.join(d, "gray"))
if r:
    e = np.zeros((H, W, 4), int)
    e[7:47, 9:59, 0] = e[7:47, 9:59, 1] = e[7:47, 9:59, 2] = ga
    e[7:47, 9:59, 3] = 255
    p = PSDImage.open(os.path.join(d, "gray.psd"))
    check_layers("gray.psd", r[0], r[1], r[2], [(t, t.visible, t.opacity, e) for t in p.descendants()])
gm = rng.integers(0, 256, (H, W), dtype=np.uint8)
PSDImage.frompil(Image.fromarray(gm, "L")).save(os.path.join(d, "graymerged.psd"))
r = load(os.path.join(d, "graymerged.psd"), os.path.join(d, "graymerged"))
if r:
    px = r[2][0]["px"] if len(r[2]) == 1 else None
    if px is None or (px[..., 0] != gm).any() or (px[..., 1] != gm).any() or (px[..., 3] != 255).any():
        problem("graymerged.psd: the picture didn't come back as one opaque gray layer")

# layerless RGBA (the composite stored over white)
ra = rng.integers(0, 256, (H, W, 4), dtype=np.uint8)
ra[:10, :, 3] = 0
ra[10:20, :, 3] = 255
PSDImage.fromarray(ra, mode="RGBA").save(os.path.join(d, "rgbamerged.psd"))
r = load(os.path.join(d, "rgbamerged.psd"), os.path.join(d, "rgbamerged"))
if r:
    p = PSDImage.open(os.path.join(d, "rgbamerged.psd"))
    want = np.asarray(p.topil().convert("RGBA")).astype(int)
    got = r[2][0]["px"] if len(r[2]) == 1 else None
    if got is None:
        problem("rgbamerged.psd: not one layer")
    else:
        if (got[..., 3] != want[..., 3]).any():
            problem("rgbamerged.psd: transparency differs from psd-tools'")
        dd = np.abs(premul(got) - premul(want)).max()
        if dd > 1:
            problem(f"rgbamerged.psd: colour differs from psd-tools' by {dd}")

# ---- made byte by byte: what psd-tools doesn't write ----
def be(fmt, *v): return struct.pack(">" + fmt, *v)
def pascal(b, pad=4):
    s = bytes([len(b)]) + b
    return s + b"\0" * ((-len(s)) % pad)
def block(key, data): return b"8BIM" + key + be("I", len(data)) + data
def layer(rect, chans, key=b"norm", opacity=255, clip=0, flags=0, name=b"", blocks=b"", mask=b""):
    """chans: [(id, bytes with compression)]"""
    rec = be("4i", *rect) + be("H", len(chans))
    for cid, data in chans:
        rec += be("hI", cid, len(data))
    extra = be("I", len(mask)) + mask + be("I", 0) + pascal(name) + blocks
    rec += b"8BIM" + key + bytes([opacity, clip, flags, 0]) + be("I", len(extra)) + extra
    return rec, b"".join(c[1] for c in chans)
def raw(arr): return be("H", 0) + arr.astype(np.uint8).tobytes()
def rle(arr):
    rows = [bytes(r) for r in arr.astype(np.uint8)]
    enc = []
    for row in rows:   # (literal runs of up to 128 only: simple, valid)
        out = b""
        for i in range(0, len(row), 128):
            seg = row[i:i + 128]
            out += bytes([len(seg) - 1]) + seg
        enc.append(out)
    return be("H", 1) + b"".join(be("H", len(e)) for e in enc) + b"".join(enc)
def psd_file(w, h, recs, merged_rgb, count_sign=1):
    li = be("h", count_sign * len(recs)) + b"".join(r[0] for r in recs) + b"".join(r[1] for r in recs)
    li += b"\0" * (len(li) % 2)
    lm = be("I", len(li)) + li + be("I", 0)
    img = be("H", 0) + b"".join(merged_rgb[..., c].astype(np.uint8).tobytes() for c in range(3))
    return (b"8BPS" + be("H", 1) + b"\0" * 6 + be("HIIHH", 3, h, w, 8, 3) + be("I", 0) + be("I", 0) +
            be("I", len(lm)) + lm + img)

w2, h2 = 70, 50
bg = rng.integers(0, 256, (h2, w2, 3))
pix = rng.integers(0, 256, (20, 30, 4)); pix[..., 3] = rng.integers(1, 256, (20, 30))
recs = [
    layer((0, 0, h2, w2), [(0, raw(bg[..., 0])), (1, raw(bg[..., 1])), (2, rle(bg[..., 2]))], name=b"Fond \x8et\x8e"),
    # a group: its divider (bottom), a layer partly off the canvas, the group's own record (top), hidden at 50%
    layer((0, 0, 0, 0), [(-1, raw(np.zeros((0, 0)))), (0, raw(np.zeros((0, 0))))], name=b"</Layer group>",
          blocks=block(b"lsct", be("I", 3))),
    layer((40, -10, 60, 20), [(-1, rle(pix[..., 3])), (0, rle(pix[..., 0])), (1, raw(pix[..., 1])), (2, raw(pix[..., 2]))],
          key=b"over", opacity=200, name=b"in group", blocks=block(b"luni", be("I", 9) + "Grupé ✓ x".encode("utf-16-be")) + block(b"iOpa", b"\x40\0\0\0")),
    layer((0, 0, 0, 0), [(-1, raw(np.zeros((0, 0))))], key=b"pass", opacity=128, name=b"Group", flags=0,
          blocks=block(b"lsct", be("I", 1) + b"8BIMpass")),
    # an Invert adjustment layer with a mask; a Posterize one; Levels; Curves (can't: left out)
    layer((0, 0, 0, 0), [(-1, raw(np.zeros((0, 0)))), (-2, rle(np.full((10, 20), 128)))], opacity=180, name=b"Invert",
          blocks=block(b"nvrt", b""), mask=be("4i", 5, 5, 15, 25) + bytes([0, 0]) + b"\0\0"),
    layer((0, 0, 0, 0), [(-1, raw(np.zeros((0, 0))))], name=b"Posterize", flags=2, blocks=block(b"post", be("HH", 4, 0))),
    layer((0, 0, 0, 0), [(-1, raw(np.zeros((0, 0))))], name=b"Levels",
          blocks=block(b"levl", be("H", 2) + be("5H", 20, 230, 0, 255, 150) + be("5H", 0, 255, 0, 255, 100) * 28)),
    layer((0, 0, 0, 0), [(-1, raw(np.zeros((0, 0))))], name=b"Curves", blocks=block(b"curv", b"\0" * 8)),
]
open(os.path.join(d, "hand.psd"), "wb").write(psd_file(w2, h2, recs, bg))
r = load(os.path.join(d, "hand.psd"), os.path.join(d, "hand"))
if r:
    w_, h_, L, fl = r
    names = [(x["kind"], x["name"]) for x in L]
    want = [("pixels", "Fond été"), ("pixels", "Grupé ✓ x"), ("adjust", "Invert"), ("adjust", "Posterize"), ("adjust", "Levels")]
    if names != want:
        problem(f"hand.psd: layers {names}, wanted {want}")
    else:
        e = np.zeros((h2, w2, 4), int); e[..., :3] = bg; e[..., 3] = 255
        if (L[0]["px"] != e).any():
            problem("hand.psd: background's pixels differ")
        e = np.zeros((h2, w2, 4), int); e[40:50, 0:20] = pix[0:10, 10:30]
        if (premul(L[1]["px"]) != premul(e)).any():
            problem("hand.psd: the layer partly off the canvas differs")
        x = L[1]
        if (x["blend"], x["opacity"], x["fill"], x["visible"]) != (KEYS.index("over"), 200 * 128 // 255, 0x40, 1):
            problem(f"hand.psd: grouped layer's settings {x['blend'], x['opacity'], x['fill'], x['visible']}")
        x = L[2]
        m = np.zeros((h2, w2), int); m[5:15, 5:25] = 128
        if not x["mask"] or x["mdef"] != 0 or (x["m"] != m).any() or x["opacity"] != 180:
            problem("hand.psd: Invert's mask or opacity differs")
        if L[3]["visible"] != 0:
            problem("hand.psd: hidden Posterize shown")
    # the composite: invert at 180 * mask 128 over the rest, then levels (posterize hidden)
    def lev(v, lo, hi, g):
        t = np.clip((v - lo) / (hi - lo), 0, 1) ** (1 / g)
        return np.floor(t * 255 + 0.5)
    base_ = np.zeros((h2, w2, 3)); base_[:] = bg
    # (not modelled exactly here: the grouped layer's overlay; checked only where it isn't)
    inv = base_.copy()
    a = 180 * 128 // 255
    inv[5:15, 5:25] = np.floor((base_[5:15, 5:25] * (255 - a) + (255 - base_[5:15, 5:25]) * a + 127) / 255)
    want_flat = lev(inv, 20, 230, 1.5)
    region = np.ones((h2, w2), bool); region[40:50, 0:20] = False
    dd = np.abs(want_flat - fl[..., :3]).max(axis=2)
    if (dd[region] > 2).any():
        problem(f"hand.psd: composite differs by {dd[region].max()} at {np.argwhere((dd > 2) & region)[:3].tolist()}")

# 16-bit grayscale as Photoshop keeps it: the layers in an 'Lr16' block, ZIP with prediction and 16-bit PackBits
def zip16(arr, predict):
    a = arr.astype(np.int64)
    if predict:
        a = np.concatenate([a[:, :1], np.diff(a, axis=1)], axis=1) % 65536
    return be("H", 3 if predict else 2) + zlib.compress(a.astype(">u2").tobytes())
def rle16(arr):
    b = arr.astype(">u2").view(np.uint8).reshape(arr.shape[0], -1)
    return rle(b)
gw, gh = 50, 40
g1 = rng.integers(0, 65536, (30, 35)); a1 = rng.integers(0, 65536, (30, 35))
g2 = rng.integers(0, 65536, (gh, gw))
recs = [layer((0, 0, gh, gw), [(0, rle16(g2))], name=b"deep base"),
        layer((5, 10, 35, 45), [(-1, zip16(a1, False)), (0, zip16(g1, True))], key=b"scrn", name=b"deep zip")]
li = be("h", len(recs)) + b"".join(r[0] for r in recs) + b"".join(r[1] for r in recs)
li += b"\0" * ((-len(li)) % 4)
lm = be("I", 0) + be("I", 0) + b"8BIMLr16" + be("I", len(li)) + li
merged = be("H", 0) + g2.astype(">u2").tobytes()
open(os.path.join(d, "lr16.psd"), "wb").write(b"8BPS" + be("H", 1) + b"\0" * 6 + be("HIIHH", 1, gh, gw, 16, 1) +
                                              be("I", 0) + be("I", 0) + be("I", len(lm)) + lm + merged)
r = load(os.path.join(d, "lr16.psd"), os.path.join(d, "lr16"))
if r:
    L = r[2]
    to8 = lambda v: (v * 255 + 32767) // 65535
    if [(x["name"], x["blend"]) for x in L] != [("deep base", 0), ("deep zip", KEYS.index("scrn"))]:
        problem(f"lr16.psd: layers {[(x['name'], x['blend']) for x in L]}")
    else:
        e = np.zeros((gh, gw, 4), int); e[..., 0] = e[..., 1] = e[..., 2] = to8(g2); e[..., 3] = 255
        if (L[0]["px"] != e).any():
            problem("lr16.psd: 16-bit PackBits layer differs")
        e = np.zeros((gh, gw, 4), int)
        e[5:35, 10:45, 0] = e[5:35, 10:45, 1] = e[5:35, 10:45, 2] = to8(g1); e[5:35, 10:45, 3] = to8(a1)
        if (premul(L[1]["px"]) != premul(e)).any():
            problem("lr16.psd: 16-bit ZIP layer differs")
sys.exit(1 if bad else 0)
E
for f in rt.psd gen8.psd gen16.psd gray.psd graymerged.psd rgbamerged.psd hand.psd lr16.psd empty.psd; do
	[ -f $D/$f ] && run fuzz $D/$f $N $RANDOM
done
exit $fail
