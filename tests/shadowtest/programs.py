#!/usr/bin/env python3
"""programs.py FOLDER PROGRAMS HEIGHT: the shadows of the menus of Deskpad's own programs, and of the Start menu over each of
them, as they're used: with something typed, the caret blinking. Once it's there a shadow doesn't change by a pixel; and
the caret blinks all the same, and is all that's drawn. Prints problems only."""
import os, subprocess, sys, time
from PIL import ImageChops, ImageGrab

work, progs, H = sys.argv[1], sys.argv[2], int(sys.argv[3])
CARET = 'write notepad cmd'.split()   # (typed in as they open)


def x(*a):
    return subprocess.run(["xdotool", *map(str, a)], capture_output=True, text=True).stdout.split()


def watched(what, *do, later=None, typed=()):
    s = subprocess.Popen([work + "/strip", "2.6"], stdout=subprocess.PIPE, text=True)
    time.sleep(0.2)
    for a in do:
        x(*a)
    if later or typed:   # (with its shadow there)
        time.sleep(1.2)
    for k in typed:
        x("key", k), time.sleep(0.13)
    if later:
        for k in range(3):
            x("set_window", "--name", f"{later[1]} {k}", later[0]), time.sleep(0.4)
    r = s.communicate()[0].split()
    if len(r) < 4:
        print(f"{what}: no menu came")
    elif int(r[0]):
        print(f"{what}: its shadow changed {r[0]} times in 2.6 s")
    elif max(int(r[1]), int(r[2])) < 25:
        print(f"{what}: it has no shadow (darker by {r[1]} and {r[2]})")
    x("key", "Escape"), time.sleep(0.2), x("key", "Escape"), time.sleep(0.4)


for n in "sheet write show notepad folio explorer moviemaker cmd".split():
    home = f"{work}/home-{n}"
    os.makedirs(home + "/c/deskpad")
    env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home + "/c", XDG_DATA_HOME=home + "/d", XDG_CACHE_HOME=home + "/k", XDG_STATE_HOME=home + "/s")
    p = subprocess.Popen([progs + "/deskpad-" + n], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(100):
        time.sleep(0.1)
        if x("search", "--onlyvisible", "--pid", p.pid):
            break
    time.sleep(1)
    w = (x("getactivewindow") or ["0"])[0]
    if n != "sheet":   # (as it opens: the case it was found in)
        x("type", "--delay", 30, "abc"), time.sleep(0.3)
    if n != "cmd":   # (it has no menu bar)
        watched(f"{n}'s menu", ("mousemove", "--window", w, 28, 12, "click", 1))
    if n in CARET:
        c = subprocess.run([work + "/strip", "caret", "0", "0", "1024", str(H - 38)], capture_output=True, text=True).stdout.split()
        if len(c) < 3 or int(c[0]) < 2:
            print(f"{n}: its caret doesn't blink")
        elif int(c[1]) > 20 or int(c[2]) > 40:
            print(f"{n}: more than its caret is drawn as it blinks ({c[1]} x {c[2]})")
    x("key", "super+Up"), time.sleep(0.7)
    watched(f"the Start menu over {n}", ("mousemove", 30, H - 12, "click", 1))
    # (and its name changing meanwhile, which has its title and the taskbar drawn again, as the clock does each minute)
    if n == "write":
        watched(f"the Start menu, {n}'s name changing", ("mousemove", 30, H - 12, "click", 1), later=(w, n))
        # (and searched in: what's found is shown in the same menu, taller for some and never less wide, its shadow with it)
        watched(f"the Start menu over {n}, typed in", ("mousemove", 30, H - 12, "click", 1), typed="p a i n t BackSpace BackSpace BackSpace BackSpace e x Escape".split())
    p.kill(), p.wait()
    time.sleep(0.4)

# a window at each text size, laid out left to right and right to left, is whole again where the Start menu was
for lang in "en_US.UTF-8", "ar_EG.UTF-8":
    for size in 100, 125, 150, 175:
        home = f"{work}/home-{lang}-{size}"
        os.makedirs(home + "/c/deskpad")
        with open(home + "/c/deskpad/deskpad.conf", "w") as f:
            f.write(f"[accessibility]\ntext_size={size}\n")
        env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home + "/c", XDG_DATA_HOME=home + "/d", XDG_CACHE_HOME=home + "/k", XDG_STATE_HOME=home + "/s", LANG=lang)
        p = subprocess.Popen([progs + "/deskpad-explorer", "/usr"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(3), x("key", "super+Up"), time.sleep(1)
        seen = []
        for k in range(2):
            x("mousemove", 600, H - 60), time.sleep(0.4)
            seen.append(ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB").crop((0, 0, 1024, H - 30)))
            if not k:
                x("mousemove", 30, H - 12, "click", 1), time.sleep(0.6)
                for key in "p", "a", "Escape", "Escape":
                    x("key", key), time.sleep(0.3)
        left = ImageChops.difference(*seen).getbbox()
        if left:
            print(f"text at {size}%, {lang}: something's left in {left} where the Start menu was")
        p.kill(), p.wait(), time.sleep(0.4)
