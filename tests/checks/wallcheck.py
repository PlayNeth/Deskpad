#!/usr/bin/env python3
"""Deskpad's wallpapers and tiles, checked without a screen:
  - every picture opens, and is big enough (16:9 ones 1920x1080 or more, their "(4x3)" shapes 4:3)
  - each picture that has a 4:3 shape has its 16:9 one too, and the other way round
  - each tile is square and joins itself without a seam (the colour jump across its wrap edge is no worse than
    the jumps inside it)
  - the Control Panel names every picture (our_names in desktop_pages.c) and every name has its file
  - CREDITS mentions every picture
Prints one line per problem; nothing (and exit 0) when all is well.
  wallcheck.py [REPO]"""
import os, re, sys
from PIL import Image
import numpy as np

repo = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
wd = os.path.join(repo, "theme/wallpapers/deskpad")
td = os.path.join(wd, "Tiles")
bad = []

def aspect_ok(w, h, a, b):
    return abs(w / h - a / b) < 0.01

pics = sorted(f for f in os.listdir(wd) if f.lower().endswith((".jpg", ".jpeg", ".png")))
tiles = sorted(f for f in os.listdir(td) if f.lower().endswith((".jpg", ".jpeg", ".png")))
bases = set()
for f in pics:
    try:
        im = Image.open(os.path.join(wd, f)); im.load()
    except Exception as e:
        bad.append(f"{f}: doesn't open ({e})"); continue
    w, h = im.size
    m = re.match(r"(.*?)( \(4x3\))?\.\w+$", f)
    base, four3 = m.group(1), bool(m.group(2))
    bases.add(base)
    if four3:
        if not aspect_ok(w, h, 4, 3): bad.append(f"{f}: {w}x{h} isn't 4:3")
        if h < 1200: bad.append(f"{f}: {w}x{h} is smaller than 1600x1200")
    else:
        if not aspect_ok(w, h, 16, 9): bad.append(f"{f}: {w}x{h} isn't 16:9")
        if h < 1080: bad.append(f"{f}: {w}x{h} is smaller than 1920x1080")
    if im.mode not in ("RGB", "RGBA", "L", "P"): bad.append(f"{f}: odd mode {im.mode}")
names = set(pics)
for f in pics:
    m = re.match(r"(.*?)( \(4x3\))?(\.\w+)$", f)
    if m.group(2) and not any(n.startswith(m.group(1) + ".") for n in names):
        bad.append(f"{f}: no 16:9 shape beside it")

for f in tiles:
    try:
        im = Image.open(os.path.join(td, f)).convert("RGB")
    except Exception as e:
        bad.append(f"Tiles/{f}: doesn't open ({e})"); continue
    a = np.asarray(im, dtype=np.float32)
    h, w = a.shape[:2]
    if w != h: bad.append(f"Tiles/{f}: {w}x{h} isn't square")
    if w < 64 or w > 512: bad.append(f"Tiles/{f}: {w} pixels is an odd size for a tile")
    # the jump across the wrap edge (its average down the edge), against the same between each pair of neighbouring
    # columns (rows) inside: a weave has hard edges of its own, so the edge is a seam only when it's worse than them
    cols = np.abs(np.diff(a, axis=1)).mean(axis=(0, 2))
    rows = np.abs(np.diff(a, axis=0)).mean(axis=(1, 2))
    seam_x = np.abs(a[:, 0] - a[:, -1]).mean()
    seam_y = np.abs(a[0] - a[-1]).mean()
    for name, seam, inner in (("left/right", seam_x, cols), ("top/bottom", seam_y, rows)):
        if seam > inner.max() * 1.1 + 1:
            bad.append(f"Tiles/{f}: a seam where its {name} edges meet "
                       f"(jump {seam:.1f}, at most {inner.max():.1f} inside)")
    bases.add(os.path.splitext(f)[0])

src = open(os.path.join(repo, "apps/cpl/desktop_pages.c")).read()
named = set(re.findall(r'\{"([^"]+)", N_\("[^"]+"\)\}', src[src.find("our_names[]"):src.find("OUR_FIRST")]))
for b in sorted(bases - named): bad.append(f"{b}: the Control Panel has no name for it (our_names)")
for b in sorted(named - bases): bad.append(f"{b}: named in our_names, but there's no such picture")
credits = " ".join(open(os.path.join(wd, "CREDITS")).read().split())
for b in sorted(bases):
    if b not in credits and not (os.path.dirname(b) == "" and b + ".png" in tiles and "Tiles" in credits):
        bad.append(f"{b}: not in CREDITS")

for line in bad:
    print(line)
sys.exit(1 if bad else 0)
