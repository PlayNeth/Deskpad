#!/usr/bin/env python3
"""Display Properties' background preview, checked against the picture itself: for each of Deskpad's wallpapers
(Fill) and tiles (Tile), the Control Panel is opened on it in the harness, the little monitor's screen grabbed, and
compared with the desktop it stands for, shrunk properly (an area average). A preview that shimmers into stripes,
shows the wrong picture, or the wrong part of it, comes out far from that. Prints one line per picture (its
difference, 0-255) and FAIL for those past the limit; exit 1 when any failed.
  wallpreview.py [REPO] [LIMIT]       (needs the harness's session: run.sh starts it; WP_BIN: where the programs are)"""
import os, subprocess, sys, tempfile, time, re
from PIL import Image, ImageFilter
import numpy as np

repo = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
limit = float(sys.argv[2]) if len(sys.argv) > 2 else 3.0
TMP = os.environ.get("WORK") or tempfile.mkdtemp(prefix="deskpad-tests-")
conf = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"), "deskpad/deskpad.conf")   # (the session's)
wd = os.path.join(repo, "theme/wallpapers/deskpad")
env = dict(os.environ, LANG="pt_BR.UTF-8", PATH=os.environ.get("WP_BIN", repo) + ":" + os.environ["PATH"],   # (WP_BIN: another build's programs)
           DESKPAD_WALLPAPERDIR=wd)   # (the harness's: run it after harness/env.sh)

def sh(cmd):
    return subprocess.run(cmd, shell=True, env=env, capture_output=True, text=True).stdout

def screen_size():
    m = re.search(r"dimensions:\s+(\d+)x(\d+)", sh("xdpyinfo"))
    return int(m.group(1)), int(m.group(2))

original = open(conf).read()

def set_bg(pic, fit):
    s = re.sub(r"\n\[desktop\][^\[]*", "\n", original)
    open(conf, "w").write(s.rstrip("\n") + f"\n\n[desktop]\nwallpaper = {pic}\nfit = {fit}\ncolor = #3a6ea5\n")

def grab():
    """the Control Panel opened on the Background page; the window's picture"""
    p = subprocess.Popen(["deskpad-control", "display"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wid = ""
    for _ in range(40):
        time.sleep(0.25)
        wid = sh("xdotool search --onlyvisible --name 'Propriedades de v' | head -1").strip()
        if wid:
            break
    time.sleep(1.5)
    img = None
    if wid:
        sh(f"import -window {wid} {TMP}/wp-grab.png")
        img = Image.open(f"{TMP}/wp-grab.png").convert("RGB")
    p.terminate()
    p.wait()
    return img

def screen_rect(img):
    """the monitor's screen: where the background colour alone fills it ((None) chosen)"""
    a = np.asarray(img).astype(int)
    m = (np.abs(a - [0x3a, 0x6e, 0xa5]).sum(axis=2) < 6)
    m[:, -120:] = False   # (the colour box's swatch, beside the list: not the monitor)
    ys, xs = np.nonzero(m[:200])
    return xs.min(), ys.min(), xs.max() + 1, ys.max() + 1

def desktop(pic, fit, W, Hh):
    im = Image.open(pic).convert("RGB")
    if fit == "tile":
        d = Image.new("RGB", (W, Hh))
        for y in range(0, Hh, im.height):
            for x in range(0, W, im.width):
                d.paste(im, (x, y))
        return d
    # Fill: the picture's shape nearest the screen's, covering it, centred
    base, ext = os.path.splitext(pic)
    alt = base + " (4x3)" + ext
    if abs(W / Hh - 4 / 3) < abs(W / Hh - 16 / 9) and os.path.exists(alt):
        im = Image.open(alt).convert("RGB")
    s = max(W / im.width, Hh / im.height)
    im = im.resize((round(im.width * s), round(im.height * s)), Image.BOX)
    x, y = (im.width - W) // 2, (im.height - Hh) // 2
    return im.crop((x, y, x + W, y + Hh))

W, Hh = screen_size()
set_bg("", "fill")
g = grab()
if g is None:
    print("the Control Panel didn't open"); sys.exit(2)
x0, y0, x1, y1 = screen_rect(g)
pics = [os.path.join(wd, f) for f in sorted(os.listdir(wd))
        if f.lower().endswith((".jpg", ".png")) and "(4x3)" not in f]
tiles = [os.path.join(wd, "Tiles", f) for f in sorted(os.listdir(os.path.join(wd, "Tiles"))) if f.endswith(".png")]
failed = 0
try:
    for pic in pics + tiles:
        fit = "tile" if "/Tiles/" in pic else "fill"
        set_bg(pic, fit)
        g = grab()
        name = os.path.relpath(pic, wd)
        if g is None:
            print(f"FAIL {name}: the Control Panel didn't open"); failed += 1; continue
        # (both softened a little: a fine weave a half pixel over isn't wrong, but stripes that aren't in the picture,
        # or the wrong part of it, still are)
        soft = ImageFilter.GaussianBlur(1.2)
        got = np.asarray(g.crop((x0, y0, x1, y1)).filter(soft)).astype(float)
        ref = np.asarray(desktop(pic, fit, W, Hh).resize((x1 - x0, y1 - y0), Image.BOX).filter(soft)).astype(float)
        diff = np.abs(got - ref).mean()
        bad = diff > limit
        failed += bad
        print(f"{'FAIL' if bad else 'ok  '} {name}: {diff:.1f}")
        if bad:
            Image.fromarray(np.hstack([got, ref]).astype(np.uint8)).save(f"{TMP}/wp-fail-{os.path.splitext(os.path.basename(pic))[0]}.png")
finally:
    open(conf, "w").write(original)
sys.exit(1 if failed else 0)
