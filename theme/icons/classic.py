"""Deskpad's classic icons (the theme deskpad-classic, chosen in Display > Appearance): the same pictures as smooth.py's,
pixel by pixel in flat colors with 1-pixel outlines, as Windows 2000's were. Each is designed on a 32x32 grid and
drawn at every size by scaling the grid and rounding to whole pixels (no blurring).
(used by make-icons.py; needs Pillow)
"""
import contextlib
import math
from PIL import Image, ImageDraw, ImageOps

import smooth


# ---- colors ----
INK = (0, 0, 0, 255)
OUTLINE = (64, 64, 64, 255)
GRAY = (128, 128, 128, 255)
SILVER = (192, 192, 192, 255)
FACE = (212, 208, 200, 255)
WHITE = (255, 255, 255, 255)
PAPER = (255, 255, 255, 255)
PAPER2 = (232, 232, 232, 255)
FOLDER = (250, 214, 110, 255)
FOLDER_HI = (255, 238, 170, 255)
FOLDER_LO = (214, 168, 56, 255)
FOLDER_INK = (128, 96, 32, 255)
NAVY = (10, 36, 106, 255)
BLUE = (40, 100, 210, 255)
SKY = (120, 170, 240, 255)
TEAL = (0, 128, 128, 255)
GREEN = (0, 150, 60, 255)
DKGREEN = (0, 96, 40, 255)
RED = (210, 30, 30, 255)
DKRED = (128, 0, 0, 255)
ORANGE = (240, 140, 20, 255)
YELLOW = (255, 220, 0, 255)
BEIGE = (226, 220, 200, 255)
BEIGE_LO = (180, 172, 150, 255)
PURPLE = (120, 60, 170, 255)
BROWN = (150, 100, 50, 255)
CLEAR = (0, 0, 0, 0)


class Pen:
    """draws on an image of `size` pixels in 32-grid coordinates, rounding to whole pixels"""

    def __init__(self, size):
        self.n = size
        self.img = Image.new("RGBA", (size, size), CLEAR)
        self.d = ImageDraw.Draw(self.img)
        self.k = size / 32.0

    def p(self, v):
        return math.floor(v * self.k + 0.5)   # (a half always up: round() goes to the even one, now up, now down)

    def box(self, x, y, w, h):   # whole pixels: from p(x) to p(x + w) - 1
        x0, y0 = self.p(x), self.p(y)
        x1, y1 = max(x0, self.p(x + w) - 1), max(y0, self.p(y + h) - 1)
        return x0, y0, x1, y1

    def mid(self, x, y, w, h):
        """a box meant for the middle of the picture, so that it is there to the pixel: the same box, as many pixels from
        the left as from the right (the fewer of the two it would have had: a half rounds up at both its edges)"""
        if abs(x + w / 2 - 16) > 1e-6:
            return x, y, w, h
        a, _, b, _ = self.box(x, 0, w, 1)
        m = min(a, self.n - 1 - b)
        return m / self.k, y, (self.n - 2 * m) / self.k, h

    def rect(self, x, y, w, h, fill, outline=None):
        self.d.rectangle(self.box(x, y, w, h), fill=fill, outline=outline)

    def frame(self, x, y, w, h, color):
        self.d.rectangle(self.box(x, y, w, h), outline=color)

    def hline(self, x0, x1, y, color):
        yy = self.p(y)
        self.d.line([(self.p(x0), yy), (self.p(x1) - 1, yy)], fill=color)

    def vline(self, x, y0, y1, color):
        xx = self.p(x)
        self.d.line([(xx, self.p(y0)), (xx, self.p(y1) - 1)], fill=color)

    def line(self, pts, color, width=1):
        self.d.line([(self.p(a), self.p(b)) for a, b in pts], fill=color, width=width)

    def poly(self, pts, fill, outline=None, mid=None):
        """a polygon, as far as a box with those corners goes and no further: what's past its middle ends at the pixel
        before (mid: the middle to go by, for pieces that share edges)"""
        xs, ys = [a for a, b in pts], [b for a, b in pts]
        mx, my = mid or ((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2)
        at = lambda v, m: self.p(v) - (1 if v > m else 0)
        self.d.polygon([(at(a, mx), at(b, my)) for a, b in pts], fill=fill, outline=outline)

    # What's meant to be the same on both sides is drawn once and mirrored, pixel for pixel: each part rounds its own
    # way at each size, and drawn twice they'd differ by one.

    @contextlib.contextmanager
    def mirror(self, x=None, w=None, y=None, h=None, turn=False):
        """what's drawn inside, its left half copied onto the right about the middle of x..x+w, its top half onto the
        bottom about that of y..y+h (turn: and across the diagonal too, as a wheel is). Gives the last column of the
        left half: a stem down the middle is so many pixels to there"""
        under, self.img = self.img, Image.new("RGBA", (self.n, self.n), CLEAR)
        self.d = ImageDraw.Draw(self.img)
        yield None if x is None else (self.box(x, 0, w, 1)[0] + self.box(x, 0, w, 1)[2]) // 2
        self.flip(x, w, y, h, turn)
        under.alpha_composite(self.img)
        self.img, self.d = under, ImageDraw.Draw(under)

    def flip(self, x=None, w=None, y=None, h=None, turn=False):
        """the same done to all that's drawn so far"""
        src, out = self.img.copy().load(), self.img.load()
        cx = None if x is None else self.box(x, 0, w, 1)[0] + self.box(x, 0, w, 1)[2]
        cy = None if y is None else self.box(0, y, 1, h)[1] + self.box(0, y, 1, h)[3]
        get = lambda i, j: src[i, j] if 0 <= i < self.n and 0 <= j < self.n else CLEAR
        for j in range(self.n):
            for i in range(self.n):
                a, b = i if cx is None else min(i, cx - i), j if cy is None else min(j, cy - j)
                if turn and 2 * a - cx < 2 * b - cy:   # (an eighth of it is drawn: the one above the middle)
                    a, b = b + (cx - cy) // 2, a - (cx - cy) // 2
                out[i, j] = get(a, b)

    @contextlib.contextmanager
    def clean(self, color):
        """a thick line or arc with no pixels sticking out where it bends or ends: what's drawn inside goes on a sheet eight
        times the size (white on it; gives its ImageDraw and how many of its pixels a unit is), and each pixel that's more
        than half covered is taken"""
        z = 8
        big = Image.new("L", (self.n * z, self.n * z), 0)
        yield ImageDraw.Draw(big), z * self.k
        small = big.resize((self.n, self.n), Image.BOX).load()
        for j in range(self.n):
            for i in range(self.n):
                if small[i, j] > 127:
                    self.d.point((i, j), fill=color)

    def turn_round(self):
        """left for right, all of it (one of a pair: the other's the same, facing it)"""
        self.img = ImageOps.mirror(self.img)
        self.d = ImageDraw.Draw(self.img)

    def even(self, v, size, n, each):
        """n things of `each` along size from v, the same whole pixels apart, in its middle: [(first, last pixel)]"""
        a, _, b, _ = self.box(v, 0, size, 1)
        room, one = b - a + 1, max(1, self.p(each))
        step = (room - one) // (n - 1)
        while step <= one and one > 1:   # (small sizes: a pixel between them, always)
            one -= 1
            step = (room - one) // (n - 1)
        a += (room - one - step * (n - 1)) // 2
        return [(a + i * step, a + i * step + one - 1) for i in range(n)]

    def ellipse(self, x, y, w, h, fill, outline=None):
        self.d.ellipse(self.box(x, y, w, h), fill=fill, outline=outline)

    def bevel(self, x, y, w, h, fill=FACE):
        """a raised box (two light edges, two dark), as Windows' buttons and cases"""
        x0, y0, x1, y1 = self.box(x, y, w, h)
        self.d.rectangle((x0, y0, x1, y1), fill=fill, outline=OUTLINE)
        if x1 - x0 > 3 and y1 - y0 > 3:
            self.d.line([(x0 + 1, y1 - 1), (x0 + 1, y0 + 1), (x1 - 1, y0 + 1)], fill=WHITE)
            self.d.line([(x0 + 2, y1 - 1), (x1 - 1, y1 - 1), (x1 - 1, y0 + 2)], fill=GRAY)


# ---------- the shapes the icons are made of ----------

def page(pen, x=6, y=2, w=20, h=28, fill=PAPER):
    """a sheet with its top right corner folded"""
    x, y, w, h = pen.mid(x, y, w, h)
    f, mid = 6, (x + w / 2, y + h / 2)
    pen.poly([(x, y), (x + w - f, y), (x + w, y + f), (x + w, y + h), (x, y + h)], fill, OUTLINE, mid)
    pen.poly([(x + w - f, y), (x + w - f, y + f), (x + w, y + f)], PAPER2, OUTLINE, mid)


def text_lines(pen, x=9, y=10, w=14, n=6, step=3, color=GRAY):
    last = -10
    for i in range(n):
        yy = pen.p(y + i * step)
        if yy - last < 2:   # (small sizes: a line a pixel below another would merge with it; left out)
            continue
        last = yy
        ww = w if i % 3 != 2 else w * 0.6
        pen.hline(x, x + ww, y + i * step, color)


def folder(pen, x=1, y=6, w=30, h=22, open_=False, fill=FOLDER):
    """a manila folder, its tab on the left"""
    x, y, w, h = pen.mid(x, y, w, h)
    tab = w * 0.4
    pen.poly([(x, y + 2), (x + 2, y), (x + tab, y), (x + tab + 2, y + 3), (x + w, y + 3), (x + w, y + h), (x, y + h)],
             FOLDER_LO, FOLDER_INK, (x + w / 2, y + h / 2))
    if open_:   # the front flap, leaning back
        pen.poly([(x + 4, y + 8), (x + w, y + 8), (x + w - (3 if pen.n > 16 else 0), y + h), (x, y + h)], fill, FOLDER_INK, (x + w / 2, y + h / 2))
        pen.hline(x + 5, x + w - 1, y + 9, FOLDER_HI)
    else:
        pen.rect(x, y + 6, w, h - 6, fill, FOLDER_INK)
        x0, y0, x1, y1 = pen.box(x, y + 6, w, h - 6)   # (the light just inside its edge, in pixels: never on it)
        pen.d.line([(x0 + 1, y1 - 1), (x0 + 1, y0 + 1), (x1 - 1, y0 + 1)], fill=FOLDER_HI)


def emblem_area(x=14, y=14, s=14):
    return x, y, s


def house(pen, x, y, s):
    with pen.mirror(x, s):
        pen.poly([(x + s / 2, y), (x + s, y + s / 2), (x, y + s / 2)], RED, DKRED if pen.p(s) > 8 else RED)
        pen.rect(x + s * 0.15, y + s / 2, s * 0.7, s / 2, WHITE, OUTLINE)
        pen.rect(x + s * 0.39, y + s * 0.65, s * 0.22, s * 0.35, BROWN)


def note(pen, x, y, s, color=NAVY):
    pen.ellipse(x, y + s * 0.62, s * 0.4, s * 0.35, color)
    pen.ellipse(x + s * 0.55, y + s * 0.5, s * 0.4, s * 0.35, color)
    pen.rect(x + s * 0.32, y, s * 0.1, s * 0.8, color)
    pen.rect(x + s * 0.87, y - s * 0.12, s * 0.1, s * 0.8, color)
    pen.poly([(x + s * 0.32, y), (x + s * 0.97, y - s * 0.12), (x + s * 0.97, y + s * 0.12), (x + s * 0.32, y + s * 0.24)], color)


def picture(pen, x, y, s):
    pen.rect(x, y, s, s * 0.8, SKY)
    pen.poly([(x, y + s * 0.8), (x + s * 0.35, y + s * 0.35), (x + s * 0.6, y + s * 0.6), (x + s * 0.75, y + s * 0.45),
              (x + s, y + s * 0.8)], GREEN)
    pen.ellipse(x + s * 0.62, y + s * 0.12, s * 0.22, s * 0.22, YELLOW)
    pen.frame(x, y, s, s * 0.8, OUTLINE)   # (over them: they end at it)


def film(pen, x, y, s):
    pen.rect(x, y, s, s * 0.8, OUTLINE)
    with pen.mirror(x, s, y, s * 0.8):
        pen.rect(x + s * 0.18, y + s * 0.12, s * 0.64, s * 0.56, SKY)
        x0, y0, x1, y1 = pen.box(x, y, s, s * 0.8)
        one = max(1, pen.p(s * 0.08))   # the holes down its sides
        n = 4 if y1 - y0 > 8 else 3
        for a, b in pen.even(y + s * 0.04, s * 0.72, n, s * 0.1):
            pen.d.rectangle((x0 + max(1, pen.p(s * 0.04)), a, x0 + max(1, pen.p(s * 0.04)) + one - 1, b), fill=WHITE)


def down_arrow(pen, x, y, s, color=GREEN):
    with pen.mirror(x, s):
        edge = DKGREEN if pen.p(s) > 8 else color   # (small: an edge would leave nothing inside it)
        pen.poly([(x + s * 0.3, y), (x + s * 0.7, y), (x + s * 0.7, y + s * 0.45), (x + s, y + s * 0.45), (x + s / 2, y + s),
                  (x, y + s * 0.45), (x + s * 0.3, y + s * 0.45)], color, edge)


def monitor(pen, x=3, y=3, w=26, h=20, screen=TEAL):
    x, y, w, h = pen.mid(x, y, w, h)
    pen.bevel(x, y, w, h, BEIGE)
    with pen.mirror(x, w):
        pen.rect(x + w * 0.12, y + h * 0.14, w * 0.76, h * 0.68, screen, OUTLINE)
        pen.rect(x + w * 0.35, y + h, w * 0.3, 3, BEIGE_LO, OUTLINE)
        pen.rect(x + w * 0.15, y + h + 3, w * 0.7, 3, BEIGE, OUTLINE)


def window_shape(pen, x, y, w, h, title=NAVY, body=WHITE):
    x, y, w, h = pen.mid(x, y, w, h)
    pen.rect(x, y, w, h, body, OUTLINE)
    x0, y0, x1, _ = pen.box(x, y, w, h)   # (its title bar inside its edges)
    pen.d.rectangle((x0 + 1, y0 + 1, x1 - 1, y0 + max(1, pen.p(max(3, h * 0.2)))), fill=title)


def globe(pen, x, y, s):
    pen.ellipse(x, y, s, s, (60, 130, 220, 255), OUTLINE)
    pen.poly([(x + s * 0.2, y + s * 0.25), (x + s * 0.45, y + s * 0.15), (x + s * 0.55, y + s * 0.35), (x + s * 0.4, y + s * 0.55),
              (x + s * 0.25, y + s * 0.5)], GREEN)
    pen.poly([(x + s * 0.6, y + s * 0.55), (x + s * 0.85, y + s * 0.5), (x + s * 0.8, y + s * 0.8), (x + s * 0.62, y + s * 0.85)], GREEN)
    pen.ellipse(x, y, s, s, None, OUTLINE)


def magnifier(pen, x, y, s):
    x0, y0, x1, _ = pen.box(x, y, s * 0.68, s * 0.68)
    a, b = x0 + (x1 - x0) * 7 // 8, pen.p(x + s * 0.95)   # (its handle on the lens's own slant)
    down = y0 - x0
    pen.d.line([(a, a + down), (b, b + down)], fill=OUTLINE, width=max(2, pen.p(3)))
    pen.ellipse(x, y, s * 0.68, s * 0.68, (200, 230, 255, 255), OUTLINE)
    pen.ellipse(x + s * 0.12, y + s * 0.12, s * 0.2, s * 0.2, WHITE)


def badge_x(pen, x, y, s, color=RED, over=None, beside=None):
    # an X filling the box's width, in its middle: two strokes a pixel a row, each row as wide, so it's the same on
    # both sides at every size (a wide slanted line, drawn as a line, comes out lopsided when it's small). As wide
    # as the box to the pixel; a row less tall than wide for each pixel of thickness past the first, as Windows'.
    # over=(x0, y0, x1, y1), pixels: in the middle of that instead (what it's drawn on: measured as drawn, since
    # its edges round their own way at each size); beside=(y0, y1): level with that, where it stands
    x0, y0, x1, _ = pen.box(x, y, s, s)
    w = x1 - x0 + 1
    if over and (over[2] - over[0] + 1 - w) % 2:
        w += 1   # (a pixel wider: the same room on its left and right)
    t = min(max(2 if w >= 8 else 1, pen.p(s / 6)), max(1, w - 2))
    n = w - t + 1
    y0 += (w - n + 1) // 2   # (half a pixel to spare: lower. On a button that's its middle: the button's dark
    #                          bottom edge is a pixel thicker than its light top one)
    if over:
        x0 = over[0] + (over[2] - over[0] + 1 - w) // 2
        y0 = over[1] + (over[3] - over[1] + 1 - n + 1) // 2   # (half a pixel to spare: lower, under a folded corner)
    if beside:
        y0 = beside[0] + (beside[1] - beside[0] + 1 - n + 1) // 2
    for k in range(n):
        pen.d.rectangle((x0 + k, y0 + k, x0 + k + t - 1, y0 + k), fill=color)
        pen.d.rectangle((x0 + n - 1 - k, y0 + k, x0 + n - 1 - k + t - 1, y0 + k), fill=color)


def letter_a(pen, x, y, w, h, thick, over=None):
    """a capital A, its two legs alike (over=(x, w): in the middle of that)"""
    with pen.mirror(*(over or (x, w))) as m:
        pen.d.line([(pen.p(x + thick / 2), pen.p(y + h - 1)), (m, pen.p(y))], fill=NAVY, width=max(1, pen.p(thick)))
        t = max(1, pen.p(thick * 0.8))
        yy = pen.p(y + h * 0.62)
        pen.d.rectangle((pen.p(x + w * 0.22), yy, pen.n - 1, yy + t - 1), fill=NAVY)


def star(pen, x, y, s):
    """a star of five points, s across"""
    if pen.p(s) < 8:   # (too few pixels for its slants: put one by one)
        x0, y0 = pen.p(x), pen.p(y)
        for j, row in enumerate(("   o   ", "  oyo  ", "ooyyyoo", " oyyyo ", " oyoyo ", " oo oo ")):
            for i, c in enumerate(row):
                if c != " ":
                    pen.d.point((x0 + i, y0 + j), fill=YELLOW if c == "y" else (150, 110, 0, 255))
        return
    k = s / 12.0
    with pen.mirror(x, s):
        pen.poly([(x + a * k, y + b * k) for a, b in ((6, 0), (8, 4), (12, 4), (9, 7), (10, 11), (6, 9), (2, 11), (3, 7), (0, 4), (4, 4))],
                 YELLOW, OUTLINE)


def query(pen, color):
    """a question mark, its stem and its dot in one line down the middle"""
    if pen.n < 22:   # (too few pixels for a curve: put one by one)
        for j, row in enumerate((" #### ", "##  ##", "   ## ", "  ##  ", "      ", "  ##  ")):
            for i, c in enumerate(row):
                if c == "#":
                    pen.d.point((pen.n // 2 - 3 + i, 5 + j), fill=color)
        return
    w = max(2, pen.p(3))
    x = (pen.n - w + 1) // 2
    # its hook: a line that thick drawn eight times the size, round where it turns, and each pixel taken that's more than
    # half covered (a thick line drawn straight at this size leaves pixels sticking out where it turns)
    z = 8
    big = Image.new("L", (pen.n * z, pen.n * z), 0)
    d = ImageDraw.Draw(big)
    k = pen.k
    top, right = round(8 * k - w / 2) + w / 2, round(21 * k - w / 2) + w / 2   # (its top and its right side on whole pixels)
    left, mid = pen.n - right, x + w / 2
    pts = [(a * z, b * z) for a, b in ((left, top + 3.5 * k), (left, top + 2 * k), (left + 2 * k, top), (right - 2 * k, top),
                                       (right, top + 2 * k), (right, top + 5 * k), (mid, top + 8.5 * k))]   # (its left end straight down: cut square)
    r = w * z / 2
    d.line(pts, fill=255, width=w * z)
    for px, py in pts[1:-1]:
        d.ellipse((px - r, py - r, px + r, py + r), fill=255)
    small = big.resize((pen.n, pen.n), Image.BOX).load()
    arch = round(top + 2 * k)   # (down to where it turns to come down, its two sides the same)
    for j in range(pen.n):
        for i in range(pen.n):
            if small[i, j] > 127 or (j < arch and small[pen.n - 1 - i, j] > 127):
                pen.d.point((i, j), fill=color)
    pen.d.rectangle((x, pen.p(15), x + w - 1, pen.p(20)), fill=color)
    pen.d.rectangle((x, pen.p(22.5), x + w - 1, pen.p(22.5) + w - 1), fill=color)


# ---------- the icons ----------

ICONS = {}   # name -> (context, draw function)


def icon(context, *names):
    def deco(fn):
        for n in names:
            ICONS[n] = (context, fn)
        return fn
    return deco


# places

@icon("places", "folder", "inode-directory", "folder-remote")
def _folder(pen):
    folder(pen)


@icon("places", "folder-open", "folder-drag-accept")
def _folder_open(pen):
    folder(pen, open_=True)


def ribbon(pen, x, y, w, h):
    """a bookmark's"""
    with pen.mirror(x, w):
        pen.poly([(x, y), (x + w, y), (x + w, y + h), (x + w / 2, y + h - w * 0.42), (x, y + h)], RED, DKRED, (x + w / 2, y + h / 2))


def folder_with(emblem):
    def draw(pen):
        folder(pen)
        emblem(pen)
    return draw


ICONS["user-home"] = ("places", folder_with(lambda pen: house(pen, 12, 13, 14)))
ICONS["folder-documents"] = ("places", folder_with(lambda pen: (page(pen, 12, 11, 12, 15), text_lines(pen, 14, 16, 7, 3, 3))))
ICONS["folder-music"] = ("places", folder_with(lambda pen: note(pen, 12, 15, 12)))
ICONS["folder-pictures"] = ("places", folder_with(lambda pen: picture(pen, 12, 14, 13)))
ICONS["folder-videos"] = ("places", folder_with(lambda pen: film(pen, 12, 15, 13)))
ICONS["folder-download"] = ("places", folder_with(lambda pen: down_arrow(pen, 13, 12, 13)))
ICONS["folder-publicshare"] = ("places", folder_with(lambda pen: globe(pen, 13, 13, 13)))
ICONS["folder-templates"] = ("places", folder_with(lambda pen: page(pen, 13, 12, 11, 14, PAPER2)))
ICONS["user-desktop"] = ("places", lambda pen: monitor(pen, screen=(58, 110, 165, 255)))
ICONS["folder-desktop"] = ICONS["user-desktop"]
ICONS["user-bookmarks"] = ("places", folder_with(lambda pen: ribbon(pen, 14, 12, 10, 15)))


def trash(pen, full=False):
    # a wire waste basket: wider at the top
    x, _, w, _ = pen.mid(4, 5, 24, 3)   # (its rim in the middle of the picture, and the basket under the rim's middle)
    with pen.mirror(x, w):
        pen.poly([(6, 7), (26, 7), (23, 30), (9, 30)], SILVER, OUTLINE)
        for i in range(1, 3):   # the wires
            x0 = 6 + i * 4
            pen.line([(x0, 8), (x0 - (x0 - 16) * 0.15, 28.5)], GRAY)
    pen.rect(x, 5, w, 3, FACE, OUTLINE)
    if full:
        pen.poly([(8, 5), (12, 1), (16, 4), (21, 0), (25, 5)], PAPER, OUTLINE)
        pen.poly([(10, 5), (14, 2), (18, 5)], (220, 220, 140, 255), OUTLINE)


@icon("places", "user-trash", "user-trash-empty")
def _trash(pen):
    trash(pen)


@icon("places", "user-trash-full")
def _trash_full(pen):
    trash(pen, full=True)


@icon("devices", "computer", "computer-laptop")
def _computer(pen):
    monitor(pen, 1, 2, 24, 18)
    pen.bevel(18, 18, 13, 12, BEIGE)   # the case beside it
    pen.hline(20, 29, 22, OUTLINE)
    pen.rect(27, 25, 2, 2, GREEN)


@icon("devices", "drive-harddisk", "drive-harddisk-system", "drive-multidisk")
def _hdd(pen):
    pen.bevel(2, 10, 28, 14, SILVER)
    pen.rect(5, 18, 16, 2, OUTLINE)
    pen.rect(25, 18, 3, 2, GREEN)


def holes(pen, x, w, y, s):
    """a USB plug's two: a pixel or more from its edges and from each other (inside a mirror: the left one)"""
    x0, _, x1, _ = pen.box(x, y, w, s)
    a, t = x0 + max(2, pen.p(2)), pen.p(y - 2) + max(2, pen.p(2))
    b = min(a + max(1, pen.p(s)) - 1, max(a, (x0 + x1) // 2 - 1))
    pen.d.rectangle((a, t, b, t + max(1, pen.p(s)) - 1), fill=OUTLINE)


@icon("devices", "drive-removable-media", "drive-removable-media-usb", "media-removable", "media-flash")
def _usb(pen):
    pen.bevel(7, 11, 18, 19, (60, 60, 70, 255))
    with pen.mirror(7, 18):
        pen.rect(10, 3, 12, 8, SILVER, OUTLINE)
        holes(pen, 10, 12, 5, 2.6)
        pen.rect(12, 18, 8, 6, (220, 60, 60, 255))


@icon("devices", "phone", "smartphone", "pda")
def _phone(pen):
    pen.bevel(8, 2, 16, 28, (60, 65, 75, 255))
    with pen.mirror(8, 16):
        pen.rect(10, 5, 12, 19, SKY, OUTLINE)
        pen.hline(13, 19, 3.5, SILVER)
        pen.rect(14, 26, 4, 2, SILVER)


@icon("devices", "media-optical", "drive-optical", "media-optical-cd-audio", "media-optical-dvd")
def _cd(pen):
    pen.ellipse(2, 2, 28, 28, SILVER, OUTLINE)
    with pen.mirror(2, 28, 2, 28):
        pen.ellipse(6, 6, 20, 20, (200, 220, 240, 255))
        pen.ellipse(11, 11, 10, 10, WHITE, OUTLINE)
    x0, y0, x1, y1 = pen.box(2, 2, 28, 28)
    r = max(1, pen.p(2))   # the hole in it
    m = (x0 + x1 + 1) // 2
    pen.d.ellipse((x0 + x1 - (m + r - 1), x0 + x1 - (m + r - 1), m + r - 1, m + r - 1), fill=CLEAR, outline=OUTLINE)


def keys(pen, x, y, w, h):
    """three rows of six, all alike (too small for an edge of their own: only grey)"""
    for c, d in pen.even(y, h, 3, 2.2):
        for a, b in pen.even(x, w, 6, 3):
            edge = b - a > 1 and d - c > 1
            pen.d.rectangle((a, c, b, d), fill=WHITE if edge else GRAY, outline=GRAY)


@icon("devices", "input-keyboard")
def _kbd(pen):
    w, h, places, f = smooth.keys(pen.n)
    cable = max(3, round(9 * pen.n / 64))
    x, y = (pen.n - w) // 2, round((pen.n - h - cable) / 2) + cable
    a, b, up = x + w * 45 // 100, x + w * 3 // 4, y - max(2, cable * 2 // 3)
    pen.d.line([(a, y), (a, up), (b, up), (b, y - cable)], fill=OUTLINE, width=f)
    for i in range(f):
        pen.d.rectangle((x + i, y + i, x + w - 1 - i, y + h - 1 - i), fill=BEIGE, outline=OUTLINE)
    if pen.n >= 32:   # (its light and its shade)
        l, t, r, u = x + f, y + f, x + w - 1 - f, y + h - 1 - f
        pen.d.line([(l, u), (r, u), (r, t)], fill=BEIGE_LO)
        pen.d.line([(l, u), (l, t), (r, t)], fill=WHITE)
    for kx, ky, kw, kh in places:
        edge = kh > 2 * f
        pen.d.rectangle((x + kx, y + ky, x + kx + kw - 1, y + ky + kh - 1), fill=WHITE if edge else (96, 96, 96, 255), outline=GRAY if edge else None)


@icon("devices", "input-mouse")
def _mouse(pen):
    with pen.mirror(8, 16) as m:
        pen.ellipse(8, 4, 16, 25, BEIGE, OUTLINE)
        pen.d.line([(m, pen.p(4)), (m, pen.p(13))], fill=OUTLINE)
        pen.hline(8, 24, 13, OUTLINE)


@icon("devices", "input-touchpad", "input-tablet")
def _touchpad(pen):
    pen.bevel(3, 5, 26, 23, BEIGE)                      # the palm rest
    with pen.mirror(3, 26) as m:
        pen.rect(7, 8, 18, 12, BEIGE_LO, OUTLINE)       # the pad, sunk in it
        pen.hline(8, 24, 9, GRAY)
        x0, y0, _, y1 = pen.box(7, 22, 18, 3)           # its two buttons, a pixel or two between
        pen.d.rectangle((x0, y0, m - (1 if pen.n < 48 else 2), y1), fill=SILVER if y1 - y0 > 1 else GRAY, outline=OUTLINE if y1 - y0 > 1 else GRAY)


@icon("devices", "printer")
def _printer(pen):
    with pen.mirror(2, 28):
        pen.rect(8, 2, 16, 10, PAPER, OUTLINE)
    pen.bevel(2, 11, 28, 12, BEIGE)
    with pen.mirror(2, 28):
        pen.rect(7, 21, 18, 9, PAPER, OUTLINE)
        text_lines(pen, 9, 24, 14, 2, 3)


@icon("devices", "audio-speakers", "multimedia-player")
def _speaker(pen):
    pen.bevel(8, 2, 16, 28, (90, 80, 70, 255))
    with pen.mirror(8, 16):
        pen.ellipse(11, 5, 10, 10, OUTLINE)
        pen.ellipse(10, 16.5, 12, 12, OUTLINE)
        pen.ellipse(13, 19.5, 6, 6, GRAY)


@icon("devices", "audio-card")
def _sound_card(pen):
    pen.rect(2, 7, 28, 16, DKGREEN, OUTLINE)            # the board
    for a, b in pen.even(5, 22, 7, 2):                  # its gold fingers
        pen.d.rectangle((a, pen.p(23), b, pen.p(27) - 1), fill=BROWN if b - a < 2 else YELLOW, outline=BROWN)
    pen.rect(5, 10, 10, 8, (40, 40, 40, 255), INK)      # the chip
    pen.rect(23, 9, 6, 13, SILVER, OUTLINE)             # the bracket's jacks
    for i in range(3):
        pen.ellipse(24, 10 + i * 4, 4, 3, (GREEN, PURPLE, BLUE)[i], INK)


@icon("devices", "input-gaming")
def _gamepad(pen):
    with pen.mirror(2, 28):
        pen.ellipse(2, 12, 10, 16, GRAY, OUTLINE)       # the grips
        pen.rect(6, 9, 20, 12, SILVER, OUTLINE)         # the body
        pen.rect(7, 10, 18, 3, GRAY)
    pen.rect(8, 14, 6, 2, INK)                          # the d-pad
    pen.rect(10, 12, 2, 6, INK)
    pen.ellipse(20, 12, 3, 3, GREEN, INK)               # the buttons
    pen.ellipse(23, 15, 3, 3, RED, INK)
    pen.ellipse(17, 15, 3, 3, BLUE, INK)
    pen.ellipse(20, 18, 3, 3, YELLOW, INK)


@icon("devices", "audio-input-microphone")
def _microphone(pen):
    with pen.mirror(8, 16) as m:
        pen.line([(8.5, 12), (8.5, 16), (11, 21), (16, 21)], OUTLINE, max(1, pen.p(1.8)))   # the holder
        pen.ellipse(11, 2, 10, 16, SILVER, OUTLINE)     # the head
        for y in (7, 10, 13):
            pen.hline(13, 19, y, GRAY)
        pen.d.rectangle((m - max(0, pen.p(1) - 1), pen.p(20), m, pen.p(27)), fill=OUTLINE)   # the stand
        pen.rect(9, 27, 14, 3, GRAY, OUTLINE)


@icon("devices", "audio-headphones", "audio-headset")
def _headphones(pen):
    with pen.mirror(3, 26):
        pen.d.arc(pen.box(5, 3, 22, 24), 180, 280, fill=OUTLINE, width=max(1, pen.p(2)))   # the band
        pen.rect(3, 15, 7, 13, (60, 60, 60, 255), INK)  # the cups
        x0, y0, x1, y1 = pen.box(3, 15, 7, 13)
        m = max(1, pen.p(2)) if x1 - x0 > 2 else 1
        pen.d.rectangle((x0 + m, y0 + m, x1 - m, y1 - m), fill=GRAY)


@icon("devices", "network-wired", "network-workgroup", "network-server")
def _network(pen):
    pen.line([(8, 18), (8, 28), (22, 28)], OUTLINE)   # (the cable first: the two feet over it, whole)
    monitor(pen, 1, 1, 15, 12)
    monitor(pen, 16, 12, 15, 12)


@icon("status", "network-wired-disconnected")
def _unplugged(pen):
    _network(pen)
    w = max(2, pen.p(4))
    for a, b in (((16, 16), (30, 30)), ((30, 16), (16, 30))):
        pen.line([a, b], RED, width=w)


# mime types

@icon("mimetypes", "text-x-generic", "text-plain", "text-x-readme", "application-x-generic", "text-x-changelog")
def _text(pen):
    page(pen)
    text_lines(pen)


@icon("mimetypes", "application-octet-stream", "unknown")
def _blank(pen):
    page(pen)


@icon("mimetypes", "text-x-script", "application-x-shellscript", "text-x-python", "application-x-perl")
def _script(pen):
    page(pen)
    pen.rect(*pen.mid(8, 10, 16, 14), (20, 20, 20, 255), OUTLINE)
    pen.line([(10, 13), (13, 16), (10, 19)], (0, 220, 0, 255))
    pen.hline(14, 20, 20, (0, 220, 0, 255))


@icon("mimetypes", "text-x-csrc", "text-x-chdr", "text-x-c++src", "text-x-c++hdr", "text-x-source", "text-x-java",
      "text-x-makefile", "application-javascript", "text-css", "application-json", "text-x-rust")
def _source(pen):
    page(pen)
    # its two angle brackets, pixel by pixel: each a pixel further out every row from its point (a slope of one in one,
    # the same rows above the point as below), the pair mirrored about the page's middle. (A slanted line drawn straight
    # leaves a ragged one.)
    a, _, b, _ = pen.box(*pen.mid(6, 0, 20, 1))   # (the page's own edges)
    t, m, gap = max(1, pen.p(1.5)), max(1, pen.p(3.5)), max(2, pen.p(3))
    if (b - a - 1) - (2 * (m + t) + gap) < 2:   # (no room left beside them: a row shorter)
        m -= 1
    gap += (b - a - 1 - gap) % 2   # (odd or even as the page is inside, so the pair is in its middle)
    cy = pen.p(17)
    for row in range(-m, m + 1):
        for i in range(t):
            x = (a + b - gap - 1) // 2 - m - t + 1 + abs(row) + i   # (the left one: its point furthest left)
            pen.d.point((x, cy + row), fill=BLUE)
            pen.d.point((a + b - x, cy + row), fill=BLUE)


@icon("mimetypes", "text-html", "application-xhtml+xml", "text-xml", "application-xml")
def _html(pen):
    page(pen)
    globe(pen, 9, 11, 15)   # (odd across on an even page at most sizes: half a pixel off its middle, and drawn clean; a pixel wider, in
                             # the middle, its land comes out ragged)


@icon("mimetypes", "image-x-generic", "image-png", "image-jpeg", "image-gif", "image-bmp", "image-svg+xml", "image-webp")
def _image(pen):
    page(pen)
    picture(pen, 9, 11, 14)


@icon("mimetypes", "deskpad-wallpaper-tile")
def _tile(pen):
    """a tiled picture (Display Properties' tiles): four squares that repeat, two colours crossed"""
    page(pen)
    y, s = 11, 14
    x, _, w, _ = pen.mid(9, y, s, s)   # (in the middle of its page, to the pixel)
    pen.rect(x, y, w, s, BEIGE, OUTLINE)
    pen.rect(x + 1, y + 1, w / 2 - 1, s / 2 - 1, SKY)
    pen.rect(x + w / 2, y + s / 2, w / 2 - 1, s / 2 - 1, SKY)


@icon("mimetypes", "audio-x-generic", "audio-mpeg", "audio-x-wav", "audio-flac", "audio-ogg", "audio-x-vorbis+ogg")
def _audio(pen):
    page(pen)
    note(pen, 10, 14, 12)


@icon("mimetypes", "video-x-generic", "video-mp4", "video-x-matroska", "video-webm", "video-x-msvideo")
def _video(pen):
    page(pen)
    film(pen, 9, 12, 14)


@icon("mimetypes", "package-x-generic", "application-x-archive", "application-x-compressed-tar", "application-zip",
      "application-x-7z-compressed", "application-x-rar", "application-x-xz-compressed-tar", "application-gzip",
      "application-x-bzip-compressed-tar", "application-x-zstd-compressed-tar")
def _archive(pen):
    # a cardboard box, taped
    mid = (16, 17.5)
    with pen.mirror(3, 26):
        pen.poly([(3, 10), (16, 5), (29, 10), (16, 15)], (230, 190, 120, 255), OUTLINE, mid)
        pen.poly([(3, 10), (16, 15), (16, 30), (3, 25)], (200, 150, 80, 255), OUTLINE, mid)
        pen.poly([(16, 15), (29, 10), (29, 25), (16, 30)], (170, 120, 60, 255), OUTLINE, mid)
    px = pen.img.load()   # (its right side in the shade)
    for j in range(pen.n):
        for i in range(pen.n // 2, pen.n):
            if px[i, j] == (200, 150, 80, 255):
                px[i, j] = (170, 120, 60, 255)
    pen.line([(10, 8), (21, 12)], (240, 230, 200, 255), width=max(1, pen.p(2)))


@icon("mimetypes", "application-x-executable", "application-x-sharedlib", "application-x-object", "application-x-msi",
      "application-x-ms-dos-executable", "application-x-appimage")
def _exec(pen):
    window_shape(pen, 2, 5, 28, 22)
    with pen.mirror(2, 28):
        pen.rect(5, 13, 22, 11, FACE)


@icon("mimetypes", "application-pdf", "application-postscript")
def _pdf(pen):
    page(pen)
    pen.rect(*pen.mid(6, 22, 20, 6), RED, OUTLINE)
    text_lines(pen, 9, 10, 14, 3, 3)


@icon("mimetypes", "x-office-document", "application-msword", "application-vnd.oasis.opendocument.text", "application-rtf",
      "application-vnd.openxmlformats-officedocument.wordprocessingml.document")
def _doc(pen):
    page(pen)
    pen.rect(6, 6, 14, 4, BLUE)
    text_lines(pen, 9, 13, 14, 5, 3)


@icon("mimetypes", "x-office-spreadsheet", "application-vnd.ms-excel", "application-vnd.oasis.opendocument.spreadsheet",
      "text-csv", "application-vnd.openxmlformats-officedocument.spreadsheetml.sheet")
def _sheet(pen):
    page(pen)
    pen.rect(8, 10, 16, 16, WHITE, GREEN)
    for i in range(1, 4):
        pen.hline(8, 24, 10 + i * 4, GREEN)
    pen.vline(14, 10, 26, GREEN)


@icon("mimetypes", "x-office-presentation", "application-vnd.ms-powerpoint", "application-vnd.oasis.opendocument.presentation",
      "application-vnd.openxmlformats-officedocument.presentationml.presentation",
      "application-vnd.openxmlformats-officedocument.presentationml.slideshow", "application-vnd.openxmlformats-officedocument.presentationml.template",
      "application-vnd.oasis.opendocument.presentation-template")
def _slides(pen):
    page(pen)
    pen.rect(*pen.mid(8, 11, 16, 11), ORANGE, OUTLINE)
    pen.rect(10, 13, 8, 2, WHITE)


@icon("mimetypes", "font-x-generic", "font-ttf", "font-otf")
def _font(pen):
    page(pen)
    letter_a(pen, 9, 9, 14, 17, 2.5, (6, 20))


@icon("mimetypes", "application-x-cd-image", "application-x-iso9660-image", "application-x-raw-disk-image")
def _iso(pen):
    _cd(pen)


@icon("mimetypes", "application-x-desktop", "application-x-theme")
def _desktopfile(pen):
    page(pen)
    window_shape(pen, 9, 12, 14, 11)


@icon("mimetypes", "application-x-bittorrent", "application-x-addon", "application-x-firmware")
def _generic_app_file(pen):
    page(pen)
    pen.bevel(*pen.mid(10, 13, 12, 10), FACE)


# applications

@icon("apps", "utilities-terminal", "deskpad-cmd", "terminal", "org.gnome.Terminal", "xterm", "Alacritty", "kitty", "konsole")
def _terminal(pen):
    window_shape(pen, 1, 3, 30, 26, body=(20, 20, 20, 255))
    pen.line([(5, 13), (9, 17), (5, 21)], (200, 200, 200, 255))
    pen.hline(11, 17, 21, (200, 200, 200, 255))


@icon("apps", "system-file-manager", "deskpad-explorer", "org.gnome.Nautilus", "thunar", "pcmanfm", "nemo")
def _filemanager(pen):
    folder(pen, 1, 4, 26, 20, open_=True)
    magnifier(pen, 16, 15, 15)


@icon("apps", "preferences-system", "preferences-desktop", "deskpad-control", "systemsettings", "gnome-control-center",
      "xcontrol")
def _controlpanel(pen):
    window_shape(pen, 2, 3, 28, 26, body=FACE)
    for i, v in enumerate((0.3, 0.7, 0.5)):   # three sliders
        y = 12 + i * 5.5
        pen.hline(6, 26, y + 1, OUTLINE)
        pen.bevel(6 + v * 16, y - 1, 4, 5, FACE)


@icon("apps", "preferences-desktop-wallpaper", "preferences-desktop-display", "video-display")
def _display(pen):
    monitor(pen, screen=(58, 110, 165, 255))


@icon("apps", "preferences-desktop-theme", "preferences-desktop-color", "applications-graphics")
def _theme(pen):
    # a painter's palette
    pen.ellipse(2, 5, 28, 22, (230, 200, 150, 255), OUTLINE)
    pen.ellipse(19, 18, 6, 6, CLEAR, OUTLINE)
    for (x, y, c) in ((6, 10, RED), (12, 8, YELLOW), (19, 9, GREEN), (7, 17, BLUE)):
        pen.ellipse(x, y, 5, 5, c)


@icon("apps", "system-run", "application-x-executable-run")
def _run(pen):
    window_shape(pen, 1, 4, 26, 22, body=FACE)
    pen.rect(4, 15, 20, 5, WHITE, OUTLINE)
    with pen.mirror(y=18, h=12):   # (the green arrow of the others' Run)
        pen.poly([(31, 24), (25, 18), (25, 22), (18, 22), (18, 26), (25, 26), (25, 30)], GREEN, DKGREEN)


@icon("apps", "system-search", "edit-find", "search")
def _search(pen):
    magnifier(pen, 3, 3, 26)


@icon("apps", "help-browser", "help-contents", "help-about", "system-help")
def _help(pen):
    pen.ellipse(2, 2, 28, 28, (60, 130, 220, 255), OUTLINE)
    query(pen, WHITE)


# (a browser with no icon of its own: Firefox, Chrome and the others keep theirs)
@icon("apps", "web-browser", "internet-web-browser")
def _browser(pen):
    globe(pen, 2, 2, 28)


@icon("apps", "accessories-text-editor", "text-editor", "gedit", "org.gnome.TextEditor", "mousepad", "leafpad")
def _editor(pen):
    page(pen, 4, 2, 20, 28)
    text_lines(pen, 7, 10, 14, 6, 3)
    pen.poly([(28, 8), (30, 10), (19, 23), (16, 24), (17, 21)], ORANGE, OUTLINE)


@icon("apps", "accessories-calculator", "galculator", "org.gnome.Calculator")
def _calc(pen):
    pen.bevel(5, 1, 22, 30, FACE)
    pen.rect(8, 4, 16, 6, (180, 210, 170, 255), OUTLINE)
    for c, d in pen.even(12, 17, 4, 4):
        for i, (a, b) in enumerate(pen.even(8, 16, 3, 5)):
            f = WHITE if i < 2 else (240, 200, 200, 255)
            pen.d.rectangle((a, c, b, d), fill=f)
            if d - c > 1:   # (room for a shadow under it, and beside)
                pen.d.line([(a, d), (b, d), (b, c)], fill=OUTLINE)


@icon("apps", "multimedia-video-player", "vlc", "mpv", "totem", "celluloid")
def _player(pen):
    film(pen, 2, 6, 28)
    with pen.mirror(y=6, h=28 * 0.8):
        pen.poly([(13, 12), (21, 17.2), (13, 22.4)], WHITE)


@icon("apps", "multimedia-audio-player", "rhythmbox", "audacious", "deadbeef")
def _music(pen):
    _cd(pen)
    note(pen, 14, 15, 13)


@icon("apps", "image-viewer", "eog", "gpicview", "org.gnome.eog", "ristretto")
def _imgview(pen):
    picture(pen, 2, 5, 28)


@icon("apps", "applications-games", "steam")
def _games(pen):
    pen.ellipse(2, 9, 28, 16, SILVER, OUTLINE)
    pen.rect(7, 15, 7, 2, OUTLINE), pen.rect(9.5, 12.5, 2, 7, OUTLINE)
    pen.ellipse(20, 12, 3, 3, RED), pen.ellipse(23, 16, 3, 3, BLUE)


@icon("apps", "applications-other", "application-default-icon", "applications-utilities", "applications-system",
      "applications-accessories", "applications-internet", "applications-office", "applications-development",
      "applications-multimedia", "applications-science", "applications-education")
def _appgeneric(pen):
    window_shape(pen, 2, 4, 28, 24)
    pen.rect(*pen.mid(5, 11, 22, 14), FACE)
    pen.bevel(*pen.mid(8, 14, 16, 8), FACE)


@icon("apps", "system-software-install", "system-software-update", "software-update-available")
def _install(pen):
    _archive(pen)
    down_arrow(pen, 16, 16, 14)


@icon("apps", "utilities-system-monitor", "gnome-system-monitor", "htop")
def _sysmon(pen):
    window_shape(pen, 2, 4, 28, 24, body=(20, 20, 20, 255))
    pen.line([(5, 22), (10, 16), (14, 19), (19, 11), (23, 15), (27, 9)], (0, 220, 0, 255))


@icon("apps", "preferences-desktop-keyboard", "preferences-desktop-keyboard-shortcuts")
def _prefkbd(pen):
    _kbd(pen)


@icon("apps", "preferences-desktop-peripherals", "preferences-desktop-mouse")
def _prefmouse(pen):
    _mouse(pen)


@icon("apps", "preferences-system-power", "preferences-system-power-management", "gnome-power-manager")
def _power_pref(pen):
    # a plug
    pen.bevel(7, 9, 18, 12, (60, 60, 60, 255))
    with pen.mirror(7, 18):
        pen.rect(10, 2, 3, 7, SILVER, OUTLINE)
        pen.rect(14, 21, 4, 9, OUTLINE)


def speaker(pen, waves, muted=False):
    """the speaker: its box and cone, and as many waves coming out of it as it's loud (Windows' tray icon's)"""
    pen.rect(3, 12, 6, 9, SILVER, OUTLINE)
    with pen.mirror(y=5, h=23):
        pen.poly([(8.6, 12), (16, 5), (16, 28), (8.6, 21)], SILVER, OUTLINE)
    for r in (5, 9, 13)[:waves]:
        with pen.mirror(y=5, h=23):
            pen.d.arc(pen.box(16 + 2 - r, 16.5 - r, r * 2, r * 2), -50, 50, fill=OUTLINE, width=max(1, pen.p(1.5)))
    if muted:   # (level with the speaker's middle: its cone runs from 5 to 28)
        badge_x(pen, 20, 12, 9, beside=(pen.p(5), pen.p(28)))


@icon("apps", "preferences-desktop-sound", "multimedia-volume-control")
def _sound(pen):
    speaker(pen, 2)


@icon("status", "network-wireless", "network-wireless-connected")
def _wireless(pen):
    """radio waves fanning up from a mast, as Windows drew a wireless network"""
    with pen.mirror(2, 28):
        pen.rect(14.5, 18, 3, 11, SILVER, OUTLINE)
        pen.ellipse(13, 14, 6, 6, BLUE, OUTLINE)
        for r in (8, 12):
            pen.d.arc(pen.box(16 - r, 17 - r, r * 2, r * 2), 200, 250, fill=BLUE, width=max(1, pen.p(2)))


def bluetooth(pen, color, rim):
    """Bluetooth's rune on its blue oval: the oval cut to smooth.py's, so the two sets' are one shape at every size, with
    a navy edge (beside the signal's bars in the tray, a gray one is the heavier)"""
    n = pen.n
    other = smooth.Pen(n)
    mid, wide = smooth.bluetooth_oval(other)
    solid = other.image().getchannel("A").point(lambda v: 255 if v > 127 else 0).load()
    inside = lambda x, y: 0 <= x < n and 0 <= y < n and solid[x, y]
    for y in range(n):
        for x in range(n):
            if inside(x, y):
                edge = not (inside(x - 1, y) and inside(x + 1, y) and inside(x, y - 1) and inside(x, y + 1))
                pen.d.point((x, y), fill=rim if edge else color)
    left, top, right, foot = pen.img.getbbox()
    if wide:   # (pixel by pixel, as the others' is)
        rows = smooth.bluetooth_rune(n)
        for y, row in enumerate(rows, (n - len(rows)) // 2):
            for x, dot in enumerate(row, math.floor(mid - len(row) / 2 + 0.5)):
                if dot != " ":
                    pen.d.point((x, y), fill=WHITE)
        return
    wide = right - left
    w = max(1, pen.p(2))
    w += (wide - w) % 2   # (a stem as odd or even across as the oval is: in its middle)
    x, a = left + (wide - w) // 2, int(pen.n * 0.145 + 0.2)
    for i in range(2 * a + 1):   # (from the middle out, up and down alike: the arms cross, and the right ones come back to the stem)
        for y in ((top + foot) // 2 - 1 - i, (top + foot) // 2 + i):
            for at in (0, i if i <= a else 2 * a - i, -i if i <= a else 0):
                pen.d.rectangle((x + at, y, x + at + w - 1, y), fill=WHITE)


@icon("status", "bluetooth", "bluetooth-active", "preferences-bluetooth")
def _bluetooth(pen):
    bluetooth(pen, BLUE, NAVY)


@icon("status", "notifications-disabled", "notification-disabled", "weather-clear-night")
def _moon(pen):
    """a crescent moon: Do Not Disturb"""
    pen.ellipse(5, 5, 22, 22, YELLOW, OUTLINE)
    pen.ellipse(12, 2, 20, 20, CLEAR)


@icon("status", "deskpad-awake")
def _cup(pen):
    """a hot cup of coffee: Keep Awake"""
    small = pen.n < 24
    pen.ellipse(19, 14, 11, 11, CLEAR if small else WHITE, OUTLINE)   # (its handle: small, a line)
    if not small:
        pen.ellipse(22, 17, 5, 5, CLEAR, OUTLINE)
    pen.poly([(3, 12), (24, 12), (24, 24), (19, 29), (8, 29), (3, 24)], WHITE, OUTLINE)
    pen.rect(3, 12, 21, 6 if small else 4, BROWN, OUTLINE)
    w, top, foot = max(1, pen.p(1.4)), pen.p(2), pen.p(10)
    for x in (9, 18):   # (the steam: to one side, then to the other)
        for y in range(top, foot):
            at = pen.p(x) + (w if (y - top) * 3 // (foot - top) == 1 else 0)
            pen.d.rectangle((at, y, at + w - 1, y), fill=GRAY)


@icon("devices", "camera-photo", "applets-screenshooter", "accessories-screenshot")
def _camera(pen):
    pen.rect(10, 7, 8, 4, SILVER, OUTLINE)
    pen.rect(3, 10, 26, 17, SILVER, OUTLINE)
    with pen.mirror(3, 26, 10, 17):
        pen.ellipse(9.5, 12, 13, 13, NAVY, OUTLINE)
        pen.ellipse(12.5, 15, 7, 7, SKY)
    pen.rect(24, 12, 3, 3, YELLOW)


@icon("devices", "scanner", "scanner-photo", "deskpad-scanner")
def _scanner(pen):
    """a flatbed scanner, its lid up: the glass, the scanning light under it, a light on the front"""
    pen.poly([(9, 3), (27, 3), (30, 14), (6, 14)], BEIGE, OUTLINE)
    pen.poly([(11, 5), (26, 5), (27, 12), (9, 12)], PAPER2)
    pen.poly([(6, 14), (30, 14), (26, 20), (2, 20)], BEIGE, OUTLINE)
    pen.poly([(8, 15), (27, 15), (24, 19), (5, 19)], NAVY)
    pen.line([(13, 15), (10, 19)], SKY, width=max(1, pen.p(2)))
    pen.poly([(26, 20), (30, 14), (30, 21), (26, 27)], BEIGE_LO, OUTLINE)
    pen.bevel(2, 20, 25, 8, BEIGE)
    pen.rect(5, 23, 3, 2, GREEN)


@icon("status", "display-brightness", "weather-clear")
def _sun(pen):
    with pen.mirror(2, 28, 2, 28, turn=True):
        w = max(1, pen.p(2))
        w += w % 2 != pen.n % 2 and w > 1   # (as many pixels either side of the middle)
        a = pen.n // 2 - (w + 1) // 2
        pen.d.rectangle((a, pen.p(3), pen.n - 1 - a, pen.p(7) - 1), fill=ORANGE)
        pen.line([(6.8, 6.8), (9.6, 9.6)], ORANGE, width=w)
        pen.ellipse(10, 10, 12, 12, YELLOW, OUTLINE)


@icon("status", "audio-volume-high")
def _vol_high(pen):
    speaker(pen, 3)


@icon("status", "audio-volume-medium")
def _vol_medium(pen):
    speaker(pen, 2)


@icon("status", "audio-volume-low")
def _vol_low(pen):
    speaker(pen, 1)


@icon("status", "audio-volume-muted", "audio-volume-off")
def _vol_muted(pen):
    speaker(pen, 0, muted=True)


def hands(pen, cy, top, dx, dy):
    """a clock's: one straight up from the middle, one to about four"""
    w = max(1, pen.p(2))
    x = (pen.n - w) // 2
    y = pen.p(cy)
    pen.d.rectangle((x, pen.p(top), x + w - 1, y), fill=OUTLINE)
    pen.d.line([(x + w // 2, y), (x + w // 2 + pen.p(dx), y + pen.p(dy))], fill=OUTLINE, width=w)


@icon("apps", "preferences-system-time", "preferences-system-date", "x-office-calendar", "clock")
def _clock(pen):
    pen.ellipse(2, 2, 28, 28, WHITE, OUTLINE)
    hands(pen, 16, 7, 6, 3)


@icon("apps", "appointment-soon", "appointment-new")
def _tasks(pen):
    window_shape(pen, 1, 3, 26, 22)
    pen.ellipse(13, 13, 18, 18, WHITE, OUTLINE)
    w = 1 if pen.n < 32 else 2
    pen.line([(22, 17), (22, 22), (26, 22)], OUTLINE, width=w)


@icon("apps", "preferences-desktop-locale", "preferences-desktop-language")
def _locale(pen):
    globe(pen, 1, 1, 24)
    page(pen, 15, 11, 15, 20)
    pen.rect(16, 16, 13, 4, RED)


@icon("apps", "deskpad-taskbar")
def _taskbar(pen):
    monitor(pen, screen=(58, 110, 165, 255))
    pen.rect(7, 16, 18, 4, FACE)
    pen.rect(7, 16, 6, 4, GREEN)


@icon("apps", "system-users", "preferences-desktop-user", "user-info", "avatar-default")
def _users(pen):
    with pen.mirror(4, 24):
        pen.poly([(4, 30), (6, 20), (12, 16), (20, 16), (26, 20), (28, 30)], BLUE, OUTLINE)
        pen.ellipse(10, 3, 12, 12, (240, 200, 160, 255), OUTLINE)


@icon("apps", "preferences-system-network", "network-transmit-receive", "preferences-system-network-proxy")
def _netpref(pen):
    _network(pen)


@icon("apps", "accessories-archiver", "file-roller", "org.gnome.FileRoller", "xarchiver", "ark")
def _archiver(pen):
    _archive(pen)


@icon("apps", "deskpad", "start-here", "distributor-logo")
def _deskpad(pen):
    # Deskpad's mark: a writing pad, ruled, with its rings
    pen.rect(6, 4, 21, 27, (0, 0, 40, 255))
    pen.rect(5, 3, 21, 27, (255, 250, 225, 255), OUTLINE)
    for i in range(5):
        pen.hline(8, 24, 12 + i * 4, (120, 160, 220, 255))
    pen.vline(10, 6, 29, (220, 80, 80, 255))
    for a, b in pen.even(6, 19, 4, 2):
        pen.d.rectangle((a, pen.p(1), b, pen.p(6) - 1), fill=GRAY, outline=OUTLINE)


# status

# the programs of Deskpad 2.0

def gear(pen, cx, cy, r, fill=SILVER):
    teeth = 8
    pts = []
    for i in range(teeth * 2):
        a = math.pi * i / teeth
        rr = r if i % 2 == 0 else r * 0.72
        for da in (-0.18, 0.18):
            pts.append((cx + rr * math.cos(a + da), cy + rr * math.sin(a + da)))
    with pen.mirror(cx - r, r * 2, cy - r, r * 2, turn=True):
        pen.poly(pts, fill, OUTLINE)
        pen.ellipse(cx - r * 0.3, cy - r * 0.3, r * 0.6, r * 0.6, WHITE, OUTLINE if pen.p(r * 0.6) > 4 else None)


@icon("apps", "deskpad-cleanup")
def _cleanup(pen):
    pen.bevel(2, 17, 28, 12, SILVER)
    pen.rect(5, 24, 14, 2, OUTLINE)
    pen.rect(24, 24, 3, 2, GREEN)
    pen.line([(27, 1), (15, 14)], BROWN, width=max(1, pen.p(2.5)))   # the broom's handle
    pen.poly([(12, 11), (18, 16), (12, 22), (5, 21), (6, 16)], YELLOW, FOLDER_INK)
    pen.line([(9, 15), (8, 20)], FOLDER_INK), pen.line([(12, 16), (11, 21)], FOLDER_INK)


def carton(pen, x, y, s):
    """a cardboard box, its flaps open (a package)"""
    k = s / 20.0
    P = lambda a, b: (x + a * k, y + b * k)
    mid = P(10, 10)
    pen.poly([P(0, 6), P(10, 9), P(10, 20), P(0, 17)], FOLDER_LO, FOLDER_INK, mid)       # left face
    pen.poly([P(10, 9), P(20, 6), P(20, 17), P(10, 20)], FOLDER, FOLDER_INK, mid)        # right face
    pen.poly([P(0, 6), P(4, 1), P(13, 4), P(10, 9)], FOLDER_HI, FOLDER_INK, mid)         # its flaps
    pen.poly([P(20, 6), P(17, 1), P(8, 3), P(10, 9)], FOLDER_HI, FOLDER_INK, mid)


@icon("apps", "deskpad-programs")
def _programs(pen):
    monitor(pen, 1, 1, 22, 17)
    pen.ellipse(19, 4, 11, 11, SILVER, OUTLINE)   # a disc behind the box
    pen.ellipse(23, 8, 3, 3, WHITE, OUTLINE)
    carton(pen, 9, 11, 20)


@icon("apps", "deskpad-programs-add")
def _programs_add(pen):
    window_shape(pen, 1, 3, 24, 20)
    pen.ellipse(15, 15, 15, 15, GREEN, DKGREEN)
    with pen.mirror(15, 15, 15, 15, turn=True):
        w = max(1, pen.p(1.5))
        x0, y0, x1, y1 = pen.box(15, 15, 15, 15)
        m = max(2, pen.p(3))
        pen.d.rectangle(((x0 + x1) // 2 - w + 1, y0 + m, x1, (y0 + y1) // 2), fill=WHITE)


@icon("apps", "deskpad-programs-update")
def _programs_update(pen):
    pen.ellipse(2, 2, 28, 28, BLUE, NAVY)
    w = max(1, pen.p(3))
    top = Pen(pen.n)
    with top.clean(WHITE) as (d, u):   # (the curve and its head as one shape: no pixel sticks out where they meet)
        d.arc((8 * u, 8 * u, 24 * u, 24 * u), 200, 340, fill=255, width=w * 8)
        d.polygon([(23 * u, 8 * u), (26 * u, 15 * u), (19 * u, 13 * u)], fill=255)
    pen.img.alpha_composite(top.img)
    pen.img.alpha_composite(top.img.rotate(180))      # (and the other one: this one turned round)


@icon("apps", "deskpad-devices")
def _devmgr(pen):
    monitor(pen, 1, 2, 24, 18)
    pen.bevel(18, 18, 13, 12, BEIGE)
    pen.rect(27, 25, 2, 2, GREEN)
    gear(pen, 9, 23, 7)


@icon("apps", "deskpad-services", "preferences-system-services")
def _services(pen):
    gear(pen, 11, 12, 10)
    gear(pen, 23, 23, 8, (170, 180, 200, 255))


def warning(pen, x, y, w, h):
    """a yellow triangle, its mark down the middle"""
    with pen.mirror(x, w) as m:
        pen.poly([(x + w / 2, y), (x + w, y + h), (x, y + h)], YELLOW, OUTLINE)
        a, _, b, _ = pen.box(x, y, w, h)
        t = max(1, pen.p(w * 0.048) + (a + b + 1) % 2)   # (half as thick as it is; an odd one has a pixel in the middle)
        pen.d.rectangle((m - t + 1, pen.p(y + h * 0.34), m, pen.p(y + h * 0.7) - 1), fill=INK)
        pen.d.rectangle((m - t + 1, pen.p(y + h * 0.77), m, max(pen.p(y + h * 0.77), pen.p(y + h * 0.87) - 1)), fill=INK)


@icon("apps", "deskpad-events", "logviewer", "org.gnome.Logs")
def _events(pen):
    page(pen, 3, 2, 20, 27)
    text_lines(pen, 6, 10, 13, 5, 3)
    warning(pen, 13, 13, 18, 17)


def letter_i(pen, x, y, s):
    """the i of information, in the middle of a disc"""
    with pen.mirror(x, s):
        pen.rect(x + s * 0.42, y + s * 0.18, s * 0.16, s * 0.15, WHITE)
        pen.rect(x + s * 0.42, y + s * 0.41, s * 0.16, s * 0.42, WHITE)


@icon("apps", "deskpad-sysinfo", "hwinfo", "hardinfo")
def _sysinfo(pen):
    monitor(pen, 1, 2, 24, 18)
    pen.bevel(18, 18, 13, 12, BEIGE)
    pen.ellipse(3, 15, 15, 15, (40, 80, 200, 255), OUTLINE)
    letter_i(pen, 3, 15, 15)


@icon("apps", "deskpad-charmap", "accessories-character-map", "gucharmap", "org.gnome.Characters")
def _charmap(pen):
    pen.rect(2, 3, 28, 26, WHITE, OUTLINE)
    x0, y0, x1, y1 = pen.box(2, 3, 28, 26)
    with pen.mirror(2, 28, 3, 26):
        for i in range(1, 3):
            pen.d.line([(pen.p(2 + i * 7), y0 + 1), (pen.p(2 + i * 7), y1 - 1)], fill=SILVER)
            pen.d.line([(x0 + 1, pen.p(3 + i * 6.5)), (x1 - 1, pen.p(3 + i * 6.5))], fill=SILVER)
        a = 9 if pen.n > 16 else 7
        pen.rect(a, a, 32 - 2 * a, 32 - 2 * a, WHITE, OUTLINE)   # the one picked, bigger
    letter_a(pen, a + 2, a + 1.5, 28 - 2 * a, 29 - 2 * a, 1.6, (2, 28))


@icon("apps", "deskpad-emoji")
def _emoji(pen):
    pen.ellipse(3, 3, 26, 26, (255, 255, 0, 255), OUTLINE)
    if pen.n <= 16:   # (each pixel where it should be)
        for x, y in ((5, 5), (5, 6), (10, 5), (10, 6), (4, 9), (5, 10), (6, 11), (7, 11), (8, 11), (9, 11), (10, 10), (11, 9)):
            pen.d.point((x, y), fill=OUTLINE)
        return
    pen.rect(10, 10, 3, 5, OUTLINE)
    pen.rect(19, 10, 3, 5, OUTLINE)
    pen.d.arc(pen.box(8, 8, 16, 16), 25, 155, fill=OUTLINE, width=max(1, pen.n // 24))


@icon("apps", "deskpad-notes", "accessories-notes", "xpad", "knotes")
def _notes(pen):
    pen.poly([(4, 4), (28, 4), (28, 22), (22, 28), (4, 28)], (255, 240, 120, 255), FOLDER_INK)
    pen.poly([(22, 28), (22, 22), (28, 22)], (230, 200, 70, 255), FOLDER_INK)
    pen.rect(4, 4, 24, 4, (250, 220, 80, 255), FOLDER_INK)
    text_lines(pen, 8, 12, 15, 4, 3, FOLDER_INK)


@icon("apps", "deskpad-recorder", "audio-recorder", "gnome-sound-recorder")
def _recorder(pen):
    _microphone(pen)
    pen.ellipse(20, 20, 10, 10, RED, DKRED)


@icon("apps", "deskpad-write", "accessories-word-processor", "wordpad", "deskpad-wordpad")
def _write(pen):
    page(pen, 4, 2, 20, 28)
    letter_a(pen, 7, 5, 9, 9, 2)
    text_lines(pen, 7, 17, 13, 4, 3)
    pen.poly([(28, 9), (31, 12), (20, 26), (16, 28), (17, 24)], BLUE, OUTLINE)


@icon("apps", "deskpad-sheet", "accessories-spreadsheet")
def _sheet_app(pen):   # a sheet of cells, its headings green, a small chart over its corner
    pen.rect(3, 3, 24, 24, WHITE, OUTLINE)
    x0, y0, x1, y1 = pen.box(3, 3, 24, 24)   # (its headings inside its edges)
    pen.d.rectangle((x0 + 1, y0 + 1, x1 - 1, y0 + pen.p(5)), fill=GREEN)
    pen.d.rectangle((x0 + 1, y0 + 1, x0 + pen.p(5), y1 - 1), fill=GREEN)
    for i in range(1, 4):
        pen.hline(4, 26, 9 + i * 5, GRAY)
    pen.vline(10, 9, 26, GRAY)
    pen.vline(18, 9, 26, GRAY)
    pen.rect(14, 15, 17, 16, WHITE, OUTLINE)
    pen.rect(16, 23, 4, 6, NAVY)
    pen.rect(21, 18, 4, 11, RED)
    pen.rect(26, 21, 3, 8, YELLOW)


@icon("apps", "deskpad-show", "accessories-presentation")
def _show(pen):   # a screen on its stand: a title, a pie, and lines
    pen.line([(16, 22), (9, 30)], OUTLINE, width=max(1, pen.p(1.5)))
    pen.line([(16, 22), (23, 30)], OUTLINE, width=max(1, pen.p(1.5)))
    pen.rect(3, 4, 26, 19, WHITE, OUTLINE)
    x0, y0, x1, y1 = pen.box(3, 4, 26, 19)
    pen.d.rectangle((x0 + 1, y0 + 1, x1 - 1, y0 + pen.p(4)), fill=RED)
    pen.rect(2, 2, 28, 3, SILVER, OUTLINE)
    pen.ellipse(6, 11, 9, 9, NAVY, OUTLINE)
    for i in range(3):
        pen.hline(18, 26, 12 + i * 3, GRAY)


@icon("apps", "deskpad-folio", "accessories-document-viewer")
def _folio(pen):   # a leaf with a ribbon in it and a line marked, another behind it
    pen.rect(9, 1, 18, 26, SILVER, OUTLINE)
    pen.rect(5, 4, 18, 26, WHITE, OUTLINE)
    pen.rect(16, 4, 5, 9, RED, OUTLINE)
    pen.hline(8, 14, 8, NAVY)
    pen.hline(8, 20, 16, GRAY)
    x0, y0, x1, y1 = pen.box(7, 19, 13, 3)
    pen.d.rectangle((x0, y0, x1, y1), fill=YELLOW)
    pen.hline(8, 18, 20, OUTLINE)
    pen.hline(8, 20, 24, GRAY)
    pen.hline(8, 15, 27, GRAY)


@icon("apps", "deskpad-camera", "camera-web", "cheese", "webcam")
def _webcam(pen):
    with pen.mirror(5, 22):
        pen.rect(12, 23, 8, 3, GRAY, OUTLINE)
        pen.rect(8, 26, 16, 3, SILVER, OUTLINE)
        pen.ellipse(5, 3, 22, 21, SILVER, OUTLINE)
        pen.ellipse(9, 7, 14, 13, (40, 40, 60, 255), OUTLINE)
    pen.ellipse(13, 10, 5, 5, (120, 160, 220, 255))


@icon("apps", "deskpad-fonts", "preferences-desktop-font")
def _fonts(pen):
    folder(pen)
    letter_a(pen, 9, 11, 14, 15, 2.5, (1, 30))


@icon("apps", "deskpad-screenrec", "screen-recorder", "simplescreenrecorder")
def _screenrec(pen):
    monitor(pen, screen=(58, 110, 165, 255))
    pen.ellipse(18, 16, 13, 13, RED, DKRED)


@icon("apps", "deskpad-clock", "alarm-clock", "org.gnome.clocks")
def _alarm(pen):
    with pen.mirror(3, 26):
        pen.ellipse(1, 2, 10, 10, YELLOW, OUTLINE)   # the bells
        pen.line([(7, 27), (4.5, 30.5)], OUTLINE, width=max(1, pen.p(2)))
        pen.ellipse(3, 5, 26, 25, RED, DKRED)
        pen.ellipse(6, 8, 20, 19, WHITE, OUTLINE)
    hands(pen, 17.5, 11, 5, 2)


@icon("apps", "deskpad-magnifier", "zoom", "accessories-magnifier")
def _magnify(pen):
    magnifier(pen, 2, 2, 28)


@icon("apps", "preferences-desktop-accessibility")
def _access(pen):
    pen.ellipse(1, 1, 30, 30, (0, 0, 168, 255), OUTLINE)
    one = smooth.Pen(pen.n)
    smooth.figure(one)
    who = one.image().getchannel("A").point(lambda a: 255 if a > 127 else 0)
    if pen.n >= 30:   # (both sides alike)
        who.paste(ImageOps.mirror(who.crop((0, 0, pen.n // 2, pen.n))), (pen.n - pen.n // 2, 0))
    pen.img.paste(WHITE, (0, 0), who)


@icon("apps", "deskpad-osk", "onboard")
def _osk(pen):
    window_shape(pen, 1, 3, 30, 22, body=FACE)
    keys(pen, 3, 10, 26, 11)
    pen.poly([(20, 17), (20, 31), (23, 28), (26, 32), (28, 31), (25, 27), (29, 26)], WHITE, INK)   # the pointer


@icon("devices", "cpu", "processor", "deskpad-chip")
def _chip(pen):
    with pen.mirror(3, 26, 3, 26, turn=True):
        for a, b in pen.even(7, 18, 5, 2):   # the legs
            pen.d.rectangle((a, pen.p(3), b, pen.n), fill=SILVER, outline=OUTLINE)
        pen.rect(8, 8, 16, 16, CLEAR)
    pen.bevel(7, 7, 18, 18, (60, 60, 70, 255))
    with pen.mirror(7, 18, 7, 18):
        pen.rect(11, 11, 10, 10, (110, 110, 120, 255))


@icon("devices", "video-card", "deskpad-video-card")
def _videocard(pen):
    pen.rect(1, 7, 30, 18, (20, 120, 60, 255), DKGREEN)
    pen.ellipse(4, 9, 14, 14, (50, 50, 55, 255), OUTLINE)   # the fan
    with pen.mirror(4, 14, 9, 14, turn=True):   # (its blades' cross through the middle)
        x0, y0, x1, y1 = pen.box(4, 9, 14, 14)
        pen.d.line([((x0 + x1) // 2, y0 + 1), ((x0 + x1) // 2, y1)], fill=GRAY)
    pen.rect(20, 10, 8, 8, (60, 60, 70, 255), OUTLINE)
    for a, b in pen.even(4, 24, 6, 2):   # the slot's contacts
        pen.d.rectangle((a, pen.p(25), b, pen.p(29) - 1), fill=FOLDER_INK if b - a < 2 else YELLOW, outline=FOLDER_INK)


@icon("devices", "usb", "deskpad-usb")
def _usbplug(pen):
    pen.bevel(9, 11, 14, 10, (60, 60, 70, 255))
    with pen.mirror(9, 14) as m:
        pen.rect(11, 2, 10, 9, SILVER, OUTLINE)
        holes(pen, 11, 10, 4, 1.8)
        pen.d.rectangle((m, pen.p(21), m, pen.p(30) - 1), fill=OUTLINE)
    pen.d.line([(m, pen.p(25)), (m - pen.p(6), pen.p(22))], fill=OUTLINE)   # (its two branches, one lower)
    x0, _, x1, _ = pen.box(9, 0, 14, 1)
    pen.d.line([(x0 + x1 - m, pen.p(27)), (x0 + x1 - m + pen.p(6), pen.p(24))], fill=OUTLINE)


@icon("apps", "deskpad-admin", "preferences-system-administration")
def _admin(pen):
    folder(pen)
    gear(pen, 20, 20, 8)


@icon("apps", "deskpad-firewall", "firewall-config")
def _firewall(pen):
    pen.rect(2, 6, 28, 22, (190, 70, 40, 255), OUTLINE)   # a brick wall
    for r in range(4):
        y = 6 + r * 5.5
        if r < 3:
            pen.hline(2, 30, y + 5.5, (230, 220, 200, 255))
        for k in range(7 if r % 2 else 0, 28, 14):
            pen.vline(2 + k, y, y + 5.5, (230, 220, 200, 255))
    globe(pen, 18, 1, 13)   # the network it keeps out


@icon("apps", "deskpad-security")
def _shield(pen):
    blue, green = (40, 110, 210, 255), (60, 180, 80, 255)
    with pen.mirror(4, 24):
        pen.poly([(16, 2), (28, 6), (27, 18), (16, 30), (5, 18), (4, 6)], blue, OUTLINE)
        pen.poly([(16, 6), (25, 9), (24, 17), (16, 26), (8, 17), (7, 9)], green)
    px = pen.img.load()   # (the same shape in the other two colours, on the right)
    for j in range(pen.n):
        for i in range(pen.n // 2, pen.n):
            px[i, j] = {blue: (230, 60, 50, 255), green: (250, 200, 40, 255)}.get(px[i, j], px[i, j])


@icon("apps", "deskpad-defrag")
def _defrag(pen):
    pen.bevel(2, 17, 28, 12, SILVER)
    pen.rect(5, 24, 14, 2, OUTLINE)
    pen.rect(24, 24, 3, 2, GREEN)
    colors = [(40, 100, 210, 255), (210, 30, 30, 255), (40, 100, 210, 255), (255, 255, 255, 255),
              (210, 30, 30, 255), (40, 100, 210, 255), (0, 150, 60, 255)]
    x0, y0, x1, y1 = pen.box(2, 3, 28, 11)   # the cells over it, as wide as it is
    pen.d.rectangle((x0, y0, x1, y1), fill=OUTLINE)
    gap = 1 if pen.n > 24 else 0   # (a line between them where there's room)
    room = x1 - x0 - 1 - gap * 6
    wide = [room // 7] * 7
    for i in ([3] if room % 7 % 2 else []) + [0, 6, 2, 4, 1, 5][:room % 7 // 2 * 2]:   # (what's over shared out evenly)
        wide[i] += 1
    x = x0 + 1
    for c, w in zip(colors, wide):
        pen.d.rectangle((x, y0 + 1, x + w - 1, y1 - 1), fill=c)
        x += w + gap


@icon("status", "dialog-information", "gtk-dialog-info", "dialog-info")
def _info(pen):
    pen.ellipse(2, 2, 28, 28, WHITE, OUTLINE)
    x0, y0, x1, y1 = pen.box(2, 2, 28, 28)
    m = 1 if pen.n < 22 else max(2, pen.p(2))   # (a white ring, but at 16)
    pen.d.ellipse((x0 + m, y0 + m, x1 - m, y1 - m), fill=(40, 80, 200, 255))
    letter_i(pen, 2, 2, 28)


@icon("status", "dialog-warning", "gtk-dialog-warning", "important")
def _warning(pen):
    warning(pen, 2, 2, 28, 27)


@icon("status", "dialog-error", "gtk-dialog-error", "process-stop", "dialog-cancel")
def _error(pen):
    pen.ellipse(2, 2, 28, 28, RED, DKRED)
    badge_x(pen, 10, 10, 12, WHITE, over=pen.box(2, 2, 28, 28))


@icon("status", "dialog-question", "gtk-dialog-question")
def _question(pen):
    pen.ellipse(2, 2, 28, 28, WHITE, OUTLINE)
    query(pen, (40, 80, 200, 255))


@icon("status", "dialog-password", "channel-secure", "security-high", "system-lock-screen")
def _password(pen):
    with pen.mirror(7, 18):
        pen.d.arc(pen.box(10, 4, 12, 18), 180, 280, fill=OUTLINE, width=max(1, pen.p(2.5)))
        pen.rect(7, 14, 18, 15, YELLOW, OUTLINE)
        pen.rect(15, 19, 2, 5, OUTLINE)


@icon("status", "image-missing", "image-loading")
def _missing(pen):
    page(pen)
    badge_x(pen, 11, 11, 10, over=pen.box(6, 2, 20, 28))


@icon("status", "battery", "battery-full", "battery-good", "battery-full-charged")
def _battery(pen):
    with pen.mirror(8, 16):
        pen.rect(12, 2, 8, 3, OUTLINE)
        pen.rect(8, 4, 16, 26, WHITE, OUTLINE)
        x0, _, x1, y1 = pen.box(8, 4, 16, 26)
        m = max(2, pen.p(2)) if pen.n > 16 else 1
        pen.d.rectangle((x0 + m, pen.p(8), x1 - m, y1 - m), fill=GREEN)


@icon("status", "battery-low", "battery-caution")
def _battery_low(pen):
    with pen.mirror(8, 16):
        pen.rect(12, 2, 8, 3, OUTLINE)
        pen.rect(8, 4, 16, 26, WHITE, OUTLINE)
        x0, _, x1, y1 = pen.box(8, 4, 16, 26)
        m = max(2, pen.p(2)) if pen.n > 16 else 1
        pen.d.rectangle((x0 + m, pen.p(23), x1 - m, y1 - m), fill=RED)


@icon("status", "network-idle", "network-wired-symbolic-fallback", "network-offline")
def _netstatus(pen):
    _network(pen)


@icon("status", "mail-unread", "mail-message-new", "emblem-mail")
def _mail(pen):
    pen.rect(2, 7, 28, 19, WHITE, OUTLINE)
    with pen.mirror(2, 28) as m:
        pen.d.line([(pen.p(2), pen.p(7)), (m, pen.p(18))], fill=OUTLINE)


# actions (the toolbars')

def arrow(pen, d, color=GREEN, edge=DKGREEN):
    """a block arrow: drawn pointing left or down, turned round for the other two"""
    if d in ("left", "right"):
        with pen.mirror(y=5, h=22):
            pen.poly([(3, 16), (14, 5), (14, 11), (29, 11), (29, 21), (14, 21), (14, 27)], color, edge)
        if d == "right":
            pen.turn_round()
    else:
        with pen.mirror(5, 22):
            pen.poly([(16, 29), (27, 18), (21, 18), (21, 3), (11, 3), (11, 18), (5, 18)], color, edge)


ICONS["go-previous"] = ("actions", lambda pen: arrow(pen, "left"))
ICONS["go-next"] = ("actions", lambda pen: arrow(pen, "right"))
ICONS["go-up"] = ("actions", lambda pen: (folder(pen, 1, 10, 22, 18), arrow_small_up(pen)))
ICONS["go-down"] = ("actions", lambda pen: arrow(pen, "down"))
ICONS["go-top"] = ICONS["go-up"]
ICONS["go-home"] = ("actions", lambda pen: house(pen, 3, 3, 26))
ICONS["go-jump"] = ICONS["go-next"]


def arrow_small_up(pen):
    with pen.mirror(17, 14):
        pen.poly([(24, 2), (31, 10), (27, 10), (27, 20), (21, 20), (21, 10), (17, 10)], OUTLINE)


@icon("actions", "document-new", "window-new", "tab-new")
def _new(pen):
    page(pen)
    star(pen, 16, 18, 12)


@icon("actions", "document-open", "document-open-recent", "folder-open-symbolic-fallback")
def _open(pen):
    folder(pen, open_=True)


@icon("actions", "document-save", "document-save-as", "media-floppy")
def _save(pen):
    pen.rect(3, 3, 26, 26, NAVY, OUTLINE)
    with pen.mirror(3, 26):
        pen.rect(8, 3, 16, 10, WHITE, OUTLINE)
        pen.rect(7, 17, 18, 12, SILVER, OUTLINE)
    pen.rect(19, 5, 3, 6, NAVY)


@icon("actions", "document-print")
def _print(pen):
    _printer(pen)


@icon("actions", "document-print-preview")
def _preview(pen):
    page(pen, 3, 2, 20, 27)
    text_lines(pen, 6, 10, 13, 3, 3)
    magnifier(pen, 13, 13, 18)


@icon("actions", "edit-cut")
def _cut(pen):
    w = max(1, pen.p(2))
    pen.line([(10, 3), (20, 19)], GRAY, width=w)
    pen.ellipse(5, 18, 10, 10, CLEAR, RED)
    if pen.n > 16:
        pen.ellipse(6, 19, 8, 8, CLEAR, RED)
    px = pen.img.load()   # the other blade and its ring: these ones' reflection
    a = pen.box(5, 0, 22, 1)
    was = pen.img.copy().load()
    for j in range(pen.n):
        for i in range(pen.n):
            k = a[0] + a[2] - i
            if 0 <= k < pen.n and was[k, j][3] and px[i, j] != RED:
                px[i, j] = was[k, j]


@icon("actions", "edit-copy")
def _copy(pen):
    page(pen, 3, 2, 16, 21)
    text_lines(pen, 5, 9, 9, 3, 3)
    page(pen, 13, 9, 16, 21)
    text_lines(pen, 15, 16, 9, 3, 3)


@icon("actions", "edit-paste")
def _paste(pen):
    pen.rect(4, 5, 20, 25, (180, 130, 70, 255), OUTLINE)
    pen.rect(9, 2, 10, 6, SILVER, OUTLINE)
    page(pen, 13, 11, 16, 19)
    text_lines(pen, 15, 18, 9, 3, 3)


@icon("actions", "edit-delete", "list-remove-all")
def _delete(pen):
    badge_x(pen, 5, 5, 22)


@icon("actions", "edit-undo", "document-revert")
def _undo(pen):
    pen.d.arc(pen.box(6, 8, 22, 18), 180, 360 + 90, fill=BLUE, width=max(1, pen.p(3)))
    pen.poly([(2, 13), (11, 13), (6.5, 21)], BLUE)


@icon("actions", "edit-redo")
def _redo(pen):
    _undo(pen)   # (Undo's, facing the other way)
    pen.turn_round()


@icon("actions", "view-refresh", "view-refresh-symbolic-fallback")
def _refresh(pen):
    pen.d.arc(pen.box(5, 5, 22, 22), 30, 330, fill=GREEN, width=max(1, pen.p(3.5)))
    pen.poly([(22, 4), (30, 12), (21, 14)], GREEN)


@icon("actions", "list-add", "add", "contact-new")
def _add(pen):
    x0, y0, x1, y1 = pen.box(4, 4, 24, 24)
    r = pen.p(3)   # (half as thick as its arms)
    a, b = (x0 + x1 + 1) // 2 - r, (x0 + x1) // 2 + r
    pen.d.rectangle((a, y0, b, y1), fill=GREEN, outline=DKGREEN)
    pen.d.rectangle((x0, a, x1, b), fill=GREEN, outline=DKGREEN)
    pen.d.rectangle((a + 1, a, b - 1, b), fill=GREEN)


@icon("actions", "list-remove", "remove")
def _remove(pen):
    pen.rect(4, 13, 24, 6, RED, DKRED)


@icon("actions", "document-properties", "preferences-other", "configure")
def _props(pen):
    page(pen)
    for a, b in pen.even(10, 15, 3, 3):
        x0 = pen.p(9)
        pen.d.rectangle((x0, a, x0 + b - a, b), fill=BLUE)
        pen.d.line([(pen.p(14), (a + b) // 2), (pen.p(23) - 1, (a + b) // 2)], fill=GRAY)


@icon("actions", "folder-new")
def _folder_new(pen):
    folder(pen)
    star(pen, 16, 3, 12)


# (edit-clear too: what empties a text box is GTK's X in it, and Windows' was this one, not Delete's red)
@icon("actions", "window-close", "application-exit", "gtk-close", "edit-clear", "edit-clear-all")
def _close(pen):
    # the title bar's X alone (8 by 7 at 16 pixels, two thick): it goes on buttons, which have their own edges
    # (a box in a box otherwise)
    badge_x(pen, 8.9, 8.9, 14.2, INK)


@icon("actions", "system-shutdown", "system-shutdown-panel", "gnome-shutdown")
def _shutdown(pen):
    monitor(pen, 2, 1, 24, 18)
    pen.ellipse(15, 15, 16, 16, RED, DKRED)
    pen.d.arc(pen.box(19, 19, 8, 8), 300, 240, fill=WHITE, width=max(1, pen.p(1.5)))
    pen.vline(23, 17, 23, WHITE)


@icon("actions", "system-log-out", "gnome-logout")
def _logout(pen):
    """the key: smooth.py's shape, so the two sets' are one key at every size, flat yellow with a dark edge. The hole in
    its bow is cut out where there's room for an edge round it; smaller, it's a dark dot of four pixels. (Drawn here
    as a ring and a thin stick it was more outline than key at 16.)"""
    n = pen.n
    other = smooth.Pen(n)
    other.shadow = other.hole = lambda *a, **k: None
    smooth.PICTURES["system-log-out"](other)
    solid = other.image().getchannel("A").point(lambda v: 255 if v > 127 else 0).load()
    k = n / 64
    cx, cy, r = 14.5 * k, 14.5 * k, 5.5 * k                      # (the hole, as smooth.py has it)
    cut = r >= 2.2
    hole = lambda x, y: cut and (x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2 < r * r
    inside = lambda x, y: 0 <= x < n and 0 <= y < n and solid[x, y] and not hole(x, y)
    for y in range(n):
        for x in range(n):
            if inside(x, y):
                edge = not (inside(x - 1, y) and inside(x + 1, y) and inside(x, y - 1) and inside(x, y + 1))
                pen.d.point((x, y), fill=OUTLINE if edge else YELLOW)
    if not cut:
        x, y = round(cx - 1), round(cy - 1)
        pen.d.rectangle((x, y, x + 1, y + 1), fill=OUTLINE)


@icon("actions", "system-reboot", "system-restart")
def _reboot(pen):
    _refresh(pen)


@icon("actions", "system-suspend", "system-hibernate")
def _suspend(pen):
    pen.ellipse(4, 4, 24, 24, (240, 220, 120, 255), OUTLINE)
    pen.ellipse(10, 2, 22, 22, CLEAR)


@icon("actions", "media-playback-start")
def _play(pen):
    # pixel by pixel: two across every row down to its point, the same below, and the point itself a single pixel, one
    # further out. (So it's an odd number of rows, one fewer than the pause bars, and half a pixel above their middle:
    # a point two pixels high looked blunt. Drawn as a shape its slope came out uneven, with a pixel alone at each corner.)
    top = pen.p(4)
    m = (pen.p(28) - top) // 2 - 1          # (the rows above the point)
    x = (pen.n - (2 * m + 1) + 1) // 2
    rows = {top + m: 2 * m + 1}
    for i in range(m):
        rows[top + i] = rows[top + 2 * m - i] = 2 + 2 * i
    inside = lambda i, j: j in rows and x <= i < x + rows[j]
    for j, w in rows.items():
        for i in range(x, x + w):
            edge = not all(inside(i + a, j + b) for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1)))
            pen.d.point((i, j), fill=DKGREEN if edge else GREEN)


@icon("actions", "media-playback-pause")
def _pause(pen):
    with pen.mirror(7, 18):
        pen.rect(7, 4, 7, 24, NAVY)


@icon("actions", "media-playback-stop")
def _stop(pen):
    a = pen.p(6)   # (the same margin on all four sides, whatever the size: 15 across in 24 it sat half a pixel off)
    pen.d.rectangle((a, a, pen.n - 1 - a, pen.n - 1 - a), fill=NAVY)


@icon("actions", "media-skip-backward")
def _skipback(pen):
    with pen.mirror(y=6, h=20):
        pen.rect(5, 6, 3, 20, NAVY)
        pen.poly([(17, 6), (8, 16), (17, 26)], NAVY)
        pen.poly([(27, 6), (18, 16), (27, 26)], NAVY)


@icon("actions", "media-skip-forward")
def _skipfwd(pen):
    _skipback(pen)
    pen.turn_round()


@icon("actions", "media-seek-backward")
def _seekback(pen):
    with pen.mirror(y=7, h=18):
        pen.poly([(16, 7), (6, 16), (16, 25)], NAVY)
        pen.poly([(26, 7), (16, 16), (26, 25)], NAVY)


@icon("actions", "media-seek-forward")
def _seekfwd(pen):
    _seekback(pen)
    pen.turn_round()


@icon("actions", "media-playlist-repeat")
def _repeat(pen):
    # a loop round, its arrowhead on top going right
    with pen.mirror(4, 24, 8, 16):
        pen.line([(16, 9), (9, 9), (5, 13), (5, 16)], NAVY, max(2, pen.p(3)))
    y = pen.p(9)
    h = max(2, pen.p(5))
    for i in range(h + 1):   # (as many pixels above the line as below it)
        pen.d.line([(pen.p(15) + i, y - h + i), (pen.p(15) + i, y + h - i)], fill=NAVY)
    t = pen.p(15) + h + 1   # (a gap before it: the loop comes round to there)
    pen.d.rectangle((t, y - h, t + max(1, pen.p(2)) - 1, y + pen.p(2.5)), fill=CLEAR)


@icon("actions", "media-record")
def _record(pen):
    pen.ellipse(6, 6, 20, 20, RED, DKRED)
    pen.ellipse(10, 9, 6, 5, (240, 120, 120, 255))


@icon("apps", "deskpad-moviemaker")
def _moviemaker(pen):
    # a clapperboard: its striped arm raised over the slate
    pen.rect(3, 13, 26, 16, (40, 40, 40, 255), INK)
    pen.hline(6, 26, 19, GRAY), pen.hline(6, 26, 24, GRAY)
    pen.poly([(3, 12), (27, 5), (28.5, 10), (4.5, 17)], WHITE, INK)
    for i in range(3):
        x = 7 + i * 7
        pen.poly([(x, 11), (x + 3.5, 10), (x + 5.5, 14.5), (x + 2, 15.5)], INK)
    pen.poly([(13, 19), (20, 22.5), (13, 26)], (120, 200, 255, 255))


@icon("actions", "edit-select-all")
def _selall(pen):
    page(pen)
    pen.rect(8, 9, 16, 16, (180, 200, 240, 255))
    text_lines(pen, 9, 11, 14, 5, 3, NAVY)


def sign(pen, plus):
    """a plus or a minus in the middle of the magnifier's lens"""
    x0, _, x1, _ = pen.box(3, 3, 26 * 0.68, 26 * 0.68)
    w = 2 if (x1 - x0) % 2 else 1 if pen.n < 32 else 3   # (its middle is a pixel, or two)
    r = max(2, pen.p(3.2)) if pen.n > 16 else 1
    a, b = (x0 + x1 - w + 1) // 2, (x0 + x1 + w - 1) // 2
    pen.d.rectangle((a - r, a, b + r, b), fill=OUTLINE)
    if plus:
        pen.d.rectangle((a, a - r, b, b + r), fill=OUTLINE)


@icon("actions", "zoom-in")
def _zoomin(pen):
    magnifier(pen, 3, 3, 26)
    sign(pen, True)


@icon("actions", "zoom-out")
def _zoomout(pen):
    magnifier(pen, 3, 3, 26)
    sign(pen, False)


@icon("actions", "mail-send", "mail-reply-sender")
def _mailsend(pen):
    _mail(pen)


@icon("actions", "bookmark-new")
def _bookmark(pen):
    ribbon(pen, 9, 3, 14, 26)


@icon("actions", "view-list", "view-list-details")
def _viewlist(pen):
    for a, b in pen.even(4, 24, 5, 3):
        x0 = pen.p(4)
        pen.d.rectangle((x0, a, x0 + max(2, pen.p(4)) - 1, b), fill=NAVY)
        pen.d.line([(pen.p(10), (a + b) // 2), (pen.p(28) - 1, (a + b) // 2)], fill=OUTLINE)


@icon("actions", "view-grid", "view-list-icons")
def _viewgrid(pen):
    for r in range(2):
        for c in range(2):
            pen.rect(5 + c * 12, 5 + r * 12, 10, 10, (90, 140, 220, 255), OUTLINE)


# ---------- the drawing tools (Paint's, Works' and the screenshot editor's) and what's by the clock ----------

def cut(pen, shape, fill, edge=OUTLINE):
    """a shape cut out on whole pixels, its edge one pixel wide just inside it at every size (slants and curves drawn as
    lines would come out ragged when they're small): shape(pen) tells what's inside, (x, y) -> whether that pixel is, and
    that's given back. fill: a color, or one for each pixel (x, y); None: only its edge"""
    within = shape(pen)
    inside = lambda x, y: 0 <= x < pen.n and 0 <= y < pen.n and within(x, y)
    for y in range(pen.n):
        for x in range(pen.n):
            if not inside(x, y):
                continue
            rim = edge and not (inside(x - 1, y) and inside(x + 1, y) and inside(x, y - 1) and inside(x, y + 1))
            color = edge if rim else fill(x, y) if callable(fill) else fill
            if color:
                pen.d.point((x, y), fill=color)
    return inside


def sheet(draw):
    """a shape drawn eight times the size, a pixel in it when more than half of it is: draw(d, z), z pixels there to one here"""
    def shape(pen):
        big = Image.new("L", (pen.n * 8, pen.n * 8), 0)
        draw(ImageDraw.Draw(big), 8, pen)
        solid = big.resize((pen.n, pen.n), Image.BOX).load()
        return lambda x, y: solid[x, y] > 127
    return shape


def polygon(*pts):
    return sheet(lambda d, z, pen: d.polygon([(a * z * pen.k, b * z * pen.k) for a, b in pts], fill=255))


def oval(x, y, w, h, round_=None):
    """an oval in a box of whole pixels, so it's the same on both sides (round_: a box with corners that round)"""
    def draw(d, z, pen):
        x0, y0, x1, y1 = pen.box(*pen.mid(x, y, w, h))
        at = (x0 * z, y0 * z, (x1 + 1) * z - 1, (y1 + 1) * z - 1)
        if round_:
            d.rounded_rectangle(at, round_ * z * pen.k, fill=255)
        else:
            d.ellipse(at, fill=255)
    return sheet(draw)


def bezier(*pts, n=24):
    """the points of curves end to end: a start, then three for each"""
    out = [pts[0]]
    for i in range(1, len(pts), 3):
        a, (b, c, d) = out[-1], pts[i:i + 3]
        for j in range(1, n + 1):
            t = j / n
            u = 1 - t
            out.append(tuple(u ** 3 * a[k] + 3 * u * u * t * b[k] + 3 * u * t * t * c[k] + t ** 3 * d[k] for k in (0, 1)))
    return out


def slant(start, end, wide, aside=0):
    """what goes up to the right, corner to corner: from `start` to `end` along the grid (0 to 32) and `wide` across, or as
    wide as wide(where along it) says, moved `aside` to the right. Counted in whole pixels along the diagonal, so its
    edges are clean stairs"""
    def shape(pen):
        def inside(x, y):
            x -= pen.p(aside)
            along, off = (x + pen.n - 1 - y) / 2 / pen.k, abs(x - (pen.n - 1 - y))
            return start <= along <= end and off <= pen.p((wide(along) if callable(wide) else wide) / 2 * 1.42)
        return inside
    return shape


def dither(a, b, share):
    """two colors as Windows mixed them, in dots: share(x, y), 0 to 1, of the second"""
    order = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))
    return lambda x, y: b if share(x, y) > (order[y % 4][x % 4] + 0.5) / 16 else a


def marching(pen, shape):
    """a selection's dotted line, round any shape: dots a pixel apart (two each where there's room), going round it"""
    n = pen.n
    inside = cut(Pen(n), shape, None)
    edge = [(x, y) for y in range(n) for x in range(n) if inside(x, y)
            and not (inside(x - 1, y) and inside(x + 1, y) and inside(x, y - 1) and inside(x, y + 1))]
    left = set(edge)
    at, path = min(edge, key=lambda q: (q[1], q[0])), []
    while at:   # (from each to one beside it: straight on before across a corner)
        path.append(at)
        left.discard(at)
        at = next((q for q in ((at[0] + a, at[1] + b) for a, b in ((1, 0), (0, 1), (-1, 0), (0, -1), (1, 1), (-1, 1), (-1, -1), (1, -1)))
                   if q in left), None)
    dot = 2 if n < 48 else 3
    each = len(path) / max(1, round(len(path) / (2 * dot - (n < 48))))
    for i, q in enumerate(path):
        if i % each < dot:
            pen.d.point(q, fill=INK)


@icon("actions", "deskpad-tool-select")
def _tool_select(pen):
    dot, step = (2, 3) if pen.n < 48 else (3, 5)
    wide, high = (dot + step * math.floor((pen.p(v) - dot) / step + 0.5) for v in (27, 22))   # (a dot in every corner)
    x0, y0 = (pen.n - wide) // 2, (pen.n - high) // 2
    for i in range(0, wide, step):
        for y in (y0, y0 + high - 1):
            pen.d.line([(x0 + i, y), (x0 + i + dot - 1, y)], fill=INK)
    for i in range(0, high, step):
        for x in (x0, x0 + wide - 1):
            pen.d.line([(x, y0 + i), (x, y0 + i + dot - 1)], fill=INK)


@icon("actions", "deskpad-tool-freeselect")
def _tool_freeselect(pen):
    marching(pen, polygon(*bezier((6, 20), (1, 12), (7, 3), (15, 6), (22, 8.5), (26, 2), (29.5, 9), (32, 16), (24, 18), (26, 23),
                                  (27, 29), (17, 27), (13, 29), (8, 31), (10, 25), (6, 20))))


@icon("actions", "deskpad-tool-select-ellipse")
def _tool_select_ellipse(pen):
    marching(pen, oval(2, 5, 28, 22))


@icon("actions", "deskpad-tool-eraser")
def _tool_eraser(pen):
    pink, light, dark = (248, 152, 168, 255), (255, 208, 216, 255), (200, 88, 112, 255)
    cut(pen, polygon((1, 22), (15, 6), (23, 6), (23, 13), (9, 29), (1, 29)), pink, DKRED)
    if pen.n > 16:
        cut(pen, polygon((1, 22), (15, 6), (23, 6), (9, 22)), light, DKRED)
        cut(pen, polygon((9, 22), (23, 6), (23, 13), (9, 29)), dark, DKRED)
        cut(pen, polygon((1, 22), (9, 22), (9, 29), (1, 29)), pink, DKRED)
    else:
        cut(pen, polygon((1, 22), (9, 22), (9, 29), (1, 29)), light, DKRED)
    pen.hline(13, 30, 28, GRAY)


@icon("actions", "deskpad-tool-fill")
def _tool_fill(pen):
    """a paint can tipped over, the paint running out of it"""
    with pen.clean(OUTLINE) as (d, z):
        d.arc((9 * z, 1 * z, 18 * z, 14 * z), 150, 380, fill=255, width=round(max(1, pen.p(1.4)) * 8))
    level = pen.p(17)
    cut(pen, polygon((14, 4), (27.5, 17), (15, 30), (2, 17)), lambda x, y: BLUE if y >= level else WHITE, OUTLINE)
    cut(pen, polygon(*bezier((28, 16), (30, 20), (31.5, 22), (31.5, 25), (31.5, 30), (24.5, 30), (24.5, 25), (24.5, 22), (26, 20), (28, 16))),
        BLUE, NAVY if pen.n > 20 else BLUE)


@icon("actions", "deskpad-tool-picker")
def _tool_picker(pen):
    big = pen.n > 20
    cut(pen, slant(4, 21, 5), lambda x, y: SKY if x + (pen.n - 1 - y) < pen.n * 0.72 else WHITE, OUTLINE)
    cut(pen, slant(1.5, 4.5, 1), OUTLINE)
    cut(pen, slant(21, 29, 8 if big else 6), GRAY if big else OUTLINE, INK)
    cut(pen, slant(18, 21.5, 13), GRAY if big else OUTLINE, INK)


@icon("actions", "deskpad-tool-pencil")
def _tool_pencil(pen):
    edge = (120, 72, 0, 255)
    cut(pen, slant(8, 27, 7), lambda x, y: YELLOW if x + y < pen.n - 1 else ORANGE, edge)
    cut(pen, slant(25, 29.5, 7), RED, DKRED)
    cut(pen, slant(1.5, 9, lambda a: (a - 1.5) * 0.85), (240, 208, 160, 255), edge)
    cut(pen, slant(1.5, 4.5, lambda a: (a - 1.5) * 0.85), INK, INK)


@icon("actions", "deskpad-tool-brush")
def _tool_brush(pen):
    cut(pen, slant(15, 29.5, 4), BROWN, (72, 40, 16, 255))
    cut(pen, slant(1.5, 13, lambda a: min((a - 1.5) * 1.8, 9 * math.sqrt(max(0, 1 - ((a - 7.5) / 7.5) ** 2)))), BLUE, NAVY)
    cut(pen, slant(11.5, 16, 5.5), SILVER, OUTLINE)


@icon("actions", "deskpad-tool-airbrush")
def _tool_airbrush(pen):
    """a spray can, and its spray"""
    pen.rect(14, 13, 14, 17, RED, DKRED)
    x0, y0, x1, y1 = pen.box(14, 13, 14, 17)
    pen.d.rectangle((x0 + 1, y0 + (y1 - y0) // 3, x1 - 1, y0 + (y1 - y0) * 2 // 3), fill=WHITE)
    pen.rect(16, 9, 10, 5, SILVER, OUTLINE)
    pen.rect(19, 4, 5, 6, OUTLINE)
    one = max(1, pen.p(1.4))
    for x, y in ((15, 5), (11, 2), (11, 8), (7, 5), (6, 0.5), (6, 10), (2, 3), (2, 8)):
        at = pen.p(x), pen.p(y)
        pen.d.rectangle((*at, at[0] + one - 1, at[1] + one - 1), fill=NAVY)


@icon("actions", "deskpad-tool-text")
def _tool_text(pen):
    """a capital A: its slants filled in, its two sides alike"""
    thick = max(2, pen.p(4.6)) / pen.k
    with pen.mirror(3, 26):
        cut(pen, polygon((16 - thick * 0.55, 3), (16 + thick * 0.55, 3), (16 + thick * 0.55, 3.1), (3 + thick * 1.15, 29), (3, 29)), NAVY, None)
        t = max(1, pen.p(3.4))
        y = pen.p(19)
        pen.d.rectangle((pen.p(9), y, pen.n - 1, y + t - 1), fill=NAVY)


@icon("actions", "deskpad-tool-line")
def _tool_line(pen):
    w, a = max(1, pen.p(1.6)), pen.p(4)
    for i in range(a, pen.n - a):   # (a step a row: the same both ways)
        pen.d.rectangle((i, pen.n - 1 - i, min(i + w - 1, pen.n - 1), pen.n - 1 - i), fill=INK)


@icon("actions", "deskpad-tool-arrow")
def _tool_arrow(pen):
    cut(pen, slant(3, 26, 2), INK, INK)
    far, long = pen.n - 1 - pen.p(3), pen.p(13)   # (its head: a corner cut across)
    for i in range(long):
        pen.d.line([(far - long + 1 + i, pen.n - 1 - far + i), (far, pen.n - 1 - far + i)], fill=INK)


@icon("actions", "deskpad-tool-curve")
def _tool_curve(pen):
    w = max(1.25, pen.p(1.6)) / pen.k
    with pen.clean(INK) as (d, z):
        for x, y in bezier((3, 25), (9, -7), (20, 40), (29, 7), n=200):
            d.ellipse(((x - w / 2) * z, (y - w / 2) * z, (x + w / 2) * z, (y + w / 2) * z), fill=255)


@icon("actions", "deskpad-tool-rectangle")
def _tool_rectangle(pen):
    pen.rect(*pen.mid(3, 6, 26, 20), WHITE, INK)


@icon("actions", "deskpad-tool-roundrect")
def _tool_roundrect(pen):
    cut(pen, oval(3, 6, 26, 20, 6.5), WHITE, INK)


@icon("actions", "deskpad-tool-ellipse")
def _tool_ellipse(pen):
    cut(pen, oval(2, 6, 28, 20), WHITE, INK)


@icon("actions", "deskpad-tool-polygon")
def _tool_polygon(pen):
    pen.poly([(3, 28), (7, 4), (18, 13), (29, 4), (27, 28)], WHITE, INK)


@icon("actions", "deskpad-tool-move")
def _tool_move(pen):
    """four arrows, out from the middle: drawn once, and turned"""
    n = pen.n
    stem = max(1, pen.p(2.1)) * 2 - n % 2   # (as odd or even across as the picture is)
    head, a = max(3, pen.p(6)), (n - stem) // 2
    top = pen.p(1.5)
    dots = {(x, y) for y in range(top + head - 1, n // 2 + 1) for x in range(a, a + stem)}
    for i in range(head):
        dots |= {(x, top + i) for x in range((n - 1) // 2 - i, n // 2 + i + 1)}   # (from its point out)
    for x, y in dots:
        for _ in range(4):
            pen.d.point((x, y), fill=NAVY)
            x, y = n - 1 - y, x


@icon("actions", "deskpad-tool-wand")
def _tool_wand(pen):
    big = pen.n > 20
    cut(pen, slant(2.5, 19, 4 if big else 3), GRAY if big else INK, INK)
    cut(pen, slant(16.5, 20, 4 if big else 3), WHITE, OUTLINE)
    if pen.n < 24:   # (its star put pixel by pixel)
        star(pen, 32 - 7.4 / pen.k, 0.6, 7.4 / pen.k)
    else:
        star(pen, 15.5, 1, 16)


@icon("actions", "deskpad-tool-crop")
def _tool_crop(pen):
    """a frame of two corners that cross: drawn once, and turned round"""
    n, w = pen.n, max(1, pen.p(2.4))
    a, end = pen.p(7), pen.p(1)
    b = n - 1 - a
    for r in ((a, end, a + w - 1, b), (end, a, b, a + w - 1)):
        pen.d.rectangle(r, fill=INK)
        pen.d.rectangle((n - 1 - r[2], n - 1 - r[3], n - 1 - r[0], n - 1 - r[1]), fill=INK)
    pen.d.rectangle((a + w, a + w, b - w, b - w), fill=WHITE)


@icon("actions", "deskpad-tool-gradient")
def _tool_gradient(pen):
    box = pen.mid(3, 6, 26, 20)
    x0, y0, x1, y1 = pen.box(*box)
    mix = dither(WHITE, NAVY, lambda x, y: (x - x0 - 0.5) / (x1 - x0 - 1))
    pen.rect(*box, WHITE, INK)
    for y in range(y0 + 1, y1):
        for x in range(x0 + 1, x1):
            pen.d.point((x, y), fill=mix(x, y))


@icon("actions", "deskpad-tool-hand")
def _tool_hand(pen):
    skin, edge = (255, 220, 184, 255), (96, 56, 24, 255)
    if pen.n < 20:   # (too few pixels for four fingers drawn: put one by one)
        for y, row in enumerate(("      ##    ", "    ##ss##  ", "   #ss#ss#s#", "   #ss#ss#s#", "   #ss#ss#s##", "   #ss#ss#s#s#", "   #ss#ss#s#s#",
                                 "## #ss#ss#s#s#", "#s##ssssssss#", "#ss#ssssssss#", " #ssssssssss#", "  #sssssssss#", "  #sssssssss#",
                                 "   #sssssss#", "    #ssssss#", "    ########")):
            for x, c in enumerate(row, 1):
                if c != " ":
                    pen.d.point((x, y), fill=edge if c == "#" else skin)
        return
    inside = cut(pen, polygon(*bezier((10, 31), (8, 26), (1.5, 22), (1.5, 17.5), (1.5, 14.5), (5.5, 14.5), (8, 18.5)),
                              *bezier((8, 6.5), (8, 3), (12, 3), (12, 6.5)), *bezier((12, 4), (12, 0.5), (16, 0.5), (16, 4)),
                              *bezier((16, 5.5), (16, 2), (20, 2), (20, 5.5)), *bezier((20, 8.5), (20, 5.5), (24, 5.5), (24, 8.5)),
                              *bezier((24, 20), (24, 26), (22.5, 28), (22, 31))), skin, edge)
    for x in (12, 16, 20):   # (between its fingers)
        at = pen.p(x)
        for y in range(pen.p(3), pen.p(16)):
            if inside(at, y):
                pen.d.point((at, y), fill=edge)


@icon("actions", "deskpad-tool-marker")
def _tool_marker(pen):
    big = pen.n > 20
    pen.rect(1, 25, 30, 6, YELLOW)
    cut(pen, slant(13, 27, 8 if big else 6, 3), GRAY if big else OUTLINE, INK)
    cut(pen, slant(8.5, 13.5, 5, 3), SILVER, OUTLINE)
    cut(pen, slant(5, 8.5, 3, 3), ORANGE, OUTLINE if big else ORANGE)


@icon("actions", "deskpad-tool-pixelate")
def _tool_pixelate(pen):
    n = 4
    each = max(2, (pen.n - 2 * pen.p(1.5) - 2) // n)
    a = (pen.n - each * n - 2) // 2
    pen.d.rectangle((a, a, a + each * n + 1, a + each * n + 1), fill=INK)
    tones = (WHITE, SKY, BLUE, SILVER, NAVY, SKY, BLUE, WHITE)
    for j in range(n):
        for i in range(n):
            x, y = a + 1 + i * each, a + 1 + j * each
            pen.d.rectangle((x, y, x + each - 1, y + each - 1), fill=tones[(i * 3 + j * 5) % 8])


@icon("actions", "deskpad-tool-counter")
def _tool_counter(pen):
    cut(pen, oval(2, 2, 28, 28), RED, DKRED)
    n = pen.n
    stem = max(1, pen.p(2)) * 2 - n % 2
    top, foot = pen.p(8), n - 1 - pen.p(8)
    a = (n - stem) // 2
    pen.d.rectangle((a, top, a + stem - 1, foot), fill=WHITE)
    for i in range(1, max(2, pen.p(3.5)) + 1):   # (the 1's flag)
        pen.d.rectangle((a - i, top + i, a - 1, top + i + (stem - 1) // 2), fill=WHITE)


@icon("actions", "deskpad-tool-painter")
def _tool_painter(pen):
    """a wide brush"""
    with pen.mirror(4, 24):
        pen.rect(13, 1, 6, 12, BROWN, (72, 40, 16, 255))
        pen.rect(5, 17, 22, 13, YELLOW, (128, 88, 0, 255))
        pen.rect(4, 11, 24, 7, SILVER, OUTLINE)
        if pen.n > 20:
            for x in (10, 14):
                pen.vline(x, 20, 27, (176, 128, 0, 255))


@icon("actions", "deskpad-tool-filter")
def _tool_filter(pen):
    n = pen.n
    edge = (128, 88, 0, 255)
    with pen.mirror(2, 28):
        cut(pen, polygon((2, 3), (30, 3), (30, 6), (19, 17.5), (19, 29), (13, 29), (13, 17.5), (2, 6)), YELLOW, edge)
    if n > 20:   # (the light on its left)
        x, y = pen.box(2, 3, 28, 3)[:2]
        for i in range(pen.p(9)):
            pen.d.point((x + 3 + i, y + pen.p(3) + i), fill=WHITE)


@icon("actions", "deskpad-tool-freeze")
def _tool_freeze(pen):
    """a table, its first row and column held"""
    x0, y0, x1, y1 = pen.box(*pen.mid(2, 2, 28, 28))
    each = max(3, (x1 - x0) // (3 if pen.n < 24 else 4))
    pen.d.rectangle((x0, y0, x1, y1), fill=WHITE)
    pen.d.rectangle((x0, y0, x1, y0 + each), fill=SKY)
    pen.d.rectangle((x0, y0, x0 + each, y1), fill=SKY)
    for i in range(2, 8):
        if x0 + i * each < x1 - 1:
            pen.d.line([(x0 + i * each, y0), (x0 + i * each, y1)], fill=GRAY)
            pen.d.line([(x0, y0 + i * each), (x1, y0 + i * each)], fill=GRAY)
    w = max(1, pen.p(1.4))
    pen.d.rectangle((x0 + each, y0, x0 + each + w - 1, y1), fill=NAVY)
    pen.d.rectangle((x0, y0 + each, x1, y0 + each + w - 1), fill=NAVY)
    pen.d.rectangle((x0, y0, x1, y1), outline=INK)


@icon("actions", "deskpad-tool-chart")
def _tool_chart(pen):
    left, foot = pen.p(3), pen.p(28)
    wide = max(3, pen.p(6))
    gap = max(1, (pen.p(30) - left - 1 - 3 * wide) // 3)
    for i, (h, color, edge) in enumerate(((11, BLUE, NAVY), (22, RED, DKRED), (16, YELLOW, (128, 88, 0, 255)))):
        x = left + 1 + gap + i * (wide + gap)
        pen.d.rectangle((x, foot - pen.p(h), x + wide - 1, foot), fill=color, outline=edge)
    pen.d.line([(left, pen.p(2)), (left, foot)], fill=INK)
    pen.d.line([(left, foot), (pen.p(31) - 1, foot)], fill=INK)


def signal(pen, lit, off=False):
    """a wireless network's four bars, `lit` of them: as wide, as tall and as far apart as smooth.py's, to the pixel"""
    for i, (x, y, w, h) in enumerate(smooth.bar_boxes(pen.n)):
        pen.d.rectangle((x, y, x + w - 1, y + h - 1), fill=BLUE if i < lit else SILVER, outline=NAVY if i < lit else GRAY)
    if off:
        badge_x(pen, 14, 14, 17)


for _i, _name in enumerate(("none", "weak", "ok", "good", "excellent")):
    icon("status", "network-wireless-signal-" + _name)(lambda pen, i=_i: signal(pen, i))
icon("status", "network-wireless-offline")(lambda pen: signal(pen, 0, True))


def balloon(pen, fill=WHITE):
    """what a notification says, by the clock: gives its box inside, in pixels"""
    x0, y0, x1, y1 = pen.box(*pen.mid(1, 3, 30, 20))
    a, tail = pen.p(8), pen.p(7)
    pen.d.rectangle((x0 + 1, y0, x1 - 1, y1), fill=OUTLINE)   # (its corners a pixel off)
    pen.d.rectangle((x0, y0 + 1, x1, y1 - 1), fill=OUTLINE)
    pen.d.rectangle((x0 + 1, y0 + 1, x1 - 1, y1 - 1), fill=fill)
    for i in range(tail):   # (its tail, down to a point: open where it leaves the box)
        pen.d.line([(a, y1 + i), (a + tail - i, y1 + i)], fill=fill)
        pen.d.point([(a, y1 + i), (a + tail - i, y1 + i)], fill=OUTLINE)
    pen.d.point((a, y1 + tail), fill=OUTLINE)
    return x0 + 1, y0 + 1, x1 - 1, y1 - 1


@icon("status", "deskpad-notify")
def _notify(pen):
    x0, y0, x1, y1 = balloon(pen)
    n = 3 if y1 - y0 > 6 else 2
    step = (y1 - y0 + 3) // (n + 1)
    top = y0 + (y1 - y0 - step * (n - 1)) // 2
    in_ = max(2, pen.p(4))
    for i in range(n):
        long = x1 - x0 - 2 * in_
        pen.d.line([(x0 + in_, top + i * step), (x0 + in_ + (long if i < n - 1 else long * 2 // 3), top + i * step)], fill=NAVY)


@icon("status", "deskpad-notify-new")
def _notify_new(pen):
    balloon(pen, (255, 240, 128, 255))


@icon("status", "deskpad-notify-quiet")
def _notify_quiet(pen):
    """a moon in it: Do Not Disturb"""
    x0, y0, x1, y1 = balloon(pen)
    s = min(y1 - y0 + 1, max(7, round((y1 - y0 + 1) * 0.86)))
    x, y = (x0 + x1 + 1 - s) // 2, (y0 + y1 + 1 - s) // 2

    def crescent(d, z, pen):
        d.ellipse((x * z, y * z, (x + s) * z - 1, (y + s) * z - 1), fill=255)
        d.ellipse(((x + s * 0.36) * z, (y - s * 0.2) * z, (x + s * 1.28) * z, (y + s * 0.72) * z), fill=0)
    if pen.n < 24:   # (no room for an edge: put pixel by pixel)
        for j, row in enumerate(("  oo  ", " oo   ", " oo   ", " ooo o", "  oooo", "   oo ")):
            for i, c in enumerate(row):
                if c != " ":
                    pen.d.point(((x0 + x1 + 1 - 6) // 2 + i, (y0 + y1 + 1 - 6) // 2 + j), fill=ORANGE)
    else:
        cut(pen, sheet(crescent), YELLOW, (150, 110, 0, 255))


@icon("status", "bluetooth-disabled")
def _bluetooth_off(pen):
    bluetooth(pen, GRAY, OUTLINE)


@icon("apps", "deskpad-copytext")
def _copy_text(pen):
    """Copy Text from Screen: a letter with the dotted box drawn round it"""
    _tool_select(pen)
    n = max(8, pen.p(15)) // 2 * 2   # (two halves alike: an even width, as the box's place is)
    x0, y0, t = (pen.n - n) // 2, (pen.n - n) // 2, max(1, pen.p(3.4))
    for y in range(n):
        out = round((n / 2 - t / 2 - 0.5) * (1 - y / (n - 1)))
        for x in (x0 + out, x0 + n - out - t):
            pen.d.rectangle((x, y0 + y, x + t - 1, y0 + y), fill=NAVY)
        if n * 0.58 <= y < n * 0.58 + max(1, pen.p(2.4)):
            pen.d.rectangle((x0 + out, y0 + y, x0 + n - out - 1, y0 + y), fill=NAVY)
