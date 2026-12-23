#!/usr/bin/env python3
"""Every custom scroll bar of the office programs and Paint, used as a person does: arrow pressed and held, track,
thumb dragged there and back. What it scrolls has to move, stay moved, and come back. (a 1280x900 display, deskpad running: run.sh sees to both)
barcheck.py [DIR of programs] [only]; silent = fine      (BARFILES: where its documents are)"""
import os, subprocess as S, sys, tempfile, time
from PIL import Image, ImageChops
BIN = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ONLY = sys.argv[2] if len(sys.argv) > 2 else ""
D = tempfile.mkdtemp(); SRC = os.environ.get("BARFILES") or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "barcheck")
SHOTS = os.environ.get("SHOTS")
bad = 0

def x(*a): S.run(["xdotool", *map(str, a)], check=False)
def look(box):
    S.run(["import", "-window", "root", D + "/s.png"])
    return Image.open(D + "/s.png").convert("RGB").crop(box)
def far(a, b):
    d = ImageChops.difference(a, b).convert("L").point(lambda v: 255 if v > 24 else 0)
    return d.histogram()[255] / (d.width * d.height)
def at(up, c, p): return (c, p) if up else (p, c)

def bar(name, up, c, lo, hi, box):
    """up: an upright one, at x = c from lo's arrow to hi's; or lying at y = c"""
    global bad
    def say(ok, what, v):
        global bad
        if not ok: bad += 1; print(f"{name}: {what} ({v:.4f})")
        elif os.environ.get("ALL"): print("  ok", name, what, f"{v:.4f}")
    M = .0025
    def hold(p, t):
        x("mousemove", *at(up, c, p)); x("mousedown", 1); time.sleep(t)
    def let(): x("mouseup", 1); time.sleep(.35)
    hold(lo, 5); let(); start = look(box)
    hold(hi, .12); let(); a = look(box); say(far(start, a) > M, "the arrow doesn't scroll", far(start, a))
    hold(hi, .15); b = look(box); time.sleep(1.2); e = look(box); let(); f = look(box)
    say(far(b, e) > M, "the arrow held doesn't go on", far(b, e)); say(far(a, f) > M, "it goes back when let go", far(a, f))
    hold(lo, 5); let(); g = look(box); say(far(start, g) < M, "the first arrow doesn't come back", far(start, g))
    hold(hi - 22, .12); let(); a = look(box); say(far(start, a) > M, "the track doesn't scroll", far(start, a))
    hold(lo, 5); let()
    hold(lo + 14, .1); mid = (lo + hi) // 2
    for i in range(1, 9): x("mousemove", *at(up, c, lo + 14 + (mid - lo) * i // 8)); time.sleep(.04)
    time.sleep(.3); a = look(box); say(far(start, a) > M, "the thumb doesn't drag", far(start, a))
    let(); b = look(box); say(far(a, b) < M, "it jumps when the thumb's let go", far(a, b))
    if SHOTS: S.run(["import", "-window", "root", f"{SHOTS}/{name.replace(' ', '-')}.png"])
    hold(lo + 14 + (mid - lo), .1); x("mousemove", *at(up, c, lo - 30)); time.sleep(.3); let()
    b = look(box); say(far(start, b) < M, "the thumb doesn't come back", far(start, b))

def run(prog, f, steps, *bars):
    bars = [b for b in bars if ONLY in b[0]]
    if not bars: return
    p = S.Popen([f"{BIN}/deskpad-{prog}", f], stdout=S.DEVNULL, stderr=S.DEVNULL); time.sleep(4)
    w = S.run(["xdotool", "getactivewindow"], capture_output=True, text=True).stdout.strip()
    x("windowmove", w, 60, 40, "windowsize", w, 1000, 800); time.sleep(1)
    for s in steps:
        if s[0] == "wheel": x("mousemove", s[1], s[2]); x("keydown", "Control_L"); x("click", "--repeat", s[3], "--delay", 60, 4); x("keyup", "Control_L"); time.sleep(4)
        elif s[0] == "click": x("mousemove", s[1], s[2], "click", 1)
        else: x("key", *s)
        time.sleep(.8)
    for b in bars: bar(*b)
    if p.poll() is not None: print(prog, "is gone:", p.returncode)
    p.kill(); p.wait(); time.sleep(.5)

far_ = (300, 200, 1000, 690)
run("write", SRC + "/long.txt", [], ("write", 1, 1051, 149, 811, (150, 170, 1000, 780)))
run("write", SRC + "/long.txt", [("wheel", 500, 400, 10)], ("write large", 1, 1051, 149, 795, (150, 170, 1000, 770)), ("write sideways", 0, 811, 70, 1035, (150, 170, 1000, 770)))
run("show", SRC + "/s.pptx", [], ("show's slides", 1, 240, 129, 781, (68, 140, 225, 770)), ("show's notes", 1, 1051, 721, 781, (260, 716, 1040, 785)))
run("show", SRC + "/s.pptx", [("click", 600, 750)], ("show's notes being typed", 1, 1051, 721, 781, (260, 716, 1040, 785)))
run("show", SRC + "/pic.pptx", [("wheel", 600, 400, 8)], ("show's slide", 1, 1051, 129, 692, far_), ("show's slide sideways", 0, 702, 264, 1035, (265, 150, 1000, 680)))
run("folio", SRC + "/long.pdf", [], ("folio's pages", 1, 240, 161, 809, (68, 180, 225, 790)), ("folio", 1, 1051, 131, 809, far_))
run("folio", SRC + "/long.pdf", [("wheel", 600, 400, 6)], ("folio sideways", 0, 809, 272, 1035, (270, 150, 1000, 780)))
run("sheet", SRC + "/t.csv", [], ("sheet", 1, 1050, 159, 789, (110, 170, 1030, 780)), ("sheet sideways", 0, 808, 616, 1035, (110, 170, 1030, 780)))
run("paint", SRC + "/n.png", [("ctrl+1",)], ("paint", 1, 796, 126, 792, (120, 150, 770, 780)), ("paint sideways", 0, 809, 104, 782, (120, 150, 770, 780)))
sys.exit(bad > 0)
