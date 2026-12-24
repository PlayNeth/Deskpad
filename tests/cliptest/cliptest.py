#!/usr/bin/env python3
"""cliptest.py FOLDER: pictures through the clipboard, in a session that's running. The clipboard history's Edit: a
picture copied comes up in the screenshot editor, is drawn on and copied again, and the first one's still in the history.
Paint's advanced mode: Copy, Cut, Paste (a layer of its own) and Copy Merged; Free Transform and the arrows on what's
pasted. Prints problems only."""
import io, os, re, subprocess, sys, time
from PIL import Image, ImageGrab

work = sys.argv[1]
RED, GREEN, BLUE = (200, 40, 40), (40, 160, 60), (40, 80, 200)


def run(*a):
    return subprocess.run(a, capture_output=True).stdout


def key(*k):
    for one in k:
        run("xdotool", "key", one)
        time.sleep(0.4)


def give(im, name):
    p = os.path.join(work, name)
    im.save(p)
    subprocess.run(["xclip", "-selection", "clipboard", "-t", "image/png", "-i", p])
    time.sleep(1)


def take():
    """what's on the clipboard, or None"""
    d = subprocess.run(["timeout", "5", "xclip", "-selection", "clipboard", "-t", "image/png", "-o"], capture_output=True).stdout
    try:
        return Image.open(io.BytesIO(d)).convert("RGBA")
    except Exception:
        return None


def drag(x0, y0, x1, y1):
    run("xdotool", "mousemove", str(x0), str(y0), "mousedown", "1", "mousemove", str((x0 + x1) // 2), str((y0 + y1) // 2),
        "mousemove", str(x1), str(y1), "mouseup", "1")
    time.sleep(0.4)


def near(a, b):
    return all(abs(x - y) < 12 for x, y in zip(a, b))


def count(im, c):
    return sum(n for n, p in im.getcolors(1 << 24) if near(p, c + (255,)))


def expect(what, im, size, *colors):
    """im: of that size, with (color, about how many pixels) in it"""
    if im is None:
        print(f"{what}: no picture on the clipboard")
    elif im.size != size:
        print(f"{what}: {im.size}, not {size}")
    else:
        for c, n in colors:
            if abs(count(im, c) - n) > n * 0.02 + 5:
                print(f"{what}: {count(im, c)} pixels of {c}, not about {n}")


def history():
    p = subprocess.Popen(["deskpad-clipboard"])
    time.sleep(1.5)
    give(Image.new("RGB", (301, 201), BLUE), "blue.png")
    run("xdotool", "mousemove", "100", "100")
    subprocess.run(["deskpad-clipboard", "--show"])
    time.sleep(1)
    key("e")
    time.sleep(2)
    x, y = (1024 - 301) // 2, (768 - 201) // 2
    key("r")
    drag(x + 50, y + 50, x + 150, y + 100)
    key("ctrl+c")
    time.sleep(1.5)
    im = take()
    expect("Edit", im, (301, 201))
    if im and im.size == (301, 201):
        if not near(im.getpixel((5, 5)), BLUE + (255,)):
            print("Edit: it isn't the picture that was copied")
        if near(im.getpixel((100, 50)), BLUE + (255,)):
            print("Edit: what was drawn isn't in it")
    subprocess.run(["deskpad-clipboard", "--show"])   # (the first one is the second in the list now)
    time.sleep(1)
    key("Down", "Return")
    time.sleep(1)
    expect("the picture before Edit, chosen in the history", take(), (301, 201), (BLUE, 301 * 201))
    p.terminate()
    p.wait()


def green():
    """the green one's box on the screen, in the canvas"""
    im = ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).convert("RGB").crop((0, 0, 640, 700))
    return box_of(im, GREEN)


def box_of(im, c):
    px, w, h = im.load(), *im.size
    at = [(x, y) for y in range(0, h, 2) for x in range(0, w, 2) if near(px[x, y], c)]
    return (min(x for x, _ in at), min(y for _, y in at), max(x for x, _ in at) + 2, max(y for _, y in at) + 2) if at else None


def merged(what, *colors):
    key("ctrl+a", "ctrl+shift+c")
    time.sleep(1)
    im = take()
    expect(what, im, (400, 300), *colors)
    key("ctrl+d")
    return im


def slanted(what, held, at, area, first):
    """a corner dragged with keys held, as much green then as the shape's area says, and undone"""
    key("ctrl+t")
    for k in held:
        run("xdotool", "keydown", k)
    drag(*at)
    for k in reversed(held):
        run("xdotool", "keyup", k)
    key("Return")
    time.sleep(0.5)
    merged(f"Paint, Free Transform, {what}", (GREEN, area), (RED, 120000 - area))
    key("ctrl+z", "ctrl+z", "ctrl+z")
    im = merged(f"Paint, Free Transform, {what}, undone", (GREEN, 8000), (RED, 112000))
    if first and im and first.tobytes() != im.tobytes():
        print(f"Paint, Free Transform, {what}, undone: not as it was")


def transform():
    first = merged("Paint, before Free Transform", (GREEN, 8000), (RED, 112000))
    x0, y0, x1, y1 = green()
    key("ctrl+t")
    run("xdotool", "keydown", "shift")
    drag(x1, y1, x1 + 50, y1 + 40)
    run("xdotool", "keyup", "shift")
    key("Return")
    time.sleep(0.5)
    merged("Paint, Free Transform: half as large again", (GREEN, 18000), (RED, 102000))
    key("ctrl+z", "ctrl+z", "ctrl+z")   # (deselected, selected, transformed)
    im = merged("Paint, Free Transform undone", (GREEN, 8000), (RED, 112000))
    if first and im and first.tobytes() != im.tobytes():
        print("Paint, Free Transform undone: not as it was")
    key("ctrl+t")
    drag(x1 + 60, y0, x1 + 60, y1 + 60)   # (turned)
    key("Escape")
    im = merged("Paint, Free Transform given up", (GREEN, 8000), (RED, 112000))
    if first and im and first.tobytes() != im.tobytes():
        print("Paint, Free Transform given up: not as it was")
    slanted("a corner alone", ["ctrl"], (x1, y0, x1 + 40, y0 - 20), 8000 + (20 * 100 + 40 * 80) // 2, first)
    slanted("Perspective", ["ctrl", "alt", "shift"], (x0, y0, x0 + 20, y0 + 2), 8000 - 20 * 80, first)
    key("v", "Right", "Right", "shift+Down")
    im = merged("Paint, the arrows", (GREEN, 8000), (RED, 112000))
    if first and im:
        a, b = box_of(first, GREEN), box_of(im, GREEN)
        if (b[0] - a[0], b[1] - a[1]) != (2, 10):
            print(f"Paint, the arrows: moved by {(b[0] - a[0], b[1] - a[1])}, not (2, 10)")
    key("ctrl+z", "ctrl+z", "ctrl+z")   # (all of them one step)
    im = merged("Paint, the arrows undone", (GREEN, 8000), (RED, 112000))
    if first and im and first.tobytes() != im.tobytes():
        print("Paint, the arrows undone: not as it was")


def paint():
    """(begun in its plain mode, whatever was left)"""
    try:
        os.unlink(os.path.join(os.environ["XDG_CONFIG_HOME"], "deskpad", "paint.conf"))
    except OSError:
        pass
    f = os.path.join(work, "red.png")
    Image.new("RGB", (400, 300), RED).save(f)
    p = subprocess.Popen(["deskpad-paint", f])
    for _ in range(40):
        time.sleep(0.25)
        w = run("xdotool", "search", "--onlyvisible", "--pid", str(p.pid)).split()
        if w:
            break
    else:
        print("Paint didn't open")
        return
    run("xdotool", "windowsize", w[-1], "900", "660")
    time.sleep(1)
    conf = os.path.join(os.environ["XDG_CONFIG_HOME"], "deskpad", "paint.conf")
    for _ in range(10):   # (it says there that it's in it: on a busy machine the window may be up before it reads keys)
        key("ctrl+shift+a")
        time.sleep(2)
        if os.path.exists(conf) and any(re.match(r"advanced\s*=\s*(1|yes|true|on)", x) for x in open(conf)):
            break
    else:
        print("Paint didn't go into its advanced mode")
        p.kill()
        return
    key("ctrl+a", "ctrl+c")
    time.sleep(1)
    expect("Paint, Copy", take(), (400, 300), (RED, 120000))
    give(Image.new("RGB", (100, 80), GREEN), "green.png")
    key("ctrl+v")
    time.sleep(1)
    key("ctrl+a", "ctrl+shift+c")
    time.sleep(1)
    expect("Paint, Copy Merged", take(), (400, 300), (GREEN, 8000), (RED, 112000))
    key("ctrl+d")
    transform()
    key("ctrl+a", "ctrl+x")   # (the layer pasted is the one it's cut from)
    time.sleep(1)
    im = take()
    if im is None or count(im, GREEN) < 7900 or count(im, RED):
        print("Paint, Cut: not what was pasted, alone")
    key("ctrl+a", "ctrl+shift+c")
    time.sleep(1)
    expect("Paint, after Cut", take(), (400, 300), (RED, 120000))
    p.kill()
    p.wait()


history()
paint()
