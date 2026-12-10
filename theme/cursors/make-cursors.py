#!/usr/bin/env python3
"""The Deskpad mouse pointers: black and white, crisp, in the manner of Windows 2000's (drawn here,
pixel by pixel). Written as Xcursor files (the format is simple: no xcursorgen needed) at two sizes:
nominal 24 (pictures on a 32-pixel canvas, as Windows had them) and 48 (the same, pixels doubled, for
HiDPI). Many names lead to each picture: the CSS ones, X11's old ones, and the hashes some toolkits ask
for. What isn't here comes from Adwaita's pointers (the theme's index.theme says so).

    python3 make-cursors.py     (writes ../icons/deskpad/cursors; needs Pillow)
"""
import os
import shutil
import struct

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "icons", "deskpad", "cursors")

# '.' see-through, 'X' black, 'O' white, 'g' gray (the hourglass's sand)
COLORS = {"X": (0, 0, 0, 255), "O": (255, 255, 255, 255), "g": (128, 128, 128, 255), ".": (0, 0, 0, 0)}

ARROW = """
X...........
XX..........
XOX.........
XOOX........
XOOOX.......
XOOOOX......
XOOOOOX.....
XOOOOOOX....
XOOOOOOOX...
XOOOOOOOOX..
XOOOOOOOOOX.
XOOOOOOXXXXX
XOOOXOOX....
XOOX.XOOX...
XOX..XOOX...
XX....XOOX..
X.....XOOX..
.......XOOX.
.......XOOX.
........XX..
"""

IBEAM = """
XXX.XXX
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
...X...
XXX.XXX
"""

HAND = """
.....XX..........
....XOOX.........
....XOOX.........
....XOOX.........
....XOOX.........
....XOOXXX.......
....XOOXOOXXX....
....XOOXOOXOOXX..
....XOOXOOXOOXOX.
XXX.XOOOOOOOOXOOX
XOOXXOOOOOOOOOOOX
XOOOXOOOOOOOOOOOX
.XOOOOOOOOOOOOOOX
..XOOOOOOOOOOOOOX
..XOOOOOOOOOOOOOX
...XOOOOOOOOOOOX.
...XOOOOOOOOOOOX.
....XOOOOOOOOOX..
....XOOOOOOOOOX..
.....XOOOOOOOOX..
.....XOOOOOOOOX..
.....XXXXXXXXXX..
"""

# the hourglass, in four states of its sand (top full -> bottom full)
HOURGLASS_FRAME = """
XXXXXXXXXXXXXXX
XOOOOOOOOOOOOOX
XXXXXXXXXXXXXXX
.XOOOOOOOOOOOX.
.XOAAAAAAAAAOX.
.XOAAAAAAAAAOX.
.XOOAAAAAAAOOX.
..XOOAAAAAOOX..
...XOOAAAOOX...
....XOOAOOX....
.....XOBOX.....
.....XOBOX.....
....XOOBOOX....
...XOOOBOOOX...
..XOOOOBOOOOX..
.XOOOOCCCOOOOX.
.XOOOCCCCCOOOX.
.XOOCCCCCCCOOX.
.XOCCCCCCCCCOX.
XXXXXXXXXXXXXXX
XOOOOOOOOOOOOOX
XXXXXXXXXXXXXXX
"""

CROSS = """
.......X.......
.......X.......
.......X.......
.......X.......
.......X.......
.......X.......
...............
XXXXXX...XXXXXX
...............
.......X.......
.......X.......
.......X.......
.......X.......
.......X.......
.......X.......
"""

MOVE = """
..........X..........
.........XOX.........
........XOOOX........
.......XOOOOOX.......
.......XXXOXXX.......
....XX...XOX...XX....
...XOX...XOX...XOX...
..XOOXXXXXOXXXXXOOX..
.XOOOOOOOOOOOOOOOOOX.
..XOOXXXXXOXXXXXOOX..
...XOX...XOX...XOX...
....XX...XOX...XX....
.......XXXOXXX.......
.......XOOOOOX.......
........XOOOX........
.........XOX.........
..........X..........
"""

NS = """
....X....
...XOX...
..XOOOX..
.XOOOOOX.
XXXXOXXXX
...XOX...
...XOX...
...XOX...
...XOX...
...XOX...
...XOX...
...XOX...
...XOX...
XXXXOXXXX
.XOOOOOX.
..XOOOX..
...XOX...
....X....
"""

NWSE = """
XXXXXXX........
XOOOOX.........
XOOOX..........
XOOOOX.........
XOXOOOX........
XX.XOOOX.......
X...XOOOX......
.....XOOOX.....
......XOOOX...X
.......XOOOX.XX
........XOOOXOX
.........XOOOOX
..........XOOOX
.........XOOOOX
........XXXXXXX
"""

NO = """
.....XXXXXX.....
...XXOOOOOOXX...
..XOOXXXXXXOOX..
.XOXXX....XXXOX.
.XOXXXX.....XOX.
XOX..XXX....XOOX
XOX...XXX....XOX
XOX....XXX...XOX
XOX.....XXX..XOX
XOOX....XXXX.XOX
.XOX.....XXXXOX.
.XOXXX....XXXOX.
..XOOXXXXXXOOX..
...XXOOOOOOXX...
.....XXXXXX.....
"""

QUESTION = """
.XXXXX.
XOOOOOX
XOXXXOX
XXX.XOX
...XOOX
..XOOX.
..XOX..
..XXX..
..XOX..
..XXX..
"""

PLUS_BADGE = """
.XXXXXXX.
XOOOOOOOX
XOOOXOOOX
XOOOXOOOX
XOXXXXXOX
XOOOXOOOX
XOOOXOOOX
XOOOOOOOX
.XXXXXXX.
"""

LINK_BADGE = """
.XXXXXXX.
XOOOOOOOX
XOOOXXXOX
XOOOOXXOX
XOOOXOXOX
XOOXOOOOX
XOXOOOOOX
XOOOOOOOX
.XXXXXXX.
"""

PENCIL = """
..........XX
.........XOOX
........XOOX.
.......XOOX..
......XOOX...
.....XOOX....
....XOOX.....
...XOOX......
..XOOX.......
.XXOX........
XXXX.........
"""


def bitmap(art, colors=None):
    rows = [r for r in art.strip("\n").split("\n")]
    w = max(len(r) for r in rows)
    img = Image.new("RGBA", (w, len(rows)), (0, 0, 0, 0))
    pal = dict(COLORS)
    if colors:
        pal.update(colors)
    for y, r in enumerate(rows):
        for x, ch in enumerate(r):
            img.putpixel((x, y), pal.get(ch, (0, 0, 0, 0)))
    return img


def outlined(img):
    """a white edge round the black (thin black lines vanish on dark backgrounds otherwise)"""
    out = Image.new("RGBA", (img.width + 2, img.height + 2), (0, 0, 0, 0))
    for y in range(img.height):
        for x in range(img.width):
            if img.getpixel((x, y))[3]:
                for dx in (-1, 0, 1):
                    for dy in (-1, 0, 1):
                        out.putpixel((x + 1 + dx, y + 1 + dy), COLORS["O"])
    out.alpha_composite(img, (1, 1))
    return out


def canvas(*layers):
    """layers: (image, x, y); on the 32x32 canvas"""
    c = Image.new("RGBA", (32, 32), (0, 0, 0, 0))
    for img, x, y in layers:
        c.alpha_composite(img, (x, y))
    return c


def rotate_art(art, quarter):
    img = bitmap(art)
    return img.rotate(-90 * quarter, expand=True)


def hourglass(frame):
    """frame 0..3: the sand running down"""
    top = {0: "g", 1: "g", 2: "O", 3: "O"}
    stream = {0: "O", 1: "g", 2: "g", 3: "O"}
    bottom = {0: "O", 1: "O", 2: "g", 3: "g"}
    art = HOURGLASS_FRAME
    if frame == 1:   # (half: the top's sand lower, the bottom's smaller)
        art = art.replace(".XOAAAAAAAAAOX.", ".XOOOOOOOOOOOX.", 2)
        art = art.replace(".XOCCCCCCCCCOX.", ".XOOOOOOOOOOOX.", 1)
    if frame == 2:
        art = art.replace(".XOOCCCCCCCOOX.", ".XOOOOOOOOOOOX.", 1)
    return bitmap(art, {"A": COLORS[top[frame]], "B": COLORS[stream[frame]], "C": COLORS[bottom[frame]]})


# ---- the pointers: name -> (frames [(image 32x32, delay ms)], hotspot at 1x) ----

def make():
    arrow = bitmap(ARROW)
    cur = {}
    cur["default"] = ([(canvas((arrow, 0, 0)), 0)], (0, 0))
    cur["text"] = ([(canvas((outlined(bitmap(IBEAM)), 8, 7)), 0)], (12, 15))
    hand = bitmap(HAND)
    cur["pointer"] = ([(canvas((hand, 2, 0)), 0)], (7, 0))
    frames = []
    for f in range(4):
        frames.append((canvas((hourglass(f), 8, 4)), 300 if f else 600))
    cur["wait"] = (frames, (15, 15))
    cur["progress"] = ([(canvas((arrow, 0, 0), (hourglass(f).resize((11, 16), Image.NEAREST), 13, 14)), d)
                        for f, (_, d) in enumerate(frames)], (0, 0))
    cur["crosshair"] = ([(canvas((outlined(bitmap(CROSS)), 7, 7)), 0)], (15, 15))
    cur["move"] = ([(canvas((bitmap(MOVE), 5, 5)), 0)], (15, 15))
    ns = bitmap(NS)
    cur["ns-resize"] = ([(canvas((ns, 11, 6)), 0)], (15, 14))
    ew = ns.rotate(-90, expand=True)
    cur["ew-resize"] = ([(canvas((ew, 6, 11)), 0)], (14, 15))
    nwse = bitmap(NWSE)
    cur["nwse-resize"] = ([(canvas((nwse, 8, 8)), 0)], (15, 15))
    cur["nesw-resize"] = ([(canvas((nwse.transpose(Image.FLIP_LEFT_RIGHT), 8, 8)), 0)], (15, 15))
    cur["not-allowed"] = ([(canvas((bitmap(NO), 8, 8)), 0)], (15, 15))
    cur["help"] = ([(canvas((arrow, 0, 0), (bitmap(QUESTION), 14, 10)), 0)], (0, 0))
    cur["copy"] = ([(canvas((arrow, 0, 0), (bitmap(PLUS_BADGE), 14, 16)), 0)], (0, 0))
    cur["alias"] = ([(canvas((arrow, 0, 0), (bitmap(LINK_BADGE), 14, 16)), 0)], (0, 0))
    cur["no-drop"] = ([(canvas((arrow, 0, 0), (bitmap(NO).resize((12, 12), Image.NEAREST), 13, 15)), 0)], (0, 0))
    cur["context-menu"] = ([(canvas((arrow, 0, 0), (bitmap("XXXXXXX\nXOOOOOX\nXOXXXOX\nXOOOOOX\nXOXXXOX\nXOOOOOX\nXXXXXXX"), 14, 14)), 0)], (0, 0))
    cur["cell"] = ([(canvas((outlined(bitmap(CROSS.replace("...............", ".......X......."))), 7, 7)), 0)], (15, 15))
    cur["pencil"] = ([(canvas((outlined(bitmap(PENCIL)), 2, 2)), 0)], (3, 13))
    col = Image.new("RGBA", (22, 15), (0, 0, 0, 0))   # (a column's edge: the double arrow over a bar)
    col.alpha_composite(ew, (0, 3))
    for y in range(15):
        col.putpixel((10, y), COLORS["X"]), col.putpixel((11, y), COLORS["X"])
    cur["col-resize"] = ([(canvas((col, 5, 8)), 0)], (15, 15))
    cur["row-resize"] = ([(canvas((col.rotate(90, expand=True), 8, 5)), 0)], (15, 15))
    cur["grab"] = cur["pointer"]
    cur["grabbing"] = cur["move"]
    cur["vertical-text"] = ([(canvas((outlined(bitmap(IBEAM).rotate(90, expand=True)), 7, 8)), 0)], (15, 11))
    cur["zoom-in"] = cur["crosshair"]
    cur["zoom-out"] = cur["crosshair"]
    cur["all-scroll"] = cur["move"]
    return cur


ALIASES = {
    "default": ["left_ptr", "arrow", "top_left_arrow", "right_ptr", "draft_large", "draft_small", "X_cursor", "x-cursor",
                "center_ptr", "dnd-none", "dnd-move", "move-arrow"],
    "text": ["xterm", "ibeam"],
    "pointer": ["hand", "hand1", "hand2", "pointing_hand", "9d800788f1b08800ae810202380a0822",
                "e29285e634086352946a0e7090d73106"],
    "wait": ["watch", "clock"],
    "progress": ["left_ptr_watch", "half-busy", "3ecb610c1bf2410f44200f48c40d3599", "08e8e1c95fe2fc01f976f1e063a24ccd",
                 "00000000000000020006000e7e9ffc3f"],
    "crosshair": ["cross", "tcross", "cross_reverse", "diamond_cross", "target"],
    "move": ["fleur", "size_all", "4498f0e0c1937ffe01fd06f973665830", "9081237383d90e509aa00f00170e968f"],
    "ns-resize": ["size_ver", "sb_v_double_arrow", "v_double_arrow", "n-resize", "s-resize", "top_side", "bottom_side",
                  "double_arrow", "00008160000006810000408080010102", "2870a09082c103050810ffdffffe0204"],
    "ew-resize": ["size_hor", "sb_h_double_arrow", "h_double_arrow", "e-resize", "w-resize", "left_side", "right_side",
                  "028006030e0e7ebffc7f7070c0600140", "14fef782d02440884392942c11205230"],
    "nwse-resize": ["size_fdiag", "nw-resize", "se-resize", "top_left_corner", "bottom_right_corner", "bd_double_arrow",
                    "c7088f0f3e6c8088236ef8e1e3e70000"],
    "nesw-resize": ["size_bdiag", "ne-resize", "sw-resize", "top_right_corner", "bottom_left_corner", "fd_double_arrow",
                    "fcf1c3c7cd4491d801f1e1c78f100000"],
    "not-allowed": ["forbidden", "circle", "crossed_circle", "03b6e0fcb3499374a867c041f52298f0"],
    "help": ["question_arrow", "whats_this", "left_ptr_help", "d9ce0ab605698f320427677b458ad60b",
             "5c6cd98b3f3ebcb1f9c7f1c204630408"],
    "copy": ["dnd-copy", "1081e37283d90000800003c07f3ef6bf", "6407b0e94181790501fd1e167b474872",
             "b66166c04f8c3109214a4fbd64a50fc8"],
    "alias": ["dnd-link", "link", "3085a0e285430894940527032f8b26df", "640fb0e74195791501fd1ed57b41487f",
              "a2a266d0498c3104214a47bd64ab0fc8"],
    "no-drop": ["dnd-no-drop", "dnd-none-drop"],
    "context-menu": [],
    "cell": ["plus"],
    "pencil": ["draft"],
    "col-resize": ["split_h", "sb_h_double_arrow_bar"],
    "row-resize": ["split_v"],
    "grab": ["openhand", "9141b49c8149039304290b508d208c40", "dnd-ask"],
    "grabbing": ["closedhand", "fcf21c00b30f7e3f83fe0dfd12e71cff"],
    "vertical-text": [],
    "zoom-in": [],
    "zoom-out": [],
    "all-scroll": [],
}


def premultiplied_argb(img):
    out = bytearray()
    for r, g, b, a in (img.get_flattened_data() if hasattr(img, 'get_flattened_data') else img.getdata()):
        out += struct.pack("<I", (a << 24) | ((r * a // 255) << 16) | ((g * a // 255) << 8) | (b * a // 255))
    return bytes(out)


def write_xcursor(path, frames, hot):
    """frames: [(32x32 image, delay)]; written at nominal 24 (as drawn) and 48 (doubled)"""
    images = []
    for nominal, scale in ((24, 1), (48, 2)):
        for img, delay in frames:
            im = img if scale == 1 else img.resize((img.width * 2, img.height * 2), Image.NEAREST)
            images.append((nominal, im, hot[0] * scale, hot[1] * scale, delay))
    header = struct.pack("<4sIII", b"Xcur", 16, 0x10000, len(images))
    toc_size = 12 * len(images)
    pos = 16 + toc_size
    toc, chunks = b"", b""
    for nominal, im, hx, hy, delay in images:
        toc += struct.pack("<III", 0xFFFD0002, nominal, pos)
        chunk = struct.pack("<IIIIIIIII", 36, 0xFFFD0002, nominal, 1, im.width, im.height, hx, hy, delay)
        chunk += premultiplied_argb(im)
        chunks += chunk
        pos += len(chunk)
    with open(path, "wb") as f:
        f.write(header + toc + chunks)


def main():
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(OUT)
    written = {}
    cur = make()
    for name, (frames, hot) in cur.items():
        key = id(frames)
        if key in written:   # (the same picture under another name: a link)
            os.symlink(written[key], os.path.join(OUT, name))
        else:
            write_xcursor(os.path.join(OUT, name), frames, hot)
            written[key] = name
        for alias in ALIASES.get(name, []):
            if not os.path.lexists(os.path.join(OUT, alias)):
                os.symlink(name, os.path.join(OUT, alias))
    # a preview sheet, for looking at them
    names = list(cur)
    sheet = Image.new("RGBA", (len(names) * 36, 36), (58, 110, 165, 255))
    for i, n in enumerate(names):
        sheet.alpha_composite(cur[n][0][0][0], (i * 36 + 2, 2))
    sheet.save(os.path.join(HERE, "preview.png"))
    print(f"{len(cur)} pointers, {len(os.listdir(OUT))} names")


if __name__ == "__main__":
    main()
