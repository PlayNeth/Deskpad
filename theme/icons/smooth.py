"""The Deskpad icons' pictures: Windows 2000's kind (a dark outline, a light from the top left), drawn smoothly.
Each is designed on a 64x64 grid. Every shape's edges are put on whole pixels, the same way on both sides, so
they're crisp at any size and what's meant to be even is. At 16 pixels a line is four units thick: what's too fine
for that has its own drawing there (Pen.px, Pen.cells: pixel by pixel).

A picture can stand in another's corner: `with p.at(x, y, s)` makes what follows s units wide, its own 64 to it.
(used by make-icons.py; needs cairocffi)
"""
import contextlib
import math

import cairocffi as cairo
from PIL import Image

OUT = "3c3c40"      # the outlines
GOLD = "8a6420"     # (folders' and boxes')
NAVY, BLUE, SKY, TEAL = "1d3f9e", "3a78dc", "8fc4f7", "0e8a88"
GREEN, RED, ORANGE, YELLOW = "26a04c", "d83a30", "f39a1f", "ffd21f"
STEEL, BEIGE, DARK, PAPER = "c3c9d0", "e4ddc9", "4a4d57", "fbfcfe"
DKGREEN, DKRED = "0d5a26", "7c1512"


def mix(a, b, t):
    v = [int(a[i:i + 2], 16) for i in (0, 2, 4)], [int(b[i:i + 2], 16) for i in (0, 2, 4)]
    return "".join("%02x" % round(x + (y - x) * t) for x, y in zip(*v))


def V(*stops): return "v", stops      # a gradient going down
def H(*stops): return "h", stops      # ...across
def D(*stops): return "d", stops      # ...from the top left to the bottom right
def flat(c): return "d", (c, c)


class Pen:
    def __init__(self, size, room=0):
        """room: so many pixels more all round it, to see what runs past its edges"""
        px, self.n = size, size + 2 * room
        size = self.n
        self.surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
        self.c = cairo.Context(self.surface)
        self.c.set_line_join(cairo.LINE_JOIN_ROUND)
        self.c.set_line_cap(cairo.LINE_CAP_ROUND)
        self.ox = self.oy = float(room)
        self.k = px / 64.0
        self.snap = True

    def image(self):
        self.surface.flush()
        return Image.frombuffer("RGBA", (self.n, self.n), bytes(self.surface.get_data()), "raw", "BGRa",
                                self.surface.get_stride(), 1)

    @property
    def tiny(self):   # (too small for the finest details)
        return self.k < 0.6

    @property
    def px(self):   # (how many pixels its 64 are: in a corner of another picture, that corner's)
        return 64 * self.k

    def cells(self, x, y, rows, colours):
        """a small thing pixel by pixel, its middle at x, y: rows of letters, each a colour (a space: nothing)"""
        x0 = math.floor(self.ox + x * self.k - len(rows[0]) / 2 + 0.5)
        y0 = math.floor(self.oy + y * self.k - len(rows) / 2 + 0.5)
        for j, row in enumerate(rows):
            for i, c in enumerate(row):
                if c != " ":
                    self.ink(colours[c])
                    self.c.rectangle(x0 + i, y0 + j, 1, 1)
                    self.c.fill()

    @contextlib.contextmanager
    def inside(self, x, y, w, h, lw=1.3):
        """what's drawn inside, only inside the edges of the box of that size"""
        t = self.thick(lw)
        _, (x0, y0, x1, y1) = self.mapper(x, y, x + w, y + h, t)
        self.c.save()
        self.c.new_path()
        self.c.rectangle(x0 + t / 2, y0 + t / 2, x1 - x0 - t, y1 - y0 - t)
        self.c.clip()
        yield
        self.c.restore()

    @contextlib.contextmanager
    def at(self, x, y, s):
        was = self.ox, self.oy, self.k
        # (put on a whole pixel, and a whole number of them wide: as many as leave its middle exactly where it's asked to be
        # across, so what's in the middle of a page is, at every size)
        mid, wide = round(2 * (self.ox + (x + s / 2) * self.k)), max(1, round(s * self.k))
        if (mid - wide) % 2:
            wide += 1 if s * self.k > wide or wide == 1 else -1
        top = self.oy + (y + s / 2) * self.k - wide / 2
        left, top = (mid - wide) // 2, math.floor(top + 0.5)
        if x + s <= 64:   # (nor past the picture's edge, where a pixel more would be cut off)
            left = min(left, math.floor(self.ox + 64 * self.k + 0.01) - wide)
        if y + s <= 64:
            top = min(top, math.floor(self.oy + 64 * self.k + 0.01) - wide)
        if x >= 0:
            left = max(left, math.ceil(self.ox - 0.01))
        if y >= 0:
            top = max(top, math.ceil(self.oy - 0.01))
        self.ox, self.oy, self.k = left, top, wide / 64.0
        yield
        self.ox, self.oy, self.k = was

    @contextlib.contextmanager
    def turned(self, x, y, degrees):
        """what's drawn inside, its (0, 0) at x, y, turned"""
        was = self.ox, self.oy, self.snap
        self.c.save()
        self.c.translate(self.ox + x * self.k, self.oy + y * self.k)
        self.c.rotate(math.radians(degrees))
        self.ox = self.oy = 0.0
        self.snap = False
        yield
        self.c.restore()
        self.ox, self.oy, self.snap = was

    @contextlib.contextmanager
    def flipped(self):
        """left for right"""
        self.c.save()
        self.c.translate(2 * self.ox + 64 * self.k, 0)
        self.c.scale(-1, 1)
        yield
        self.c.restore()

    def thick(self, w):
        return max(1, math.floor(w * self.k + 0.5)) if self.snap else max(1, w * self.k)

    # ---- a shape: its corners' box goes on whole pixels, the rest of it stretched by as much ----

    def fit(self, a, b, o, lw):
        """where a..b lands: a line lw thick inside those edges"""
        lo, hi = o + a * self.k, o + b * self.k
        if not self.snap or hi - lo < 1:
            return lo, hi
        if lw:
            lo, hi = math.floor(lo + 0.01) + lw / 2, math.ceil(hi - 0.01) - lw / 2
        else:
            lo, hi = math.floor(lo + 0.5), math.ceil(hi - 0.5)
        return (lo, hi) if hi > lo else (lo, lo + 0.01)

    def edges(self, a, b, o):
        """the whole pixels a box from a to b lies on (its first edge, and past its last), as box() puts it: what's inside
        another box is measured from these, the same number of pixels from each side, not put on pixels by itself"""
        return math.floor(o + a * self.k + 0.01), math.ceil(o + b * self.k - 0.01)

    def mapper(self, x0, y0, x1, y1, lw):
        a, b = self.fit(x0, x1, self.ox, lw)
        c, d = self.fit(y0, y1, self.oy, lw)
        kx, ky = (b - a) / ((x1 - x0) or 1), (d - c) / ((y1 - y0) or 1)
        return (lambda x, y: (a + (x - x0) * kx, c + (y - y0) * ky)), (a, c, b, d)

    def paint(self, box, fill, line, lw):
        c = self.c
        if fill is not None:
            if isinstance(fill, str):   # (one colour: lit from the top left)
                fill = D(mix(fill, "ffffff", 0.42), fill, mix(fill, "000000", 0.24))
            way, stops = fill
            x0, y0, x1, y1 = box
            g = cairo.LinearGradient(x0, y0, x1 if way != "v" else x0, y1 if way != "h" else y0)
            for i, s in enumerate(stops):
                rgb = [int(s[j:j + 2], 16) / 255 for j in (0, 2, 4)]
                g.add_color_stop_rgba(i / max(1, len(stops) - 1), *rgb, int(s[6:8], 16) / 255 if len(s) > 6 else 1)
            c.set_source(g)
            c.fill_preserve()
        if line:
            self.ink(line)
            c.set_line_width(lw)
            c.stroke_preserve()
        c.new_path()

    def ink(self, h):
        self.c.set_source_rgba(*[int(h[j:j + 2], 16) / 255 for j in (0, 2, 4)], int(h[6:8], 16) / 255 if len(h) > 6 else 1)

    def poly(self, pts, fill, line=OUT, w=1.3, close=True):
        """a shape of straight sides (x, y) and curves (x1, y1, x2, y2, x, y)"""
        lw = self.thick(w) if line else 0
        xs, ys = [q[-2] for q in pts], [q[-1] for q in pts]
        m, box = self.mapper(min(xs), min(ys), max(xs), max(ys), lw)
        self.c.new_path()
        self.c.move_to(*m(*pts[0][-2:]))
        for q in pts[1:]:
            if len(q) == 2:
                self.c.line_to(*m(*q))
            else:
                self.c.curve_to(*m(*q[:2]), *m(*q[2:4]), *m(*q[4:]))
        if close:
            self.c.close_path()
        self.paint(box, fill, line, lw)

    def box(self, x, y, w, h, fill, line=OUT, r=0, lw=1.3):
        t = self.thick(lw) if line else 0
        _, (x0, y0, x1, y1) = self.mapper(x, y, x + w, y + h, t)
        c, r = self.c, min(r * self.k, (x1 - x0) / 2, (y1 - y0) / 2)
        c.new_path()
        if r < 0.5:
            c.rectangle(x0, y0, x1 - x0, y1 - y0)
        else:
            c.arc(x1 - r, y0 + r, r, -math.pi / 2, 0)
            c.arc(x1 - r, y1 - r, r, 0, math.pi / 2)
            c.arc(x0 + r, y1 - r, r, math.pi / 2, math.pi)
            c.arc(x0 + r, y0 + r, r, math.pi, 1.5 * math.pi)
            c.close_path()
        self.paint((x0, y0, x1, y1), fill, line, t)

    def oval_path(self, x0, y0, x1, y1):
        c = self.c
        c.new_path()
        c.save()
        c.translate((x0 + x1) / 2, (y0 + y1) / 2)
        c.scale(max(0.01, (x1 - x0) / 2), max(0.01, (y1 - y0) / 2))
        c.arc(0, 0, 1, 0, 2 * math.pi)
        c.restore()

    def oval(self, x, y, rx, ry, fill, line=OUT, w=1.3):
        t = self.thick(w) if line else 0
        _, b = self.mapper(x - rx, y - ry, x + rx, y + ry, t)
        self.oval_path(*b)
        self.paint(b, fill, line, t)

    def ball(self, x, y, r, c, line=OUT, w=1.3):
        """a round thing, shining"""
        self.oval(x, y, r, r, D(mix(c, "ffffff", 0.55), c, mix(c, "000000", 0.3)), line, w)
        if r * self.k > 5:
            self.oval(x, y - r * 0.42, r * 0.66, r * 0.42, V("ffffff99", "ffffff08"), None)

    def hole(self, x, y, r, line=OUT, w=1.0):
        t = self.thick(w)
        _, b = self.mapper(x - r, y - r, x + r, y + r, t)
        self.oval_path(*b)
        self.c.save()
        self.c.set_operator(cairo.OPERATOR_CLEAR)
        self.c.fill()
        self.c.restore()
        if line:
            self.oval_path(*b)
            self.paint(b, None, line, t)

    def line(self, pts, colour, w=1.3, butt=False, middle=False):
        """a line through them: one that goes straight across or down is put on whole pixels (middle: down the middle
        of what's the same on both sides, there exactly, rather soft than half a pixel off)"""
        t = self.thick(w)
        q = [(self.ox + x * self.k, self.oy + y * self.k) for x, y in pts]
        if self.snap and len(q) == 2:
            put = lambda v: math.floor(v - t / 2 + 0.5) + t / 2
            (a, b), (e, f) = q
            if pts[0][1] == pts[1][1]:
                b = f = put(b)
                a, e, butt = round(a), round(e), butt or t < 3
            elif pts[0][0] == pts[1][0]:
                if not middle:
                    a = e = put(a)
                b, f, butt = round(b), round(f), butt or t < 3
            q = [(a, b), (e, f)]
        c = self.c
        c.new_path()
        c.move_to(*q[0])
        for a in q[1:]:
            c.line_to(*a)
        c.save()
        if butt:
            c.set_line_cap(cairo.LINE_CAP_BUTT)
        self.ink(colour)
        c.set_line_width(t)
        c.stroke()
        c.restore()

    def curve(self, pts, colour, w=1.3, butt=False):
        """a smooth line: (x, y), then (x1, y1, x2, y2, x, y)..."""
        c = self.c
        f = lambda *v: [(self.ox if i % 2 == 0 else self.oy) + a * self.k for i, a in enumerate(v)]
        c.new_path()
        c.move_to(*f(*pts[0]))
        for q in pts[1:]:
            c.curve_to(*f(*q)) if len(q) == 6 else c.line_to(*f(*q))
        c.save()
        if butt:
            c.set_line_cap(cairo.LINE_CAP_BUTT)
        self.ink(colour)
        c.set_line_width(max(1, w * self.k))
        c.stroke()
        c.restore()

    def arc(self, x, y, r, a, b, colour, w=1.3, butt=False):
        """clockwise from a to b, degrees from the right"""
        c = self.c
        c.new_path()
        c.arc(self.ox + x * self.k, self.oy + y * self.k, r * self.k, math.radians(a), math.radians(b))
        c.save()
        if butt:
            c.set_line_cap(cairo.LINE_CAP_BUTT)
        self.ink(colour)
        c.set_line_width(max(1, w * self.k))
        c.stroke()
        c.restore()

    @contextlib.contextmanager
    def within(self, x, y, rx, ry=None):
        """what's drawn inside, only inside that oval"""
        self.c.save()
        self.oval_path(*self.mapper(x - rx, y - (ry or rx), x + rx, y + (ry or rx), 0)[1])
        self.c.clip()
        yield
        self.c.restore()

    def shadow(self, x, y, rx, ry, a=0.33):
        """on the ground, under it (small: it'd only be a smudge)"""
        if self.k < 0.5:
            return
        c = self.c
        c.save()
        c.translate(self.ox + x * self.k, self.oy + y * self.k)
        c.scale(rx * self.k, ry * self.k)
        g = cairo.RadialGradient(0, 0, 0, 0, 0, 1)
        for t, v in ((0, a), (0.6, a * 0.6), (1, 0)):
            g.add_color_stop_rgba(t, 0, 0, 0, v)
        c.set_source(g)
        c.arc(0, 0, 1, 0, 7)
        c.fill()
        c.restore()


PICTURES = {}   # one of the picture's names -> its function


def pic(*names):
    def deco(fn):
        for n in names:
            PICTURES[n] = fn
        return fn
    return deco


def cut_off(name, size):
    """does it run past the picture's edge? (drawn with room round it, and what's in that room looked at)"""
    if name == "deskpad-tool-hand":   # (it goes by the picture's own pixels, and stays inside)
        return False
    pen = Pen(size, 12)
    PICTURES[name](pen)
    alpha = pen.image().getchannel("A")
    alpha.paste(0, (12, 12, 12 + size, 12 + size))
    return alpha.getextrema()[1] > 40


def put(p, fn, x, y, s, *a, **k):
    with p.at(x, y, s):
        fn(p, *a, **k)


# ---------- the shapes the pictures are made of ----------

def page(p, x=11, y=3, w=42, h=58, shadow=True):
    """a sheet, its top right corner folded"""
    f = 12
    if shadow:
        p.shadow(x + w / 2, y + h - 1, w * 0.56, 4)
    p.poly([(x, y), (x + w - f, y), (x + w, y + f), (x + w, y + h), (x, y + h)], D("ffffff", "f6f8fc", "dce3ed"))
    p.poly([(x + w - f, y), (x + w, y + f), (x + w - f, y + f)], D("c6cfdc", "f8fafc"))


def lines(p, x, y, w, n, step=6, c="8a97ab"):
    last = -9
    for i in range(n):
        at = math.floor((y + i * step) * p.k)
        if at - last >= 2:   # (small: one that would touch the last is left out)
            p.line([(x, y + i * step), (x + (w if i % 3 != 2 else w * 0.6), y + i * step)], c, 1.4)
            last = at


def folder(p, open_=False):
    p.shadow(33, 57, 30, 4)
    p.poly([(3, 16), (6, 12), (24, 12), (28, 17), (59, 17), (61, 19), (61, 55), (3, 55)], V("e6ba4c", "c58f26"), GOLD)
    p.box(8, 20, 48, 20, D("ffffff", "e9ecf2"), "b9b2a0", 1, 1)
    if open_:
        p.poly([(11, 28), (63, 28), (55, 56), (3, 56)], D("ffeeb0", "fbd66e", "e8b038"), GOLD)
        if not p.tiny:
            p.line([(13, 30.5), (60, 30.5)], "fff8dcdd", 1.3)
        return
    p.poly([(3, 26), (61, 26), (61, 56), (3, 56)], D("ffeeb0", "fbd66e", "eab43c"), GOLD)
    p.line([(5, 28.5), (59, 28.5)], "fff8dcee", 1.3)
    p.line([(5.6, 29), (5.6, 54)], "fff8dcbb", 1.2)


def monitor(p, x=5, y=5, w=54, h=42, screen=None, foot=True):
    """a screen in its case, on its foot. The case goes on whole pixels; the screen and the foot are measured from the case's
    pixels (as far in from the left as from the right, the foot under its middle), whatever size and wherever it is"""
    k = p.k
    left, right = p.edges(x, x + w, p.ox)
    top, bottom = p.edges(y, y + h, p.oy)
    ux, uy = (lambda v: (v - p.ox) / k), (lambda v: (v - p.oy) / k)   # (a pixel's edge, in the picture's units)
    if foot:
        c = ux((left + right) / 2)

        def under(half):   # (so wide about the case's middle: whole pixels, odd or even as the case is)
            a, b = p.edges(c - half, c + half, p.ox)
            n = b - a - (b - a - (right - left)) % 2
            return ux((left + right - n) / 2), n / k
        p.shadow(c, y + h + 11, w * 0.45, 4)
        if p.px < 40:   # (small: its sides on whole pixels too, not a slope's blur)
            p.box(*under(7.5)[:1], y + h - 1, under(7.5)[1], 7, H("cfc8b2", "e9e3d0", "a79f86"))
        else:
            p.poly([(c - 7, y + h - 1), (c + 7, y + h - 1), (c + 9, y + h + 6), (c - 9, y + h + 6)], H("cfc8b2", "e9e3d0", "a79f86"))
        bx, bw = under(min(17, w * 0.46))
        p.box(bx, y + h + 5, bw, 6, V("f3eedd", "cdc5ae"), OUT, 2)
    p.box(x, y, w, h, D("fdfaf0", "e6dfca", "c4bba0"), OUT, 3)
    side, above, below = (max(1, math.floor(v * k + 0.5)) for v in (5, 5, 7))
    sx, sy, sw, sh = ux(left + side), uy(top + above), (right - left - 2 * side) / k, (bottom - top - above - below) / k
    p.box(sx, sy, sw, sh, screen or D("1ba39f", "00807e", "005456"), "2a3a3a", 1.5)
    if not p.tiny:
        p.poly([(sx + 1.5, sy + 1.5), (x + w * 0.62, sy + 1.5), (x + w * 0.32, sy + sh - 1.5), (sx + 1.5, sy + sh - 1.5)],
               D("ffffff66", "ffffff0a"), None)
        p.oval(x + w - 7, y + h - 3.6, 1.2, 1.2, flat("35c04a"), None)


DESK = D("6aa0dc", "3a6ea5", "264a78")


def case(p, x=41, y=30, w=20, h=29):
    """the computer's, beside its screen"""
    p.box(x, y, w, h, D("fbf7ec", "ded6bf", "b9af93"), OUT, 2)
    left, right = p.edges(x, x + w, p.ox)   # (its slot as far from its left side as from its right, to the pixel)
    side = max(1, math.floor(3 * p.k + 0.5))
    p.box((left + side - p.ox) / p.k, y + 4, (right - left - 2 * side) / p.k, 4, flat("8d8570"), "5e5849", 0.8, 0.7)
    p.line([(x + 3, y + 12), (x + w - 3, y + 12)], "8d8570", 1)
    p.oval(x + w - 5.5, y + h - 6, 1.8, 1.8, flat("2cb84c"), None)


def computer(p):
    p.shadow(30, 59, 28, 4)
    p.poly([(21, 45), (35, 45), (37, 52), (19, 52)], H("cfc8b2", "e9e3d0", "a79f86"))
    p.box(11, 51, 34, 6, V("f3eedd", "cdc5ae"), OUT, 2)
    monitor(p, 2, 4, 52, 42, foot=False)
    case(p)


def window(p, x=3, y=7, w=58, h=48, body=None, bar=None):
    p.shadow(x + w / 2, y + h, w * 0.52, 4)
    p.box(x, y, w, h, body or D("ffffff", "f1f3f7", "dfe4ec"), OUT, 2)
    with p.inside(x, y, w, h):
        p.box(x + 1.4, y + 1.4, w - 2.8, 9 if p.px > 20 else 11, bar or H("1b3f8f", "7ab0ec"), None)
    if not p.tiny:
        for i in range(3):
            p.box(x + w - 6.4 - i * 5, y + 3.6, 3.8, 4.4, D("f7f5ef", "c9c3b4"), None)


def globe(p):
    p.oval(32, 32, 29, 29, D("a9d8ff", "3b86e0", "123f94"), "16306a")
    with p.within(32, 32, 27.6):
        land = D("8fdc7a", "3fa648", "1f6e30")
        p.poly([(10, 16), (12, 8, 26, 4, 32, 7), (36, 10), (30, 14), (34, 19), (27, 23), (26, 29), (20, 27), (22, 34),
                (17, 33), (12, 26, 8, 22, 10, 16)], land, None)
        p.poly([(22, 34), (31, 35), (35, 41), (30, 49), (26, 58), (21, 50), (19, 41)], land, None)
        p.poly([(41, 14), (48, 9), (62, 18), (62, 34), (56, 37), (53, 45), (47, 47), (43, 38), (38, 33), (37, 26), (43, 22)], land, None)
        if not p.tiny:
            p.arc(32, -6, 46, 40, 140, "ffffff44", 1)
            p.line([(3, 32), (61, 32)], "ffffff44", 1)
            p.arc(32, 70, 46, 220, 320, "ffffff44", 1)
        p.oval(25, 17, 20, 13, V("ffffff99", "ffffff08"), None)
    p.oval(32, 32, 29, 29, None, "16306a")


def house(p):
    p.shadow(32, 60, 27, 4)
    p.box(12, 29, 40, 31, D("ffffff", "f3ead6", "d3c5a4"))
    p.poly([(32, 4), (61, 33), (3, 33)], D("f27a66", "cf3528", "8c1a14"), DKRED)
    p.box(26, 40, 12, 20, H("a8703a", "7a4a20"), "4a2c12")
    if not p.tiny:
        for x in (16, 42):
            p.box(x, 39, 6.5, 8, D("d8efff", "7db8ea"), "5e5849", 0.5, 0.8)
        p.oval(35.5, 51, 1, 1, flat("ffd84a"), None)


def note(p, c="24459f"):
    dark = mix(c, "000000", 0.45)
    p.poly([(22, 13), (55, 5), (55, 15), (22, 23)], c, None)
    p.line([(24, 14), (24, 49)], c, 4, True)
    p.line([(53, 7), (53, 42)], c, 4, True)
    p.oval(16.5, 50, 10, 7.5, c, dark)
    p.oval(45.5, 43, 10, 7.5, c, dark)


def photo(p, x=3, y=9, w=58, h=46):
    p.shadow(x + w / 2, y + h, w * 0.52, 4)
    p.box(x, y, w, h, D("ffffff", "e6eaf0"), OUT, 1)
    a, b, c, d = x + 4, y + 4, w - 8, h - 8
    p.box(a, b, c, d, V("5aa7f0", "cfe9ff"), None)
    p.oval(a + c * 0.76, b + d * 0.25, w * 0.075, w * 0.075, D("fff9c0", "ffd21f", "f0a000"), None)
    p.poly([(a, b + d), (a, b + d * 0.72), (a + c * 0.3, b + d * 0.36), (a + c * 0.62, b + d * 0.8), (a + c * 0.62, b + d)],
           D("6cc060", "2f8f3a"), None)
    p.poly([(a + c * 0.3, b + d), (a + c * 0.7, b + d * 0.5), (a + c, b + d * 0.82), (a + c, b + d)], D("4aa850", "1c6b2c"), None)
    p.box(a, b, c, d, None, "5b6470", 0, 1)


def film(p, x=3, y=8, w=58, h=48):
    p.shadow(x + w / 2, y + h, w * 0.52, 4)
    p.box(x, y, w, h, D("5a5d68", "2c2e36", "15161b"), "0c0c10", 2)
    p.box(x + w * 0.2, y + 5, w * 0.6, h - 10, D("cfe8ff", "6fb0ee", "2c66b4"), "0c0c10", 1)
    n = 5 if p.k * h > 20 else 3
    step = (h - 8) / n
    for i in range(n):
        at = y + 4 + step * i + step * 0.22
        for a in (x + w * 0.06, x + w * 0.94 - w * 0.085):
            p.box(a, at, w * 0.085, step * 0.56, V("ffffff", "d4d8e0"), None, 0.6)


def arrow_down(p, c=GREEN, edge=DKGREEN):
    p.poly([(20, 4), (44, 4), (44, 30), (60, 30), (32, 60), (4, 30), (20, 30)], c, edge)
    if not p.tiny:
        p.line([(22.6, 7), (22.6, 31.5)], "ffffff77", 1.6)


def lens(p, sign=None):
    """a magnifier"""
    p.shadow(47, 60, 14, 3)
    with p.turned(39, 39, 45):
        p.box(-1, -3, 7, 6, V("f1f3f5", "868e97"), OUT)
        p.box(4.5, -4.8, 26, 9.6, V("7a7a82", "3a3a42", "17171c"), "17171c", 4)
        if not p.tiny:
            p.line([(9, -2), (26, -2)], "ffffff66", 1.3)
    p.oval(24.5, 24.5, 21.5, 21.5, D("f7f9fb", "a9b2bb", "68717a"))
    p.oval(24.5, 24.5, 17, 17, D("e6f5ff", "bfe3ff", "7dbdf0"), "5a646e", 1)
    with p.within(24.5, 24.5, 16):
        p.oval(20, 14, 13, 8.5, V("fffffff0", "ffffff20"), None)
    if sign:
        t, r = max(3.4, 1 / p.k), 8.5
        p.box(24.5 - r, 24.5 - t / 2, 2 * r, t, flat("20305c"), None)
        if sign == "+":
            p.box(24.5 - t / 2, 24.5 - r, t, 2 * r, flat("20305c"), None)


def cross(p, c=RED, edge=DKRED, r=22, t=5, level=False):
    """an X in the middle (level: when it can't be both ways, up and down)"""
    wide = round(2 * r * p.k)
    if wide < 14:   # (small: two strokes a pixel a row, sharp and the same on both sides)
        n = 2 if wide < 11 else 3
        mid = round(2 * (p.oy + 32 * p.k)) + n - 1 if level else round(2 * (p.ox + 32 * p.k))
        wide += (mid - wide) % 2   # (as many pixels on either side)
        rows = [[" "] * wide for _ in range(wide - n + 1)]
        for j in range(len(rows)):
            for i in range(n):
                rows[j][j + i] = rows[j][wide - 1 - j - i] = "x"
        p.cells(32, 32, rows, {"x": c if isinstance(c, str) else c[1][0]})
        return
    a, b = 32 - r, 32 + r
    pts = [(a + t, a), (32, 32 - t), (b - t, a), (b, a + t), (32 + t, 32), (b, b - t), (b - t, b), (32, 32 + t), (a + t, b), (a, b - t),
           (32 - t, 32), (a, a + t)]
    p.poly(pts, c, edge)


def star(p):
    pts = []
    for i in range(10):
        r, a = (30 if i % 2 == 0 else 12.5), math.radians(-90 + i * 36)
        pts.append((32 + r * math.cos(a), 34 + r * math.sin(a)))
    p.poly(pts, D("fff6b0", "ffd21f", "eb9c00"), "8a5a00")


def ribbon(p):
    p.poly([(16, 3), (48, 3), (48, 61), (32, 47), (16, 61)], H("f0685c", "d4342a", "a01e18"), DKRED)
    if not p.tiny:
        p.line([(19.5, 6), (19.5, 53)], "ffffff55", 1.6)


def trash(p, full=False):
    p.shadow(32, 60, 20, 4)
    if full:
        p.poly([(13, 16), (20, 5), (26, 11), (34, 3), (42, 9), (51, 16)], D("ffffff", "dfe3e8"), "6a6f78", 1)
        p.poly([(20, 16), (26, 8), (33, 16)], D("fbf8c8", "e2dc8c"), "7c7a50", 1)
    p.poly([(12, 15), (52, 15), (47, 60), (17, 60)], H("8c949c", "eef1f4", "b5bcc3", "7a828b"))
    for x in (18.5, 25.3, 32, 38.7, 45.5)[p.tiny::1 + p.tiny]:
        p.line([(x, 20), (32 + (x - 32) * 0.78, 57)], "5f676fcc", 1.4)
        if not p.tiny:
            p.line([(x + 1.2, 20), (32 + (x + 1.2 - 32) * 0.78, 57)], "ffffff88", 0.9)
    p.box(8, 12, 48, 7, V("fbfcfd", "c3c9cf", "8d959d"), OUT, 2.5)


def disc(p):
    p.shadow(32, 60, 26, 3.5)
    p.oval(32, 32, 29, 29, D("eef2f5", "c6ced6", "e6ebef", "b4bdc6"))
    with p.within(32, 32, 27.6):
        c, x, y, r = p.c, p.ox + 32 * p.k, p.oy + 32 * p.k, 29 * p.k
        for a, w, h, t in ((-62, 17, "8fd0ff", 0.6), (-46, 17, "b7a2ff", 0.5), (-32, 17, "ffb0d0", 0.5), (-18, 17, "ffe9a0", 0.5),
                           (118, 17, "8fd0ff", 0.6), (134, 17, "b7a2ff", 0.5), (148, 17, "ffb0d0", 0.5), (162, 17, "ffe9a0", 0.5),
                           (198, 36, "ffffff", 0.75), (18, 36, "ffffff", 0.75)):
            g = cairo.RadialGradient(x, y, r * 0.24, x, y, r)
            rgb = [int(h[i:i + 2], 16) / 255 for i in (0, 2, 4)]
            for s, v in ((0, 0), (0.4, t), (1, t * 0.55)):
                g.add_color_stop_rgba(s, *rgb, v)
            c.set_source(g)
            c.new_path()
            c.move_to(x, y)
            c.arc(x, y, r, math.radians(a), math.radians(a + w))
            c.close_path()
            c.fill()
    p.oval(32, 32, 10.5, 10.5, D("ffffff", "c9d1d9"), "7d868f", 1)
    p.hole(32, 32, 4)


def carton(p, open_=False):
    """a cardboard box"""
    p.shadow(32, 60, 28, 4)
    if open_:
        p.poly([(4, 24), (32, 32), (32, 61), (4, 51)], D("e2b06a", "c08a42"), GOLD)
        p.poly([(32, 32), (60, 24), (60, 51), (32, 61)], D("c89448", "93622a"), GOLD)
        p.poly([(10, 21), (32, 14), (54, 21), (32, 29)], V("7a5020", "a8742e"), GOLD)
        p.poly([(4, 24), (32, 32), (24, 40), (0, 31)], D("ffe6b4", "e4b46c"), GOLD)
        p.poly([(60, 24), (32, 32), (40, 40), (64, 31)], D("f6d498", "cf9a50"), GOLD)
        p.poly([(4, 24), (32, 14), (26, 7), (0, 16)], D("f0c888", "c99650"), GOLD)
        p.poly([(60, 24), (32, 14), (38, 7), (64, 16)], D("ffe0a8", "daa65c"), GOLD)
        return
    p.poly([(4, 18), (32, 8), (60, 18), (32, 29)], D("ffe8bc", "eec184"), GOLD)
    p.poly([(4, 18), (32, 29), (32, 61), (4, 49)], D("e8b872", "c8924a"), GOLD)
    p.poly([(32, 29), (60, 18), (60, 49), (32, 61)], D("cd9850", "8f5f28"), GOLD)
    p.poly([(15, 14), (21, 12), (49, 22.3), (43, 24.7)], D("fffaf0", "e6d9bc"), None)
    p.poly([(43, 24.7), (49, 22.3), (49, 33), (43, 35.4)], D("e6d9bc", "c8b890"), None)


def speaker(p, waves=2, muted=False):
    p.shadow(28, 58, 22, 3)
    p.box(4, 23, 13, 18, D("eef1f4", "b0b8c1", "7a838d"))
    p.poly([(16, 23), (33, 8), (33, 56), (16, 41)], D("f4f6f8", "bcc4cc", "78818b"))
    p.box(31, 6, 4, 52, H("d8dde2", "7a838d"), OUT, 1)
    for i in range(waves):
        p.arc(34, 32, 11 + i * 8.5, -42, 42, "2f6fd8" if p.px < 20 else mix("2f6fd8", "9cc4f5", i * 0.22), max(3, 1.2 / p.k), False)
    if muted:
        put(p, cross, 38, 20, 24, t=8, r=30, level=True)


def gear(p, c=STEEL):
    small = p.px < 12
    pts = []
    for i in range(8):
        for da, r in ((-0.27, 22.5), (-0.17, 30), (0.17, 30), (0.27, 22.5)):
            a = math.pi * i / 4 + da
            pts.append((32 + r * math.cos(a), 32 + r * math.sin(a)))
    p.poly(pts, D(mix(c, "ffffff", 0.7), c, mix(c, "000000", 0.35)))
    if small:
        p.oval(32, 32, 9, 9, flat("ffffff"), None)
        return
    p.oval(32, 32, 14, 14, D(mix(c, "000000", 0.25), mix(c, "ffffff", 0.6)), mix(c, "000000", 0.45), 1)
    p.hole(32, 32, 7.5, OUT, 1.3)


def warning(p):
    p.shadow(32, 60, 27, 3.5)
    p.poly([(28.6, 6), (30, 3, 34, 3, 35.4, 6), (61, 53), (62.6, 56, 61, 59, 57.6, 59), (6.4, 59), (3, 59, 1.4, 56, 3, 53)],
           D("fff8b8", "ffdc1e", "f0a200"), "6e5200", 1.6)
    p.poly([(27.6, 20), (36.4, 20), (34.4, 42), (29.6, 42)], V("4a4a4a", "000000"), None)
    p.oval(32, 49, 3.7, 3.7, flat("101010"), None)
    if not p.tiny:
        p.line([(29.6, 11), (9.5, 48)], "ffffffaa", 1.8)


def badge(p, c, edge, ring=False):
    """a shining disc, for a sign"""
    p.shadow(32, 60, 24, 3.5)
    if ring:
        p.oval(32, 32, 29, 29, D("ffffff", "eef1f5", "c6ccd6"))
        p.oval(32, 32, 24, 24, D(mix(c, "ffffff", 0.45), c, mix(c, "000000", 0.35)), None)
        p.oval(32, 20, 17, 11, V("ffffff88", "ffffff05"), None)
    else:
        p.oval(32, 32, 29, 29, D(mix(c, "ffffff", 0.5), c, mix(c, "000000", 0.35)), edge)
        p.oval(32, 18, 20, 13, V("ffffff88", "ffffff05"), None)


def query(p, c="ffffff"):
    p.curve([(21, 24), (21, 9, 43, 9, 43, 23), (43, 31, 32, 31, 32, 40)], c, 6.4, True)
    p.oval(32, 48.5, 4, 4, flat(c), None)


def letter_i(p, c="ffffff"):
    if p.px < 13:
        p.cells(32, 32, ("ii", "  ", "ii", "ii", "ii") if round(p.px) % 2 == 0 else ("i", " ", "i", "i", "i"), {"i": c})
        return
    p.oval(32, 17.5, 4.2, 4.2, flat(c), None)
    p.poly([(25.5, 26), (36, 26), (36, 45), (39, 45), (39, 49), (25.5, 49), (25.5, 45), (28.5, 45), (28.5, 30), (25.5, 30)], flat(c), None)


def letter_a(p, c="24459f"):
    if p.px < 12:
        p.cells(32, 32, ("  aa  ", "  aa  ", " a  a ", " a  a ", "aaaaaa", "a    a", "a    a"), {"a": c})
        return
    p.poly([(26, 4), (38, 4), (60, 60), (48, 60), (42.6, 46), (21.4, 46), (16, 60), (4, 60)], c, None)
    p.poly([(32, 17), (39, 37), (25, 37)], flat("ffffff"), None)


def pencil(p, x, y, angle, length=40, c=("ffd27a", "f59a1c", "b86408")):
    """its point at x, y"""
    with p.turned(x, y, angle):
        w, top = 3.8, -length
        p.box(-w, top, 2 * w, 5, H("ff9d9d", "c43c3c"), "7a2020", 1.5, 0.9)
        p.box(-w, top + 5, 2 * w, 3.4, H("f0f2f4", "8a929a"), "5a5f66", 0, 0.9)
        p.box(-w, top + 8.4, 2 * w, length - 8.4 - 9, H(*c), "7c4506", 0, 0.9)
        p.poly([(-w, -9), (w, -9), (0, 0)], H("fbe7c3", "d6b07a"), "7c4506", 0.9)
        p.poly([(-1.5, -3.6), (1.5, -3.6), (0, 0)], flat("2c2c30"), None)


# (a keyboard's sizes in whole pixels, by the picture's: a key's width and height and what's between two, how many across, how
# many of the number pad's, how far that is from the rest, how many rows, what's about them. Its edge is a pixel more)
KEYBOARDS = {16: (1, 1, 1, 5, 1, 2, 3, 1), 20: (1, 1, 1, 6, 2, 2, 4, 1), 22: (1, 1, 1, 7, 2, 2, 4, 1), 24: (1, 1, 1, 8, 2, 2, 4, 1),
             32: (2, 2, 1, 7, 2, 3, 4, 1), 48: (3, 3, 1, 7, 3, 4, 5, 2), 64: (4, 4, 1, 8, 3, 5, 5, 2)}


def keys(size):
    """a keyboard for a picture so big: its case's width and height, its keys (x, y, width, height), and how many pixels make one
    of its own (twice 48, 64: the same, each pixel two)"""
    n = next((s for s in (64, 48) if size > s and size % s == 0), max((s for s in KEYBOARDS if s <= size), default=16))
    f = size // n if size % n == 0 else 1
    w, h, gap, across, pad, apart, rows, about = KEYBOARDS[n]
    edge, wide, out = about + 1, across * (w + gap) - gap, []
    y = edge
    for r in range(rows):
        if r == rows - 1:   # (the space bar, between two or three others)
            row = [1, wide - 4, 1] if w == 1 else [2, 2, wide - 9, 2] if w == 2 else [w + (w + 1) // 2] * 2
            if len(row) == 2:
                row.insert(1, wide - sum(row) - 2 * gap)
        else:   # (each row a little to the right of the one above, a wide key at its end)
            by = 0 if not r or w == 1 else r % 2 if w == 2 else min(r, w - 1)
            row = [w + by] + [w] * (across - 3) + [2 * w + gap - by] if by else [w] * across
        x = edge
        for k in row:
            out.append((x, y, k, h))
            x += k + gap
        x = edge + wide + apart
        for i in range(pad):   # (a wide 0, a tall Enter, where there's room)
            if w < 3 or r < rows - 2 or (r == rows - 2 and i < pad - 1):
                out.append((x, y, w, h))
            elif r == rows - 2:
                out.append((x, y, w, 2 * h + gap))
            elif i == 0:
                out.append((x, y, (pad - 1) * (w + gap) - gap, h))
            x += w + gap
        y += h + gap + (rows > 4 and not r)   # (the function keys a little apart)
    case = 2 * edge + wide + apart + pad * (w + gap) - gap, y - gap + edge
    return *(f * v for v in case), [tuple(f * v for v in k) for k in out], f


def keyboard(p):
    n = round(p.px)
    w, h, places, f = keys(n)
    cable = max(3, round(9 * p.k))
    left, top = (n - w) // 2, round((n - h - cable) / 2) + cable
    p.shadow(32, (top + h) / p.k + 0.5, 30, 3.2)
    y = top / p.k + 1
    p.curve([(30, y), (30, y - 7, 33, y - 6.5, 40, y - 6.5), (47, y - 6.5, 48, y - 6.5, 49.5, y - 9.5)], "4a4d55", 3 if n < 32 else 2.4)
    p.box(left / p.k, top / p.k, w / p.k, h / p.k, D("fdfbf4", "e6dfcd", "bdb399"), OUT, 4 if n < 32 else 3.2)
    x0, y0 = round(p.ox) + left, round(p.oy) + top
    for x, y, kw, kh in places:
        p.ink("33363f")
        p.c.rectangle(x0 + x, y0 + y, kw, kh)
        p.c.fill()
        if kh > 2 * f:   # (the light on its upper edge)
            p.ink("6d7280")
            p.c.rectangle(x0 + x, y0 + y, kw, f)
            p.c.fill()


def mouse(p):
    p.shadow(34, 60, 19, 4)
    p.curve([(32, 12), (32, 4, 42, 8, 43.5, 2.4)], "6a7078", 2.6)
    p.poly([(32, 11), (45, 11, 49, 20, 49, 34), (49, 52, 42, 60, 32, 60), (22, 60, 15, 52, 15, 34), (15, 20, 19, 11, 32, 11)],
           D("ffffff", "e9e4d6", "aca48e"))
    p.curve([(15.5, 31), (24, 34.5, 40, 34.5, 48.5, 31)], "5e5849", 1.3)
    p.line([(32, 12), (32, 33)], "5e5849", 1.3, middle=True)
    p.box(29.4, 17, 5.2, 10, H("8f969e", "e4e8ec", "7a828b"), OUT, 2.5, 1)


def printer(p):
    p.shadow(32, 60, 29, 4)
    p.poly([(16, 4), (48, 4), (50, 24), (14, 24)], V("ffffff", "e8ecf2"))
    if not p.tiny:
        lines(p, 22, 9, 20, 3, 4, "a7b2c4")
    p.box(3, 21, 58, 26, D("fbf8ef", "e4ddc9", "b0a78e"), OUT, 3)
    p.box(10, 34, 44, 5, V("2f2c25", "5a5548"), None, 1.5)
    p.oval(54.5, 28, 2, 2, flat("2cb84c"), None)
    p.oval(48.5, 28, 1.6, 1.6, flat("8d8570"), None)
    p.poly([(13, 37), (51, 37), (54, 59), (10, 59)], V("dfe4ec", "ffffff"))
    p.box(18, 43, 12, 9, V("9ccbf7", "5fa35a"), "6c7480", 0.5, 0.7)
    lines(p, 34, 44, 13, 3, 4, "8a97ab")


def harddisk(p, y=17):
    p.shadow(32, y + 33, 30, 4)
    p.poly([(9, y), (55, y), (62, y + 14), (2, y + 14)], D("f4f6f8", "ccd2d9", "a4adb6"))
    p.box(2, y + 13, 60, 19, V("dfe4e9", "aab3bc", "7f8892"), OUT, 2)
    p.box(8, y + 20, 32, 4, V("3a3f47", "6a717b"), None, 1.5)
    p.oval(53, y + 22, 3, 3, D("b6ffb6", "18a038"), "0f5a22", 1)


def clock_hands(p, x=32, y=32, r=20):
    p.line([(x, y), (x, y - r)], "26324e", 3.2)
    p.line([(x, y), (x + r * 0.6, y + r * 0.34)], "26324e", 3.2)
    p.oval(x, y, 3, 3, D("ff8a7a", "b02018"), None)


def clock_face(p, x=32, y=32, r=29, rim=("f7f9fb", "a9b2bb", "68717a")):
    p.oval(x, y, r, r, D(*rim))
    p.oval(x, y, r - 5, r - 5, D("ffffff", "f7f9fc", "d8dfe9"), "7a838d", 1)
    for i in range(0, 12, 3 if p.tiny else 1):
        a, l = math.radians(i * 30), 4 if i % 3 == 0 else 2
        c, s = math.cos(a), math.sin(a)
        p.line([(x + c * (r - 7), y + s * (r - 7)), (x + c * (r - 7 - l), y + s * (r - 7 - l))], "4a5568", 1.7 if i % 3 == 0 else 1.1)


def person(p):
    p.shadow(32, 60, 26, 3.5)
    p.poly([(5, 60), (5, 44, 14, 37, 25, 36), (39, 36), (50, 37, 59, 44, 59, 60)], D("7fb0f2", "2f6bc8", "163c80"), "14306a")
    p.poly([(24, 36), (32, 46), (40, 36)], D("ffffff", "d8e2f0"), "14306a", 1)
    p.oval(32, 20, 14, 16.5, D("ffe6c8", "f3c493", "c98c58"), "6e4522")
    p.poly([(18, 20), (15, 8, 22, 2, 32, 2), (43, 2, 49, 8, 46, 20), (44, 14, 40, 11, 32, 11), (24, 11, 20, 14, 18, 20)],
           D("a8713c", "6e4420", "3e240e"), "3e240e", 1)


def network(p):
    p.curve([(16, 34), (16, 51), (34, 51)], "26324e", 4.5)
    p.curve([(16, 34), (16, 51), (34, 51)], "7ab0ec", 2)
    monitor(p, 3, 3, 28, 25)   # (the two as wide and as tall as each other at every size, a screen's shape in each, and neither
    monitor(p, 33, 24, 28, 25)   # on the picture's last column or row)


def camera(p):
    p.shadow(32, 56, 29, 4)
    p.poly([(21, 18), (25, 9), (39, 9), (43, 18)], D("f0f2f5", "a9b1ba"))
    p.box(3, 16, 58, 39, D("f0f2f5", "bcc3cb", "7c858f"), OUT, 4)
    p.box(3.8, 25, 56.4, 20, D("5a5e68", "2e3138"), None)
    p.oval(32, 35, 17, 17, D("f4f6f8", "a4acb5", "626a73"))
    p.oval(32, 35, 12, 12, D("5c86d8", "1c2f6e", "0a1230"), "1a1d24", 1)
    p.oval(28.5, 31, 4.5, 3.6, D("ffffffcc", "ffffff22"), None)
    p.box(49, 20, 7, 4.5, D("fff6b0", "ffc820"), "7a5c10", 1, 0.8)


def microphone(p):
    p.shadow(32, 60, 17, 3)
    p.poly([(29.5, 44), (34.5, 44), (34.5, 56), (29.5, 56)], H("dfe4e9", "7a838d"), OUT, 1)
    p.box(18, 54, 28, 6, V("eef1f4", "8f98a2"), OUT, 3)
    p.arc(32, 28, 17, 0, 180, OUT, 5)
    p.arc(32, 28, 17, 0, 180, "b4bcc5", 2.6)
    p.box(21, 3, 22, 36, H("f6f8fa", "b8c0c8", "6c757f"), OUT, 11)
    for i in range(4)[::1 + p.tiny]:
        p.line([(24.5, 13 + i * 5), (39.5, 13 + i * 5)], "4c545e", 1.4)
    p.box(21, 29.5, 22, 3, H("ffe690", "d09a20", "8a5c08"), None)


def lamp(p, r=10):
    p.oval(32, 32, r, r, D("fff9c8", "ffd21f", "f09a00"), "8a5a00")


def arrow(p, c="3a78dc", edge="10306a"):
    """a block arrow, pointing left"""
    p.poly([(4, 32), (29, 9), (29, 21), (60, 21), (60, 43), (29, 43), (29, 55)], c, edge)
    if not p.tiny:
        p.line([(30, 23.6), (57, 23.6)], "ffffff88", 1.6)


def pages(p):
    with p.at(-6, 0, 48):
        page(p), lines(p, 18, 21, 26, 5, 7)
    with p.at(16, 14, 50):
        page(p), lines(p, 18, 21, 28, 5, 7)


# ---------- places ----------

pic("folder")(folder)
pic("folder-open", "document-open")(lambda p: folder(p, True))


def on_folder(fn, x=22, y=26, s=36, **k):
    def draw(p):
        folder(p)
        put(p, fn, x, y, s, **k)
    return draw


def sheet_of_text(p):
    page(p)
    lines(p, 18, 21, 28, 6, 6)


pic("user-home")(on_folder(house))
pic("folder-documents")(on_folder(sheet_of_text, 22, 22, 40))
pic("folder-music")(on_folder(note, 23, 25, 36))
pic("folder-pictures")(on_folder(photo, 21, 24, 40))
pic("folder-videos")(on_folder(film, 21, 24, 40))
pic("folder-download")(on_folder(arrow_down, 25, 27, 34))
pic("folder-publicshare")(on_folder(globe, 26, 26, 35))
pic("folder-templates")(on_folder(page, 22, 22, 40))
pic("user-bookmarks")(on_folder(ribbon, 24, 24, 38))
pic("user-desktop", "preferences-desktop-wallpaper")(lambda p: monitor(p, screen=DESK))
pic("user-trash")(trash)
pic("user-trash-full")(lambda p: trash(p, True))


# ---------- devices ----------

pic("computer")(computer)
pic("drive-harddisk")(harddisk)
pic("media-optical", "application-x-cd-image")(disc)
pic("input-keyboard", "preferences-desktop-keyboard")(keyboard)
pic("input-mouse", "preferences-desktop-mouse")(mouse)
pic("printer", "document-print")(printer)
pic("network-wired", "preferences-system-network", "network-idle")(network)
pic("camera-photo")(camera)
pic("audio-input-microphone")(microphone)


@pic("drive-removable-media")
def usb_stick(p):
    p.shadow(32, 61, 19, 3)
    p.box(20, 3, 24, 20, D("f4f6f8", "bcc4cc", "828b95"))
    for x in (24.5, 34.5):
        p.box(x, 8, 5, 6, flat("3a3f47"), None, 0.6)
    p.box(13, 21, 38, 40, D("7a7f8c", "454954", "24262d"), "17181d", 5)
    p.box(22, 32, 20, 15, D("ff9a8c", "d83a30", "9a1e18"), "5a0f0c", 2, 1)
    p.box(28, 53, 8, 3, flat("5ee07a"), None, 1)


@pic("phone")
def phone(p):
    p.shadow(32, 62, 18, 3)
    p.box(15, 2, 34, 60, D("8a8f9c", "4a4e5a", "24262e"), "17181d", 5)
    p.box(18.5, 9, 27, 42, D("b8dcff", "5a9ae4", "24519c"), "17181d", 1, 1)
    if not p.tiny:
        p.poly([(20, 10.5), (38, 10.5), (25, 49), (20, 49)], D("ffffff66", "ffffff08"), None)
    p.line([(27, 5.6), (37, 5.6)], "aab0bc", 1.6)
    p.oval(32, 56.5, 2.8, 2.8, D("e8ebf0", "8a909c"), None)


@pic("input-touchpad")
def touchpad(p):
    p.shadow(32, 56, 30, 4)
    p.box(4, 9, 56, 47, D("fbf8ef", "e2dbc6", "b3aa90"), OUT, 4)
    p.box(12, 15, 40, 25, D("a49c86", "c9c1aa", "dcd5c0"), "5e5849", 2)
    for x in (12, 33):
        p.box(x, 43, 19, 8, D("ffffff", "d5dae0", "a4acb5"), "5e5849", 1.5)


@pic("audio-speakers")
def loudspeaker(p):
    p.shadow(32, 62, 19, 3)
    p.box(15, 3, 34, 59, D("a68a6c", "6e5238", "3c2a1a"), "24180e", 3)
    for y, r in ((17, 9), (43, 14)):
        p.oval(32, y, r, r, D("5a5d66", "1c1d22"), "0c0c10")
        p.oval(32, y, r * 0.68, r * 0.68, D("2a2c32", "6e727c"), None)
        p.oval(32, y, r * 0.3, r * 0.3, D("e4e8ec", "7a828c"), None)


@pic("audio-card")
def sound_card(p):
    p.shadow(30, 56, 28, 4)
    for i in range(9):
        p.box(8 + i * 4.4, 45, 3, 9, V("fff0a0", "c8901c"), None)
    p.box(3, 14, 52, 33, D("4ac070", "1c8040", "0c4a22"), "0a3418", 1.5)
    p.box(9, 21, 18, 16, D("5a5d66", "26282e", "101114"), "0c0c10", 1)
    for y in (19, 27, 35):
        p.box(33, y, 11, 4, D("e8c890", "a87830"), "5a3c10", 1, 0.8)
    p.box(50, 8, 11, 46, D("f4f6f8", "bcc4cc", "808a94"), OUT, 1)
    for y, c in ((17, GREEN), (30, "8a4ac8"), (43, BLUE)):
        p.ball(55.5, y, 3.8, c, OUT, 1)


@pic("input-gaming", "applications-games")
def gamepad(p):
    p.shadow(32, 56, 28, 4)
    p.poly([(17, 14), (47, 14), (58, 14, 63, 34, 62, 47), (61, 57, 52, 57, 48, 49), (44, 42), (20, 42), (16, 49),
            (12, 57, 3, 57, 2, 47), (1, 34, 6, 14, 17, 14)], D("f0f2f6", "aab2bd", "6a727e"))
    for a in (0, 1):
        x, y, w, h = ((10, 24, 15, 5), (15, 19, 5, 15))[a]
        p.box(x, y, w, h, flat("34373f"), None, 1)
    for x, y, c in ((47, 19.5, "e8b800"), (52.6, 26, RED), (47, 32.5, GREEN), (41.4, 26, BLUE)):
        p.ball(x, y, 3.3, c, OUT, 0.8)
    p.box(29, 24, 6, 2.6, flat("5a606a"), None, 1)


@pic("audio-headphones")
def headphones(p):
    p.shadow(32, 60, 26, 3)
    p.arc(32, 33, 24, 180, 360, "1c1d22", 7, True)
    p.arc(32, 33, 24, 180, 360, "8a8f9a", 3, True)
    for x in (3, 45):
        p.box(x, 31, 16, 28, D("8a8f9a", "4a4d57", "1e2026"), "101114", 6)
    for x in (12, 45):
        p.box(x, 34, 7, 22, D("c4c9d2", "7a808c"), "101114", 3, 1)


@pic("scanner")
def scanner(p):
    p.shadow(32, 58, 30, 4)
    p.poly([(17, 4), (55, 4), (61, 29), (11, 29)], D("fdfaf0", "e2dbc6", "b3aa90"))
    p.poly([(20, 8), (52, 8), (56, 26), (15, 26)], D("ffffff", "dfe4ec"), None)
    p.poly([(11, 28), (61, 28), (54, 42), (3, 42)], D("f3eedd", "cdc5ae"))
    p.poly([(16, 30.5), (56, 30.5), (50.5, 39.5), (9.5, 39.5)], D("2c4a9a", "122458"), None)
    p.poly([(27, 30.5), (34, 30.5), (28, 39.5), (21, 39.5)], D("e6fbff", "7ad0ff"), None)
    p.poly([(54, 42), (61, 28), (61, 44), (54, 57)], D("c4bba0", "9a917a"))
    p.box(3, 41, 52, 16, D("fdfaf0", "e2dbc6", "b3aa90"), OUT, 1.5)
    p.oval(11, 49, 2.6, 2.6, D("b6ffb6", "18a038"), "0f5a22", 0.9)
    p.box(18, 47.5, 12, 3.4, flat("8d8570"), None, 1)


@pic("cpu")
def chip(p):
    p.shadow(33, 60, 26, 4)
    if p.px < 20:   # (four legs a side, each a pixel)
        g, n = "7a828c", round(p.px)
        row = "".join("k" if i in (n // 2 - 4, n // 2 - 2, n // 2 + 1, n // 2 + 3) else " " for i in range(n))
        p.cells(32, 32, [row] * (n - 2), {"k": g})
        p.cells(32, 32, [("k" if c == "k" else " ") * (n - 2) for c in row], {"k": g})
        p.box(12, 12, 40, 40, D("7a7f8c", "3e414b", "1e2026"), "101114")
        p.box(20, 20, 24, 24, D("e4e8ec", "aab2ba", "747d87"), None)
        return
    for i in range(6):
        a = 14.8 + i * 6
        p.box(a, 4, 4.4, 56, V("f4f6f8", "a0a8b1", "e4e8ec", "a0a8b1"), "5a626b", 0, 0.8)
        p.box(4, a, 56, 4.4, H("f4f6f8", "a0a8b1", "e4e8ec", "a0a8b1"), "5a626b", 0, 0.8)
    p.box(11, 11, 42, 42, D("7a7f8c", "3e414b", "1e2026"), "101114", 2)
    p.box(19, 19, 26, 26, D("e4e8ec", "aab2ba", "747d87"), "17181d", 1.5, 1)
    p.oval(23.5, 23.5, 1.8, 1.8, flat("4a4e58"), None)


@pic("video-card")
def video_card(p):
    p.shadow(32, 58, 30, 4)
    for i in range(8):
        p.box(11 + i * 5, 46, 3.4, 9, V("fff0a0", "c8901c"), None)
    p.box(2, 12, 60, 36, D("4ac070", "1c8040", "0c4a22"), "0a3418", 2)
    p.oval(22, 30, 15, 15, D("6a6e78", "2c2e35", "121317"), "0c0c10")
    for i in range(6):
        with p.turned(22, 30, i * 60):
            p.poly([(0, -3), (3, -12.5), (-4, -12.5)], D("b4bac4", "7a808c"), None)
    p.oval(22, 30, 4, 4, D("e4e8ec", "7a828c"), "1c1d22", 1)
    p.box(41, 18, 16, 16, D("5a5d66", "26282e", "101114"), "0c0c10", 1)
    for x in (42, 48, 54):
        p.box(x, 38, 3.6, 5, D("e8c890", "a87830"), None)


@pic("usb")
def usb_plug(p):
    p.curve([(32, 40), (32, 60)], "17181d", 6), p.curve([(32, 40), (32, 60)], "6a6e78", 3)
    p.box(20, 3, 24, 20, D("f4f6f8", "bcc4cc", "828b95"))
    for x in (24.5, 34.5):
        p.box(x, 8, 5, 6, flat("3a3f47"), None, 0.6)
    p.box(15, 21, 34, 25, D("7a7f8c", "454954", "24262d"), "17181d", 4)
    p.line([(32, 41), (32, 26)], "ffffff", 1.6, middle=True)
    p.poly([(29, 28), (35, 28), (32, 23.5)], flat("ffffff"), None)
    p.line([(32, 37), (26.5, 33.5)], "ffffff", 1.4), p.line([(32, 35), (37.5, 31.5)], "ffffff", 1.4)
    p.oval(26.5, 32.5, 1.9, 1.9, flat("ffffff"), None), p.box(35.8, 28.8, 3.4, 3.4, flat("ffffff"), None)
    p.oval(32, 41.5, 2.4, 2.4, flat("ffffff"), None)


# ---------- kinds of files ----------

def on_page(fn, x=17, y=20, s=30, **k):
    def draw(p):
        page(p)
        put(p, fn, x, y, s, **k)
    return draw


pic("text-x-generic")(sheet_of_text)
pic("application-octet-stream")(page)
pic("text-html")(on_page(globe, 16, 21, 32))
pic("image-x-generic")(on_page(photo, 14, 19, 36))
pic("audio-x-generic")(on_page(note, 16, 21, 32))
pic("video-x-generic")(on_page(film, 14, 20, 36))
pic("font-x-generic")(on_page(letter_a, 17, 20, 30))
pic("package-x-generic", "accessories-archiver")(carton)


@pic("text-x-script")
def script(p):
    page(p)
    p.box(15, 20, 34, 28, D("4a4e58", "1c1e24", "0c0d10"), "0c0c10", 2)
    p.line([(20, 27), (26, 33), (20, 39)], "58e878", 2.6)
    p.line([(29, 40), (41, 40)], "58e878", 2.4)


@pic("text-x-csrc")
def source(p):
    page(p)
    p.line([(26, 24), (17, 34), (26, 44)], "2a5cc0", 4)
    p.line([(38, 24), (47, 34), (38, 44)], "2a5cc0", 4)


@pic("deskpad-wallpaper-tile")
def tile(p):
    page(p)
    for i in range(4):
        x, y = i % 2, i // 2
        p.box(16 + x * 16, 20 + y * 16, 16, 16, D("b4d8ff", "5a9ae4") if x == y else D("fbf7ec", "ded6bf"), None)
    p.box(16, 20, 32, 32, None, OUT)


def program_window(p):
    window(p)
    p.box(8, 21, 48, 28, D("e4e0d6", "cfc9bb"), "9a9484", 1, 1)
    if not p.tiny:
        p.box(33, 39, 18, 7, D("ffffff", "d8d2c4", "aaa392"), "5e5849", 1, 0.9)
        p.line([(13, 27), (44, 27)], "8d8570", 1.4), p.line([(13, 32), (37, 32)], "8d8570", 1.4)


pic("application-x-executable")(program_window)


@pic("application-pdf")
def pdf(p):
    page(p)
    lines(p, 18, 20, 28, 3, 6)
    p.box(7, 38, 50, 16, D("f47a6c", "cf2e24", "941812"), DKRED, 2)
    if p.k * 64 < 40:
        p.line([(14, 46), (50, 46)], "ffffff", 3.4)
        return
    w = "ffffff"
    p.curve([(15, 51), (15, 41.5), (19, 41.5), (24, 41.5, 24, 47, 19, 47), (15, 47)], w, 2)
    p.curve([(28, 42), (28, 50.5), (30, 50.5), (37, 50.5, 37, 41.5, 30, 41.5), (28, 41.5)], w, 2)
    p.curve([(41.5, 51), (41.5, 41.5), (48.5, 41.5)], w, 2), p.curve([(41.5, 46), (47, 46)], w, 2)


@pic("x-office-document")
def document(p):
    page(p)
    with p.inside(11, 3, 42, 58):
        p.box(12.4, 10, 26, 7 if p.px > 20 else 9, H("2a5cc0", "7ab0ec"), None)
    lines(p, 18, 24, 28, 6, 5.6)


@pic("x-office-spreadsheet")
def spreadsheet(p):
    page(p)
    cells(p, 15, 20, 34, 33, 3, 5)


def cells(p, x, y, w, h, cols, rows):
    p.box(x, y, w, h, D("ffffff", "eef4ef"), "1c7a3c")
    with p.inside(x, y, w, h):
        p.box(x + 1.4, y + 1.4, w - 2.8, h / rows - 1.4, V("4cc474", "1c8a42"), None)
    if p.k * h / rows < 2.4:
        rows = max(2, rows // 2)
    for i in range(1, rows):
        p.line([(x + 1, y + h * i / rows), (x + w - 1, y + h * i / rows)], "6fae84", 1)
    for i in range(1, cols):
        p.line([(x + w * i / cols, y + 1), (x + w * i / cols, y + h - 1)], "6fae84", 1)


@pic("x-office-presentation")
def presentation(p):
    page(p)
    p.box(14, 21, 36, 26, D("ffc46a", "f08a1c", "b85808"), "6a3204", 1.5)
    p.line([(18, 27), (34, 27)], "ffffff", 2.6)
    for i, h in enumerate((6, 10, 14)):
        p.box(33 + i * 4.6, 44 - h, 3.4, h, V("ffffff", "ffe6c4"), None)


@pic("application-x-desktop")
def shortcut(p):
    page(p), put(p, window, 14, 21, 36)


@pic("application-x-bittorrent")
def app_file(p):
    page(p), put(p, gear, 17, 21, 30)


# ---------- programs ----------

@pic("utilities-terminal")
def terminal(p):
    window(p, 2, 6, 60, 50, D("44464e", "16171b", "08080a"))
    p.line([(9, 24), (16, 31), (9, 38)], "e8ecf0", 2.8)
    p.line([(21, 39), (34, 39)], "e8ecf0", 2.8)


@pic("system-file-manager")
def file_manager(p):
    put(p, folder, -1, -5, 56, True)
    put(p, lens, 26, 26, 38)


@pic("preferences-system")
def control_panel(p):
    window(p, 3, 5, 58, 52, D("f4f1e8", "dcd6c8", "c0b9a8"))
    for i, v in enumerate((0.25, 0.7, 0.45)):
        y = 24 + i * 11.5
        p.line([(10, y), (54, y)], "5e5849", 2.4)
        p.box(8 + v * 38, y - 4.6, 7, 9.2, (D("a8d0ff", "3a78dc", "1c4690"), D("ffb0a4", "d83a30", "8c1a14"), D("a4ecb4", "26a04c", "0d5a26"))[i], OUT, 1.5, 1)


@pic("preferences-desktop-theme")
def palette(p):
    p.shadow(32, 57, 28, 4)
    p.poly([(32, 7), (52, 7, 62, 18, 62, 29), (62, 42, 51, 41, 45, 41), (38, 41, 40, 47, 43, 50), (45, 55, 38, 57, 32, 57),
            (14, 57, 2, 46, 2, 32), (2, 18, 14, 7, 32, 7)], D("fbe6bc", "e2b878", "a87838"), "5a3c14")
    for x, y, c in ((15, 25, RED), (27, 16.5, YELLOW), (42, 17, GREEN), (52, 27, BLUE), (15, 39, "8a4ac8")):
        p.ball(x, y, 5, c, None)
    p.hole(29.5, 46, 4.5, "5a3c14", 1.2)


@pic("system-run")
def run(p):
    window(p, 1, 6, 54, 44, D("f4f1e8", "dcd6c8", "c0b9a8"))
    p.box(7, 30, 40, 10, D("e8ecf0", "ffffff"), "7a838d", 0, 1)
    p.line([(11, 32.5), (11, 37.5)], "24459f", 1.6)
    with p.flipped():
        put(p, arrow, 0, 32, 32, GREEN, DKGREEN)


pic("system-search", "deskpad-magnifier")(lens)
pic("zoom-in")(lambda p: lens(p, "+"))
pic("zoom-out")(lambda p: lens(p, "-"))
pic("web-browser")(globe)
pic("image-viewer")(photo)


@pic("help-browser")
def help_(p):
    badge(p, "2f6fd8", "14306a"), query(p)


@pic("accessories-text-editor")
def notepad(p):
    page(p, 6, 3, 42, 58), lines(p, 12, 20, 30, 7, 5.4)
    pencil(p, 31, 53, 36, 49)


@pic("accessories-calculator")
def calculator(p):
    p.shadow(32, 61, 23, 3.5)
    p.box(9, 2, 46, 59, D("fbf9f4", "dcd8ce", "a29d90"), OUT, 4)
    p.box(14, 8, 36, 12, V("9fbf93", "d0eac4"), "4b5a46", 1.5)
    if not p.tiny:
        for x in (38, 44):
            p.line([(x, 11), (x + 3, 11), (x + 3, 17), (x, 17), (x, 11)], "24341f", 1.2)
    n = 3 if p.tiny else 4
    s = 36 / n
    for r in range(n):
        for c in range(n):
            red = c == n - 1
            p.box(14 + c * s + s * 0.07, 24 + r * s * 0.94, s * 0.86, s * 0.78,
                  D("ffd9d4", "ec9488", "b8564a") if red else D("ffffff", "ece8e0", "b4aea0"), "5a564c", 1.4, 0.8)


@pic("multimedia-video-player")
def player(p):
    film(p, 2, 8, 60, 48)
    p.oval(32, 32, 14, 14, D("ffffffee", "ffffffaa"), "0c0c1066", 1)
    p.poly([(27.5, 23.5), (41, 32), (27.5, 40.5)], D("5a9af0", "1d4fae"), None)


@pic("multimedia-audio-player")
def music(p):
    disc(p), put(p, note, 24, 20, 42)


pic("applications-other")(lambda p: program_window(p))


@pic("system-software-install")
def install(p):
    put(p, carton, -2, 0, 58), put(p, arrow_down, 32, 30, 33)


@pic("utilities-system-monitor")
def system_monitor(p):
    window(p, 2, 6, 60, 50, D("44464e", "16171b", "08080a"))
    if not p.tiny:
        for i in range(3):
            p.line([(5, 25 + i * 9), (59, 25 + i * 9)], "2c6a3c", 1)
        for i in range(5):
            p.line([(12 + i * 10, 18), (12 + i * 10, 54)], "2c6a3c", 1)
    p.line([(6, 46), (15, 36), (23, 42), (33, 23), (42, 33), (50, 27), (58, 20)], "5cf07c", 3)


@pic("preferences-system-power")
def plug(p):
    p.curve([(32, 44), (32, 55, 42, 50, 45, 59.5)], "17181d", 6), p.curve([(32, 44), (32, 55, 42, 50, 45, 59.5)], "6a6e78", 3)
    for x in (20, 38):
        p.box(x, 3, 6, 19, H("f4f6f8", "bcc4cc", "808a94"), OUT, 1.5)
    p.poly([(12, 20), (52, 20), (52, 31), (52, 42, 44, 47, 37, 47), (27, 47), (20, 47, 12, 42, 12, 31)], D("8a8f9c", "454954", "1e2026"), "101114")
    p.poly([(35, 23), (26, 34), (31, 34), (28, 44), (38, 31), (33, 31)], D("fff6a0", "ffc010"), None)


pic("preferences-desktop-sound", "audio-volume-medium")(lambda p: speaker(p, 2))
pic("audio-volume-high")(lambda p: speaker(p, 3))
pic("audio-volume-low")(lambda p: speaker(p, 1))
pic("audio-volume-muted")(lambda p: speaker(p, 0, True))


@pic("preferences-system-time")
def clock(p):
    p.shadow(32, 60, 24, 3.5)
    clock_face(p), clock_hands(p, r=17)


pic("system-users")(person)


@pic("appointment-soon")
def tasks(p):
    put(p, program_window, -1, -4, 56)
    with p.at(23, 23, 39):
        clock_face(p), clock_hands(p, r=17)


@pic("preferences-desktop-locale")
def locale(p):
    """the world, and a calendar"""
    put(p, globe, 0, 0, 50)
    p.shadow(45, 62, 19, 3)
    p.box(28, 27, 34, 35, D("ffffff", "f6f8fc", "dce3ed"), OUT, 2)
    with p.inside(28, 27, 34, 35):
        p.box(29.4, 28.4, 31.2, 9, V("f0685c", "b8281e"), None, 1)
    for x in (35, 52):
        p.box(x, 23, 3.4, 8, H("f4f6f8", "7c848e"), "4a4f58", 1.6, 0.8)
    for r in range(3 if p.px > 20 else 0):
        for c in range(4):
            p.box(33 + c * 6.4, 42 + r * 6, 4, 3.6, flat("d8443a" if (r, c) == (1, 2) else "8a97ab"), None)


@pic("deskpad-taskbar")
def taskbar(p):
    monitor(p, screen=DESK)
    p.box(11, 31, 42, 7.5, V("f1eee6", "cfc9bb"), None)
    p.box(12, 32, 11, 5.5, D("7ad890", "26a04c", "146a30"), None if p.tiny else DKGREEN, 0.6, 0.8)
    first, wide, gap = p.edges(25, 25, p.ox)[0], max(2, round(7.5 * p.k)), max(1, round(1.5 * p.k))
    for i in range(2):   # (two windows' buttons: as wide as each other, a whole pixel or more between them)
        p.box((first + i * (wide + gap) - p.ox) / p.k, 32, wide / p.k, 5.5, D("ffffff", "e4e0d6", "b8b2a2"), None if p.tiny else "7a7466", 0.4, 0.8)


@pic("deskpad")
def deskpad(p):
    p.shadow(34, 61, 25, 3.5)
    p.poly([(14, 9), (56, 9), (56, 61), (14, 61)], flat("0a1a4e8c"), None)
    p.box(9, 6, 44, 53, D("fffef4", "fdf6d8", "ecdda6"), OUT, 1.5)
    n = 7 if p.k > 0.6 else 4
    for i in range(n):
        p.line([(11, 21 + i * 36 / n), (51, 21 + i * 36 / n)], "8fb1e4", 1.2)
    p.line([(19, 14), (19, 57)], "e06060", 1.4)
    p.poly([(52, 50), (52, 58), (44, 58)], D("fffef4", "c4b57c"), "9c8f60", 0.8)
    n = 6 if p.k > 0.6 else 4
    for i in range(n):
        x = 14.5 + i * 33 / (n - 1)
        p.box(x - 1.7, 2, 3.4, 9.5, H("f4f6f8", "7c848e"), "4a4f58", 1.7, 0.8)


def broom(p):
    with p.turned(41, 22, 40):
        p.box(-2.4, -24, 4.8, 30, H("d8a060", "a06a30", "6a4218"), "4a2c12", 2, 1)
        p.poly([(-6, 5), (6, 5), (12, 29), (-12, 29)], H("ffe890", "f0b830", "b87c10"), "7a5208")
        p.box(-6.6, 3.6, 13.2, 5, H("f07a6c", "b8281e"), DKRED, 1, 1)
        if not p.tiny:
            for i in (-5, 0, 5):
                p.line([(i * 0.7, 12), (i * 1.5, 26)], "a87010", 1.2)


@pic("deskpad-cleanup")
def cleanup(p):
    harddisk(p, 28), broom(p)


@pic("deskpad-programs")
def programs(p):
    if p.px < 20:
        put(p, disc, 24, 0, 40), put(p, carton, 0, 12, 52, True)
        return
    put(p, disc, 28, 2, 36), put(p, monitor, -2, -2, 50), put(p, carton, 18, 22, 42, True)


@pic("deskpad-programs-add")
def programs_add(p):
    put(p, program_window, -1, -4, 56)
    with p.at(26, 26, 36):
        p.ball(32, 32, 30, GREEN, DKGREEN)
        p.box(15, 27, 34, 10, flat("ffffff"), None), p.box(27, 15, 10, 34, flat("ffffff"), None)


def turning(p, c, edge, r=20.5, w=8, head=11):
    """two arrows going round after each other, clockwise: each one shape, its head square to the circle (r to its
    middle, w thick; head: how far that reaches to either side of it)"""
    k, x, y = p.k, p.ox + 32 * p.k, p.oy + 32 * p.k
    start, neck, long = math.radians(186), math.radians(293), 1.45 * head
    lean = neck + math.pi / 2 + long / r / 2   # (which way it points: along the circle, halfway round what it covers)
    cx, cy = r * math.cos(neck), r * math.sin(neck)
    side = lambda q: (cx + q * math.sin(lean), cy - q * math.cos(lean))   # (on its base, q out from the middle)
    for turn in (1, -1):
        go = lambda v: (x + turn * v[0] * k, y + turn * v[1] * k)
        angle = lambda v: math.atan2(turn * v[1], turn * v[0])
        a = start if turn == 1 else start - math.pi
        p.c.new_path()
        p.c.arc(x, y, (r + w / 2) * k, a, angle(side(w / 2)))
        for v in (side(w / 2), side(head), (cx + long * math.cos(lean), cy + long * math.sin(lean)), side(-head), side(-w / 2)):
            p.c.line_to(*go(v))
        p.c.arc_negative(x, y, (r - w / 2) * k, angle(side(-w / 2)), a)
        p.c.close_path()
        p.paint((x - 27 * k, y - 27 * k, x + 27 * k, y + 27 * k), c, edge, p.thick(1.3))


@pic("deskpad-programs-update")
def programs_update(p):
    badge(p, "2f6fd8", "14306a"), turning(p, flat("ffffff"), None, 15, 5.6, 8)


pic("view-refresh", "system-reboot")(lambda p: turning(p, "2fae55", DKGREEN))


@pic("deskpad-devices")
def device_manager(p):
    if p.px < 20:
        monitor(p, 8, 1, 56, 44), put(p, gear, 0, 24, 40)
        return
    computer(p), put(p, gear, 0, 30, 34)


@pic("deskpad-services")
def services(p):
    put(p, gear, 0, 0, 44), put(p, gear, 30, 30, 34, "9ab4d8")


@pic("deskpad-events")
def events(p):
    put(p, sheet_of_text, -6, -1, 60), put(p, warning, 27, 27, 37)


@pic("deskpad-sysinfo")
def system_information(p):
    if p.px < 20:
        monitor(p, 8, 1, 56, 44)
        with p.at(0, 24, 40):
            badge(p, "2f6fd8", "14306a"), letter_i(p)
        return
    computer(p)
    with p.at(2, 27, 35):
        badge(p, "2f6fd8", "14306a"), letter_i(p)


@pic("deskpad-charmap")
def character_map(p):
    p.shadow(32, 60, 30, 4)
    p.box(3, 5, 58, 54, D("ffffff", "f1f4f8", "dbe2ec"), OUT, 1.5)
    for i in range(1, 4):
        p.line([(4.5, 5 + i * 13.5), (59.5, 5 + i * 13.5)], "b4bfce", 1)
        p.line([(3 + i * 14.5, 6.5), (3 + i * 14.5, 57.5)], "b4bfce", 1)
    p.box(15, 14, 34, 36, D("ffffff", "e6eefa"), "24459f", 2, 1.8)
    put(p, letter_a, 20, 20, 24)


@pic("deskpad-emoji")
def emoji(p):
    p.shadow(32, 60, 22, 4)
    p.oval(32, 31, 27, 27, D("fff6b0", "ffd84a", "eca51c"), "8a5a10", 1.6)
    p.oval(22.5, 25, 3.6, 5.2, "4a2c08", None)
    p.oval(41.5, 25, 3.6, 5.2, "4a2c08", None)
    p.arc(32, 31, 16, 25, 155, "4a2c08", 3.6)


@pic("deskpad-notes")
def notes(p):
    p.shadow(33, 58, 28, 4)
    p.poly([(5, 6), (59, 6), (59, 43), (45, 57), (5, 57)], D("fffbc0", "ffee80", "f4cf48"), "8a7220")
    p.poly([(45, 57), (45, 43), (59, 43)], D("fff6b0", "d8ac28"), "8a7220")
    p.box(6.4, 7.4, 51.2, 8, V("ffe070", "f0c238"), None)
    lines(p, 12, 23, 38, 5, 6.4, "8a7220")


@pic("deskpad-recorder")
def recorder(p):
    put(p, microphone, -6, 0, 62), put(p, record, 32, 32, 32)


@pic("media-record")
def record(p):
    p.ball(32, 32, 26, RED, DKRED)


@pic("deskpad-write")
def write(p):
    page(p, 6), put(p, letter_a, 10, 8, 20)
    if p.px >= 20:
        p.line([(33, 20), (42, 20)], "cf3528", 2.6), p.line([(33, 26), (42, 26)], "cf3528", 2.6)
    lines(p, 12, 34, 30, 4, 6)
    pencil(p, 33, 55, 38, 42, ("a9cbf8", "3f7fdc", "1f479c"))


@pic("deskpad-sheet")
def sheet(p):
    p.shadow(32, 61, 28, 3.5)
    p.box(4, 4, 47, 47, D("ffffff", "f2f5f2", "dfe7e0"), OUT, 1.5)
    with p.inside(4, 4, 47, 47, 1.3):
        p.box(5.4, 5.4, 44.2, 8.6 if p.px > 20 else 11, V("4cc474", "1c8a42"), None)
        p.box(5.4, 5.4, 10, 44.2, H("4cc474", "1c8a42"), None)
    for i in range(4 if not p.tiny else 2):
        y = 14.5 + i * (9 if not p.tiny else 14)
        p.line([(5.4, y), (49.6, y)], "9ab4a2", 1)
    for x in (15.6, 27, 38.4)[:2 if p.tiny else 3]:
        p.line([(x, 5.4), (x, 49.6)], "9ab4a2", 1)
    p.box(26, 27, 35, 33, D("ffffff", "f4f6fa", "dfe4ec"), OUT, 1.5)
    for x, h, c in ((31, 12, BLUE), (40.5, 23, RED), (50, 17, "f0b41c")):
        p.box(x, 56 - h, 7, h, H(mix(c, "ffffff", 0.45), c, mix(c, "000000", 0.25)), None if p.tiny else OUT, 0, 0.8)
    p.line([(29, 56.6), (59, 56.6)], "50545c", 1.4)


@pic("deskpad-show")
def show(p):   # a screen on its stand, a slide on it: a title, a pie cut and what's said of it
    p.shadow(32, 61, 24, 3)
    for x in (18, 46):
        p.line([(32, 44), (x, 60)], OUT, 4), p.line([(32, 44), (x, 60)], "a9b0b8", 2)
    p.box(4, 5, 56, 5, H("f4f6f8", "8a939d"), OUT, 2)
    p.box(7, 10, 50, 35, D("ffffff", "f4f6fa", "dfe4ec"), OUT, 0.5, 1.5)
    p.box(8.2, 11.2, 47.6, 7 if p.px > 20 else 9, H("e8734a", "b3331f"), None)
    p.oval(22, 32, 9, 9, D("6fa4ee", "2f6fd0", "1f479c"), None if p.tiny else OUT, 0.9)
    p.poly([(23.5, 30.5), (23.5, 21), (28, 22, 32.5, 26, 33, 30.5)], D("ffe08a", "f0b41c", "c98a08"), None if p.tiny else OUT, 0.9)
    lines(p, 38, 25, 14, 3, 6)


@pic("deskpad-folio")
def folio(p):   # a leaf with a ribbon in it and a line marked, another behind it
    p.shadow(33, 60, 24, 3)
    p.poly([(22, 5), (55, 9), (51, 57), (18, 53)], D("e9edf3", "cdd5e0", "aab4c2"), OUT, 2)
    p.box(8, 6, 38, 52, D("ffffff", "f6f8fb", "e2e7ef"), OUT, 2, 1.5)
    if p.px > 20:
        for y in (30, 36, 48):
            p.line([(14, y), (40 if y != 48 else 31, y)], "8f9bad", 2.4)
        p.line([(13, 42), (39, 42)], "ffd84a", 6), p.line([(14, 42), (37, 42)], "5f6b7d", 2.4)
        p.line([(14, 13), (27, 13)], "3a5fb0", 3.4), p.line([(14, 19), (24, 19)], "8f9bad", 2.4)
    else:
        p.line([(14, 40), (40, 40)], "ffc928", 9), p.line([(14, 26), (28, 26)], "5f7cb8", 5)
    p.poly([(31, 6), (41, 6), (41, 27), (36, 22), (31, 27)], V("f0563f", "a81e10"), None if p.tiny else OUT, 1)


@pic("deskpad-camera")
def webcam(p):
    p.shadow(32, 61, 22, 3)
    p.poly([(26, 44), (38, 44), (41, 55), (23, 55)], H("e4e8ec", "8a939d"))
    p.box(14, 53, 36, 7, V("f4f6f8", "9aa3ad"), OUT, 3)
    p.oval(32, 25, 23, 23, D("ffffff", "c6cdd5", "7e8792"))
    p.oval(32, 25, 14.5, 14.5, D("5a5e68", "17181d"), "101114")
    p.oval(32, 25, 9, 9, D("7aa4f0", "1c2f6e", "0a1230"), None)
    p.oval(28.4, 20.8, 3.6, 3, D("ffffffdd", "ffffff33"), None)
    p.oval(49, 13.5, 1.9, 1.9, flat("2cd850"), None)


@pic("deskpad-fonts")
def fonts(p):
    folder(p), put(p, letter_a, 19, 29, 26)


@pic("deskpad-screenrec")
def screen_recorder(p):
    monitor(p, screen=DESK), put(p, record, 31, 31, 33)


@pic("deskpad-clock")
def alarm(p):
    p.shadow(32, 61, 24, 3)
    for s in (-1, 1):
        p.line([(32 + s * 17, 53), (32 + s * 22, 60)], "3c3c40", 4.4)
        p.oval(32 + s * 19, 13, 9.5, 9.5, D("fff2a0", "f0b41c", "a86c04"), "6a4404")
    p.box(29.6, 3, 4.8, 9, H("e4e8ec", "8a939d"), OUT, 1.5, 1)
    clock_face(p, 32, 35, 25, ("ff9a8c", "d2362c", "841610")), clock_hands(p, 32, 35, 14)


def pointer(p):
    p.poly([(12, 2), (12, 52), (24, 41), (32, 60), (41, 56), (33, 38), (50, 38)], D("ffffff", "ffffff", "dfe4ec"), "101114", 3)


@pic("deskpad-osk")
def on_screen_keyboard(p):
    put(p, keyboard, 0, -7, 64), put(p, pointer, 32, 26, 38)


def figure(p, c="ffffff"):
    """someone with their arms out"""
    if p.px < 30:
        p.cells(32, 32, ("   ff   ", "   ff   ", "ffffffff", "  ffff  ", "   ff   ", "  ffff  ", " ff  ff ", " f    f ") if p.px < 20 else
                ("    ff    ", "   ffff   ", "    ff    ", "ffffffffff", "ffffffffff", "   ffff   ", "   ffff   ", "   ffff   ", "  ff  ff  ", "  ff  ff  ", " ff    ff "), {"f": c})
        return
    p.oval(32, 14.5, 4.6, 4.6, flat(c), None)
    half = [(36, 22.6), (47.5, 19.6), (49.5, 22.5), (48.6, 25), (38, 28.2), (38, 34.5), (42.6, 49.5), (41, 52.3), (38, 51.4), (33, 38.5)]
    p.poly(half + [(64 - x, y) for x, y in reversed(half)], flat(c), None)


@pic("preferences-desktop-accessibility")
def accessibility(p):
    badge(p, "2f6fd8", "0f2f78"), figure(p)


@pic("deskpad-admin")
def admin(p):
    folder(p), put(p, gear, 26, 25, 37)


@pic("deskpad-firewall")
def firewall(p):
    p.shadow(32, 60, 30, 4)
    p.box(3, 13, 58, 46, D("e8dccc", "c8b8a4"), "5a2410", 1)
    rows, brick = (4, 19.3) if not p.tiny else (3, 29)
    h = 46 / rows
    for r in range(rows):
        x = 3 - (brick / 2 if r % 2 else 0)
        while x < 61:
            a, b = max(3, x), min(61, x + brick)
            if b - a > 2:
                p.box(a + 0.9, 13 + r * h + 0.9, b - a - 1.8, h - 1.8, D("f09a70", "c4552c", "8a3414"), None, 0.6)
            x += brick
    p.box(3, 13, 58, 46, None, "5a2410", 1)
    put(p, globe, 29, 1, 33)


@pic("deskpad-security")
def shield(p):
    p.shadow(32, 61, 17, 3)

    def path(k, fill, line, w=1.3):
        m = lambda *v: tuple((32 if i % 2 == 0 else 31) + (a - (32 if i % 2 == 0 else 31)) * k for i, a in enumerate(v))
        p.poly([m(32, 2), m(40, 7, 48, 9, 57, 9), m(58, 34, 50, 51, 32, 62), m(14, 51, 6, 34, 7, 9), m(16, 9, 24, 7, 32, 2)], fill, line, w)
    path(1, D("f8fafc", "bcc4ce", "78828e"), OUT)
    c = p.c
    for i, colours in enumerate((("9ac4ff", "1f5fd0"), ("ff9c8c", "cc2418"), ("96e4a0", "199a3c"), ("ffe88c", "e7a500"))):
        c.save()
        x, y = p.ox + round(32 * p.k), p.oy + round(31 * p.k)
        c.rectangle(0 if i % 2 == 0 else x, 0 if i < 2 else y, x if i % 2 == 0 else p.n, y if i < 2 else p.n)
        c.clip()
        path(0.84, D(*colours), None)
        c.restore()
    c.save()
    c.rectangle(0, 0, p.n, p.oy + 26 * p.k)
    c.clip()
    path(0.84, V("ffffff77", "ffffff00"), None)
    c.restore()
    path(0.84, None, "5b6470", 0.9)


@pic("deskpad-defrag")
def defrag(p):
    harddisk(p, 28)
    cs = (BLUE, RED, BLUE, "f4f6f8", RED, BLUE, GREEN, "f4f6f8")
    n = 8 if not p.tiny else 5
    p.box(3, 5, 58, 21, flat("2c2e35"), "17181d", 1.5)
    for i in range(n * 2 if not p.tiny else n):
        w, r = 54 / n, i // n
        h = 8.4 if not p.tiny else 17
        p.box(5 + (i % n) * w + 0.6, 7 + r * 9, w - 1.2, h - 0.8, cs[(i + r * 3) % 8], None, 0.4)


@pic("deskpad-moviemaker")
def movie_maker(p):
    p.shadow(32, 60, 29, 4)
    p.box(4, 25, 56, 34, D("6a6e78", "2e3037", "121317"), "08080a", 2)
    p.poly([(26, 33), (42, 42.5), (26, 52)], D("d0ecff", "5aa6f0", "2468b8"), None)

    def stripes(x, y, turn):
        with p.turned(x, y, turn):
            p.box(0, -9.5, 57, 9.5, D("ffffff", "e6e9ee"), "08080a", 1)
            for i in range(4):
                a = 5 + i * 14
                p.poly([(a, -0.6), (a + 7, -0.6), (a + 11, -8.9), (a + 4, -8.9)], flat("17181d"), None)
    stripes(4, 25.5, -14)
    p.oval(8, 21.5, 2, 2, D("e4e8ec", "7a828c"), None)


# ---------- status ----------

@pic("network-wireless")
def wireless(p):
    p.shadow(32, 61, 15, 3)
    p.poly([(29, 36), (35, 36), (38, 60), (26, 60)], H("f4f6f8", "8a939d"))
    p.ball(32, 31, 6.5, BLUE, "14306a")
    for r in (15, 25):
        for a in (180, 0):
            p.arc(32, 31, r, a - 42, a + 42, "2f6fd8", 4)


def bar_boxes(px):
    """a signal's four bars (the classic ones are these too), counted in whole pixels: each as wide as the next, and as
    much taller: [(x, y, wide, high)]"""
    gap = 0 if px < 19 else max(1, round(px * 3 / 64))
    wide = (px - px // 32 * 2 - 3 * gap) // 4
    left, foot = (px - 4 * wide - 3 * gap) // 2, px - max(1, round(px / 16))
    step = int(foot * 0.24)
    high = [foot - 1 - (3 - i) * step for i in range(4)]
    return [(left + i * (wide + gap), foot - h, wide, h) for i, h in enumerate(high)]


def bars(p, n, off=False):
    p.shadow(32, 60, 29, 3)
    px = round(p.px)
    for i, box in enumerate(bar_boxes(px)):
        lit = i < n
        at = (v * 64 / px for v in box)
        p.box(*at, H("8cc0ff", "2f6fd8", "163c84") if lit else H("e8eaee", "c4c9d0", "9aa1aa"),
              "14306a" if lit else "7a828c", 0, 1)
    if off:
        put(p, cross, 28, 28, 36, r=30, t=8)


for i, names in enumerate((("network-wireless-signal-none",), ("network-wireless-signal-weak",), ("network-wireless-signal-ok",),
                           ("network-wireless-signal-good",), ("network-wireless-signal-excellent",))):
    pic(*names)(lambda p, i=i: bars(p, i))
pic("network-wireless-offline")(lambda p: bars(p, 0, True))


@pic("network-wired-disconnected")
def unplugged(p):
    network(p), put(p, cross, 28, 28, 36, r=30, t=8)


def balloon(p, c="ffffff"):
    p.shadow(30, 61, 22, 3)
    p.poly([(6, 6), (58, 6), (60, 6, 62, 8, 62, 10), (62, 42), (62, 44, 60, 46, 58, 46), (32, 46), (17, 61), (17, 46), (6, 46),
            (4, 46, 2, 44, 2, 42), (2, 10), (2, 8, 4, 6, 6, 6)], D("ffffff", c, mix(c, "8a94a4", 0.3)))


@pic("deskpad-notify")
def notify(p):
    balloon(p), lines(p, 12, 16, 40, 3, 10, "7a88a0")


pic("deskpad-notify-new")(lambda p: balloon(p, "fff3a8"))


@pic("deskpad-notify-quiet")
def quiet(p):
    balloon(p), put(p, moon, 16, 9, 34)


@pic("deskpad-awake")
def cup(p):   # (a hot cup of coffee: Keep Awake)
    p.shadow(28, 61, 25, 3)
    for c, w in ((OUT, 9), ("eef1f5", 5)):   # (its handle)
        p.curve([(45, 32), (60, 29, 60, 49, 43, 48)], c, w, True)
    p.poly([(6, 26), (48, 26), (48, 44), (48, 53, 42, 59, 34, 59), (20, 59), (12, 59, 6, 53, 6, 44)], H("ffffff", "eef1f5", "a9b2bf"))
    p.box(6, 24, 42, 9, V("5a3210", "8a5424"), OUT, 0 if p.tiny else 4)
    for x in ((18, 36) if p.tiny else (15, 27, 39)):   # (the steam)
        p.curve([(x, 19), (x - 6, 13, x + 6, 9, x, 3)], "7a88a0", 4)


pic("bluetooth-disabled")(lambda p: bluetooth(p, ("e4e7ea", "a4abb4", "6c747e"), "4a5058"))


def rune(arm, tips=True):
    """Bluetooth's rune in lines a pixel wide, its arms going out `arm` pixels: the same drawing at every size that's drawn
    pixel by pixel, on an oval odd across and even in height as every icon is, so in its middle both ways (without its
    tips where they'd touch the oval's edge)"""
    half = [{0, i} for i in range(arm)] + [{-i, 0, i} for i in range(arm, -1, -1)]
    rows = ["".join("o" if i in row else " " for i in range(-arm, arm + 1)) for row in half + half[::-1]]
    return rows if tips else rows[1:-1]


def bluetooth_oval(p, c=("9cc8ff", "2f6fd8", "12377c"), edge="14306a"):
    """Bluetooth's oval (the classic one is cut to it); where its middle is across, in pixels, and how wide it is when the
    rune on it is drawn to the pixel (or 0)"""
    px = round(p.px)
    wide = 11 if px < 19 else 13 if px < 21 else 15 if px < 28 else 0   # (about as wide for its height at every size)
    if not wide:
        p.box(12, 2, 40, 60, D(*c), edge, 20)
        return px / 2, 0
    left = (px - wide) // 2 + wide % 2
    p.box(left * 64 / px, 2, wide * 64 / px, 60, D(*c), edge, 20)
    return left + wide / 2, wide


def bluetooth_rune(px):   # (the lines of each small size: 16 without the tips, which would touch the edge)
    return rune(3 if px < 21 else 4, px > 16)


@pic("bluetooth")
def bluetooth(p, c=("9cc8ff", "2f6fd8", "12377c"), edge="14306a"):
    px = round(p.px)
    p.shadow(32, 61, 17, 3)   # (gone by the picture's last row: not cut off there)
    mid, wide = bluetooth_oval(p, c, edge)
    if not wide:
        p.line([(21.5, 22), (42.5, 42), (32, 52), (32, 12), (42.5, 22), (21.5, 42)], "ffffff", 4)
    elif px < 23:
        p.cells(mid * 64 / px, 32, bluetooth_rune(px), {"o": "ffffff"})
    else:   # (between the two: a pixel and a half, its slanted lines smooth, so the step up to the large ones' isn't sudden)
        a, c_ = 4.25, p.c
        c_.save()
        p.ink("ffffff"), c_.set_line_width(1.5), c_.set_line_join(cairo.LINE_JOIN_MITER), c_.set_line_cap(cairo.LINE_CAP_BUTT)
        c_.new_path()
        for i, (x, y) in enumerate(((-a, -a), (a, a), (0, 2 * a), (0, -2 * a), (a, -a), (-a, a))):
            (c_.line_to if i else c_.move_to)(p.ox + mid + x, p.oy + px / 2 + y)
        c_.stroke()
        c_.restore()


@pic("notifications-disabled")
def moon(p):
    p.poly([(38, 4), (20, 4, 6, 17, 6, 34), (6, 50, 19, 61, 34, 61), (46, 61, 55, 54, 59, 44), (40, 51, 24, 38, 27, 21), (28, 13, 32, 8, 38, 4)],
           D("fffbd0", "ffd93c", "e09c08"), "8a5a00")


pic("system-suspend")(moon)


@pic("display-brightness")
def sun(p):
    for i in range(8):
        with p.turned(32, 32, i * 45):
            p.line([(0, -21), (0, -27.5)], "f08a10", 5)
    lamp(p, 14)


@pic("dialog-information")
def information(p):
    badge(p, "2f62d0", None, True), put(p, letter_i, 3, 3, 58)


pic("dialog-warning")(warning)


@pic("dialog-error")
def error(p):
    badge(p, "d6281e", DKRED), cross(p, flat("ffffff"), None, 12.5, 4.2)


@pic("dialog-question")
def question(p):
    p.shadow(32, 60, 24, 3.5)
    p.oval(32, 32, 29, 29, D("ffffff", "f1f4f9", "c6ccd6")), query(p, "2450b8")


@pic("dialog-password")
def padlock(p):
    p.shadow(32, 61, 23, 3)
    for c, w in ((OUT, 8), ("c3c9d0", 5)):
        p.curve([(20, 32), (20, 20), (20, 3, 44, 3, 44, 20), (44, 32)], c, w, True)
    p.box(11, 28, 42, 33, D("fff2a0", "f8c52c", "b87c08"), "6a4404", 4)
    p.oval(32, 41, 4.4, 4.4, flat("4a3004"), None)
    p.poly([(30, 42), (34, 42), (35.4, 53), (28.6, 53)], flat("4a3004"), None)


@pic("image-missing")
def missing(p):
    page(p), put(p, cross, 16, 20, 32, t=7)


def battery_of(p, c, level):
    p.shadow(32, 62, 17, 3)
    p.box(24, 2, 16, 8, V("eef1f4", "8a939d"), OUT, 2)
    p.box(15, 7, 34, 54, H("f4f6f8", "ffffff", "aeb6bf"), OUT, 4)
    p.box(20, 56 - 44 * level, 24, 44 * level, H(mix(c, "ffffff", 0.5), c, mix(c, "000000", 0.3)), None, 1.5)


pic("battery")(lambda p: battery_of(p, "2cb84c", 1))
pic("battery-low")(lambda p: battery_of(p, "d83a30", 0.25))


@pic("mail-unread", "mail-send")
def mail(p):
    p.shadow(32, 54, 29, 4)
    p.box(3, 13, 58, 40, D("ffffff", "f4f1e6", "d8d0b8"), OUT, 2)
    p.line([(5, 51), (25, 32)], "a49c86", 1.3), p.line([(59, 51), (39, 32)], "a49c86", 1.3)
    p.poly([(3.6, 13.6), (60.4, 13.6), (35, 36.5), (33, 38.4, 31, 38.4, 29, 36.5)], D("ffffff", "fbf8ee", "e2dac4"))


# ---------- the toolbars' ----------

pic("go-previous")(arrow)


@pic("go-next")
def forward(p):
    with p.flipped():
        arrow(p)


pic("go-down")(arrow_down)
pic("go-home")(house)


@pic("go-up")
def up(p):
    folder(p)
    p.poly([(36, 21), (54, 39), (43, 39), (43, 52), (29, 52), (29, 39), (18, 39)], D("6c94e8", "1d4fae", "0c2866"), "0a1e50")


@pic("document-new")
def new(p):
    page(p), put(p, star, 32, 32, 31)


@pic("folder-new")
def new_folder(p):
    folder(p), put(p, star, 33, 1, 31)


@pic("document-save")
def floppy(p):
    p.shadow(32, 60, 29, 3.5)
    p.poly([(4, 4), (56, 4), (60, 8), (60, 60), (4, 60)], D("7a9ae0", "2c4ea8", "122460"), "0c1a44")
    p.box(15, 5, 34, 21, D("ffffff", "c6cdd5", "8a939d"), "0c1a44", 1)
    p.box(37, 8, 7, 14, flat("22356e"), None, 0.6)
    p.box(12, 34, 40, 26, D("ffffff", "f4f6fa", "dfe4ec"), "0c1a44", 1)
    lines(p, 17, 41, 30, 3, 6)


@pic("document-print-preview")
def preview(p):
    put(p, sheet_of_text, -6, 0, 60), put(p, lens, 24, 24, 40)


@pic("edit-cut")
def scissors(p):
    for s in (-1, 1):
        p.poly([(32 + s * 13, 3), (32 + s * 14.5, 11), (32 - s * 5, 41), (32 - s * 9, 39)], D("ffffff", "b4bcc6", "6c7580"), "3c434c", 1)
    for s in (-1, 1):
        x = 32 + s * 13.5
        p.oval(x, 49, 11, 11, D("ff9a8c", "d2362c", "8a1812"), DKRED)
        p.hole(x, 49, 5.6, DKRED, 1)
    p.oval(32, 31, 2.4, 2.4, D("ffffff", "7a828c"), "3c434c", 0.9)


pic("edit-copy")(pages)


@pic("edit-paste")
def paste(p):
    p.shadow(30, 61, 27, 3.5)
    p.box(5, 7, 44, 53, D("e2b078", "b07838", "6e4418"), "42280c", 3)
    p.box(10, 12, 34, 43, D("ffffff", "e6eaf0"), None)
    p.box(16, 3, 22, 10, D("f4f6f8", "b4bcc5", "7a838d"), OUT, 2.5)
    with p.at(19, 17, 48):
        page(p), lines(p, 18, 21, 28, 5, 7)


pic("edit-delete")(lambda p: cross(p, RED, DKRED, 25, 6.5))
pic("window-close")(lambda p: cross(p, flat("202226"), None, 16, 4))


@pic("edit-undo")
def undo(p):
    pts = [(3, 25), (23, 7), (23, 18), (44, 16, 60, 26, 60, 42), (60, 50, 56, 56, 50, 60), (54, 46, 44, 33, 23, 34), (23, 44)]
    p.poly(pts, D("9cc4ff", "3a78dc", "14408c"), "10306a")


@pic("edit-redo")
def redo(p):
    with p.flipped():
        undo(p)


@pic("list-add")
def add(p):
    p.poly([(24, 5), (40, 5), (40, 24), (59, 24), (59, 40), (40, 40), (40, 59), (24, 59), (24, 40), (5, 40), (5, 24), (24, 24)], GREEN, DKGREEN)
    if not p.tiny:
        p.line([(27, 8), (27, 26)], "ffffff77", 1.6), p.line([(8, 26.8), (24, 26.8)], "ffffff77", 1.6)


@pic("list-remove")
def remove(p):
    p.box(5, 24, 54, 16, RED, DKRED, 1)


@pic("document-properties")
def properties(p):
    page(p)
    for i in range(3):
        y = 24 + i * 11
        p.box(17, y - 3, 6.4, 6.4, (D("a8d0ff", "2f6fd8"), D("a4ecb4", "26a04c"), D("ffb0a4", "d83a30"))[i], "4a5568", 1, 0.9)
        p.line([(28, y), (47, y)], "6c7a90", 1.8)


@pic("system-shutdown")
def shutdown(p):
    if p.px < 23:   # (the button alone: beside a screen it'd be a red blot)
        badge(p, "d6281e", DKRED)
        p.arc(32, 34, 14, -50, 230, "ffffff", 7)
        p.cells(32, 23, ("oo",) * round(p.px * 0.44), {"o": "ffffff"})
        return
    monitor(p, 3, 2, 52, 40)
    with p.at(27, 27, 35):
        badge(p, "d6281e", DKRED)
        p.arc(32, 34, 14.5, -50, 230, "ffffff", 5.4)
        p.line([(32, 13), (32, 31)], "ffffff", 5.4)


@pic("system-log-out")
def log_out(p):
    with p.turned(20, 20, 45):
        p.poly([(11, -4), (48, -4), (52, 0), (48, 4), (44, 4), (44, 11), (39, 11), (39, 6.5), (35, 6.5), (35, 11), (30, 11), (30, 4), (11, 4)],
               V("fff2a0", "f0b41c", "a86c04"), "6a4404")
    p.oval(18.5, 18.5, 15.5, 15.5, D("fff6b0", "f4bc24", "a86c04"), "6a4404")
    p.hole(14.5, 14.5, 5.5, "6a4404", 1.2)


@pic("media-playback-start")
def play(p):
    p.poly([(14, 5), (56, 32), (14, 59)], GREEN, DKGREEN)


NOTE = D("7a9ae0", "2c4ea8", "122460")
NEDGE = "0c1a44"


@pic("media-playback-pause")
def pause(p):
    p.box(12, 7, 15, 50, NOTE, NEDGE, 2), p.box(37, 7, 15, 50, NOTE, NEDGE, 2)


@pic("media-playback-stop")
def stop(p):
    p.box(10, 10, 44, 44, NOTE, NEDGE, 2)


def seek(p, bar=False):
    o = 3 if bar else 0
    if bar:
        p.box(6, 11, 7, 42, NOTE, NEDGE, 1)
    for x in (10 + o, 32 + o):
        p.poly([(x + 22, 12), (x, 32), (x + 22, 52)], NOTE, NEDGE)


def seek_forward(p, bar=False):
    with p.flipped():
        seek(p, bar)


pic("media-seek-backward")(seek)
pic("media-seek-forward")(seek_forward)
pic("media-skip-backward")(lambda p: seek(p, True))
pic("media-skip-forward")(lambda p: seek_forward(p, True))


@pic("media-playlist-repeat")
def repeat(p):
    for a in (0, 180):
        with p.turned(32, 32, a):
            for c, w in ((NEDGE, 9), ("3f66c4", 6)):
                p.curve([(-23, 3), (-23, -9, -19, -14, -9, -14), (9, -14)], c, w, True)
            p.poly([(8, -25), (25, -14), (8, -3)], "3f66c4", NEDGE)
            p.curve([(4, -14), (12, -14)], "3f66c4", 6, True)


@pic("edit-select-all")
def select_all(p):
    page(p)
    p.box(15, 18, 34, 36, D("b4d2ff", "7aa8f0"), None)
    lines(p, 18, 23, 28, 5, 6.4, "14306a")


pic("bookmark-new")(ribbon)


@pic("view-list")
def view_list(p):
    n = 4
    for i in range(n):
        y = 11 + i * 14
        p.box(6, y - 4.5, 9, 9, D("a8d0ff", "2f6fd8", "1c4690"), "14306a", 1, 1)
        p.line([(21, y), (58, y)], "4a5568", 2.4)


@pic("view-grid")
def view_grid(p):
    for i in range(4):
        p.box(7 + (i % 2) * 27, 7 + (i // 2) * 27, 23, 23, D("b4d8ff", "5a9ae4", "2458a4"), "14306a", 2)


# ---------- the tools' (Paint, the screenshot editor, Works) ----------

PEN = "2f62c8"                        # (their lines: seen on a light bar and, in High Contrast, on a black one)
WASH = D("e4efff", "bcd6ff", "8cb4f4")


def dashes(p, x, y, w, h):
    """a dotted box: each side starts and ends with a dash, the ones between as far apart"""
    t = p.thick(2.4)
    _, (x0, y0, x1, y1) = p.mapper(x, y, x + w, y + h, t)
    p.c.save()
    p.c.set_line_cap(cairo.LINE_CAP_BUTT)
    p.c.set_line_width(t)
    p.ink(PEN)
    for a, b, c, d in ((x0, y0, x1, y0), (x0, y1, x1, y1), (x0, y0, x0, y1), (x1, y0, x1, y1)):
        long = max(c - a, d - b) + t
        n = 2 * round(long / (6 * p.k) / 2) + 1
        p.c.set_dash([long / n])
        e, f = (t / 2, 0) if c > a else (0, t / 2)
        p.c.move_to(a - e, b - f)
        p.c.line_to(c + e, d + f)
        p.c.stroke()
    p.c.restore()


@pic("deskpad-tool-select")
def tool_select(p):
    if p.px < 40:   # (small: a dash at each corner and even ones between)
        w, h = (round((v * p.k - 2) / 3) * 3 + 2 for v in (54, 44))
        x0, y0 = (round(p.px) - w) // 2, (round(p.px) - h) // 2
        p.ink("cfe0fc88")
        p.c.rectangle(p.ox + x0 + 1, p.oy + y0 + 1, w - 2, h - 2)
        p.c.fill()
        p.ink(PEN)
        for i in range(0, w, 3):
            for y in (y0, y0 + h - 1):
                p.c.rectangle(p.ox + x0 + i, p.oy + y, 2, 1)
        for i in range(0, h, 3):
            for x in (x0, x0 + w - 1):
                p.c.rectangle(p.ox + x, p.oy + y0 + i, 1, 2)
        p.c.fill()
        return
    p.box(7, 11, 50, 42, D("e4efff88", "bcd6ff88"), None)
    dashes(p, 6, 10, 52, 44)


def dotted_edge(p, shape):
    """small, a dashed line round a shape that isn't a box: on whole pixels (two on, one off, going round), as the
    box's is; smooth dashes that short are too pale to see. shape(pen, fill, line) draws it."""
    n = round(p.px)
    q = Pen(n)
    shape(q, flat("000000"), None)
    a = q.image().getchannel("A").load()
    inside = lambda x, y: 0 <= x < n and 0 <= y < n and a[x, y] > 127
    edge = [(x, y) for y in range(n) for x in range(n) if inside(x, y)
            and not (inside(x - 1, y) and inside(x + 1, y) and inside(x, y - 1) and inside(x, y + 1))]
    mx, my = sum(x for x, _ in edge) / len(edge), sum(y for _, y in edge) / len(edge)
    edge.sort(key=lambda q: math.atan2(q[1] - my, q[0] - mx))
    shape(p, D("e4efff88", "bcd6ff88"), None)
    p.ink(PEN)
    for i, (x, y) in enumerate(edge):
        if i % 3 < 2:
            p.c.rectangle(p.ox + x, p.oy + y, 1, 1)
    p.c.fill()


@pic("deskpad-tool-freeselect")
def tool_free(p):
    c = [(12, 40), (2, 24, 14, 6, 30, 12), (44, 17, 52, 4, 59, 18), (64, 32, 48, 36, 52, 46), (54, 58, 34, 54, 26, 58), (16, 62, 20, 50, 12, 40)]
    if p.px < 40:
        dotted_edge(p, lambda q, fill, line: q.poly(c, fill, line))
        return
    p.poly(c, D("e4efff88", "bcd6ff88"), None)
    p.c.save()
    p.c.set_dash([max(2, 5 * p.k), max(1.6, 4 * p.k)])
    p.c.set_line_cap(cairo.LINE_CAP_BUTT)
    p.poly(c, None, PEN, 2.6)
    p.c.restore()


@pic("deskpad-tool-select-ellipse")
def tool_select_oval(p):
    if p.px < 40:
        dotted_edge(p, lambda q, fill, line: q.oval(32, 32, 27, 20, fill, line))
        return
    p.c.save()
    p.oval(32, 32, 27, 20, D("e4efff88", "bcd6ff88"), None)
    n = 20   # (as many in each quarter, one across each end)
    long = math.pi * (3 * 47 - math.sqrt((3 * 27 + 20) * (27 + 3 * 20))) * p.k / n / 2
    p.c.set_dash([long, long], long / 2)
    p.c.set_line_cap(cairo.LINE_CAP_BUTT)
    p.oval(32, 32, 27, 20, None, PEN, 2.6)
    p.c.restore()


@pic("deskpad-tool-eraser")
def tool_eraser(p):
    p.shadow(28, 58, 24, 3)
    p.poly([(4, 42), (30, 12), (42, 12), (16, 42)], D("ffd0d8", "f490a4"), "7a2a3a")
    p.poly([(16, 42), (42, 12), (42, 24), (16, 54)], D("f08098", "b84860"), "7a2a3a")
    p.poly([(4, 42), (16, 42), (16, 54), (4, 54)], D("ffb4c2", "e87890"), "7a2a3a")
    p.poly([(26, 17), (30, 12), (42, 12), (38, 17)], D("8cb4f4", "3a6ed0"), None)
    p.line([(24, 57), (60, 57)], "7a828c", 2)


@pic("deskpad-tool-fill")
def tool_fill(p):
    p.curve([(18, 22), (12, 4, 30, 0, 34, 18)], "5a626c", 3.4)
    p.poly([(28, 10), (54, 34), (30, 58), (6, 34)], D("ffffff", "c8ced6", "7e8792"), OUT)
    p.poly([(10, 32), (50, 32), (53, 34), (30, 57), (7, 34)], D("7ab4ff", "2f6fd8", "163c84"), None)
    p.poly([(28, 10), (54, 34), (30, 58), (6, 34)], None, OUT)
    p.poly([(56, 34), (60, 42, 63, 46, 63, 51), (63, 60, 50, 60, 50, 51), (50, 46, 53, 42, 56, 34)], D("8cc0ff", "2f6fd8", "163c84"), "14306a", 1)


@pic("deskpad-tool-picker")
def tool_picker(p):
    with p.turned(32, 32, 45):
        p.box(-4, -6, 8, 30, H("ffffff", "cfe4fa", "8cacd0"), OUT, 2)
        p.box(-3, 8, 6, 15, H("8cc0ff", "2f6fd8", "163c84"), None, 1)
        p.poly([(-3, 24), (3, 24), (0, 33)], flat("2f6fd8"), OUT, 1)
        p.box(-9, -12, 18, 7, H("7a7f8c", "3e414b", "1e2026"), "101114", 2)
        p.box(-6, -33, 12, 22, H("7a7f8c", "3e414b", "1e2026"), "101114", 6)


@pic("deskpad-tool-pencil")
def tool_pencil(p):
    pencil(p, 6, 58, 45, 70 if p.px > 20 else 66)


@pic("deskpad-tool-brush")
def tool_brush(p):
    with p.turned(10, 54, 45):
        p.box(-3.6, -66, 7.2, 38, H("e4b070", "a86c30", "6a4018"), "4a2c12", 3)
        p.box(-5, -30, 10, 9, H("f6f8fa", "b4bcc5", "6c757f"), OUT, 1)
        p.poly([(-5, -21), (5, -21), (10, -10, 4, -4, 0, 5), (-4, -4, -10, -10, -5, -21)], D("6a90e8", "2448a8", "10286a"), "0c1a44")


@pic("deskpad-tool-airbrush")
def tool_spray(p):
    p.shadow(43, 61, 16, 3)
    p.box(29, 25, 28, 36, H("ff9a8c", "d83a30", "8c1a14"), DKRED, 3)
    p.box(29, 34, 28, 13, H("ffffff", "f0f2f5", "bcc3cc"), None)
    p.box(33, 16, 20, 10, H("f4f6f8", "b4bcc5", "78818b"), OUT, 2)
    p.box(38, 7, 10, 10, H("7a7f8c", "3e414b", "1e2026"), "101114", 1.5)
    for x, y in ((28, 11), (20, 5), (20, 17), (11, 2), (10, 11), (11, 21), (3, 7), (3, 17)):
        p.box(x - 2, y - 1, 4, 4, flat(PEN), None, 1.5)


@pic("deskpad-tool-text")
def tool_text(p):
    letter_a(p, PEN)


@pic("deskpad-tool-line")
def tool_line(p):
    p.line([(8, 56), (56, 8)], PEN, 5)


@pic("deskpad-tool-arrow")
def tool_arrow(p):
    p.line([(8, 56), (44, 20)], PEN, 6)
    p.poly([(58, 6), (52, 36), (28, 12)], PEN, "14306a")


@pic("deskpad-tool-curve")
def tool_curve(p):
    p.curve([(5, 50), (18, -14, 40, 80, 59, 13)], PEN, 5)


pic("deskpad-tool-rectangle")(lambda p: p.box(5, 12, 54, 40, WASH, PEN, 0, 3.4))
pic("deskpad-tool-roundrect")(lambda p: p.box(5, 12, 54, 40, WASH, PEN, 13, 3.4))
pic("deskpad-tool-ellipse")(lambda p: p.oval(32, 32, 28, 21, WASH, PEN, 3.4))
pic("deskpad-tool-polygon")(lambda p: p.poly([(6, 54), (14, 10), (36, 26), (58, 8), (54, 54)], WASH, PEN, 3.4))


@pic("deskpad-tool-move")
def tool_move(p):
    a, b, h = 4.5, 12, 11
    pts = []
    for turn in range(4):
        for x, y in ((-a, -a), (-a, -29 + h), (-b, -29 + h), (0, -29), (b, -29 + h), (a, -29 + h)):
            for _ in range(turn):
                x, y = -y, x
            pts.append((32 + x, 32 + y))
    p.poly(pts, D("8cb4f4", "2f62c8", "163c84"), "14306a", 1)


@pic("deskpad-tool-wand")
def tool_wand(p):
    p.line([(8, 56), (36, 28)], "101114", 9), p.line([(9, 55), (35, 29)], "5a5f6c", 4.6)
    p.line([(33, 31), (38, 26)], "ffffff", 6)
    put(p, star, 32, 0, 32)


@pic("deskpad-tool-crop")
def tool_crop(p):
    p.box(20, 20, 24, 24, WASH, None)
    for a, b in (((16, 3), (16, 48)), ((3, 16), (48, 16)), ((16, 48), (61, 48)), ((48, 16), (48, 61))):
        p.line([a, b], PEN, 6, True)


@pic("deskpad-tool-gradient")
def tool_gradient(p):
    p.box(5, 13, 54, 38, H("ffffff", "a8c8f8", "2f62c8", "0c1e50"), "14306a", 1.5, 2)


def curve_part(a, b, c, d, t0, t1):
    """the piece of a curve from t0 to t1: where it starts, and (x1, y1, x2, y2, x, y) to go on with"""
    at = lambda u, v, t: (u[0] + (v[0] - u[0]) * t, u[1] + (v[1] - u[1]) * t)

    def split(q, t):
        ab, bc, cd = at(q[0], q[1], t), at(q[1], q[2], t), at(q[2], q[3], t)
        abc, bcd = at(ab, bc, t), at(bc, cd, t)
        return (q[0], ab, abc, at(abc, bcd, t)), (at(abc, bcd, t), bcd, cd, q[3])
    q = split((a, b, c, d), t1)[0]
    q = split(q, t0 / t1)[1] if t0 else q
    return q[0], (*q[1], *q[2], *q[3])


HAND_CREASES = {16: (6, 8), 20: (7, 10, 12), 22: (8, 11, 14), 24: (8, 11, 14)}   # (the columns between its fingers; at 16
                                                                              # there's no room for the third: the step in
                                                                              # its top is it)


@pic("deskpad-tool-hand")
def tool_hand(p):
    p.shadow(33, 61, 18, 3)
    small = p.px < 28
    fingers = [(16, 12), (16, 6, 24, 6, 24, 12), (24, 7), (24, 1, 32, 1, 32, 7), (32, 10), (32, 4, 40, 4, 40, 10), (40, 16),
               (40, 11, 48, 11, 48, 17), (48, 40)]
    if small:
        shape = [(20, 60), (16, 50, 4, 42, 4, 35), (4, 29, 11, 29, 16, 37)] + fingers + [(48, 50, 45, 54, 44, 60)]
    else:   # (the wrist's two corners a little round: the sides stop short of them, and a small curve goes round)
        a, left = curve_part((20, 60), (16, 50), (4, 42), (4, 35), 0.07, 1)
        _, right = curve_part((48, 40), (48, 50), (45, 54), (44, 60), 0, 0.94)
        shape = [(21.6, 60), (20.5, 60, 20.2, 59.6, *a), left, (4, 29, 11, 29, 16, 37)] + fingers + \
                [right, (43.8, 59.6, 43.5, 60, 42.4, 60)]
    p.poly(shape, D("ffe9d0", "f6c89c", "cf9058"), "6e4522", 1.6)
    if not small:
        for x in (24, 32, 40):   # (between its fingers: without them it's a mitten)
            p.line([(x, 14), (x, 30)], "a86c3c", 1.2)
        return
    # small: the same shape and edge; inside the edge a clean column up each finger and a short tan crease between them,
    # on whole pixels (three lines as dark as the edge, and tips that ran into one another, were all there was to see)
    n, k = round(p.px), p.k
    crease = HAND_CREASES.get(n) or tuple(math.floor(x * k) for x in (24, 32, 40))
    solid = p.image().convert("RGBA").getchannel("A").point(lambda v: 255 * (v >= 128)).load()
    inside = lambda x, y: all(0 <= x + i < n and 0 <= y + j < n and solid[x + i, y + j] for i in (-1, 0, 1) for j in (-1, 0, 1))
    across = [x for x in range(n) if inside(x, math.floor(22 * k))]
    marks = (across[0] - 1, *crease, across[-1] + 1)
    cols = [range(marks[i] + 1, marks[i + 1]) for i in range(len(marks) - 1)]
    top = [min([y for x in c for y in range(n) if inside(x, y)], default=n) for c in cols]
    end = math.floor(28 * k) - 1

    def dot(x, y, colour):
        p.ink(colour)
        p.c.rectangle(p.ox + x, p.oy + y, 1, 1)
        p.c.fill()
    for i, c in enumerate(cols):
        for x in c:
            for y in range(top[i], end + 1):
                if inside(x, y):   # (the hand's own gradient, as it'd be here)
                    dot(x, y, mix("ffe9d0", "f6c89c", min(1, (x - 4 * k) / (44 * k) + y / p.px)))
    for i, x in enumerate(crease):
        for y in range(max(top[i], top[i + 1]) + 1, end + 1):
            dot(x, y, mix("f6c89c", "b98250", 0.75 if y < end else 0.4))


@pic("deskpad-tool-marker")
def tool_marker(p):
    p.box(3, 49, 58, 12, D("fff27a", "ffe000"), None, 1)
    with p.turned(20, 52, 40):
        p.box(-7, -54, 14, 34, H("7a7f8c", "3e414b", "1e2026"), "101114", 3)
        p.poly([(-7, -20), (7, -20), (4.5, -9), (-4.5, -9)], H("f4f6f8", "a4acb5"), OUT)
        p.poly([(-4.5, -9), (4.5, -9), (4.5, 0), (-4.5, -4)], H("fff27a", "f0c800"), "7a6000", 1)


@pic("deskpad-tool-pixelate")
def tool_pixelate(p):
    tones = ("dfe8f6", "8cb0ec", "4a78cc", "b8d0f4", "2a56a8", "a4c0f0", "6c96e0", "e8f0fc")
    for j in range(4):
        for i in range(4):
            p.box(6 + i * 13, 6 + j * 13, 13, 13, flat(tones[(i * 3 + j * 5) % 8]), None)
    p.box(5, 5, 54, 54, None, "14306a", 0)


@pic("deskpad-tool-counter")
def tool_counter(p):
    p.ball(32, 32, 27, RED, DKRED)
    if p.px < 24:
        p.cells(32, 32, (" oo ", "ooo ", " oo ", " oo ", " oo ", " oo ", " oo ", " oo "), {"o": "ffffff"})
    else:
        p.poly([(21, 24), (30, 15), (36, 15), (36, 49), (28, 49), (28, 27), (24, 30)], flat("ffffff"), None)


@pic("deskpad-tool-painter")
def tool_painter(p):
    """Works' Format Painter: a wide brush"""
    p.box(27, 1, 10, 24, H("e4b070", "a86c30", "6a4018"), "4a2c12", 4)
    p.box(9, 23, 46, 11, H("f6f8fa", "b4bcc5", "6c757f"), OUT, 2)
    p.poly([(11, 34), (53, 34), (53, 59), (46, 63, 40, 55, 32, 59), (24, 55, 18, 63, 11, 59)], H("ffe890", "f4bc34", "b87c10"), "7a5208")
    for x in (18, 27.3, 36.7, 46) if not p.tiny else (25, 39):
        p.line([(x, 37), (x, 52)], "a87010", 1.4)


@pic("deskpad-tool-filter")
def tool_filter(p):
    p.poly([(4, 6), (60, 6), (60, 11), (38, 34), (38, 52), (26, 61), (26, 34), (4, 11)], H("fff2a0", "f4bc24", "a86c04"), "6a4404")


@pic("deskpad-tool-freeze")
def tool_freeze(p):
    """Works' Freeze Panes: a table, its first row and column held"""
    p.box(4, 4, 56, 56, D("ffffff", "e8eef6"), "3a4658")
    with p.inside(4, 4, 56, 56):
        p.box(4, 4, 56, 17, V("a8ccff", "5a92e4"), None), p.box(4, 4, 17, 56, H("a8ccff", "5a92e4"), None)
        for i in (1, 2, 3) if not p.tiny else (2,):
            p.line([(4 + i * 14, 4), (4 + i * 14, 60)], "8a97ab", 1), p.line([(4, 4 + i * 14), (60, 4 + i * 14)], "8a97ab", 1)
        p.line([(21, 4), (21, 60)], "14306a", 3), p.line([(4, 21), (60, 21)], "14306a", 3)


@pic("deskpad-tool-chart")
def tool_chart(p):
    for x, h, c in ((12, 24, BLUE), (28, 46, RED), (44, 34, "f0b41c")):
        p.box(x, 56 - h, 12, h, H(mix(c, "ffffff", 0.45), c, mix(c, "000000", 0.25)), mix(c, "000000", 0.5), 0, 1)
    p.line([(6, 4), (6, 57)], PEN, 2.6), p.line([(5, 57), (61, 57)], PEN, 2.6)


@pic("deskpad-copytext")
def copy_text(p):
    """Copy Text from Screen: a letter with the dotted box drawn round it"""
    tool_select(p)
    with p.at(18 if p.px < 40 else 17, 18 if p.px < 40 else 17, 28 if p.px < 40 else 30):
        letter_a(p, PEN)
