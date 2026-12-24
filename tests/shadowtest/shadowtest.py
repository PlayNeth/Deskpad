#!/usr/bin/env python3
"""shadowtest.py FOLDER WIDTH HEIGHT: menus' shadows, in a session that's running (movie and shade built in the folder).
Over a window that's still, or changes now and then, the shadow is what's there now, darkened; over one that moves there's
none till that has stopped, and one that begins to move has it put away for good: it never comes and goes. And when the menus are gone, everything's as it was, to the pixel. Prints problems
only."""
import os, subprocess, sys, time
from PIL import Image, ImageChops, ImageGrab

work, W, H = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])


def x(*a):
    subprocess.run(["xdotool", *map(str, a)], capture_output=True)


def start(on=True):
    if on:
        x("mousemove", 30, H - 12, "click", 1)
        time.sleep(1)
    else:
        x("key", "Escape")
        time.sleep(0.2)
        x("key", "Escape")
        time.sleep(0.6)


def look(what, good=0, bare=0):
    g, b, wrong = map(int, subprocess.run([work + "/shade", str(H - 300), "120", "1.5"], capture_output=True, text=True).stdout.split())
    if os.environ.get("VERBOSE"):
        print(what, g, b, wrong, file=sys.stderr)
    if wrong > 5 or g < good or b < bare:
        print(f"{what}: right {g / 10}% of the time, none {b / 10}%, wrong {wrong / 10}%")


def shot():
    return ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB").crop((0, 0, W - 160, H))   # (but for the clock)


def same(what, was, part=lambda im: im):
    """as it was, given a moment for the last menu to close"""
    for _ in range(12):
        box = ImageChops.difference(part(was), part(shot())).getbbox()
        if not box:
            return
        time.sleep(0.25)
    print(f"{what}: not as it was, in {box}")


def film(*a):
    p = subprocess.Popen([work + "/movie", *map(str, a)])
    time.sleep(1)
    return p


p = film(20, 5)
before = shot()
start()
look("over a window that's still", good=990)
first = shot()
for _ in range(2):   # (All Programs' folders one after another, quickly, then none)
    for y in (76, 128, 100, 116, 90, 150):
        x("mousemove", 330, H - 80), time.sleep(0.15), x("mousemove", 440, H - y), time.sleep(0.15)
x("mousemove", 330, H - 80), time.sleep(0.8), x("mousemove", 330, H - 128), time.sleep(1.2)
x("mousemove", 30, H - 12), time.sleep(0.6)
# (its row under the pointer may be lit: only the shadow below it, and past that)
same("the Start menu's shadow, after its folders", first, lambda im: im.crop((0, H - 27, W - 160, H)))
start(False)
same("the screen, after the Start menu", before)
p.kill()
p = film(0.5)
start()
look("over one that changes every two seconds", good=950)
start(False)
p.kill()
p = film(30, 105)
start()
look("over one that moves", bare=950)
time.sleep(3)
look("once that's still", good=990)
start(False)
p.kill()
for rate in (60, 12, 5, 2):   # (from the moment the menu opens: how many times the shadow comes, and how many it goes)
    p = film(rate)
    x("mousemove", 30, H - 12, "click", 1)
    came, went = map(int, subprocess.run([work + "/shade", str(H - 300), "120", "4", "turns"], capture_output=True, text=True).stdout.split())
    if came < 0:
        print(f"over one that draws {rate} times a second: the menu was not found")
    elif came > 1 or went > 1 or (rate > 9 and came):
        print(f"over one that draws {rate} times a second: the shadow comes {came} times and goes {went}")
    start(False)
    p.kill()
    time.sleep(0.5)
time.sleep(10)   # (what's remembered of those is forgotten)
