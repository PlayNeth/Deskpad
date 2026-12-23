#!/usr/bin/env python3
"""The Deskpad icon theme: Deskpad's own pictures, in the manner of Windows 2000's (flat colors, a
dark outline, a light from the top left), drawn pixel-exact at 16, 22, 24, 32 and 48 pixels. Each icon is
designed on a 32x32 grid and drawn at every size by scaling the grid and rounding to whole pixels (no
blurring), with 1-pixel outlines at every size. What isn't here comes from Adwaita (Inherits).

    python3 make-icons.py        (writes deskpad/ next to itself; needs Pillow)
"""
import math
import os
import shutil
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "deskpad")
SIZES = (16, 22, 24, 32, 48)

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
        return int(round(v * self.k))

    def box(self, x, y, w, h):   # whole pixels: from p(x) to p(x + w) - 1
        x0, y0 = self.p(x), self.p(y)
        x1, y1 = max(x0, self.p(x + w) - 1), max(y0, self.p(y + h) - 1)
        return x0, y0, x1, y1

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

    def poly(self, pts, fill, outline=None):
        self.d.polygon([(self.p(a), self.p(b)) for a, b in pts], fill=fill, outline=outline)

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
    f = 6
    pen.poly([(x, y), (x + w - f, y), (x + w, y + f), (x + w, y + h), (x, y + h)], fill, OUTLINE)
    pen.poly([(x + w - f, y), (x + w - f, y + f), (x + w, y + f)], PAPER2, OUTLINE)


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
    tab = w * 0.4
    pen.poly([(x, y + 2), (x + 2, y), (x + tab, y), (x + tab + 2, y + 3), (x + w, y + 3), (x + w, y + h), (x, y + h)],
             FOLDER_LO, FOLDER_INK)
    if open_:   # the front flap, leaning back
        pen.poly([(x + 4, y + 8), (x + w + 1, y + 8), (x + w - 3, y + h), (x, y + h)], fill, FOLDER_INK)
        pen.hline(x + 5, x + w, y + 9, FOLDER_HI)
    else:
        pen.rect(x, y + 6, w, h - 6, fill, FOLDER_INK)
        pen.hline(x + 1, x + w - 1, y + 7, FOLDER_HI)
        pen.vline(x + 1, y + 7, y + h - 1, FOLDER_HI)


def emblem_area(x=14, y=14, s=14):
    return x, y, s


def house(pen, x, y, s):
    pen.poly([(x + s / 2, y), (x + s, y + s / 2), (x, y + s / 2)], RED, DKRED)
    pen.rect(x + s * 0.15, y + s / 2, s * 0.7, s / 2, WHITE, OUTLINE)
    pen.rect(x + s * 0.42, y + s * 0.65, s * 0.22, s * 0.35, BROWN)


def note(pen, x, y, s, color=NAVY):
    pen.ellipse(x, y + s * 0.62, s * 0.4, s * 0.35, color)
    pen.ellipse(x + s * 0.55, y + s * 0.5, s * 0.4, s * 0.35, color)
    pen.rect(x + s * 0.32, y, s * 0.1, s * 0.8, color)
    pen.rect(x + s * 0.87, y - s * 0.12, s * 0.1, s * 0.8, color)
    pen.poly([(x + s * 0.32, y), (x + s * 0.97, y - s * 0.12), (x + s * 0.97, y + s * 0.12), (x + s * 0.32, y + s * 0.24)], color)


def picture(pen, x, y, s):
    pen.rect(x, y, s, s * 0.8, SKY, OUTLINE)
    pen.poly([(x + 1, y + s * 0.78), (x + s * 0.35, y + s * 0.35), (x + s * 0.6, y + s * 0.6), (x + s * 0.75, y + s * 0.45),
              (x + s - 1, y + s * 0.78)], GREEN)
    pen.ellipse(x + s * 0.62, y + s * 0.12, s * 0.22, s * 0.22, YELLOW)


def film(pen, x, y, s):
    pen.rect(x, y, s, s * 0.8, OUTLINE)
    pen.rect(x + s * 0.18, y + s * 0.12, s * 0.64, s * 0.56, SKY)
    for i in range(4):
        pen.rect(x + s * 0.04, y + s * (0.08 + i * 0.18), s * 0.08, s * 0.1, WHITE)
        pen.rect(x + s * 0.88, y + s * (0.08 + i * 0.18), s * 0.08, s * 0.1, WHITE)


def down_arrow(pen, x, y, s, color=GREEN):
    pen.poly([(x + s * 0.3, y), (x + s * 0.7, y), (x + s * 0.7, y + s * 0.45), (x + s, y + s * 0.45), (x + s / 2, y + s),
              (x, y + s * 0.45), (x + s * 0.3, y + s * 0.45)], color, DKGREEN)


def monitor(pen, x=3, y=3, w=26, h=20, screen=TEAL):
    pen.bevel(x, y, w, h, BEIGE)
    pen.rect(x + w * 0.12, y + h * 0.14, w * 0.76, h * 0.68, screen, OUTLINE)
    pen.rect(x + w * 0.35, y + h, w * 0.3, 3, BEIGE_LO, OUTLINE)
    pen.rect(x + w * 0.15, y + h + 3, w * 0.7, 3, BEIGE, OUTLINE)


def window_shape(pen, x, y, w, h, title=NAVY, body=WHITE):
    pen.rect(x, y, w, h, body, OUTLINE)
    pen.rect(x + 1, y + 1, w - 2, max(3, h * 0.2), title)


def globe(pen, x, y, s):
    pen.ellipse(x, y, s, s, (60, 130, 220, 255), OUTLINE)
    pen.poly([(x + s * 0.2, y + s * 0.25), (x + s * 0.45, y + s * 0.15), (x + s * 0.55, y + s * 0.35), (x + s * 0.4, y + s * 0.55),
              (x + s * 0.25, y + s * 0.5)], GREEN)
    pen.poly([(x + s * 0.6, y + s * 0.55), (x + s * 0.85, y + s * 0.5), (x + s * 0.8, y + s * 0.8), (x + s * 0.62, y + s * 0.85)], GREEN)
    pen.ellipse(x, y, s, s, None, OUTLINE)


def magnifier(pen, x, y, s):
    pen.line([(x + s * 0.6, y + s * 0.6), (x + s * 0.95, y + s * 0.95)], OUTLINE, width=max(2, pen.p(3)))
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
ICONS["user-bookmarks"] = ("places", folder_with(lambda pen: pen.poly([(14, 12), (24, 12), (24, 27), (19, 23), (14, 27)], RED, DKRED)))


def trash(pen, full=False):
    # a wire waste basket: wider at the top
    pen.poly([(6, 7), (26, 7), (23, 30), (9, 30)], SILVER, OUTLINE)
    for i in range(1, 5):   # the wires
        x0 = 6 + i * 4
        pen.line([(x0, 8), (x0 - (x0 - 16) * 0.15, 29)], GRAY)
    pen.rect(4, 5, 24, 3, FACE, OUTLINE)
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


@icon("devices", "drive-removable-media", "drive-removable-media-usb", "media-removable", "media-flash")
def _usb(pen):
    pen.rect(10, 3, 12, 8, SILVER, OUTLINE)
    pen.rect(12, 5, 3, 3, OUTLINE), pen.rect(17, 5, 3, 3, OUTLINE)
    pen.bevel(7, 11, 18, 19, (60, 60, 70, 255))
    pen.rect(12, 18, 8, 6, (220, 60, 60, 255))


@icon("devices", "phone", "smartphone", "pda")
def _phone(pen):
    pen.bevel(8, 2, 16, 28, (60, 65, 75, 255))
    pen.rect(10, 5, 12, 19, SKY, OUTLINE)
    pen.hline(13, 19, 3.5, SILVER)
    pen.rect(14, 26, 4, 2, SILVER)


@icon("devices", "media-optical", "drive-optical", "media-optical-cd-audio", "media-optical-dvd")
def _cd(pen):
    pen.ellipse(2, 2, 28, 28, SILVER, OUTLINE)
    pen.ellipse(6, 6, 20, 20, (200, 220, 240, 255))
    pen.ellipse(11, 11, 10, 10, WHITE, OUTLINE)
    pen.ellipse(14, 14, 4, 4, CLEAR, OUTLINE)


@icon("devices", "input-keyboard")
def _kbd(pen):
    pen.bevel(1, 9, 30, 15, BEIGE)
    for r in range(3):
        for c in range(6):
            pen.rect(3 + c * 4.5, 12 + r * 3.5, 3, 2, WHITE, GRAY)


@icon("devices", "input-mouse")
def _mouse(pen):
    pen.ellipse(8, 4, 16, 25, BEIGE, OUTLINE)
    pen.vline(16, 4, 13, OUTLINE)
    pen.hline(8, 24, 13, OUTLINE)


@icon("devices", "input-touchpad", "input-tablet")
def _touchpad(pen):
    pen.bevel(3, 5, 26, 23, BEIGE)                      # the palm rest
    pen.rect(7, 8, 18, 12, BEIGE_LO, OUTLINE)           # the pad, sunk in it
    pen.hline(8, 24, 9, GRAY)
    pen.rect(7, 22, 8.5, 3, SILVER, OUTLINE)            # its two buttons
    pen.rect(16.5, 22, 8.5, 3, SILVER, OUTLINE)


@icon("devices", "printer")
def _printer(pen):
    pen.rect(8, 2, 16, 10, PAPER, OUTLINE)
    pen.bevel(2, 11, 28, 12, BEIGE)
    pen.rect(7, 21, 18, 9, PAPER, OUTLINE)
    text_lines(pen, 9, 24, 14, 2, 3)


@icon("devices", "audio-speakers", "multimedia-player")
def _speaker(pen):
    pen.bevel(8, 2, 16, 28, (90, 80, 70, 255))
    pen.ellipse(11, 6, 10, 10, OUTLINE)
    pen.ellipse(10, 17, 12, 12, OUTLINE)
    pen.ellipse(13, 20, 6, 6, GRAY)


@icon("devices", "audio-card")
def _sound_card(pen):
    pen.rect(2, 7, 28, 16, DKGREEN, OUTLINE)            # the board
    for i in range(7):                                  # its gold fingers
        pen.rect(6 + i * 3, 23, 2, 4, YELLOW, BROWN)
    pen.rect(5, 10, 10, 8, (40, 40, 40, 255), INK)      # the chip
    pen.rect(23, 9, 6, 13, SILVER, OUTLINE)             # the bracket's jacks
    for i in range(3):
        pen.ellipse(24, 10 + i * 4, 4, 3, (GREEN, PURPLE, BLUE)[i], INK)


@icon("devices", "input-gaming")
def _gamepad(pen):
    pen.ellipse(2, 12, 10, 16, GRAY, OUTLINE)          # the grips
    pen.ellipse(20, 12, 10, 16, GRAY, OUTLINE)
    pen.rect(6, 9, 20, 12, SILVER, OUTLINE)             # the body
    pen.rect(7, 10, 18, 3, GRAY)
    pen.rect(8, 14, 6, 2, INK)                          # the d-pad
    pen.rect(10, 12, 2, 6, INK)
    pen.ellipse(20, 12, 3, 3, GREEN, INK)               # the buttons
    pen.ellipse(23, 15, 3, 3, RED, INK)
    pen.ellipse(17, 15, 3, 3, BLUE, INK)
    pen.ellipse(20, 18, 3, 3, YELLOW, INK)


@icon("devices", "audio-input-microphone", "audio-input-microphone-symbolic")
def _microphone(pen):
    pen.ellipse(11, 2, 10, 16, SILVER, OUTLINE)         # the head
    pen.hline(13, 20, 7, GRAY)
    pen.hline(13, 20, 10, GRAY)
    pen.hline(13, 20, 13, GRAY)
    pen.line([(8, 12), (8, 16), (11, 21), (21, 21), (24, 16), (24, 12)], OUTLINE, 2)   # the holder
    pen.rect(15, 21, 2, 6, OUTLINE)                     # the stand
    pen.rect(9, 27, 14, 3, GRAY, OUTLINE)


@icon("devices", "audio-headphones", "audio-headset")
def _headphones(pen):
    pen.d.arc(pen.box(5, 3, 22, 24), 180, 360, fill=OUTLINE, width=max(1, pen.p(2)))   # the band
    pen.rect(3, 15, 7, 13, (60, 60, 60, 255), INK)     # the cups
    pen.rect(22, 15, 7, 13, (60, 60, 60, 255), INK)
    pen.rect(5, 17, 3, 9, GRAY)
    pen.rect(24, 17, 3, 9, GRAY)


@icon("devices", "network-wired", "network-workgroup", "network-server")
def _network(pen):
    monitor(pen, 1, 1, 15, 12)
    monitor(pen, 16, 12, 15, 12)
    pen.line([(8, 18), (8, 28), (22, 28)], OUTLINE)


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
    pen.rect(8, 10, 16, 14, (20, 20, 20, 255), OUTLINE)
    pen.line([(10, 13), (13, 16), (10, 19)], (0, 220, 0, 255))
    pen.hline(14, 20, 20, (0, 220, 0, 255))


@icon("mimetypes", "text-x-csrc", "text-x-chdr", "text-x-c++src", "text-x-c++hdr", "text-x-source", "text-x-java",
      "text-x-makefile", "application-javascript", "text-css", "application-json", "text-x-rust")
def _source(pen):
    page(pen)
    pen.line([(13, 12), (9, 17), (13, 22)], BLUE, width=max(1, pen.p(1.5)))
    pen.line([(19, 12), (23, 17), (19, 22)], BLUE, width=max(1, pen.p(1.5)))


@icon("mimetypes", "text-html", "application-xhtml+xml", "text-xml", "application-xml")
def _html(pen):
    page(pen)
    globe(pen, 9, 11, 15)


@icon("mimetypes", "image-x-generic", "image-png", "image-jpeg", "image-gif", "image-bmp", "image-svg+xml", "image-webp")
def _image(pen):
    page(pen)
    picture(pen, 9, 11, 14)


@icon("mimetypes", "deskpad-wallpaper-tile")
def _tile(pen):
    """a tiled picture (Display Properties' tiles): four squares that repeat, two colours crossed"""
    page(pen)
    x, y, s = 9, 11, 14
    pen.rect(x, y, s, s, BEIGE, OUTLINE)
    h = s / 2
    pen.rect(x + 1, y + 1, h - 1, h - 1, SKY)
    pen.rect(x + h, y + h, h - 1, h - 1, SKY)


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
    pen.poly([(3, 10), (16, 5), (29, 10), (16, 15)], (230, 190, 120, 255), OUTLINE)
    pen.poly([(3, 10), (16, 15), (16, 30), (3, 25)], (200, 150, 80, 255), OUTLINE)
    pen.poly([(16, 15), (29, 10), (29, 25), (16, 30)], (170, 120, 60, 255), OUTLINE)
    pen.line([(9, 7.5), (22, 12.5)], (240, 230, 200, 255), width=max(1, pen.p(2)))


@icon("mimetypes", "application-x-executable", "application-x-sharedlib", "application-x-object", "application-x-msi",
      "application-x-ms-dos-executable", "application-x-appimage")
def _exec(pen):
    window_shape(pen, 2, 5, 28, 22)
    pen.rect(5, 13, 22, 11, FACE)


@icon("mimetypes", "application-pdf", "application-postscript")
def _pdf(pen):
    page(pen)
    pen.rect(6, 22, 20, 6, RED, OUTLINE)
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
      "application-vnd.openxmlformats-officedocument.presentationml.presentation")
def _slides(pen):
    page(pen)
    pen.rect(8, 11, 16, 11, ORANGE, OUTLINE)
    pen.rect(10, 13, 8, 2, WHITE)


@icon("mimetypes", "font-x-generic", "font-ttf", "font-otf")
def _font(pen):
    page(pen)
    w = max(1, pen.p(2.5))
    pen.line([(10, 26), (16, 9), (22, 26)], NAVY, width=w)
    pen.line([(12.5, 20), (19.5, 20)], NAVY, width=max(1, pen.p(2)))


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
    pen.bevel(10, 13, 12, 10, FACE)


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
    pen.poly([(20, 22), (30, 22), (30, 18), (31, 18), (31, 30), (30, 30), (30, 26), (20, 26)], OUTLINE)


@icon("apps", "system-search", "edit-find", "search")
def _search(pen):
    magnifier(pen, 3, 3, 26)


@icon("apps", "help-browser", "help-contents", "help-about", "system-help")
def _help(pen):
    pen.ellipse(2, 2, 28, 28, (60, 130, 220, 255), OUTLINE)
    pen.line([(11, 11), (13, 8), (19, 8), (21, 11), (21, 13), (16, 16), (16, 20)], WHITE, width=max(2, pen.p(3)))
    pen.rect(14.5, 22, 3, 3, WHITE)


@icon("apps", "web-browser", "firefox", "chromium", "google-chrome", "internet-web-browser", "org.mozilla.firefox")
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
    for r in range(4):
        for c in range(3):
            pen.bevel(8 + c * 5.5, 12 + r * 4.5, 5, 4, WHITE if c < 2 else (240, 200, 200, 255))


@icon("apps", "multimedia-video-player", "vlc", "mpv", "totem", "celluloid")
def _player(pen):
    film(pen, 2, 6, 28)
    pen.poly([(13, 12), (21, 16.5), (13, 21)], WHITE)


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
    pen.rect(5, 11, 22, 14, FACE)
    pen.bevel(8, 14, 16, 8, FACE)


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
    pen.rect(10, 2, 3, 8, SILVER, OUTLINE), pen.rect(19, 2, 3, 8, SILVER, OUTLINE)
    pen.bevel(7, 9, 18, 12, (60, 60, 60, 255))
    pen.rect(14, 21, 4, 9, OUTLINE)


def speaker(pen, waves, muted=False):
    """the speaker: its box and cone, and as many waves coming out of it as it's loud (Windows' tray icon's)"""
    pen.rect(3, 12, 6, 9, SILVER, OUTLINE)
    pen.poly([(9, 12), (16, 5), (16, 28), (9, 21)], SILVER, OUTLINE)
    for r in (5, 9, 13)[:waves]:
        pen.d.arc(pen.box(16 + 2 - r, 16.5 - r, r * 2, r * 2), -50, 50, fill=OUTLINE, width=max(1, pen.p(1.5)))
    if muted:   # (level with the speaker's middle: its cone runs from 5 to 28)
        badge_x(pen, 20, 12, 9, beside=(pen.p(5), pen.p(28)))


@icon("apps", "preferences-desktop-sound", "multimedia-volume-control")
def _sound(pen):
    speaker(pen, 2)


@icon("status", "network-wireless", "network-wireless-signal-excellent", "network-wireless-connected")
def _wireless(pen):
    """radio waves fanning up from a mast, as Windows drew a wireless network"""
    pen.rect(14.5, 18, 3, 11, SILVER, OUTLINE)
    pen.ellipse(13, 14, 6, 6, BLUE, OUTLINE)
    for r in (8, 12):
        for side in (-1, 1):
            a0, a1 = (200, 250) if side < 0 else (290, 340)
            pen.d.arc(pen.box(16 - r, 17 - r, r * 2, r * 2), a0, a1, fill=BLUE, width=max(1, pen.p(2)))


@icon("status", "bluetooth", "bluetooth-active", "preferences-bluetooth")
def _bluetooth(pen):
    """Bluetooth's rune on its blue oval"""
    pen.ellipse(7, 2, 18, 28, BLUE, OUTLINE)
    w = max(1, pen.p(2))
    pen.line([(16, 6), (16, 26)], WHITE, width=w)
    pen.line([(11, 11), (21, 21), (16, 26)], WHITE, width=w)
    pen.line([(11, 21), (21, 11), (16, 6)], WHITE, width=w)


@icon("status", "notifications-disabled", "notification-disabled", "weather-clear-night")
def _moon(pen):
    """a crescent moon: Do Not Disturb"""
    pen.ellipse(5, 5, 22, 22, YELLOW, OUTLINE)
    pen.ellipse(12, 2, 20, 20, CLEAR)


@icon("devices", "camera-photo", "applets-screenshooter", "accessories-screenshot")
def _camera(pen):
    pen.rect(10, 7, 8, 4, SILVER, OUTLINE)
    pen.rect(3, 10, 26, 17, SILVER, OUTLINE)
    pen.ellipse(10, 12, 13, 13, NAVY, OUTLINE)
    pen.ellipse(13, 15, 7, 7, SKY)
    pen.rect(23, 12, 4, 3, YELLOW)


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


@icon("status", "display-brightness", "display-brightness-symbolic", "weather-clear")
def _sun(pen):
    pen.ellipse(10, 10, 12, 12, YELLOW, OUTLINE)
    import math
    for k in range(8):
        a = k * math.pi / 4
        pen.line([(16 + 9 * math.cos(a), 16 + 9 * math.sin(a)), (16 + 13 * math.cos(a), 16 + 13 * math.sin(a))],
                 ORANGE, width=max(1, pen.p(2)))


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


@icon("apps", "preferences-system-time", "preferences-system-date", "x-office-calendar", "clock")
def _clock(pen):
    pen.ellipse(2, 2, 28, 28, WHITE, OUTLINE)
    pen.line([(16, 16), (16, 7)], OUTLINE, width=max(1, pen.p(2)))
    pen.line([(16, 16), (22, 19)], OUTLINE, width=max(1, pen.p(2)))


@icon("apps", "system-users", "preferences-desktop-user", "user-info", "avatar-default", "system-users-symbolic")
def _users(pen):
    pen.ellipse(10, 3, 12, 12, (240, 200, 160, 255), OUTLINE)
    pen.poly([(4, 30), (6, 20), (12, 16), (20, 16), (26, 20), (28, 30)], BLUE, OUTLINE)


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
    for i in range(4):
        pen.rect(8 + i * 5, 1, 2, 5, GRAY, OUTLINE)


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
    pen.poly(pts, fill, OUTLINE)
    pen.ellipse(cx - r * 0.3, cy - r * 0.3, r * 0.6, r * 0.6, WHITE, OUTLINE)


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
    pen.poly([P(0, 6), P(10, 9), P(10, 20), P(0, 17)], FOLDER_LO, FOLDER_INK)       # left face
    pen.poly([P(10, 9), P(20, 6), P(20, 17), P(10, 20)], FOLDER, FOLDER_INK)        # right face
    pen.poly([P(0, 6), P(4, 1), P(13, 4), P(10, 9)], FOLDER_HI, FOLDER_INK)         # its flaps
    pen.poly([P(20, 6), P(17, 1), P(8, 3), P(10, 9)], FOLDER_HI, FOLDER_INK)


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
    pen.rect(21, 18, 3, 9, WHITE)
    pen.rect(18, 21, 9, 3, WHITE)


@icon("apps", "deskpad-programs-update")
def _programs_update(pen):
    pen.ellipse(2, 2, 28, 28, BLUE, NAVY)
    w = max(1, pen.p(3))
    pen.d.arc(pen.box(8, 8, 16, 16), 200, 340, fill=WHITE, width=w)
    pen.d.arc(pen.box(8, 8, 16, 16), 20, 160, fill=WHITE, width=w)
    pen.poly([(23, 8), (26, 15), (19, 13)], WHITE)    # the arrows' heads
    pen.poly([(9, 24), (6, 17), (13, 19)], WHITE)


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


@icon("apps", "deskpad-events", "logviewer", "org.gnome.Logs")
def _events(pen):
    page(pen, 3, 2, 20, 27)
    text_lines(pen, 6, 10, 13, 5, 3)
    pen.poly([(22, 13), (31, 30), (13, 30)], YELLOW, OUTLINE)
    pen.rect(21, 19, 2, 6, INK)
    pen.rect(21, 26.5, 2, 2, INK)


@icon("apps", "deskpad-sysinfo", "hwinfo", "hardinfo")
def _sysinfo(pen):
    monitor(pen, 1, 2, 24, 18)
    pen.bevel(18, 18, 13, 12, BEIGE)
    pen.ellipse(3, 15, 15, 15, (40, 80, 200, 255), OUTLINE)
    pen.rect(9.5, 18, 3, 2.5, WHITE)
    pen.rect(9.5, 21.5, 3, 6, WHITE)


@icon("apps", "deskpad-charmap", "accessories-character-map", "gucharmap", "org.gnome.Characters")
def _charmap(pen):
    pen.rect(2, 3, 28, 26, WHITE, OUTLINE)
    for i in range(1, 4):
        pen.vline(2 + i * 7, 3, 29, SILVER)
        pen.hline(2, 30, 3 + i * 6.5, SILVER)
    pen.rect(9, 9.5, 14, 13, WHITE, OUTLINE)   # the one picked, bigger
    w = max(1, pen.p(2))
    pen.line([(11, 21), (16, 11), (21, 21)], NAVY, width=w)
    pen.line([(13, 17.5), (19, 17.5)], NAVY, width=w)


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


@icon("apps", "deskpad-wordpad", "accessories-word-processor", "wordpad")
def _wordpad(pen):
    page(pen)
    text_lines(pen, x=9, y=14, w=14, n=4, step=3)
    w = max(1, pen.p(2))
    pen.line([(9, 11), (12, 5), (15, 11)], NAVY, width=w)
    pen.line([(18, 5), (23, 5)], RED, width=w)
    pen.line([(18, 9), (23, 9)], RED, width=w)


@icon("apps", "deskpad-sheet", "accessories-spreadsheet")
def _sheet_app(pen):   # a sheet of cells, its headings green, a small chart over its corner
    pen.rect(3, 3, 24, 24, WHITE, OUTLINE)
    pen.rect(4, 4, 22, 5, GREEN)
    pen.rect(4, 4, 6, 22, GREEN)
    for i in range(1, 4):
        pen.hline(4, 26, 9 + i * 5, GRAY)
    pen.vline(10, 9, 26, GRAY)
    pen.vline(18, 9, 26, GRAY)
    pen.rect(14, 15, 17, 16, WHITE, OUTLINE)
    pen.rect(16, 23, 4, 6, NAVY)
    pen.rect(21, 18, 4, 11, RED)
    pen.rect(26, 21, 3, 8, YELLOW)


@icon("apps", "deskpad-camera", "camera-web", "cheese", "webcam")
def _webcam(pen):
    pen.rect(12, 23, 8, 3, GRAY, OUTLINE)
    pen.rect(8, 26, 16, 3, SILVER, OUTLINE)
    pen.ellipse(5, 3, 22, 21, SILVER, OUTLINE)
    pen.ellipse(9, 7, 14, 13, (40, 40, 60, 255), OUTLINE)
    pen.ellipse(13, 10, 5, 5, (120, 160, 220, 255))


@icon("apps", "deskpad-fonts", "preferences-desktop-font")
def _fonts(pen):
    folder(pen)
    w = max(1, pen.p(2.5))
    pen.line([(10, 25), (16, 11), (22, 25)], NAVY, width=w)
    pen.line([(12.5, 20), (19.5, 20)], NAVY, width=max(1, pen.p(2)))


@icon("apps", "deskpad-screenrec", "screen-recorder", "simplescreenrecorder")
def _screenrec(pen):
    monitor(pen, screen=(58, 110, 165, 255))
    pen.ellipse(18, 16, 13, 13, RED, DKRED)


@icon("apps", "deskpad-clock", "alarm-clock", "org.gnome.clocks")
def _alarm(pen):
    pen.ellipse(1, 2, 10, 10, YELLOW, OUTLINE)   # the bells
    pen.ellipse(21, 2, 10, 10, YELLOW, OUTLINE)
    pen.line([(7, 27), (4, 31)], OUTLINE, width=max(1, pen.p(2)))
    pen.line([(25, 27), (28, 31)], OUTLINE, width=max(1, pen.p(2)))
    pen.ellipse(3, 5, 26, 25, RED, DKRED)
    pen.ellipse(6, 8, 20, 19, WHITE, OUTLINE)
    pen.line([(16, 17.5), (16, 11)], OUTLINE, width=max(1, pen.p(2)))
    pen.line([(16, 17.5), (21, 19)], OUTLINE, width=max(1, pen.p(2)))


@icon("apps", "deskpad-magnifier", "zoom", "accessories-magnifier")
def _magnify(pen):
    magnifier(pen, 2, 2, 28)


@icon("apps", "deskpad-osk", "onboard", "preferences-desktop-accessibility")
def _osk(pen):
    window_shape(pen, 1, 3, 30, 22, body=FACE)
    for r in range(3):
        for c in range(6):
            pen.rect(3 + c * 4.5, 9 + r * 4, 3, 3, WHITE, GRAY)
    pen.poly([(20, 17), (20, 31), (23, 28), (26, 32), (28, 31), (25, 27), (29, 26)], WHITE, INK)   # the pointer


@icon("devices", "cpu", "processor", "deskpad-chip")
def _chip(pen):
    for i in range(5):   # the legs
        pen.rect(8 + i * 4, 3, 2, 26, SILVER, OUTLINE)
        pen.rect(3, 8 + i * 4, 26, 2, SILVER, OUTLINE)
    pen.bevel(7, 7, 18, 18, (60, 60, 70, 255))
    pen.rect(11, 11, 10, 10, (110, 110, 120, 255))


@icon("devices", "video-card", "deskpad-video-card")
def _videocard(pen):
    pen.rect(1, 7, 30, 18, (20, 120, 60, 255), DKGREEN)
    pen.ellipse(4, 9, 14, 14, (50, 50, 55, 255), OUTLINE)   # the fan
    pen.line([(11, 10), (11, 22)], GRAY), pen.line([(5, 16), (17, 16)], GRAY)
    pen.rect(20, 10, 8, 8, (60, 60, 70, 255), OUTLINE)
    for i in range(6):   # the slot's contacts
        pen.rect(5 + i * 4, 25, 2, 4, YELLOW, FOLDER_INK)


@icon("devices", "usb", "deskpad-usb")
def _usbplug(pen):
    pen.rect(11, 2, 10, 9, SILVER, OUTLINE)
    pen.rect(13, 4, 2, 2, OUTLINE), pen.rect(17, 4, 2, 2, OUTLINE)
    pen.bevel(9, 11, 14, 10, (60, 60, 70, 255))
    pen.line([(16, 21), (16, 30)], OUTLINE, width=max(1, pen.p(2)))
    pen.line([(16, 25), (10, 22)], OUTLINE), pen.line([(16, 27), (22, 24)], OUTLINE)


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
    pts = [(16, 2), (28, 6), (27, 18), (16, 30), (5, 18), (4, 6)]
    pen.poly(pts, (40, 110, 210, 255), OUTLINE)
    pen.poly([(16, 2), (28, 6), (27, 18), (16, 30)], (230, 60, 50, 255), OUTLINE)
    pen.poly([(16, 6), (25, 9), (24, 17), (16, 26), (16, 6)], (250, 200, 40, 255))
    pen.poly([(16, 6), (7, 9), (8, 17), (16, 26)], (60, 180, 80, 255))


@icon("apps", "deskpad-defrag")
def _defrag(pen):
    pen.bevel(2, 17, 28, 12, SILVER)
    pen.rect(5, 24, 14, 2, OUTLINE)
    pen.rect(24, 24, 3, 2, GREEN)
    colors = [(40, 100, 210, 255), (210, 30, 30, 255), (40, 100, 210, 255), (255, 255, 255, 255),
              (210, 30, 30, 255), (40, 100, 210, 255), (0, 150, 60, 255)]
    for i, c in enumerate(colors):   # the cells over it
        pen.rect(3 + i * 4, 3, 4, 11, c, OUTLINE)


@icon("status", "dialog-information", "gtk-dialog-info", "dialog-info")
def _info(pen):
    pen.ellipse(2, 2, 28, 28, WHITE, OUTLINE)
    pen.ellipse(4, 4, 24, 24, (40, 80, 200, 255))
    pen.rect(14, 7, 4, 4, WHITE)
    pen.rect(14, 13, 4, 12, WHITE)


@icon("status", "dialog-warning", "gtk-dialog-warning", "important")
def _warning(pen):
    pen.poly([(16, 2), (30, 28), (2, 28)], YELLOW, OUTLINE)
    pen.rect(14.5, 10, 3, 10, INK)
    pen.rect(14.5, 22, 3, 3, INK)


@icon("status", "dialog-error", "gtk-dialog-error", "process-stop", "dialog-cancel")
def _error(pen):
    pen.ellipse(2, 2, 28, 28, RED, DKRED)
    badge_x(pen, 10, 10, 12, WHITE, over=pen.box(2, 2, 28, 28))


@icon("status", "dialog-question", "gtk-dialog-question")
def _question(pen):
    pen.ellipse(2, 2, 28, 28, WHITE, OUTLINE)
    pen.line([(11, 11), (13, 7), (19, 7), (21, 11), (21, 13), (16, 16), (16, 20)], (40, 80, 200, 255), width=max(2, pen.p(3)))
    pen.rect(14.5, 22, 3, 3, (40, 80, 200, 255))


@icon("status", "dialog-password", "channel-secure", "security-high", "system-lock-screen")
def _password(pen):
    pen.rect(7, 14, 18, 15, YELLOW, OUTLINE)
    pen.d.arc(pen.box(10, 4, 12, 18), 180, 360, fill=OUTLINE, width=max(1, pen.p(2.5)))
    pen.rect(15, 19, 2, 5, OUTLINE)


@icon("status", "image-missing", "image-loading")
def _missing(pen):
    page(pen)
    badge_x(pen, 11, 11, 10, over=(pen.p(6), pen.p(2), pen.p(26), pen.p(30)))


@icon("status", "battery", "battery-full", "battery-good", "battery-full-charged")
def _battery(pen):
    pen.rect(12, 2, 8, 3, OUTLINE)
    pen.rect(8, 4, 16, 26, WHITE, OUTLINE)
    pen.rect(10, 8, 12, 20, GREEN)


@icon("status", "battery-low", "battery-caution")
def _battery_low(pen):
    pen.rect(12, 2, 8, 3, OUTLINE)
    pen.rect(8, 4, 16, 26, WHITE, OUTLINE)
    pen.rect(10, 23, 12, 5, RED)


@icon("status", "network-idle", "network-wired-symbolic-fallback", "network-offline")
def _netstatus(pen):
    _network(pen)


@icon("status", "mail-unread", "mail-message-new", "emblem-mail")
def _mail(pen):
    pen.rect(2, 7, 28, 19, WHITE, OUTLINE)
    pen.line([(2, 7), (16, 18), (30, 7)], OUTLINE)


# actions (the toolbars')

def arrow(pen, d, color=GREEN, edge=DKGREEN):
    shapes = {
        "left": [(3, 16), (14, 5), (14, 11), (29, 11), (29, 21), (14, 21), (14, 27)],
        "right": [(29, 16), (18, 5), (18, 11), (3, 11), (3, 21), (18, 21), (18, 27)],
        "up": [(16, 3), (27, 14), (21, 14), (21, 29), (11, 29), (11, 14), (5, 14)],
        "down": [(16, 29), (27, 18), (21, 18), (21, 3), (11, 3), (11, 18), (5, 18)],
    }
    pen.poly(shapes[d], color, edge)


ICONS["go-previous"] = ("actions", lambda pen: arrow(pen, "left"))
ICONS["go-next"] = ("actions", lambda pen: arrow(pen, "right"))
ICONS["go-up"] = ("actions", lambda pen: (folder(pen, 1, 10, 22, 18), arrow_small_up(pen)))
ICONS["go-down"] = ("actions", lambda pen: arrow(pen, "down"))
ICONS["go-top"] = ICONS["go-up"]
ICONS["go-home"] = ("actions", lambda pen: house(pen, 3, 3, 26))
ICONS["go-jump"] = ICONS["go-next"]


def arrow_small_up(pen):
    pen.poly([(24, 2), (31, 10), (27, 10), (27, 20), (21, 20), (21, 10), (17, 10)], OUTLINE)


@icon("actions", "document-new", "window-new", "tab-new")
def _new(pen):
    page(pen)
    pen.poly([(22, 18), (24, 22), (28, 22), (25, 25), (26, 29), (22, 27), (18, 29), (19, 25), (16, 22), (20, 22)], YELLOW, OUTLINE)


@icon("actions", "document-open", "document-open-recent", "folder-open-symbolic-fallback")
def _open(pen):
    folder(pen, open_=True)


@icon("actions", "document-save", "document-save-as", "media-floppy")
def _save(pen):
    pen.rect(3, 3, 26, 26, NAVY, OUTLINE)
    pen.rect(8, 3, 16, 10, WHITE, OUTLINE)
    pen.rect(19, 5, 3, 6, NAVY)
    pen.rect(7, 17, 18, 12, SILVER, OUTLINE)


@icon("actions", "document-print", "document-print-preview")
def _print(pen):
    _printer(pen)


@icon("actions", "edit-cut")
def _cut(pen):
    w = max(1, pen.p(2))
    pen.line([(10, 3), (20, 19)], GRAY, width=w)
    pen.line([(22, 3), (12, 19)], GRAY, width=w)
    pen.ellipse(5, 18, 10, 10, CLEAR, RED)
    pen.ellipse(17, 18, 10, 10, CLEAR, RED)
    pen.ellipse(6, 19, 8, 8, CLEAR, RED)
    pen.ellipse(18, 19, 8, 8, CLEAR, RED)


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
    pen.d.arc(pen.box(4, 8, 22, 18), 90, 360, fill=BLUE, width=max(1, pen.p(3)))
    pen.poly([(21, 13), (30, 13), (25.5, 21)], BLUE)


@icon("actions", "view-refresh", "view-refresh-symbolic-fallback")
def _refresh(pen):
    pen.d.arc(pen.box(5, 5, 22, 22), 30, 330, fill=GREEN, width=max(1, pen.p(3.5)))
    pen.poly([(22, 4), (30, 12), (21, 14)], GREEN)


@icon("actions", "list-add", "add", "contact-new")
def _add(pen):
    pen.rect(13, 4, 6, 24, GREEN, DKGREEN)
    pen.rect(4, 13, 24, 6, GREEN, DKGREEN)
    pen.rect(14, 14, 4, 4, GREEN)


@icon("actions", "list-remove", "remove")
def _remove(pen):
    pen.rect(4, 13, 24, 6, RED, DKRED)


@icon("actions", "document-properties", "preferences-other", "configure")
def _props(pen):
    page(pen)
    for i in range(3):
        pen.rect(9, 10 + i * 6, 3, 3, BLUE)
        pen.hline(14, 23, 11.5 + i * 6, GRAY)


@icon("actions", "folder-new")
def _folder_new(pen):
    folder(pen)
    pen.poly([(22, 3), (24, 7), (28, 7), (25, 10), (26, 14), (22, 12), (18, 14), (19, 10), (16, 7), (20, 7)], YELLOW, OUTLINE)


# (edit-clear too: what empties a text box is GTK's X in it, and Windows' was this one, not Delete's red)
@icon("actions", "window-close", "application-exit", "gtk-close", "edit-clear", "edit-clear-all")
def _close(pen):
    # the title bar's X alone (8 by 7 at 16 pixels, two thick): it goes on buttons, which have their own edges
    # (a box in a box otherwise)
    badge_x(pen, 9, 9, 14, INK)


@icon("actions", "system-shutdown", "system-shutdown-panel", "gnome-shutdown")
def _shutdown(pen):
    monitor(pen, 2, 1, 24, 18)
    pen.ellipse(15, 15, 16, 16, RED, DKRED)
    pen.d.arc(pen.box(19, 19, 8, 8), 300, 240, fill=WHITE, width=max(1, pen.p(1.5)))
    pen.vline(23, 17, 23, WHITE)


@icon("actions", "system-log-out", "gnome-logout")
def _logout(pen):
    pen.ellipse(2, 3, 13, 13, YELLOW, OUTLINE)
    pen.ellipse(6, 7, 5, 5, CLEAR, OUTLINE)
    pen.poly([(12, 14), (29, 28), (27, 30), (10, 16)], YELLOW, OUTLINE)
    pen.rect(22, 23, 3, 5, YELLOW, OUTLINE)


@icon("actions", "system-reboot", "system-restart")
def _reboot(pen):
    _refresh(pen)


@icon("actions", "system-suspend", "system-hibernate")
def _suspend(pen):
    pen.ellipse(4, 4, 24, 24, (240, 220, 120, 255), OUTLINE)
    pen.ellipse(10, 2, 22, 22, CLEAR)


@icon("actions", "media-playback-start")
def _play(pen):
    pen.poly([(8, 4), (27, 16), (8, 28)], GREEN, DKGREEN)


@icon("actions", "media-playback-pause")
def _pause(pen):
    pen.rect(7, 4, 7, 24, NAVY), pen.rect(18, 4, 7, 24, NAVY)


@icon("actions", "media-playback-stop")
def _stop(pen):
    pen.rect(6, 6, 20, 20, NAVY)


@icon("actions", "media-skip-backward")
def _skipback(pen):
    pen.rect(5, 6, 3, 20, NAVY)
    pen.poly([(17, 6), (8, 16), (17, 26)], NAVY)
    pen.poly([(27, 6), (18, 16), (27, 26)], NAVY)


@icon("actions", "media-skip-forward")
def _skipfwd(pen):
    pen.poly([(5, 6), (14, 16), (5, 26)], NAVY)
    pen.poly([(15, 6), (24, 16), (15, 26)], NAVY)
    pen.rect(24, 6, 3, 20, NAVY)


@icon("actions", "media-seek-backward")
def _seekback(pen):
    pen.poly([(16, 7), (6, 16), (16, 25)], NAVY)
    pen.poly([(27, 7), (17, 16), (27, 25)], NAVY)


@icon("actions", "media-seek-forward")
def _seekfwd(pen):
    pen.poly([(5, 7), (15, 16), (5, 25)], NAVY)
    pen.poly([(16, 7), (26, 16), (16, 25)], NAVY)


@icon("actions", "media-playlist-repeat")
def _repeat(pen):
    # a loop round, its arrowhead on top going right
    pen.line([(9, 9), (23, 9), (27, 13), (27, 19), (23, 23), (9, 23), (5, 19), (5, 13), (9, 9)], NAVY, 3)
    pen.poly([(19, 4), (26, 9), (19, 14)], NAVY)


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


@icon("actions", "zoom-in")
def _zoomin(pen):
    magnifier(pen, 3, 3, 26)
    pen.rect(8, 12.5, 8, 2, OUTLINE), pen.rect(11, 9.5, 2, 8, OUTLINE)


@icon("actions", "zoom-out")
def _zoomout(pen):
    magnifier(pen, 3, 3, 26)
    pen.rect(8, 12.5, 8, 2, OUTLINE)


@icon("actions", "mail-send", "mail-reply-sender")
def _mailsend(pen):
    _mail(pen)


@icon("actions", "bookmark-new")
def _bookmark(pen):
    pen.poly([(9, 3), (23, 3), (23, 29), (16, 23), (9, 29)], RED, DKRED)


@icon("actions", "view-list", "view-list-details")
def _viewlist(pen):
    for i in range(5):
        pen.rect(4, 5 + i * 5, 4, 3, NAVY)
        pen.hline(10, 28, 6.5 + i * 5, OUTLINE)


@icon("actions", "view-grid", "view-list-icons")
def _viewgrid(pen):
    for r in range(2):
        for c in range(2):
            pen.rect(5 + c * 12, 5 + r * 12, 10, 10, (90, 140, 220, 255), OUTLINE)


# ---------- writing it out ----------

CONTEXTS = {"places": "Places", "devices": "Devices", "mimetypes": "MimeTypes", "apps": "Applications",
            "status": "Status", "actions": "Actions"}


def main():
    # (only the icons' own folders are made again: the pointers live beside them, in cursors, from make-cursors.py)
    for size in SIZES:
        d = os.path.join(OUT, f"{size}x{size}")
        if os.path.isdir(d):
            shutil.rmtree(d)
    drawn = {}   # (context, function) -> the first name drawn with it (the others are links to it)
    dirs = []
    for size in SIZES:
        for ctx in CONTEXTS:
            os.makedirs(os.path.join(OUT, f"{size}x{size}", ctx), exist_ok=True)
            dirs.append(f"{size}x{size}/{ctx}")
    for name, (ctx, fn) in sorted(ICONS.items()):
        key = (ctx, fn)
        for size in SIZES:
            path = os.path.join(OUT, f"{size}x{size}", ctx, name + ".png")
            if key in drawn:
                os.symlink(drawn[key] + ".png", path)
                continue
            pen = Pen(size)
            fn(pen)
            pen.img.save(path)
        drawn.setdefault(key, name)
    with open(os.path.join(OUT, "index.theme"), "w") as f:
        f.write("[Icon Theme]\nName=Deskpad\nComment=Deskpad's icons, in the manner of Windows 2000\n"
                "Inherits=Adwaita,hicolor\nExample=folder\n")
        f.write("Directories=" + ",".join(dirs) + "\n\n")
        for d in dirs:
            size = int(d.split("x")[0])
            ctx = d.split("/")[1]
            f.write(f"[{d}]\nSize={size}\nContext={CONTEXTS[ctx]}\nType=Fixed\n\n")
    print(f"{len(ICONS)} names, {len(set(drawn.values()))} pictures, {len(SIZES)} sizes")


if __name__ == "__main__":
    main()
