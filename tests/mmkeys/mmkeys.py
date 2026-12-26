#!/usr/bin/env python3
"""mmkeys.py FOLDER: Movie Maker's timeline by the keyboard, in a session that's running: events grouped and ungrouped,
trimmed to the cursor, moved by frames, the cursor sent to their edges, the loop marked. Each time a project is opened,
the keys pressed, it's saved, and what's in the file looked at. Prints problems only."""
import os, re, subprocess, sys, time
from PIL import ImageGrab
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'harness'))
sys.dont_write_bytecode = True   # (nothing left in the source)
from place import place

work = sys.argv[1]
path = os.path.join(work, "keys.dpv")
PROJECT = """deskpad-video 1
video w=640 h=360 fps=30/1 loop_a=0 loop_b=0
track kind=video name="One" level=1 pan=0 mute=0 solo=0 height=62
event kind=color start=1 length=4 offset=0 fade_in=0 fade_out=0 level=1 group=1 trans=crossfade color=c03030
track kind=video name="Two" level=1 pan=0 mute=0 solo=0 height=62
event kind=color start=1 length=4 offset=0 fade_in=0 fade_out=0 level=1 group=1 trans=crossfade color=3030c0
"""
LANE, SECOND, W, H = 257, 42, 1000, 700


def x(*a):
    return subprocess.run(["xdotool", *map(str, a)], capture_output=True, text=True).stdout


def run(what, keys, check):
    with open(path, "w") as f:
        f.write(PROJECT)
    p = subprocess.Popen(["deskpad-moviemaker", path], stderr=subprocess.DEVNULL)
    try:
        for _ in range(60):
            time.sleep(0.25)
            w = x("search", "--onlyvisible", "--pid", p.pid).split()
            if w:
                break
        else:
            print(f"{what}: Movie Maker didn't open")
            return
        x("windowsize", "--sync", w[-1], W, H)
        time.sleep(1)
        left, top = place(w[-1])[:2]
        # (the second track's event, two seconds in: found by its colour, wherever the layout has it)
        im = ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB")
        cx = left + LANE + SECOND * 2
        ys = [y for y in range(top + H // 2, top + H) if near(im.getpixel((cx, y)), (0x30, 0x30, 0xc0))]
        if not ys:
            print(f"{what}: the event isn't on the timeline")
            return
        x("mousemove", cx, ys[len(ys) // 2], "click", 1)
        time.sleep(0.4)
        for k in keys.split():
            x("key", k)
            time.sleep(0.25)
        x("key", "ctrl+s")
        time.sleep(0.8)
        got = open(path).read()
        ev = [dict(re.findall(r"(\w+)=(\S+)", l)) for l in got.splitlines() if l.startswith("event")]
        mk = [round(float(m), 3) for m in re.findall(r"^marker t=(\S+)", got, re.M)]
        loop = tuple(round(float(v), 3) for v in re.search(r"loop_a=(\S+) loop_b=(\S+)", got).groups())
        said = check(ev, mk, loop)
        if said is not True:
            print(f"{what}: {said if said else 'not right'}: {[(e['start'], e['length'], e['group'], e['color']) for e in ev]} markers {mk} loop {loop}")
    finally:
        p.kill()
        p.wait()


def near(a, b):
    return all(abs(p - q) < 24 for p, q in zip(a, b))


def at(ev, start, length):
    return len(ev) == 2 and all(abs(float(e["start"]) - start) < 1e-3 and abs(float(e["length"]) - length) < 1e-3 for e in ev)


run("U", "u", lambda e, m, l: len(e) == 2 and all(v["group"] == "0" for v in e))
run("U, then Delete: only the one clicked", "u Delete", lambda e, m, l: len(e) == 1 and e[0]["color"] == "c03030")
run("Delete, grouped", "Delete", lambda e, m, l: not e)
run("G", "u ctrl+a g", lambda e, m, l: len(e) == 2 and e[0]["group"] == e[1]["group"] != "0")
run("Alt+[", "Home ctrl+Right ctrl+Right ctrl+Right alt+bracketleft", lambda e, m, l: at(e, 3, 2))
run("Alt+]", "Home ctrl+Right ctrl+Right ctrl+Right alt+bracketright", lambda e, m, l: at(e, 1, 2))
run("Alt+], the cursor outside", "Home alt+bracketright", lambda e, m, l: at(e, 1, 4))
run("the keypad's 6 and 4", "KP_6 KP_6 KP_6 KP_4", lambda e, m, l: at(e, 1 + 2 / 30, 4))
run("[ and ]", "bracketleft m bracketright m", lambda e, m, l: m == [1, 5])
run("Ctrl+Alt+arrows", "Home ctrl+alt+Right m ctrl+alt+Right m ctrl+alt+Left m", lambda e, m, l: m == [1, 5, 1])
run("I and O", "Home ctrl+Right ctrl+Right i ctrl+Right ctrl+Right o", lambda e, m, l: l == (2, 4))
run("undo", "u alt+bracketleft ctrl+z", lambda e, m, l: at(e, 1, 4) and e[0]["group"] == e[1]["group"] == "1")
