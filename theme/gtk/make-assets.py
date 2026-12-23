#!/usr/bin/env python3
"""deskpad-gtk's pictures: check boxes, radio buttons, arrows, the scroll bar's checkerboard, the
trackbar's pointer, the title bar buttons. Drawn pixel by pixel in the Windows 2000 manner (each at 1x,
and at 2x by doubling the pixels, for HiDPI), into gtk-3.0/assets (GTK 4's is a link to it): what's there before is cleared, so the folder holds what this makes and
nothing else.  Needs Pillow.

    python3 make-assets.py            (run from anywhere; writes next to itself)
"""
import os
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "gtk-3.0", "assets")

FACE = (212, 208, 200, 255)
WHITE = (255, 255, 255, 255)
SHADOW = (128, 128, 128, 255)
DARK = (64, 64, 64, 255)
BLACK = (0, 0, 0, 255)
CLEAR = (0, 0, 0, 0)
SELTEXT = (255, 255, 255, 255)


def save(img, name):
    os.makedirs(OUT, exist_ok=True)
    img.save(os.path.join(OUT, name + ".png"))
    img.resize((img.width * 2, img.height * 2), Image.NEAREST).save(os.path.join(OUT, name + "@2.png"))


def canvas(w, h, fill=CLEAR):
    return Image.new("RGBA", (w, h), fill)


def px(img, x, y, c):
    if 0 <= x < img.width and 0 <= y < img.height:
        img.putpixel((x, y), c)


def hline(img, x0, x1, y, c):
    for x in range(x0, x1 + 1):
        px(img, x, y, c)


def vline(img, x, y0, y1, c):
    for y in range(y0, y1 + 1):
        px(img, x, y, c)


def rect(img, x, y, w, h, c):
    for yy in range(y, y + h):
        hline(img, x, x + w - 1, yy, c)


def sunken(img, x, y, w, h, inner):
    """the two-ring sunken edge of a field: gray/white outside, dark/face inside"""
    hline(img, x, x + w - 2, y, SHADOW)
    vline(img, x, y, y + h - 2, SHADOW)
    hline(img, x, x + w - 1, y + h - 1, WHITE)
    vline(img, x + w - 1, y, y + h - 1, WHITE)
    hline(img, x + 1, x + w - 3, y + 1, DARK)
    vline(img, x + 1, y + 1, y + h - 3, DARK)
    hline(img, x + 1, x + w - 2, y + h - 2, FACE)
    vline(img, x + w - 2, y + 1, y + h - 2, FACE)
    rect(img, x + 2, y + 2, w - 4, h - 4, inner)


def raised(img, x, y, w, h, fill=FACE):
    """a button's edge: white/dark outside, face/gray inside"""
    rect(img, x, y, w, h, fill)
    hline(img, x, x + w - 2, y, WHITE)
    vline(img, x, y, y + h - 2, WHITE)
    hline(img, x, x + w - 1, y + h - 1, DARK)
    vline(img, x + w - 1, y, y + h - 1, DARK)
    hline(img, x + 1, x + w - 2, y + h - 2, SHADOW)
    vline(img, x + w - 2, y + 1, y + h - 2, SHADOW)


def pressed(img, x, y, w, h, fill=FACE):
    rect(img, x, y, w, h, fill)
    hline(img, x, x + w - 1, y, DARK)
    vline(img, x, y, y + h - 1, DARK)
    hline(img, x + 1, x + w - 1, y + h - 1, WHITE)
    vline(img, x + w - 1, y + 1, y + h - 1, WHITE)
    hline(img, x + 1, x + w - 2, y + 1, SHADOW)
    vline(img, x + 1, y + 1, y + h - 2, SHADOW)


# ---- check boxes: 13x13, a sunken white box (face when disabled or pressed), the tick drawn in ----

TICK = [(3, 5), (3, 6), (3, 7), (4, 6), (4, 7), (4, 8), (5, 7), (5, 8), (5, 9), (6, 6), (6, 7), (6, 8),
        (7, 5), (7, 6), (7, 7), (8, 4), (8, 5), (8, 6), (9, 3), (9, 4), (9, 5)]


def check(state, enabled, hot=False):
    img = canvas(13, 13)
    sunken(img, 0, 0, 13, 13, FACE if (not enabled or hot) else WHITE)
    mark = BLACK if enabled else SHADOW
    if state == "checked":
        for (x, y) in TICK:
            px(img, x, y, mark)
    elif state == "mixed":   # the tick in gray, as Windows showed the third state (here: a bar, clearer); black
        rect(img, 3, 5, 7, 3, BLACK if enabled and hot else SHADOW)   # while it's held down, or it'd be the disabled one
    return img


# ---- radio buttons: 12x12, a round sunken well ----

RING_OUT_DARK = [(4, 0), (5, 0), (6, 0), (7, 0), (2, 1), (3, 1), (8, 1), (9, 1), (1, 2), (1, 3), (0, 4), (0, 5),
                 (0, 6), (0, 7), (1, 8), (1, 9)]          # gray: top and left, outside
RING_OUT_LIGHT = [(10, 2), (10, 3), (11, 4), (11, 5), (11, 6), (11, 7), (10, 8), (10, 9), (2, 10), (3, 10),
                  (8, 10), (9, 10), (4, 11), (5, 11), (6, 11), (7, 11)]   # white: bottom and right
RING_IN_DARK = [(4, 1), (5, 1), (6, 1), (7, 1), (2, 2), (3, 2), (8, 2), (9, 2), (2, 3), (1, 4), (1, 5), (1, 6),
                (1, 7), (2, 8)]
RING_IN_LIGHT = [(9, 3), (10, 4), (10, 5), (10, 6), (10, 7), (9, 8), (2, 9), (3, 9), (8, 9), (9, 9), (4, 10),
                 (5, 10), (6, 10), (7, 10)]
DOT = [(5, 4), (6, 4), (4, 5), (5, 5), (6, 5), (7, 5), (4, 6), (5, 6), (6, 6), (7, 6), (5, 7), (6, 7)]


def radio(on, enabled, hot=False):
    img = canvas(12, 12)
    inner = FACE if (not enabled or hot) else WHITE
    for y in range(2, 10):   # the well
        for x in range(2, 10):
            if (x, y) not in ((2, 2), (9, 2), (2, 9), (9, 9)):
                px(img, x, y, inner)
    for p in RING_OUT_DARK:
        px(img, *p, SHADOW)
    for p in RING_OUT_LIGHT:
        px(img, *p, WHITE)
    for p in RING_IN_DARK:
        px(img, *p, DARK)
    for p in RING_IN_LIGHT:
        px(img, *p, FACE)
    if on:
        for p in DOT:
            px(img, *p, BLACK if enabled else SHADOW)
    return img


# ---- arrows: the black triangles of scroll bars, combo boxes, spin buttons and menus ----

def triangle(direction, size, color, emboss=False):
    """size: the length of its base (odd); its height is (size + 1) / 2"""
    hgt = (size + 1) // 2
    w, h = (size, hgt) if direction in ("up", "down") else (hgt, size)
    img = canvas(w + (1 if emboss else 0), h + (1 if emboss else 0))
    def draw(dx, dy, c):
        for i in range(hgt):
            span = size - 2 * i
            if direction == "down":
                hline(img, dx + i, dx + i + span - 1, dy + i, c)
            elif direction == "up":
                hline(img, dx + i, dx + i + span - 1, dy + hgt - 1 - i, c)
            elif direction == "right":
                vline(img, dx + i, dy + i, dy + i + span - 1, c)
            else:
                vline(img, dx + hgt - 1 - i, dy + i, dy + i + span - 1, c)
    if emboss:   # (disabled: gray, with a white one a pixel down and right, as Windows drew it)
        draw(1, 1, WHITE)
    draw(0, 0, color)
    return img


def arrow_box(direction, w, h, size, enabled=True):
    """an arrow centered in a transparent w x h box (so it sits where GTK puts an icon)"""
    img = canvas(w, h)
    t = triangle(direction, size, BLACK if enabled else SHADOW, emboss=not enabled)
    e = 0 if enabled else 1   # (the white one's pixel isn't counted: disabled, the arrow stays where it was)
    img.alpha_composite(t, ((w - t.width + e) // 2, (h - t.height + e) // 2))
    return img


# ---- the combo box's button: a raised square with the arrow, laid at the right of the field ----

def combo_button(state):
    img = canvas(16, 17)
    if state == "pressed":
        pressed(img, 0, 0, 16, 17)
        t = triangle("down", 7, BLACK)
        img.alpha_composite(t, (5, 8))
    else:
        raised(img, 0, 0, 16, 17)
        t = triangle("down", 7, BLACK if state != "disabled" else SHADOW, emboss=state == "disabled")
        img.alpha_composite(t, (4, 7))
    return img


# ---- the trackbar's pointer (Windows 2000's: a raised block with a point at the bottom) ----

def trackbar(state, vertical=False):
    w, h = 11, 21
    img = canvas(w, h)
    body = 16   # the square part; the point below it
    fill = FACE
    rect(img, 0, 0, w, body, fill)
    for i in range(5):   # the point
        hline(img, i, w - 1 - i, body + i, fill)
    hline(img, 0, w - 2, 0, WHITE)
    vline(img, 0, 0, body, WHITE)
    for i in range(5):   # its edges: white on the left slope, dark on the right
        px(img, i, body + i, WHITE)
        px(img, w - 1 - i, body + i, DARK)
        px(img, w - 2 - i, body + i, SHADOW)
    vline(img, w - 1, 0, body, DARK)
    vline(img, w - 2, 1, body, SHADOW)
    if state == "hover":   # (no hover in Windows 2000: kept the same)
        pass
    if state == "disabled":
        rect(img, 3, 3, w - 6, body - 6, FACE)
        for y in range(3, body - 3):   # a dithered face, as disabled thumbs were
            for x in range(3 + y % 2, w - 3, 2):
                px(img, x, y, WHITE)
    if vertical:
        img = img.rotate(90, expand=True)   # (pointing right: rotate the down-pointing one)
        img = img.transpose(Image.FLIP_TOP_BOTTOM)
    return img


# ---- the checkerboard of a scroll bar's trough ----

def dither():
    img = canvas(2, 2)
    a, b = WHITE, FACE
    px(img, 0, 0, a), px(img, 1, 1, a), px(img, 1, 0, b), px(img, 0, 1, b)
    return img


# ---- the title bar's buttons (for programs that draw their own: CSD), 16x14 ----

def tab_close():
    """a tab's close button: the title bar's X alone, in the middle of 16x13 (the button's own edge shows under
    the pointer)"""
    img = canvas(16, 13)
    for i in range(7):   # (8 by 7: seven rows, so its top and bottom halves are the same)
        for d in (0, 1):
            px(img, 4 + i + d, 3 + i, BLACK)
            px(img, 10 - i + d, 3 + i, BLACK)
    return img


def title_button(kind, state):
    img = canvas(16, 14)
    (pressed if state == "pressed" else raised)(img, 0, 0, 16, 14)
    if state == "disabled":   # (gray, with a white one a pixel down and right, as Windows drew what can't be used)
        title_glyph(img, kind, 1, WHITE)
        title_glyph(img, kind, 0, SHADOW)
    else:
        title_glyph(img, kind, 1 if state == "pressed" else 0, BLACK)
    return img


def title_glyph(img, kind, o, c):
    """the same ones Deskpad draws on its own title bars (src/frame.c), pixel for pixel"""
    if kind == "close":
        for i in range(7):   # (8 by 7, as Windows' was: with six rows its halves differed)
            for d in (0, 1):
                px(img, 4 + i + d + o, 3 + i + o, c)
                px(img, 10 - i + d + o, 3 + i + o, c)
    elif kind == "minimize":
        rect(img, 4 + o, 9 + o, 6, 2, c)
    elif kind == "maximize":
        rect(img, 3 + o, 2 + o, 9, 2, c)
        vline(img, 3 + o, 2 + o, 10 + o, c)
        vline(img, 11 + o, 2 + o, 10 + o, c)
        hline(img, 3 + o, 11 + o, 10 + o, c)
    elif kind == "restore":
        rect(img, 6 + o, 2 + o, 6, 2, c)
        vline(img, 11 + o, 2 + o, 7 + o, c)
        vline(img, 6 + o, 2 + o, 4 + o, c)
        hline(img, 10 + o, 11 + o, 7 + o, c)
        rect(img, 3 + o, 5 + o, 6, 2, c)
        vline(img, 3 + o, 5 + o, 10 + o, c)
        vline(img, 8 + o, 5 + o, 10 + o, c)
        hline(img, 3 + o, 8 + o, 10 + o, c)


# ---- tree expanders: Windows 2000's boxed + and - ----

def expander(open_, color=BLACK):
    img = canvas(9, 9)
    rect(img, 0, 0, 9, 9, WHITE)
    hline(img, 0, 8, 0, SHADOW), hline(img, 0, 8, 8, SHADOW)
    vline(img, 0, 0, 8, SHADOW), vline(img, 8, 0, 8, SHADOW)
    hline(img, 2, 6, 4, color)
    if not open_:
        vline(img, 4, 2, 6, color)
    return img


# ---- a menu's tick and dot (no box), 9x9: black, white on the selection, gray when disabled ----

def menu_mark(kind, color, emboss=False):
    img = canvas(9, 9)
    for o, c in ((1, WHITE), (0, color)) if emboss else ((0, color),):   # (disabled: embossed, as a menu's words are)
        if kind == "check":
            for (x, y) in TICK:
                px(img, x - 2 + o, y - 2 + o, c)
        else:
            for y in range(2, 7):
                for x in range(2, 7):
                    if (x, y) not in ((2, 2), (6, 2), (2, 6), (6, 6)):
                        px(img, x + o, y + o, c)
    return img


def main():
    for f in os.listdir(OUT) if os.path.isdir(OUT) else ():
        if f.endswith(".png"):
            os.remove(os.path.join(OUT, f))
    for kind in ("check", "radio"):
        save(menu_mark(kind, BLACK), f"menu-{kind}")
        save(menu_mark(kind, SELTEXT), f"menu-{kind}-selected")
        save(menu_mark(kind, SHADOW, emboss=True), f"menu-{kind}-disabled")
    for state in ("unchecked", "checked", "mixed"):
        save(check(state, True), f"check-{state}")
        save(check(state, True, hot=True), f"check-{state}-active")
        save(check(state, False), f"check-{state}-disabled")
    for on, name in ((False, "off"), (True, "on")):
        save(radio(on, True), f"radio-{name}")
        save(radio(on, True, hot=True), f"radio-{name}-active")
        save(radio(on, False), f"radio-{name}-disabled")
    for d in ("up", "down", "left", "right"):
        save(arrow_box(d, 9, 9, 7, enabled=True), f"arrow-small-{d}")
        save(arrow_box(d, 9, 9, 7, enabled=False), f"arrow-small-{d}-disabled")
        if d in ("up", "down"):   # (only a menu's own arrows, which point sideways, are ever on the selection)
            continue
        img = arrow_box(d, 9, 9, 7)   # (white: on a selected menu item)
        white = canvas(9, 9)
        for y in range(9):
            for x in range(9):
                if img.getpixel((x, y))[3]:
                    px(white, x, y, SELTEXT)
        save(white, f"arrow-small-{d}-selected")
    for st in ("normal", "pressed", "disabled"):
        save(combo_button(st), f"combo-button-{st}")
    for st in ("normal", "disabled"):
        save(trackbar(st), f"trackbar-{st}")
        save(trackbar(st, vertical=True), f"trackbar-vertical-{st}")
    save(dither(), "dither")
    save(tab_close(), "tab-close")
    for k in ("close", "minimize", "maximize", "restore"):
        save(title_button(k, "normal"), f"title-{k}")
        save(title_button(k, "pressed"), f"title-{k}-pressed")
        save(title_button(k, "disabled"), f"title-{k}-disabled")
    save(expander(False), "expander-closed")
    save(expander(True), "expander-open")


if __name__ == "__main__":
    main()
