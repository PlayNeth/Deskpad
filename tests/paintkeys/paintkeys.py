#!/usr/bin/env python3
"""paintkeys.py FOLDER: Alt with the mouse in Paint's advanced mode, in a session that's running with Deskpad's window
manager: it zooms out and takes away from a selection there (and Shift makes a square), and moves the window elsewhere (as the window manager has
it); and Help > Keyboard Shortcuts, which opens Help at the program's own page, in Paint and in Movie Maker. Prints
problems only."""
import glob, os, re, subprocess, sys, time
from PIL import Image, ImageGrab

work = sys.argv[1]
mark = f"DISPLAY={os.environ['DISPLAY']}".encode()   # (this session's processes)
env = dict(os.environ, LC_ALL="C.UTF-8", LANGUAGE="")


def x(*a):
    return subprocess.run(["xdotool", *map(str, a)], capture_output=True, text=True).stdout


def key(*k):
    for one in k:
        x("key", one)
        time.sleep(0.4)


def pointer(x0, y0, x1, y1, *held):
    """a drag, or a click where it ends where it began, with keys held"""
    x("mousemove", x0, y0)
    for k in held:
        x("keydown", k)
    x("mousedown", 1, "mousemove", (x0 + x1) // 2, (y0 + y1) // 2, "mousemove", x1, y1, "mouseup", 1)
    for k in held:
        x("keyup", k)
    time.sleep(0.5)


def title(w):
    return x("getwindowname", w).strip()


def place(w):
    return x("getwindowgeometry", w)


def program(*a):
    """it and its window, (None, None) when it doesn't come up"""
    p = subprocess.Popen(a, env=env, stderr=subprocess.DEVNULL)
    for _ in range(60):
        time.sleep(0.25)
        w = x("search", "--onlyvisible", "--pid", p.pid).split()
        if w:
            time.sleep(1)
            x("windowactivate", w[-1])
            time.sleep(0.5)
            return p, w[-1]
    print(f"{a[0]}: it didn't open")
    p.kill()
    p.wait()
    return None, None


def helps():
    """the topics Help's open at: {process: topic}"""
    got = {}
    for f in glob.glob("/proc/[0-9]*/cmdline"):
        try:
            a = open(f, "rb").read().split(b"\0")
            if os.path.basename(a[0]) == b"deskpad-help" and mark in open(f[:-7] + "environ", "rb").read().split(b"\0"):
                got[int(f.split("/")[2])] = a[1].decode()
        except OSError:
            pass
    return got


def shortcuts(what, topic):
    was = helps()
    key("alt+h", "Down", "Return")   # (its first item is lit: Help Topics)
    time.sleep(1.5)
    new = {p: t for p, t in helps().items() if p not in was}
    if list(new.values()) != [topic]:
        print(f"{what}: Help > Keyboard Shortcuts opened {list(new.values())}, not {topic}")
    for p in new:
        os.kill(p, 15)
    time.sleep(0.5)


path = os.path.join(work, "white.png")
Image.new("RGB", (300, 200), (255, 255, 255)).save(path)
p, w = program("deskpad-paint", path)
if p:
    if "%" in title(w):   # (as it was left: in advanced mode)
        key("ctrl+shift+a")
    shortcuts("Paint", "paint-keys")
    x("windowactivate", w)
    key("ctrl+shift+a", "ctrl+1")
    # (the picture, found by its white, in the gray round it)
    im = ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB")
    white, gray = (255, 255, 255), (128, 128, 128)
    box = next(((i, y) for y in range(100, im.height - 200) for i in range(41, im.width - 300)
                if im.getpixel((i, y)) == white and im.getpixel((i - 1, y)) == gray == im.getpixel((i, y - 1)) and
                im.getpixel((i + 299, y + 199)) == white and im.getpixel((i + 300, y + 199)) == gray), None)
    if not box:
        print("the picture isn't on the screen")
    else:
        X, Y = box
        was = place(w)
        key("z")
        pointer(X + 150, Y + 100, X + 150, Y + 100)
        if "@ 200%" not in title(w):
            print(f"the Zoom tool's click: {title(w)}, not 200%")
        pointer(X + 150, Y + 100, X + 150, Y + 100, "alt")
        if "@ 100%" not in title(w):
            print(f"Alt and the Zoom tool's click: {title(w)}, not 100%")
        key("ctrl+0", "ctrl+1", "m")
        pointer(X + 50, Y + 50, X + 250, Y + 150)
        pointer(X + 150, Y + 20, X + 280, Y + 180, "alt")
        key("alt+BackSpace", "ctrl+d")
        im = ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB")
        for at, want, why in ((100, (0, 0, 0), "still selected"), (200, (255, 255, 255), "taken away by Alt")):
            if im.getpixel((X + at, Y + 100)) != want:
                print(f"the selection: {im.getpixel((X + at, Y + 100))} where it's {why}")
        # (Shift, once the drag's begun: 120 x 60 gone, a square of 120)
        key("ctrl+z", "ctrl+z")
        x("mousemove", X + 50, Y + 50, "mousedown", 1, "mousemove", X + 80, Y + 60)
        x("keydown", "shift", "mousemove", X + 120, Y + 80, "mousemove", X + 170, Y + 110, "mouseup", 1, "keyup", "shift")
        key("alt+BackSpace", "ctrl+d")
        im = ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB")
        for (i, j), want in (((168, 168), (0, 0, 0)), ((172, 100), (255, 255, 255)), ((100, 172), (255, 255, 255))):
            if im.getpixel((X + i, Y + j)) != want:
                print(f"a square by Shift, 120 a side: {im.getpixel((X + i, Y + j))} at {(i - 50, j - 50)} of it")
        if place(w) != was:
            print("Alt and the mouse moved the window in advanced mode")
        shortcuts("Paint's advanced mode", "paint-keys")
        x("windowactivate", w)
        key("ctrl+shift+a")
        was = place(w)
        pointer(X + 150, Y + 100, X + 190, Y + 130, "alt")
        if place(w) == was:
            print("Alt and a drag didn't move the window out of advanced mode")
    p.kill()
    p.wait()
p, w = program("deskpad-moviemaker")
if p:
    shortcuts("Movie Maker", "movie-maker-keys")
    p.kill()
    p.wait()
