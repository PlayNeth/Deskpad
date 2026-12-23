#!/usr/bin/env python3
"""Tests for deskpad's common/compfx.c against independent references (numpy, scipy, Pillow).

Builds fxtest.c with the module three ways: SSE2 and plain (FX_PLAIN), both with ASan+UBSan, and a plain -O2
one for timing. Every run goes through both sanitized builds, which must agree within 1. Prints problems only
and exits 0 when clean; -v also prints the measured errors and timings."""
import colorsys
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from scipy import ndimage
from scipy.interpolate import PchipInterpolator

try:
    from PIL import Image, ImageFilter
except ImportError:
    Image = None

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.environ.get("DESKPAD_SRC") or os.path.dirname(os.path.dirname(HERE))
VERBOSE = "-v" in sys.argv
# (gcc-14 beside the system's compilers where it's installed; the system's gcc otherwise)
GCC = "gcc-14" if shutil.which("gcc-14") else "gcc"
CCS = [c for c in (GCC, "clang") if shutil.which(c)]
problems = []
TMP = tempfile.mkdtemp(prefix="fxtest-")


def problem(msg):
    problems.append(msg)
    print("PROBLEM:", msg)


def info(msg):
    if VERBOSE:
        print("  " + msg)


# ---------- building ----------

CFLAGS = ["-std=c11", "-D_DEFAULT_SOURCE", "-Wall", "-Wextra", "-Wno-unused-parameter", "-O2",
          "-Wp,-D_FORTIFY_SOURCE=3", "-Wformat", "-Werror=format-security", "-I" + os.path.join(SRC, "common")]


def build():
    srcs = [os.path.join(HERE, "fxtest.c"), os.path.join(SRC, "common/compfx.c"), os.path.join(SRC, "common/comp.c")]
    bins = {}
    # the module itself must compile without a warning, with both compilers, both ways
    for cc in CCS:
        for extra in ([], ["-DFX_PLAIN"]):
            r = subprocess.run([cc] + CFLAGS + extra + ["-c", srcs[1], "-o", os.path.join(TMP, "m.o")],
                               capture_output=True, text=True)
            if r.returncode or r.stderr.strip():
                problem("%s %s: compfx.c doesn't compile clean:\n%s" % (cc, " ".join(extra), r.stderr))
    for name, extra in (("sse", ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-g"]),
                        ("plain", ["-DFX_PLAIN", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-g"]),
                        ("fast", [])):
        out = os.path.join(TMP, "fxtest-" + name)
        r = subprocess.run([os.environ.get("FXCC", GCC)] + CFLAGS + extra + srcs + ["-lm", "-lpthread", "-o", out],
                           capture_output=True, text=True)
        if r.returncode:
            problem("build %s failed:\n%s" % (name, r.stderr))
            sys.exit(1)
        bins[name] = out
    return bins


BINS = None
_n = [0]


def tmpfile(tag):
    _n[0] += 1
    return os.path.join(TMP, "%s%d.raw" % (tag, _n[0]))


# ---------- pictures ----------

def premul(rgba):
    """straight uint8 (h, w, 4) RGBA -> premultiplied uint32 0xAARRGGBB"""
    a = rgba[..., 3].astype(np.uint32)
    c = [(rgba[..., i].astype(np.uint32) * a + 127) // 255 for i in range(3)]
    return (a << 24) | (c[0] << 16) | (c[1] << 8) | c[2]


def chans(px):
    """uint32 -> int (h, w, 4) as R, G, B, A (premultiplied as they are)"""
    px = px.astype(np.uint32)
    return np.stack([(px >> 16) & 255, (px >> 8) & 255, px & 255, px >> 24], axis=-1).astype(np.int32)


def unpremul_ch(c):
    """premultiplied channels -> straight, as compfx rounds it"""
    a = c[..., 3:4]
    out = np.where(a > 0, (c * 255 + a // 2) // np.maximum(a, 1), 0)
    out = np.minimum(out, 255)
    out[..., 3] = c[..., 3]
    return out


def picture(w, h, seed=1, alpha=False):
    """a test picture: smooth noise with hard-edged shapes on it (straight RGBA)"""
    rng = np.random.default_rng(seed)
    img = ndimage.gaussian_filter(rng.random((h, w, 3)) * 255, sigma=(3, 3, 0))
    img = (img - img.min()) / (img.max() - img.min() + 1e-9) * 255
    for _ in range(6):
        x0, y0 = rng.integers(0, w), rng.integers(0, h)
        img[y0:y0 + rng.integers(5, h // 2 + 6), x0:x0 + rng.integers(5, w // 2 + 6)] = rng.integers(0, 256, 3)
    rgba = np.zeros((h, w, 4), np.uint8)
    rgba[..., :3] = np.clip(img + 0.5, 0, 255).astype(np.uint8)
    rgba[..., 3] = 255
    if alpha:
        a = ndimage.gaussian_filter(rng.random((h, w)), 4)
        a = (a - a.min()) / (a.max() - a.min())
        rgba[..., 3] = np.clip(a * 400 - 120, 0, 255).astype(np.uint8)
    return rgba


def write(px):
    f = tmpfile("in")
    px.astype("<u4").tofile(f)
    return f


def write_sel(sel):
    f = tmpfile("sel")
    sel.astype(np.uint8).tofile(f)
    return f


def run(args, w, h, outw=None, outh=None, what=""):
    """runs both sanitized builds; returns the SSE2 one's output (uint32 array) and its stdout"""
    outs = []
    stdout = ""
    for name in ("sse", "plain"):
        out = tmpfile("out")
        full = [BINS[name]] + [a if a != "OUT" else out for a in args]
        r = subprocess.run(full, capture_output=True, text=True)
        if r.returncode:
            problem("%s (%s): exit %d\n%s" % (what or " ".join(args[:3]), name, r.returncode, r.stderr[-3000:]))
            return None, ""
        if r.stderr.strip():
            problem("%s (%s): stderr: %s" % (what, name, r.stderr[-2000:]))
        n = (outw or w) * (outh or h)
        data = np.fromfile(out, "<u4")
        if data.size != n:
            problem("%s: output size %d, not %d" % (what, data.size, n))
            return None, ""
        outs.append(data.reshape((outh or h, outw or w)))
        if name == "sse":
            stdout = r.stdout
    d = np.abs(chans(outs[0]) - chans(outs[1])).max()
    if d > 1:
        problem("%s: SSE2 and plain differ by %d" % (what, d))
    return outs[0], stdout


def filt(mode, name, img, sel=None, what=None, **kw):
    h, w = img.shape
    args = ["filter", mode, name, write(img), str(w), str(h), "OUT", write_sel(sel) if sel is not None else "-"]
    args += ["%s=%s" % (k, v) for k, v in kw.items()]
    ow, oh = (kw.get("pw"), kw.get("ph")) if mode == "preview" else (None, None)
    out, so = run(args, w, h, ow, oh, what or "%s %s %s" % (mode, name, kw))
    return out, so


def adjust(mode, name, img, sel=None, **kw):
    h, w = img.shape
    args = ["adjust", mode, name, write(img), str(w), str(h), "OUT", write_sel(sel) if sel is not None else "-"]
    args += ["%s=%s" % (k, v) for k, v in kw.items()]
    return run(args, w, h, what="adjust %s %s %s" % (mode, name, kw))[0]


def lut(*ops):
    """ops: lists of words; returns the (3, 256) tables"""
    args = []
    for i, op in enumerate(ops):
        if i:
            args.append("/")
        args += op
    out = tmpfile("lut")
    for name in ("sse", "plain"):
        r = subprocess.run([BINS[name], "lut", out] + args, capture_output=True, text=True)
        if r.returncode:
            problem("lut %s: %s" % (args, r.stderr))
            return np.zeros((3, 256), int)
    return np.fromfile(out, np.uint8).reshape(3, 256).astype(int)


def maxdiff(a, b):
    return int(np.abs(np.asarray(a, np.int64) - np.asarray(b, np.int64)).max())


def check(name, got, ref, tol, mean_tol=None):
    got, ref = np.asarray(got, np.float64), np.asarray(ref, np.float64)
    d = np.abs(got - ref)
    info("%-44s max %.2f  mean %.3f" % (name, d.max(), d.mean()))
    if d.max() > tol:
        problem("%s: off by up to %.2f (tolerance %d), mean %.3f" % (name, d.max(), tol, d.mean()))
    if mean_tol is not None and d.mean() > mean_tol:
        problem("%s: mean error %.3f over %.3f" % (name, d.mean(), mean_tol))


def same(name, a, b):
    if a is None or b is None:
        return
    if not np.array_equal(a, b):
        d = np.abs(chans(a) - chans(b))
        ys, xs = np.nonzero(d.max(axis=-1))
        problem("%s: not identical (%d pixels, up to %d; first at %d,%d)" % (name, len(ys), d.max(), xs[0], ys[0]))
    else:
        info("%-44s identical" % name)


# ---------- filters against references ----------

def test_gaussian():
    rgba = picture(150, 130, seed=2)
    px = premul(rgba)
    ref_in = rgba[..., :3].astype(np.float64)
    for sigma in (0.5, 0.8, 1.5, 2.9, 3.0, 5.0, 10.0, 25.0):
        out, _ = filt("buf", "gaussian", px, radius=sigma)
        if out is None:
            continue
        ref = ndimage.gaussian_filter(ref_in, sigma=(sigma, sigma, 0), mode="nearest", truncate=4.0)
        got = chans(out)[..., :3]
        # (a true kernel under 3; three extended boxes, an approximation, from there)
        # (rounded to bytes between the two directions: within 1; the boxes' approximation: within 3, as Pillow's)
        check("gaussian sigma %.1f vs scipy" % sigma, got, np.floor(ref + 0.5), 1 if sigma < 3 else 3,
              0.2 if sigma < 3 else 0.65)
        if (chans(out)[..., 3] != 255).any():
            problem("gaussian %.1f: opaque picture lost alpha" % sigma)


def test_box_motion():
    rgba = picture(120, 100, seed=3)
    px = premul(rgba)
    f = rgba[..., :3].astype(np.float64)
    for r in (1, 3, 7):
        out, _ = filt("buf", "box", px, radius=r)
        ref = ndimage.uniform_filter(f, size=(2 * r + 1, 2 * r + 1, 1), mode="nearest")
        check("box blur r%d vs scipy uniform_filter" % r, chans(out)[..., :3], np.floor(ref + 0.5), 1)
    for ang, axis in ((0, 1), (90, 0), (180, 1)):
        out, _ = filt("buf", "motion", px, angle=ang, distance=7)
        ref = ndimage.uniform_filter1d(f, size=7, axis=axis, mode="nearest")
        check("motion blur %d deg 7px vs uniform_filter1d" % ang, chans(out)[..., :3], np.floor(ref + 0.5), 1)
    # (45 degrees: compare with an independent bilinear line average)
    out, _ = filt("buf", "motion", px, angle=45, distance=9)
    h, w = f.shape[:2]
    acc = np.zeros_like(f)
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    for i in range(9):
        t = i - 4
        sx, sy = xx + t * np.cos(np.pi / 4), yy - t * np.sin(np.pi / 4)
        for c in range(3):
            acc[..., c] += ndimage.map_coordinates(f[..., c], [sy, sx], order=1, mode="nearest")
    acc /= 9
    check("motion blur 45 deg 9px vs bilinear reference", chans(out)[..., :3], np.floor(acc + 0.5), 1)


def test_unsharp_sharpen():
    if Image is None:
        problem("Pillow missing: unsharp/sharpen references skipped")
        return
    rgba = picture(140, 120, seed=4)
    px = premul(rgba)
    pil = Image.fromarray(rgba[..., :3])
    f = rgba[..., :3].astype(np.int64)
    for radius, pct in ((1.0, 80), (2.0, 150), (5.0, 100), (12.0, 250)):
        out, _ = filt("buf", "unsharp", px, radius=radius, amount=pct, threshold=0)
        got = chans(out)[..., :3]
        # (Pillow clamps at the picture's edge before each of its box passes: compared inside only)
        m = int(3 * radius) + 3
        ref = np.asarray(pil.filter(ImageFilter.UnsharpMask(radius=radius, percent=pct, threshold=0)))
        # (Pillow blurs with boxes at every radius, compfx with a true kernel under 3: the blur's 1 times amount)
        check("unsharp r%.0f %d%% vs Pillow (inside)" % (radius, pct), got[m:-m, m:-m], ref[m:-m, m:-m],
              2 + pct // 50, 0.3)
        # (and everywhere, against the same sum done on scipy's Gaussian)
        b = np.floor(ndimage.gaussian_filter(f.astype(float), (radius, radius, 0), mode="nearest") + 0.5).astype(np.int64)
        d = f - b
        ref = np.clip(f + np.trunc(d * pct / 100).astype(np.int64), 0, 255)
        check("unsharp r%.0f %d%% vs scipy-based sum" % (radius, pct), got, ref, 2 + 3 * pct // 100,
              0.25 * (1 + pct / 100))
    out, _ = filt("buf", "unsharp", px, radius=2.0, amount=120, threshold=6)
    ref = np.asarray(pil.filter(ImageFilter.UnsharpMask(radius=2.0, percent=120, threshold=6)))
    d = np.abs(chans(out)[..., :3] - ref)[9:-9, 9:-9]
    bad = (d > 3).mean()
    info("%-44s %.4f of channels off by > 3" % ("unsharp threshold 6 vs Pillow (inside)", bad))
    # (where a channel's difference is near the threshold, a blur 1 apart can flip it)
    if bad > 0.01:
        problem("unsharp threshold 6: %.4f of channels differ from Pillow by more than 3" % bad)
    out, _ = filt("buf", "sharpen", px)
    ref = np.asarray(pil.filter(ImageFilter.SHARPEN))
    check("sharpen vs Pillow SHARPEN (inside)", chans(out)[1:-1, 1:-1, :3], ref[1:-1, 1:-1], 1)
    out, _ = filt("buf", "sharpenmore", px)
    k = -np.ones((3, 3))
    k[1, 1] = 9
    f = rgba[..., :3].astype(np.float64)
    ref = np.clip(np.stack([ndimage.correlate(f[..., c], k, mode="nearest") for c in range(3)], -1), 0, 255)
    check("sharpen more vs numpy 3x3", chans(out)[..., :3], np.floor(ref + 0.5), 1)


def test_median_pixelate():
    rgba = picture(90, 80, seed=5, alpha=True)
    px = premul(rgba)
    c = chans(px)
    for r in (1, 2, 3, 5):
        out, _ = filt("buf", "median", px, radius=r)
        ref = np.stack([ndimage.median_filter(c[..., i], size=2 * r + 1, mode="nearest") for i in range(4)], -1)
        check("median r%d vs scipy median_filter (premult.)" % r, chans(out), ref, 0)
    if Image is not None:
        rgb = picture(90, 80, seed=6)
        out, _ = filt("buf", "median", premul(rgb), radius=2)
        ref = np.asarray(Image.fromarray(rgb[..., :3]).filter(ImageFilter.MedianFilter(5)))
        check("median r2 vs Pillow MedianFilter(5)", chans(out)[..., :3], ref, 0)
    for cell in (2, 7, 16):
        out, _ = filt("buf", "pixelate", px, cell=cell)
        h, w = px.shape
        ref = np.zeros_like(c)
        for y0 in range(0, h, cell):
            for x0 in range(0, w, cell):
                blk = c[y0:y0 + cell, x0:x0 + cell].reshape(-1, 4)
                ref[y0:y0 + cell, x0:x0 + cell] = np.floor(blk.mean(axis=0) + 0.5)
        check("mosaic %d vs numpy block means" % cell, chans(out), ref, 1)


def test_emboss_edges_noise_clouds():
    flat = np.full((60, 70), 0xff5a7896, np.uint32)
    out, _ = filt("buf", "emboss", flat, angle=135, distance=3, amount=200)
    if out is not None and not (out == 0xff808080).all():
        problem("emboss of a flat picture isn't all grey 128")
    out, _ = filt("buf", "edges", flat)
    if out is not None and not (out == 0xffffffff).all():
        problem("find edges of a flat picture isn't all white")
    rgba = picture(100, 90, seed=7)
    px = premul(rgba)
    out, _ = filt("buf", "edges", px)
    f = rgba[..., :3].astype(np.float64)
    gx = np.stack([ndimage.sobel(f[..., i], axis=1, mode="nearest") for i in range(3)], -1)
    gy = np.stack([ndimage.sobel(f[..., i], axis=0, mode="nearest") for i in range(3)], -1)
    ref = 255 - np.clip(np.floor(np.hypot(gx, gy) / 4 + 0.5), 0, 255)
    check("find edges vs scipy sobel", chans(out)[..., :3], ref, 1)
    # emboss of a horizontal ramp, light from the right: a constant grey above 128
    ramp = np.zeros((40, 80, 4), np.uint8)
    ramp[..., :3] = (np.arange(80) * 3)[None, :, None]
    ramp[..., 3] = 255
    out, _ = filt("buf", "emboss", premul(ramp), angle=0, distance=2, amount=100)
    if out is not None:
        g = chans(out)[5:-5, 5:-5, :3]
        if not ((g == 134).all()):
            problem("emboss of a ramp (3/px, height 2): expected 134 inside, got %s" % np.unique(g)[:8])
    # noise: spread, centred, mono, only where there's something
    gray = np.full((200, 200), 0xff808080, np.uint32)
    gray[:20, :20] = 0
    for gauss in (0, 1):
        out, _ = filt("buf", "noise", gray, amount=10, gaussian=gauss, seed=3)
        d = chans(out)[20:, 20:, :3] - 128
        sd = d.std()
        exp = 12.8 / np.sqrt(3)
        info("%-44s mean %.3f sd %.3f (expected %.3f)" % ("noise gaussian=%d amount 10" % gauss, d.mean(), sd, exp))
        if abs(d.mean()) > 0.2 or abs(sd - exp) > 0.05 * exp:
            problem("noise gaussian=%d: mean %.3f sd %.3f, expected 0 and %.3f" % (gauss, d.mean(), sd, exp))
        if (out[:20, :20] != 0).any():
            problem("noise put colour on transparent pixels")
        if (chans(out)[..., 3] != np.where(gray == 0, 0, 255)).any():
            problem("noise changed alpha")
    out, _ = filt("buf", "noise", gray, amount=20, mono=1, seed=9)
    c = chans(out)[20:, 20:]
    if not ((c[..., 0] == c[..., 1]) & (c[..., 1] == c[..., 2])).all():
        problem("monochromatic noise isn't the same in the three channels")
    out2, _ = filt("buf", "noise", gray, amount=20, mono=1, seed=10)
    if out is not None and out2 is not None and np.array_equal(out, out2):
        problem("noise: another seed gave the same noise")
    out, _ = filt("buf", "clouds", gray, fg=0x102030, bg=0xf0e0d0, seed=1)
    if out is not None:
        c = chans(out)
        lo, hi = np.array([0x10, 0x20, 0x30]), np.array([0xf0, 0xe0, 0xd0])
        if (c[..., 3] != 255).any() or (c[..., :3] < lo).any() or (c[..., :3] > hi).any():
            problem("clouds outside its two colours or not opaque")
        if c[..., 0].std() < 15:
            problem("clouds hardly vary (sd %.1f)" % c[..., 0].std())
        out2, _ = filt("buf", "clouds", gray, fg=0x102030, bg=0xf0e0d0, seed=2)
        if np.array_equal(out, out2):
            problem("clouds: another seed gave the same clouds")
    # radial: a flat picture stays flat; the centre pixel stays
    out, _ = filt("buf", "radial", flat, amount=50, cx=30, cy=25)
    if out is not None and not (out == flat).all():
        problem("spin blur changed a flat picture")
    out, _ = filt("buf", "radial", px, amount=40, zoom=1, cx=50, cy=45)
    if out is not None and out[45, 50] != px[45, 50]:
        problem("zoom blur changed its centre pixel")
    out, _ = filt("buf", "radial", px, amount=40, zoom=0, cx=50, cy=45)
    if out is not None and maxdiff(chans(out), chans(px)) == 0:
        problem("spin blur did nothing")


# ---------- tiles, previews, transparency, selections ----------

ALL = [("gaussian", dict(radius=1.7)), ("gaussian", dict(radius=6.5)), ("box", dict(radius=5)),
       ("motion", dict(angle=30, distance=12)), ("radial", dict(amount=20, cx=300, cy=200)),
       ("radial", dict(amount=15, zoom=1, cx=100, cy=300)),
       ("unsharp", dict(amount=150, radius=3.5, threshold=2)), ("sharpen", {}), ("sharpenmore", {}),
       ("noise", dict(amount=15, gaussian=1, seed=5)), ("median", dict(radius=3)), ("pixelate", dict(cell=9)),
       ("emboss", dict(angle=120, distance=3, amount=150)), ("edges", {}),
       ("clouds", dict(fg=0x2040ff, bg=0xffffff, seed=4))]


def test_tiles_and_previews():
    w, h = 610, 470
    full = premul(picture(w, h, seed=8, alpha=True))
    part = full.copy()   # (something only in the middle: tiles left empty round it)
    part[:90, :] = 0
    part[400:, :] = 0
    part[:, :130] = 0
    part[:, 520:] = 0
    rng = np.random.default_rng(1)
    sel = np.clip(ndimage.gaussian_filter(rng.random((h, w)), 6) * 2000 - 900, 0, 255).astype(np.uint8)
    for name, kw in ALL:
        for pic, tag in ((full, "full"), (part, "middle")):
            buf, _ = filt("buf", name, pic, **kw)
            lay, _ = filt("layer", name, pic, **kw)
            same("%s %s: layer (tiles) vs one buffer [%s]" % (name, kw, tag), lay, buf)
            if tag == "middle":
                for (x, y, pw, ph) in ((0, 0, 200, 150), (137, 95, 211, 173), (480, 380, 130, 90), (64, 64, 64, 64)):
                    pv, _ = filt("preview", name, pic, px=x, py=y, pw=pw, ph=ph, **kw)
                    if lay is not None:
                        same("%s %s: preview %d,%d %dx%d vs layer" % (name, kw, x, y, pw, ph), pv,
                             lay[y:y + ph, x:x + pw])
        # (a selection: the same through the tiles, a preview, and the buffer; and a mix of before and after)
        bs, _ = filt("buf", name, part, sel=sel, **kw)
        ls, _ = filt("layer", name, part, sel=sel, **kw)
        same("%s %s: layer vs buffer with a selection" % (name, kw), ls, bs)
        pv, _ = filt("preview", name, part, sel=sel, px=150, py=100, pw=300, ph=250, **kw)
        if ls is not None:
            same("%s %s: preview vs layer with a selection" % (name, kw), pv, ls[100:350, 150:450])
        b0, _ = filt("buf", name, part, **kw)
        if bs is not None and b0 is not None:
            s = sel[..., None].astype(np.int64)
            ref = (chans(part) * (255 - s) + chans(b0) * s + 127) // 255
            check("%s: selection mixes before and after" % name, chans(bs), ref, 0)
    # threads: the same either way
    out1, _ = filt("buf", "gaussian", full, radius=8, threads=1)
    out2, _ = filt("buf", "gaussian", full, radius=8, threads=4)
    same("gaussian: 1 thread vs 4", out1, out2)
    out1, _ = filt("buf", "median", full, radius=2, threads=1)
    out2, _ = filt("buf", "median", full, radius=2, threads=3)
    same("median: 1 thread vs 3", out1, out2)


def test_tile_making():
    w, h = 640, 480
    px = np.zeros((h, w), np.uint32)
    px[100:126, 100:126] = 0xffff0000
    _, so = filt("layer", "gaussian", px, radius=10)
    a, b = map(int, so.split()[1:3]) if so.startswith("tiles") else (0, 0)
    info("gaussian on one tile: tiles %d -> %d" % (a, b))
    if not (a == 1 and b == 4):
        problem("gaussian of a square in one tile, reaching into 3 others: tiles %d -> %d (expected 1 -> 4)" % (a, b))
    _, so = filt("layer", "noise", px, amount=50)
    if so.split()[1:3] != ["1", "1"]:
        problem("noise on a layer made tiles: %s" % so.strip())
    dot = np.zeros((h, w), np.uint32)
    dot[200:202, 300:302] = 0xff00ff00
    out, so = filt("layer", "median", dot, radius=2)
    if so.split()[1:3] != ["1", "0"] or (out is not None and out.any()):
        problem("median erasing a dot should give its tile back: %s" % so.strip())
    _, so = filt("layer", "clouds", dot, fg=0, bg=0xffffff)
    if so.split()[2:3] != [str(((w + 63) // 64) * ((h + 63) // 64))]:
        problem("clouds should fill every tile: %s" % so.strip())


def test_transparency():
    w, h = 200, 180
    for colour, name in ((0xffff0000, "red"), (0xffffffff, "white")):
        px = np.zeros((h, w), np.uint32)
        px[60:120, 50:130] = colour
        for f, kw in (("gaussian", dict(radius=5)), ("gaussian", dict(radius=1.3)), ("box", dict(radius=4)),
                      ("motion", dict(angle=33, distance=15)), ("radial", dict(amount=30, cx=20, cy=30)),
                      ("unsharp", dict(radius=4, amount=200)), ("median", dict(radius=2)),
                      ("pixelate", dict(cell=7)), ("sharpenmore", {})):
            out, _ = filt("layer", f, px, **kw)
            if out is None:
                continue
            c = chans(out)
            if name == "red":
                bad = (c[..., 0] != c[..., 3]) | (c[..., 1] != 0) | (c[..., 2] != 0)
            else:
                bad = (c[..., 0] != c[..., 3]) | (c[..., 1] != c[..., 3]) | (c[..., 2] != c[..., 3])
            if bad.any():
                ys, xs = np.nonzero(bad)
                problem("%s %s on a %s square: fringe not %s (premult. %s at %d,%d)" % (
                    f, kw, name, name, c[ys[0], xs[0]], xs[0], ys[0]))
            elif f in ("gaussian", "box", "motion") and not ((c[..., 3] > 0) & (c[..., 3] < 255)).any():
                problem("%s on a square made no soft edge" % f)
    # lock transparency: alpha stays
    pic = premul(picture(150, 120, seed=9, alpha=True))
    for f, kw in (("gaussian", dict(radius=4)), ("noise", dict(amount=30)), ("clouds", dict(fg=0xff0000, bg=0xff))):
        out, _ = filt("layer", f, pic, lock=1, **kw)
        if out is not None and (chans(out)[..., 3] != chans(pic)[..., 3]).any():
            problem("%s with lock_alpha changed alpha" % f)
        pv, _ = filt("preview", f, pic, lock=1, px=10, py=20, pw=90, ph=70, **kw)
        if out is not None:
            same("%s lock_alpha: preview vs layer" % f, pv, out[20:90, 10:100])


# ---------- tables ----------

def test_luts():
    v = np.arange(256, dtype=np.float64)
    ident = np.tile(np.arange(256), (3, 1))
    if maxdiff(lut(["levels"]), ident):
        problem("levels at its defaults isn't the identity")
    for ib, g, iw, ob, ow in ((10, 1.0, 240, 0, 255), (30, 1.8, 200, 20, 230), (0, 0.5, 255, 40, 255), (50, 2.5, 180, 255, 0)):
        t = lut(["levels", "ib=%d" % ib, "g=%g" % g, "iw=%d" % iw, "ob=%d" % ob, "ow=%d" % ow])
        ref = ob + (ow - ob) * np.clip((v - ib) / (iw - ib), 0, 1) ** (1 / g)
        check("levels %d %.1f %d -> %d %d" % (ib, g, iw, ob, ow), t[0], np.floor(ref + 0.5), 0)
    # per channel, then the master after it
    t = lut(["levels", "ch=1", "ib=40"], ["levels", "g=1.5"])
    red = np.floor(np.clip((v - 40) / 215, 0, 1) * 255 + 0.5)
    ref = np.floor(255 * (red / 255) ** (1 / 1.5) + 0.5)
    check("levels red then master", t[0], ref, 0)
    check("levels: green only master", t[1], np.floor(255 * (v / 255) ** (1 / 1.5) + 0.5), 0)
    for pts in ([0, 0, 255, 255], [0, 0, 64, 40, 192, 220, 255, 255], [0, 20, 100, 100, 128, 200, 255, 230],
                [30, 0, 90, 140, 160, 120, 220, 255], [0, 255, 255, 0], [0, 0, 128, 255, 255, 0]):
        t = lut(["curves", "pts=" + ",".join(map(str, pts))])
        x, y = np.array(pts[0::2], float), np.array(pts[1::2], float)
        ref = PchipInterpolator(x, y)(np.clip(v, x[0], x[-1]))
        check("curves %s vs scipy Pchip" % pts, t[0], np.clip(np.floor(ref + 0.5), 0, 255), 0)
        if len(pts) >= 4:
            d = np.diff(t[0][int(x[0]):int(x[-1]) + 1])
            for i in range(len(x) - 1):   # (monotone between points: no overshoot)
                seg = t[0][int(x[i]):int(x[i + 1]) + 1]
                if seg.min() < min(y[i], y[i + 1]) - 0.5 or seg.max() > max(y[i], y[i + 1]) + 0.5:
                    problem("curves %s overshoots between points %d and %d" % (pts, i, i + 1))
    t = lut(["curves", "ch=4", "pts=0,0,128,180,255,255"])
    if maxdiff(t[:2], ident[:2]) or t[2][128] != 180:
        problem("curves on blue only touched the wrong tables")
    if maxdiff(lut(["bc", "b=0", "c=0"]), ident):
        problem("brightness/contrast 0 0 isn't the identity")
    for b, c in ((60, 0), (-80, 0), (0, 50), (0, -40), (100, 100), (-150, -50)):
        t = lut(["bc", "b=%d" % b, "c=%d" % c])[0]
        if (np.diff(t) < 0).any() or t[0] != 0 or t[255] != 255:
            problem("brightness/contrast %d %d: not monotone or clips/moves the ends" % (b, c))
        if b and (t[128] > 128) != (b > 0):
            problem("brightness %d moved the middle the wrong way (%d)" % (b, t[128]))
        if c > 0 and not b and not (t[64] < 64 and t[192] > 192):
            problem("contrast %d didn't steepen" % c)
        if c < 0 and not b and not (t[64] > 64 and t[192] < 192):
            problem("contrast %d didn't flatten" % c)

    def srgb2lin(c):
        c = c / 255
        return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)

    def lin2srgb(l):
        l = np.clip(l, 0, 1)
        return np.where(l <= 0.0031308, l * 12.92, 1.055 * l ** (1 / 2.4) - 0.055) * 255

    for e, o, g in ((0, 0, 1), (1, 0, 1), (-1.5, 0.02, 1), (0.5, -0.03, 1.6)):
        t = lut(["exposure", "e=%g" % e, "o=%g" % o, "g=%g" % g])
        l = np.maximum(srgb2lin(v) * 2 ** e + o, 0) ** (1 / g)
        check("exposure %g %g %g" % (e, o, g), t[0], np.floor(lin2srgb(l) + 0.5), 0)
    check("invert", lut(["invert"])[0], 255 - v, 0)
    for n in (2, 4, 7):
        t = lut(["posterize", "n=%d" % n])[0]
        if len(np.unique(t)) != n or t[0] != 0 or t[255] != 255:
            problem("posterize %d: %d levels" % (n, len(np.unique(t))))
        check("posterize %d" % n, t, np.floor(np.floor(v * n / 256) * 255 / (n - 1) + 0.5), 0)
    check("threshold 100", lut(["threshold", "level=100"])[0], np.where(v >= 100, 255, 0), 0)
    # the tables on a picture: straight colours through them, then premultiplied again
    pic = premul(picture(50, 40, seed=10, alpha=True))
    t = lut(["levels", "ib=20", "g=1.3", "iw=230"], ["invert", "ch=2"])
    h, w = pic.shape
    out, _ = run(["lutapply", write(pic), str(w), str(h), "OUT", "-", "levels", "ib=20", "g=1.3", "iw=230", "/",
                  "invert", "ch=2"], w, h, what="lutapply")
    s = unpremul_ch(chans(pic))
    ref = np.stack([t[0][s[..., 0]], t[1][s[..., 1]], t[2][s[..., 2]], s[..., 3]], -1).astype(np.uint8)
    check("lut applied to a premultiplied picture", chans(out), chans(premul(ref)), 0)


# ---------- adjustments ----------

def straight(px):
    return unpremul_ch(chans(px))


def per_pixel(px, fn):
    """an independent reference: fn on each straight colour (0..1 floats)"""
    s = straight(px)
    out = s.copy()
    h, w = px.shape
    for y in range(h):
        for x in range(w):
            if s[y, x, 3]:
                out[y, x, :3] = [int(np.floor(np.clip(c, 0, 1) * 255 + 0.5)) for c in fn(*(s[y, x, :3] / 255.0))]
    return chans(premul(out.astype(np.uint8)))


def test_adjustments():
    pic = premul(picture(40, 36, seed=11, alpha=True))
    # (every hue, saturation and lightness, too)
    rng = np.random.default_rng(5)
    rnd = rng.integers(0, 256, (24, 40, 4)).astype(np.uint8)
    rnd[..., 3] = 255
    pics = [pic, premul(rnd)]

    def huesat(hue, sat, light, colorize=0):
        def f(r, g, b):
            hh, ll, ss = colorsys.rgb_to_hls(r, g, b)
            if colorize:
                hh, ss = hue / 360.0, sat / 100.0
            else:
                hh = (hh + hue / 360.0) % 1.0
                ss = min(1.0, max(0.0, ss * (1 + sat / 100.0)))
            rgb = colorsys.hls_to_rgb(hh, ll, ss)
            lt = light / 100.0
            return [c * (1 - lt) + lt if lt > 0 else c * (1 + lt) for c in rgb]
        return f

    for args in ((0, 0, 0), (40, 0, 0), (-120, 30, 0), (180, -60, 20), (25, 100, -40), (0, -100, 0), (90, 50, 70)):
        for p in pics:
            out = adjust("buf", "huesat", p, hue=args[0], sat=args[1], light=args[2])
            check("hue/sat %s vs colorsys" % (args,), chans(out), per_pixel(p, huesat(*args)), 1)
    out = adjust("buf", "huesat", pics[1], hue=200, sat=60, light=10, colorize=1)
    check("hue/sat colorize vs colorsys", chans(out), per_pixel(pics[1], huesat(200, 60, 10, 1)), 1)

    def bw(wts):
        def f(r, g, b):
            c = [r, g, b]
            order = sorted(range(3), key=lambda i: c[i])
            mn, md, mx = order
            if c[mx] == c[mn]:
                return [r] * 3
            prim = {0: wts[0], 1: wts[2], 2: wts[4]}[mx]
            sec = {frozenset((0, 1)): wts[1], frozenset((1, 2)): wts[3], frozenset((0, 2)): wts[5]}[frozenset((mx, md))]
            v = c[mn] + (c[md] - c[mn]) * sec / 100 + (c[mx] - c[md]) * prim / 100
            return [v] * 3
        return f

    for wts in ((40, 60, 40, 60, 20, 80), (100, 0, -50, 200, 10, 300), (0, 0, 0, 0, 0, 0)):
        out = adjust("buf", "bw", pics[1], w=",".join(map(str, wts)))
        check("black & white %s" % (wts,), chans(out), per_pixel(pics[1], bw(wts)), 1)
    out = adjust("buf", "bw", pics[1], w="100,100,100,100,100,100")
    s = straight(pics[1])
    check("black & white all 100%: the brightest channel", chans(out)[..., 0], s[..., :3].max(-1), 0)

    def balance(cr, mg, yb, preserve):
        def f(r, g, b):
            h0, l0, s0 = colorsys.rgb_to_hls(r, g, b)
            a, bb, sc = 0.25, 0.333, 0.7
            sh = min(max((l0 - bb) / -a + 0.5, 0), 1) * sc
            mid = min(max((l0 - bb) / a + 0.5, 0), 1) * min(max((l0 + bb - 1) / -a + 0.5, 0), 1) * sc
            hi = min(max((l0 + bb - 1) / a + 0.5, 0), 1) * sc
            out = [min(max(c + (k[0] * sh + k[1] * mid + k[2] * hi) / 100, 0), 1) for c, k in zip((r, g, b), (cr, mg, yb))]
            if preserve:
                h1, l1, s1 = colorsys.rgb_to_hls(*out)
                out = colorsys.hls_to_rgb(h1, l0, s1)
            return out
        return f

    for cr, mg, yb, pr in (((0, 0, 0), (0, 0, 0), (0, 0, 0), 0), ((30, 0, -20), (0, 40, 0), (-50, 0, 60), 0),
                           ((30, 0, -20), (0, 40, 0), (-50, 0, 60), 1), ((100, 100, 100), (-100, 0, 0), (0, 0, 0), 1)):
        out = adjust("buf", "colorbalance", pics[1], cr=",".join(map(str, cr)), mg=",".join(map(str, mg)),
                     yb=",".join(map(str, yb)), preserve=pr)
        check("color balance %s %s %s %d" % (cr, mg, yb, pr), chans(out), per_pixel(pics[1], balance(cr, mg, yb, pr)), 1)

    stops = [(0.0, 0x000080), (0.5, 0xff0000), (1.0, 0xffff80)]
    out = adjust("buf", "gradmap", pics[0], stops=",".join("%g:%d" % s for s in stops))
    s = straight(pics[0])
    y = (299 * s[..., 0] + 587 * s[..., 1] + 114 * s[..., 2] + 500) // 1000
    ref = s.copy()
    for i, sh in enumerate((16, 8, 0)):
        ref[..., i] = np.floor(np.interp(y / 255.0, [p for p, _ in stops], [(c >> sh) & 255 for _, c in stops]) + 0.5)
    check("gradient map 3 stops", chans(out), chans(premul(ref.astype(np.uint8))), 1)
    out = adjust("buf", "threshold", pics[0], level=120)
    ref = s.copy()
    ref[..., :3] = np.where(y >= 120, 255, 0)[..., None]
    check("threshold 120 (by lightness)", chans(out), chans(premul(ref.astype(np.uint8))), 0)

    for name, kw in (("vibrance", dict(vib=0, vsat=0)), ("photofilter", dict(density=0)),
                     ("colorbalance", dict(cr="0,0,0", mg="0,0,0", yb="0,0,0"))):
        out = adjust("buf", name, pics[1], **kw)
        check("%s at nothing: unchanged" % name, chans(out), chans(pics[1]), 1)
    out = adjust("buf", "vibrance", pics[1], vib=0, vsat=-100)
    c = straight(out)
    if np.abs(c[..., 0] - c[..., 1]).max() > 1 or np.abs(c[..., 1] - c[..., 2]).max() > 1:
        problem("vibrance with saturation -100 isn't grey")
    out = adjust("buf", "vibrance", pics[1], vib=80, vsat=0)
    s0, s1 = straight(pics[1])[..., :3], straight(out)[..., :3]
    sat0, sat1 = s0.max(-1) - s0.min(-1), s1.max(-1) - s1.min(-1)
    gain = (sat1 - sat0).astype(float)
    if (sat1 < sat0 - 1).any():
        problem("vibrance +80 lowered some saturation")
    low, high = sat0 < 60, sat0 > 200
    if gain[low].mean() <= gain[high].mean():
        problem("vibrance didn't favour the less saturated colours")
    out = adjust("buf", "photofilter", pics[1], rgb=0xec8a00, density=60, preserve=1)
    l0 = (0.3 * s0[..., 0] + 0.59 * s0[..., 1] + 0.11 * s0[..., 2])
    s1 = straight(out)[..., :3]
    l1 = (0.3 * s1[..., 0] + 0.59 * s1[..., 1] + 0.11 * s1[..., 2])
    check("photo filter preserving luminosity", l1, l0, 2)
    out = adjust("buf", "photofilter", pics[1], rgb=0xec8a00, density=60, preserve=0)
    s1 = straight(out)[..., :3].astype(float)
    if not (s1[..., 2] <= s0[..., 2]).all() or (s1[..., 2] - s0[..., 2]).mean() > -10:
        problem("photo filter (warming) didn't take blue out")
    # a selection, and through a layer's tiles
    sel = (np.arange(40)[None, :] * 255 // 39).repeat(36, 0).astype(np.uint8)
    for name, kw in (("huesat", dict(hue=60, sat=20, light=10)), ("gradmap", dict(stops="0:0,1:16777215")),
                     ("bw", {})):
        full = adjust("buf", name, pics[0], **kw)
        part = adjust("buf", name, pics[0], sel=sel, **kw)
        lay = adjust("layer", name, pics[0], sel=sel, **kw)
        same("adjust %s: layer vs buffer with a selection" % name, lay, part)
        # (mixed as plain colours, before it's premultiplied again; full's plain colours are themselves rounded
        # through premultiplying, so compared premultiplied)
        s0, s1 = straight(pics[0]), straight(full)
        k = sel[..., None].astype(np.int64)
        mix = (s0 * (255 - k) + s1 * k + 127) // 255
        mix[..., 3] = s0[..., 3]
        check("adjust %s: selection mixes before and after" % name, chans(part), chans(premul(mix.astype(np.uint8))), 1)


def test_extremes():
    """tiny pictures and big settings: nothing out of bounds (the sanitizers watch), flat stays flat"""
    rng = np.random.default_rng(3)
    big = [("gaussian", dict(radius=250)), ("gaussian", dict(radius=0.1)), ("box", dict(radius=500)),
           ("motion", dict(angle=17, distance=300)), ("radial", dict(amount=100, cx=-50, cy=9)),
           ("unsharp", dict(radius=250, amount=500, threshold=255)), ("median", dict(radius=5)),
           ("pixelate", dict(cell=1000)), ("emboss", dict(distance=100, amount=500)), ("noise", dict(amount=400)),
           ("sharpen", {}), ("edges", {}), ("clouds", dict(seed=0xffffffff))]
    for w, h in ((1, 1), (1, 7), (9, 1), (2, 3), (65, 64), (64, 65)):
        pic = premul(rng.integers(0, 256, (h, w, 4)).astype(np.uint8))
        flat = np.full((h, w), 0xff336699, np.uint32)
        for name, kw in big:
            filt("buf", name, pic, **kw)
            lay, _ = filt("layer", name, pic, **kw)
            pv, _ = filt("preview", name, pic, px=-3, py=-2, pw=w + 5, ph=h + 4, **kw)
            if lay is not None and pv is not None:
                same("%s %s %dx%d: preview past the edges vs layer" % (name, kw, w, h), pv[2:2 + h, 3:3 + w], lay)
                if pv[:2].any() or pv[:, :3].any():
                    problem("%s: preview wrote outside the picture" % name)
            if name in ("gaussian", "box", "motion", "radial", "median", "pixelate", "unsharp", "sharpen"):
                out, _ = filt("buf", name, flat, **kw)
                if out is not None and not (out == flat).all():
                    problem("%s %s %dx%d changed a flat picture" % (name, kw, w, h))


def test_timing():
    times = {}
    for threads in (1, 0):
        best = None
        for _ in range(3):
            r = subprocess.run([BINS["fast"], "time", "4000", "3000", "10", str(threads)], capture_output=True, text=True)
            if r.returncode:
                problem("timing run failed: %s" % r.stderr)
                return
            t = [float(x) for x in r.stdout.split()]
            best = t if best is None else [min(a, b) for a, b in zip(best, t)]
        times[threads] = best
    print("timing: gaussian r=10 on 4000x3000: %.3f s single-threaded (buffer), %.3f s (layer, tiles); "
          "%.3f s / %.3f s with %d threads" % (times[1][0], times[1][1], times[0][0], times[0][1], os.cpu_count())
          ) if VERBOSE else None
    if times[1][0] > 2.0:
        problem("gaussian r=10 4000x3000 took %.2f s single-threaded" % times[1][0])


def main():
    global BINS
    BINS = build()
    for t in (test_luts, test_adjustments, test_gaussian, test_box_motion, test_unsharp_sharpen, test_median_pixelate,
              test_emboss_edges_noise_clouds, test_transparency, test_extremes, test_tile_making, test_tiles_and_previews,
              test_timing):
        info("-- " + t.__name__)
        t()
    subprocess.run(["rm", "-rf", TMP])
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
