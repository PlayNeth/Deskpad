"""The small icons of one colour, by the names newer GTK programs ask for (ending in -symbolic): GTK draws each in the colour of
the text beside it. They're drawn as Windows 2000's small icons were, on a grid of 16 by 16, and written as SVG, the only
kind it colours: every pixel's a square, so they're sharp at 16, 32 and 48.

A grid's rows are texts: # is a pixel, o a pale one, ! one in the colour for errors, * for warnings, = for what's gone well.
What isn't here comes from Adwaita."""
import math

PALE = 0.4
KINDS = {"#": "", "o": f' opacity="{PALE}"', "!": ' class="error"', "*": ' class="warning"', "=": ' class="success"'}
COLORS = {"#": "#2e3436", "o": "#2e3436", "!": "#cc0000", "*": "#f57900", "=": "#33d17a"}   # (for who doesn't colour them)
N = 16


class Art:
    def __init__(self, text="", x=None, y=None):
        """a drawing in letters, with its corner at x, y (in the middle, unless it's said)"""
        self.at = {}
        rows = [r.strip() for r in text.strip().split("\n")] if text.strip() else []
        w = max((len(r) for r in rows), default=0)
        if w > N or len(rows) > N or any(len(r) != w for r in rows):
            raise SystemExit(f"a drawing whose rows aren't alike, or too many:\n{text}")
        x, y = (N - w) // 2 if x is None else x, (N - len(rows)) // 2 if y is None else y
        for j, row in enumerate(rows):
            for i, c in enumerate(row):
                if c != ".":
                    self.at[x + i, y + j] = c

    def copy(self):
        a = Art()
        a.at = dict(self.at)
        return a

    def box(self, x, y, w, h, c="#"):
        a = self.copy()
        for j in range(y, y + h):
            for i in range(x, x + w):
                a.at[i, j] = c
                if c == ".":
                    del a.at[i, j]
        return a

    def frame(self, x, y, w, h, c="#"):
        return self.box(x, y, w, 1, c).box(x, y + h - 1, w, 1, c).box(x, y, 1, h, c).box(x + w - 1, y, 1, h, c)

    def ring(self, x, y, r, inner=0, c="#", part=lambda dx, dy: True):
        """what's between inner and r of x, y (0.5: between two pixels)"""
        a = self.copy()
        for j in range(N):
            for i in range(N):
                d = math.hypot(i - x, j - y)
                if inner <= d < r and part(i - x, j - y):
                    a.at[i, j] = c
        return a

    def put(self, other, dx=0, dy=0, gap=0):
        """another over it (gap: with so much room round it)"""
        a = self.copy()
        for (i, j) in other.at:
            for v in range(-gap, gap + 1):
                for u in range(-gap, gap + 1):
                    a.at.pop((i + dx + u, j + dy + v), None)
        for (i, j), c in other.at.items():
            a.at[i + dx, j + dy] = c
        return a

    def cut(self, other, dx=0, dy=0):
        a = self.copy()
        for (i, j) in other.at:
            a.at.pop((i + dx, j + dy), None)
        return a

    def dyed(self, c):
        a = Art()
        a.at = {p: c for p in self.at}
        return a

    def moved(self, dx, dy):
        return Art().put(self, dx, dy)

    def flip(self):
        a = Art()
        a.at = {(N - 1 - i, j): c for (i, j), c in self.at.items()}
        return a

    def over(self):   # (upside down)
        a = Art()
        a.at = {(i, N - 1 - j): c for (i, j), c in self.at.items()}
        return a

    def turn(self):   # (a quarter, clockwise)
        a = Art()
        a.at = {(N - 1 - j, i): c for (i, j), c in self.at.items()}
        return a

    def svg(self):
        out = []
        for c, kind in KINDS.items():
            left = {p for p, k in self.at.items() if k == c}
            path = ""
            while left:   # (as few squares as they come to: as wide as it goes, then as far down)
                x, y = min(left, key=lambda p: (p[1], p[0]))
                w = h = 1
                while (x + w, y) in left:
                    w += 1
                while all((x + i, y + h) in left for i in range(w)):
                    h += 1
                left -= {(x + i, y + j) for i in range(w) for j in range(h)}
                path += f"M{x} {y}h{w}v{h}h-{w}z"
            if path:
                out.append(f'<path{kind} fill="{COLORS[c]}" d="{path}"/>')
        return f'<svg xmlns="http://www.w3.org/2000/svg" width="{N}" height="{N}" viewBox="0 0 {N} {N}">' + "".join(out) + "</svg>\n"


ICONS = {}      # (a folder of the theme's -> name -> its drawing, or the name of the one it's the same as)
context = ""


def icon(names, art, *more):
    """one drawing and the names it goes by (more: written as letters, where it's put)"""
    first, *others = names.split()
    art = Art(art, *more) if isinstance(art, str) else art
    if any(not (0 <= i < N and 0 <= j < N) for i, j in art.at):
        raise SystemExit(f"{first}: past its edge")
    for n in (first, *others):
        if any(n in v for v in ICONS.values()):
            raise SystemExit(f"{n}: drawn twice")
        ICONS.setdefault(context, {})[n] = art if n == first else first
    return art


# ---------- pieces ----------

CROSS = Art("""
    ##....##
    ###..###
    .######.
    ..####..
    ..####..
    .######.
    ###..###
    ##....##""")
SMALL_CROSS = Art("""
    #...#
    ##.##
    .###.
    ##.##
    #...#""", 0, 0)
SMALL_PLUS = Art("""
    ..##..
    ..##..
    ######
    ######
    ..##..
    ..##..""", 0, 0)
TICK = Art("""
    ..........#
    .........##
    ........###
    #......###.
    ##....###..
    ###..###...
    .######....
    ..####.....
    ...##......""")
SMALL_TICK = Art("""
    .....#
    #...##
    ##.##.
    .###..
    ..#...""", 0, 0)
STAR = Art("""
    ......##......
    ......##......
    .....####.....
    .....####.....
    ##############
    .############.
    ..##########..
    ...########...
    ...########...
    ..##########..
    ..####..####..
    ..##......##..
    .#..........#.""")
SPARK = Art("""
    ..#..
    #.#.#
    .###.
    #####
    .###.
    #.#.#
    ..#..""", 0, 0)   # (what's new)
BANG = Art("""
    ##
    ##
    ##
    ##
    ##
    ..
    ##
    ##""")
BOLT = Art("""
    ...##
    ..##.
    .##..
    #####
    ..##.
    .##..
    ##...""", 0, 0)
NOTE = Art("""
    ....#######
    ....#######
    ....#.....#
    ....#.....#
    ....#.....#
    ....#.....#
    ....#.....#
    .####..####
    #####.#####
    #####.#####
    .###...###.""")
SMALL_NOTE = Art("""
    .####
    .#..#
    .#..#
    ##.##
    ##.##""", 0, 0)
PAGE = Art("""
    ########...
    #......##..
    #......#.#.
    #......####
    #.........#
    #.........#
    #.........#
    #.........#
    #.........#
    #.........#
    #.........#
    #.........#
    #.........#
    ###########""")
SMALL_PAGE = Art("""
    ####..
    #..##.
    #....#
    #....#
    #....#
    #....#
    ######""", 0, 0)
FOLDER = Art("""
    .#####........
    #######.......
    #############.
    ..............
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############""")
LENS = Art("""
    ...####.......
    .##....##.....
    .#......#.....
    #........#....
    #........#....
    #........#....
    #........#....
    .#......#.....
    .##....##.....
    ...#######....
    ........###...
    .........####.
    ..........####
    ...........##.""")
SMALL_LENS = Art("""
    .###...
    #...#..
    #...#..
    #...#..
    .####..
    ....##.
    .....##""", 0, 0)
PENCIL = Art("""
    .........##..
    ........####.
    .......#.####
    ......#...###
    .....#...#.#.
    ....#...#.#..
    ...#...#.#...
    ..#...#.#....
    .#...#.#.....
    .##.#.#......
    .####.#......
    .#####.......
    ###..........""")
SMALL_PENCIL = Art("""
    .....##
    ....###
    ...###.
    ..###..
    .###...
    .##....
    #......""", 0, 0)
ARROW = Art("""
    ......#......
    ......##.....
    ......###....
    ...........#.
    ............#
    ............#
    ...........#.
    ......###....
    ......##.....
    ......#......""").box(2, 6, 11, 4)   # (to the right)
SMALL_ARROW = Art("""
    ..#...
    ..##..
    ######
    ######
    ..##..
    ..#...""", 0, 0)
TRIANGLE = Art("""
    #...
    ##..
    ###.
    ####
    ####
    ###.
    ##..
    #...""")   # (to the right)
LOCK = Art("""
    ..######..
    .##....##.
    .#......#.
    .#......#.
    .#......#.
    ##########
    ##########
    ####..####
    ####..####
    #####.####
    ##########
    ##########""")
SMALL_LOCK = Art("""
    .###.
    #...#
    #...#
    #####
    ##.##
    #####""", 0, 0)
SCREEN = Art("""
    ##############
    #............#
    #............#
    #............#
    #............#
    #............#
    #............#
    #............#
    ##############
    ......##......
    ...########...""")
SMALL_SCREEN = Art("""
    ########
    #......#
    #......#
    #......#
    ########
    ...##...
    .######.""", 0, 0)
PERSON = Art("""
    .....####.....
    ....######....
    ....######....
    ....######....
    ....######....
    .....####.....
    ..............
    ...########...
    .############.
    ##############
    ##############
    ##############""")
SMALL_PERSON = Art("""
    ..###..
    ..###..
    ..###..
    .......
    .#####.
    #######
    #######""", 0, 0)
SPEAKER = Art("""
    .....#
    ....##
    ...###
    ######
    ######
    ######
    ######
    ######
    ######
    ...###
    ....##
    .....#""", 1, 2)
MIC = Art("""
    ...####...
    ..######..
    ..######..
    ..######..
    ..######..
    ..######..
    #.######.#
    #..####..#
    ##......##
    .########.
    ....##....
    ....##....
    ..######..""")
BIN = Art("""
    ....####....
    ############
    ............
    .##########.
    .##########.
    .#.##.##.##.
    .#.##.##.##.
    .#.##.##.##.
    .#.##.##.##.
    .#.##.##.##.
    .#.##.##.##.
    .##########.
    ..########..""")
GEAR = Art("""
    .....####.....
    .##..####..##.
    .############.
    ..##########..
    ..##########..
    #############.
    ##############
    ##############
    .#############
    ..##########..
    ..##########..
    .############.
    .##..####..##.
    .....####.....""").cut(Art().ring(7.5, 7.5, 2.9))
SMALL_GEAR = Art("""
    ..#.#..
    .#####.
    ###.###
    .#...#.
    ###.###
    .#####.
    ..#.#..""", 0, 0)
SHIELD = Art("""
    .....##.....
    ############
    ############
    ############
    ############
    ############
    ############
    ############
    .##########.
    .##########.
    ..########..
    ...######...
    ....####....
    .....##.....""")
CLOCK = Art().ring(7.5, 7.5, 7.4, 6).box(7, 4, 1, 5).box(7, 8, 4, 1)
SMALL_CLOCK = Art("""
    ..###..
    .#...#.
    #..#..#
    #..##.#
    #.....#
    .#...#.
    ..###..""", 0, 0)
DISC = Art().ring(7.5, 7.5, 7.2)
SLASH = Art()
for _k in range(14):
    SLASH = SLASH.box(1 + _k, 1 + _k, 2 if _k < 13 else 1, 1)
PHONE = Art().frame(4, 1, 8, 14).box(4, 2, 8, 1).box(4, 12, 8, 2).cut(Art().box(7, 12, 2, 1))
CAMERA = Art("""
    ....######....
    ....######....
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############""").cut(Art().ring(7.5, 8.5, 3.4)).ring(7.5, 8.5, 2)
WINDOW = Art().frame(1, 2, 14, 12).box(1, 2, 14, 3)
PRINTER = Art("""
    ...########...
    ...#......#...
    ...#......#...
    ...#......#...
    ##############
    ##############
    ###########.##
    ##############
    ##..........##
    ##.########.##
    ...#......#...
    ...########...""")
CALENDAR = Art("""
    ...##....##...
    ##############
    ##############
    ##############
    #............#
    #.##.##.##.#.#
    #.##.##.##.#.#
    #............#
    #.##.##.##.#.#
    #.##.##.##.#.#
    #............#
    #.##.##......#
    ##############""")
ENVELOPE = Art("""
    ##############
    ##..........##
    #.##......##.#
    #...##..##...#
    #.....##.....#
    #............#
    #............#
    #............#
    #............#
    ##############""")
DRIVE = Art("""
    ..##########..
    .#..........#.
    .#..........#.
    #............#
    ##############
    #............#
    #.######..##.#
    #............#
    ##############""")
CARD = Art("""
    ##########
    #........#
    #........#
    #........#
    #........#
    #........#
    ##########""")


def low(art, piece, gap=1):
    """a small piece laid at the lower right corner"""
    w, h = max(i for i, _ in piece.at) + 1, max(j for _, j in piece.at) + 1
    return art.put(piece, N - w, N - h, gap)


def signed(glyph, ground=DISC):
    """a sign with something cut out of it"""
    return ground.cut(glyph)


# ---------- what's done ----------

context = "actions"
icon("edit-find system-search folder-saved-search preferences-system-search", LENS)
icon("zoom-in", LENS.box(3, 5, 6, 2).box(5, 3, 2, 6))
icon("zoom-out", LENS.box(3, 5, 6, 2))
icon("zoom-original", LENS.box(5, 3, 2, 6).box(4, 4, 1, 1))
icon("zoom-fit-best", LENS.box(3, 3, 2, 1).box(3, 3, 1, 2).box(7, 3, 2, 1).box(8, 3, 1, 2).box(3, 7, 1, 2).box(3, 8, 2, 1).box(7, 8, 2, 1).box(8, 7, 1, 2))
icon("edit-find-replace", low(LENS.moved(-1, -1), SMALL_PENCIL))
icon("open-menu", Art().box(2, 3, 12, 2).box(2, 7, 12, 2).box(2, 11, 12, 2))
icon("view-more", Art().box(7, 2, 2, 2).box(7, 7, 2, 2).box(7, 12, 2, 2))
icon("view-more-horizontal content-loading", Art().box(2, 7, 2, 2).box(7, 7, 2, 2).box(12, 7, 2, 2))
icon("list-drag-handle", Art().box(5, 3, 2, 2).box(9, 3, 2, 2).box(5, 7, 2, 2).box(9, 7, 2, 2).box(5, 11, 2, 2).box(9, 11, 2, 2))
icon("go-next", ARROW)
icon("go-previous", ARROW.flip())
icon("go-down", ARROW.turn())
icon("go-up", ARROW.turn().over())
last = icon("go-last", ARROW.moved(-1, 0).cut(Art().box(0, 0, 1, 16)).box(13, 3, 2, 10))
icon("go-first", last.flip())
icon("go-bottom", last.turn())
icon("go-top", last.turn().over())
icon("go-jump mail-forward", """
    ........#....
    ........##...
    ........###..
    ..##########.
    .############
    .############
    ##..#######..
    ##......###..
    ##......##...
    ##......#....
    ##...........
    ##...........""")
icon("go-home user-home", """
    ......##..##..
    .....####.##..
    ....########..
    ...########...
    ..##########..
    .############.
    ##############
    ..##########..
    ..####..####..
    ..###....###..
    ..###....###..
    ..###....###..
    ..###....###..""")
icon("pan-end", TRIANGLE)
icon("pan-start", TRIANGLE.flip())
icon("pan-down", TRIANGLE.turn())
icon("pan-up", TRIANGLE.turn().over())
icon("window-close", """
    ##......##
    ###....###
    .###..###.
    ..######..
    ...####...
    ...####...
    ..######..
    .###..###.
    ###....###
    ##......##""")
icon("window-minimize", Art().box(3, 11, 8, 2))
icon("window-maximize", Art().frame(2, 2, 12, 12).box(2, 3, 12, 1))
icon("window-restore", Art().frame(5, 2, 9, 8).box(5, 3, 9, 1).put(Art().frame(2, 6, 9, 8).box(2, 7, 9, 1).box(3, 8, 7, 5, "o")).cut(Art().box(3, 8, 7, 5)))
icon("list-add value-increase", Art().box(7, 3, 2, 10).box(3, 7, 10, 2))
icon("list-remove value-decrease", Art().box(3, 7, 10, 2))
icon("list-remove-all edit-clear-all", """
    ........####..
    .......#....#.
    ......#......#
    .....#.......#
    ....##......#.
    ...####....#..
    ..######..#...
    .##########...
    ##########....
    .########.....
    ..######......
    ...####.......
    ##############""")
icon("object-select emblem-ok emblem-default", TICK)
icon("selection-mode", Art().frame(1, 1, 14, 14).put(TICK))
icon("process-stop", signed(CROSS, Art("""
    ....######....
    ...########...
    ..##########..
    .############.
    ##############
    ##############
    ##############
    ##############
    ##############
    ##############
    .############.
    ..##########..
    ...########...
    ....######....""")))
icon("action-unavailable", Art().ring(7.5, 7.5, 7.2, 5.3).put(Art("""
    ##......
    ###.....
    .###....
    ..###...
    ...###..
    ....###.
    .....###
    ......##""")))
icon("edit-cut", """
    ..#........#..
    ..##......##..
    ...#......#...
    ...##....##...
    ....##..##....
    .....####.....
    ......##......
    .....####.....
    ..####..####..
    .##..#..#..##.
    .#...#..#...#.
    .##.##..##.##.
    ..###....###..""")
icon("edit-copy", """
    ########......
    #......#......
    #.####.#......
    #......#......
    #.##.#########
    #....#.......#
    #.##.#.#####.#
    #....#.......#
    #.##.#.#####.#
    #....#.......#
    ######.#####.#
    .....#.......#
    .....#.#####.#
    .....#.......#
    .....#########""")
icon("edit-paste", """
    ....####......
    ####....####..
    ##.######.##..
    ##........##..
    ##........##..
    ##...#########
    ##...#.......#
    ##...#.#####.#
    ##...#.......#
    ##...#.#####.#
    ##...#.......#
    ##...#.#####.#
    ######.......#
    .....#########""")
icon("edit-delete", """
    ##.........#.
    ####......##.
    .####....##..
    ..####..##...
    ...#####.....
    ....####.....
    ....#####....
    ...##.####...
    ..##...####..
    .##.....####.
    ##.......####
    ##........##.""")
icon("edit-clear", """
    ....##########
    ...###########
    ..####.####.##
    .######.##.###
    ########..####
    ########..####
    .######.##.###
    ..####.####.##
    ...###########
    ....##########""")
undo = icon("edit-undo mail-reply-sender mail-replied", """
    ....#.........
    ...##.........
    ..##########..
    .############.
    ..###########.
    ...##......###
    ....#.......##
    ............##
    ...........###
    .........####.
    ....########..
    ....######....""")
icon("edit-redo", undo.flip())
icon("mail-reply-all", undo.put(Art("""
    ...#
    ..##
    .##.
    ##..
    .##.
    ..##
    ...#""", 0, 0), 0, 1, 1))
dashes = Art()
for _k in (1, 4, 7, 10, 13):
    dashes = dashes.box(_k, 1, 2, 1).box(_k, 14, 2, 1).box(1, _k, 1, 2).box(14, _k, 1, 2)
icon("edit-select-all", dashes.box(4, 4, 8, 8))
icon("edit-select", dashes.put(Art("""
    #......
    ##.....
    ###....
    ####...
    #####..
    ######.
    #######
    ####...
    ##.##..
    #..##..""", 5, 4), 0, 0, 1))
icon("document-edit", PENCIL)
icon("document-new", PAGE)
OPEN = Art("""
    .#####........
    #.....#.......
    #.....#####...
    #..........#..
    #..........#..
    #..###########
    #.###########.
    #.###########.
    ############..
    ############..
    ###########...
    ###########...""")
icon("document-open folder-open folder-visiting folder-drag-accept", OPEN)
icon("document-open-recent", CLOCK)
icon("document-save media-floppy", """
    #############.
    ###......#.###
    ###......#.###
    ###......#.###
    ###......#####
    ##############
    ##############
    ##############
    ###........###
    ###.######.###
    ###........###
    ###.######.###
    ###........###
    ##############""")
icon("document-save-as", low(Art("""
    #############.
    ###......#.###
    ###......#.###
    ###......#.###
    ###......#####
    ##############
    ##############
    ##############
    ###........###
    ###.######.###
    ###........###
    ###.######.###
    ###........###
    ##############""", 0, 0), SMALL_PENCIL))
icon("document-print printer printer-printing", PRINTER)
icon("document-print-preview", low(PAGE.moved(-1, 0), SMALL_LENS))
icon("document-page-setup", PAGE.box(5, 5, 7, 1, "o").box(5, 12, 7, 1, "o").box(5, 5, 1, 8, "o").box(11, 5, 1, 8, "o"))
icon("document-properties", PAGE.box(4, 4, 3, 1).box(4, 7, 2, 2).box(7, 7, 4, 1).box(4, 11, 2, 2).box(7, 11, 4, 1))
icon("document-send", low(PAGE.moved(-2, 0), SMALL_ARROW))
icon("document-revert", low(PAGE.moved(-1, 0), SMALL_ARROW.flip().moved(-10, 0)))
icon("send-to emblem-shared", """
    ........#.....
    ........##....
    ####....###...
    #...########..
    #..##########.
    #..##########.
    #..########...
    #..##...###...
    #..##...##....
    #.......#...#.
    #...........#.
    #...........#.
    #############.""")
icon("folder-new", FOLDER.put(SPARK, 11, 0, 1))
icon("tab-new", Art("""
    .######.......
    #......#......
    #......#......
    #......#######
    #............#
    #............#
    #............#
    #............#
    #............#
    ##############""").put(SPARK, 11, 0, 1))
icon("window-new", WINDOW.put(SPARK, 11, 0, 1))
icon("bookmark-new", low(Art().box(3, 1, 9, 14).cut(Art("""
    ....#....
    ...###...
    ..#####..
    .#######.""", 3, 11)), SMALL_PLUS))
icon("user-bookmarks", Art().box(4, 1, 9, 14).cut(Art("""
    ....#....
    ...###...
    ..#####..
    .#######.""", 4, 11)))
icon("starred emblem-favorite", STAR)
icon("star-new", low(STAR.moved(-1, -1), SMALL_PLUS))
hollow = icon("non-starred", """
    ......##......
    ......##......
    .....#..#.....
    .....#..#.....
    ######..######
    .#..........#.
    ..#........#..
    ...#......#...
    ...#......#...
    ..#...##...#..
    ..#.##..##.#..
    ..##......##..
    .#..........#.""")
icon("semi-starred", hollow.put(STAR.cut(Art().box(8, 0, 8, 16))))
icon("view-refresh emblem-synchronizing software-update-available", """
    ....######..#.
    ..##########..
    .###....####..
    .##....#####..
    ##............
    ##............
    ..............
    ............##
    ............##
    ..#####....##.
    ..####....###.
    ..##########..
    .#..######....""")
icon("system-software-install folder-download emblem-downloads", """
    .....####.....
    .....####.....
    .....####.....
    .....####.....
    ..##########..
    ...########...
    ....######....
    .....####.....
    ......##......
    ..............
    ##..........##
    ##..........##
    ##############
    ##############""")
icon("view-list", Art().box(1, 2, 2, 2).box(5, 2, 10, 2).box(1, 7, 2, 2).box(5, 7, 10, 2).box(1, 12, 2, 2).box(5, 12, 10, 2))
icon("view-list-bullet", Art().ring(2.5, 2.5, 1.6).ring(2.5, 7.5, 1.6).ring(2.5, 12.5, 1.6).box(6, 2, 9, 1).box(6, 7, 9, 1).box(6, 12, 9, 1))
icon("view-list-ordered", Art("""
    .#...........
    ##...########
    .#...........
    .............
    .............
    ##...........
    .#...########
    #............
    ##...........
    .............
    ##...........
    .#...########
    ##...........
    .#...........
    ##...........""", 1, 0))
icon("view-grid", Art().frame(2, 2, 5, 5).frame(9, 2, 5, 5).frame(2, 9, 5, 5).frame(9, 9, 5, 5).box(3, 3, 3, 3, "o").box(10, 3, 3, 3, "o").box(3, 10, 3, 3, "o").box(10, 10, 3, 3, "o"))
apps = Art()
for _x in (2, 7, 12):
    for _y in (2, 7, 12):
        apps = apps.box(_x - 1, _y - 1, 3, 3)
icon("view-app-grid", apps)
side = Art().frame(1, 2, 14, 12).box(1, 3, 14, 1)
icon("sidebar-show", side.box(2, 4, 4, 9).cut(Art().box(3, 5, 2, 1).box(3, 7, 2, 1).box(3, 9, 2, 1)))
icon("sidebar-show-right", side.box(10, 4, 4, 9).cut(Art().box(11, 5, 2, 1).box(11, 7, 2, 1).box(11, 9, 2, 1)))
CORNER = Art("""
    #####
    ####.
    ###..
    ####.
    #.###
    ...##""", 0, 0)
full = CORNER.moved(1, 1)
icon("view-fullscreen", full.put(full.flip()).put(full.over()).put(full.flip().over()))
back = Art("""
    ##....
    ###..#
    .###.#
    ..####
    ...###
    .#####""", 1, 1)
icon("view-restore", back.put(back.flip()).put(back.over()).put(back.flip().over()))
icon("view-dual", Art().frame(1, 2, 7, 12).frame(8, 2, 7, 12).box(3, 5, 3, 1).box(3, 7, 3, 1).box(3, 9, 3, 1).box(10, 5, 3, 1).box(10, 7, 3, 1).box(10, 9, 3, 1))
icon("view-paged", Art().frame(3, 1, 10, 14).box(5, 4, 6, 1).box(5, 6, 6, 1).box(5, 8, 6, 1).box(5, 10, 4, 1))
icon("view-continuous", Art().box(3, 0, 1, 6).box(12, 0, 1, 6).box(3, 5, 10, 1).box(5, 1, 6, 1).box(5, 3, 6, 1).box(3, 8, 10, 1).box(3, 8, 1, 8).box(12, 8, 1, 8).box(5, 10, 6, 1).box(5, 12, 6, 1).box(5, 14, 6, 1))
SORT = Art("""
    ..##..
    ..##..
    ..##..
    ..##..
    ..##..
    ..##..
    ..##..
    ..##..
    ######
    .####.
    ..##..""", 9, 3)
icon("view-sort-descending", SORT.box(1, 3, 8, 2).box(1, 7, 6, 2).box(1, 11, 4, 2).put(SORT, 0, 0, 1))
icon("view-sort-ascending", SORT.box(1, 3, 4, 2).box(1, 7, 6, 2).box(1, 11, 8, 2).put(SORT, 0, 0, 1))
icon("view-wrapped", Art().box(1, 2, 14, 2).box(1, 7, 13, 2).box(13, 7, 2, 6).box(1, 12, 4, 2).put(Art("""
    ..#...
    .##...
    ######
    ######
    .##...
    ..#...""", 7, 9)))
EYE = Art("""
    ....######....
    ..##......##..
    .#...####...#.
    #...##..##...#
    #...#..###...#
    #...######...#
    .#...####...#.
    ..##......##..
    ....######....""")
icon("view-reveal", EYE)
icon("view-conceal", EYE.put(SLASH.flip(), 0, 0, 1))
icon("view-pin", """
    ...######...
    ....####....
    ....####....
    ....####....
    ....####....
    ..########..
    .##########.
    .....##.....
    .....##.....
    .....##.....
    ......#.....
    ......#.....""")
icon("media-playback-start", """
    ##........
    ####......
    ######....
    ########..
    ##########
    ##########
    ########..
    ######....
    ####......
    ##........""", 4, 3)
icon("media-playback-pause", Art().box(3, 3, 4, 10).box(9, 3, 4, 10))
icon("media-playback-stop", Art().box(3, 3, 10, 10))
icon("media-record", Art().ring(7.5, 7.5, 5.3))
WEDGE = Art("""
    #.....
    ##....
    ###...
    ####..
    #####.
    ######
    ######
    #####.
    ####..
    ###...
    ##....
    #.....""", 0, 0)
fast = icon("media-seek-forward", WEDGE.moved(2, 2).put(WEDGE, 8, 2))
icon("media-seek-backward", fast.flip())
skip = icon("media-skip-forward", WEDGE.moved(1, 2).put(WEDGE, 7, 2).box(13, 2, 2, 12))
icon("media-skip-backward", skip.flip())
icon("media-eject", """
    .....##.....
    ....####....
    ...######...
    ..########..
    .##########.
    ############
    ............
    ############
    ############""")
REPEAT = Art("""
    .........#....
    .........##...
    .###########..
    ############..
    ##.......##...
    ##.......#....
    ##..........##
    ##..........##
    ....#.......##
    ...##.......##
    ..############
    ..###########.
    ...##.........
    ....#.........""")
icon("media-playlist-repeat", REPEAT)
icon("media-playlist-repeat-song", REPEAT.put(Art("""
    .#
    ##
    .#
    .#""", 7, 6)))
icon("media-playlist-shuffle", """
    ..........#...
    ..........##..
    ###....######.
    ####..#######.
    ...##.##..##..
    ....#.#...#...
    .....##.......
    .....##.......
    ....#.#...#...
    ...##.##..##..
    ####..#######.
    ###....######.
    ..........##..
    ..........#...""")
icon("media-playlist-consecutive", ARROW.moved(-1, 0).cut(Art().box(0, 0, 1, 16)).box(13, 3, 2, 10).cut(Art().box(1, 0, 2, 16)))
left = Art("""
    ....#.........
    ...##.........
    ..#######.....
    .#########....
    ..#########...
    ...##....##...
    ....#.....##..
    ..........##..
    .........##...""", 1, 0)
icon("object-rotate-left", left.put(Art().frame(2, 9, 8, 6)))
icon("object-rotate-right", left.put(Art().frame(2, 9, 8, 6)).flip())
FLIPS = Art().box(7, 1, 2, 2).box(7, 5, 2, 2).box(7, 9, 2, 2).box(7, 13, 2, 2)
flips = icon("object-flip-horizontal", FLIPS.put(Art("""
    ....#
    ...##
    ..###
    .####
    #####""", 1, 6)).put(Art("""
    #....
    ##...
    #.#..
    #..#.
    #####""", 10, 6)))
icon("object-flip-vertical", flips.turn())
LINES = {"left": (14, 9, 12, 7), "right": (14, 9, 12, 7), "center": (14, 8, 12, 6), "fill": (14, 14, 14, 14)}
for _how, _w in LINES.items():
    lines = Art()
    for _k, w in enumerate(_w):
        lines = lines.box(1 if _how in ("left", "fill") else 15 - w if _how == "right" else 8 - w // 2, 2 + _k * 3 + _k // 2, w, 2)
    icon(f"format-justify-{_how}", lines)
indent = Art().box(1, 2, 14, 2).box(7, 6, 8, 1).box(7, 9, 8, 1).box(1, 12, 14, 2)
icon("format-indent-more", indent.put(Art("""
    #..
    ##.
    ###
    ###
    ##.
    #..""", 2, 5)))
icon("format-indent-less", indent.put(Art("""
    ..#
    .##
    ###
    ###
    .##
    ..#""", 2, 5)))
icon("format-text-bold", """
    ########..
    .###..###.
    .###..###.
    .###..###.
    .#######..
    .#######..
    .###..###.
    .###...###
    .###...###
    .###..###.
    ########..""")
icon("format-text-italic", """
    ...#####
    .....##.
    .....##.
    ....##..
    ....##..
    ...##...
    ...##...
    ..##....
    ..##....
    .##.....
    #####...""")
icon("format-text-underline", """
    ####..####
    .##....##.
    .##....##.
    .##....##.
    .##....##.
    .##....##.
    .##....##.
    .###..###.
    ..######..
    ..........
    ##########
    ##########""")
icon("format-text-strikethrough", """
    ....#####...
    ...##...##..
    ...##.......
    ...###......
    ....#####...
    ############
    .......###..
    ........##..
    ...##...##..
    ....#####...""")
icon("insert-link", """
    ........#####.
    .......##...##
    ......##.....#
    .....##......#
    ....##..##..##
    ....#..##..##.
    .##...##..##..
    ##..##...##...
    #..##..#......
    ##.....##.....
    #.....##......
    #....##.......
    ##..##........
    .####.........""")
icon("insert-image image-x-generic emblem-photos folder-pictures", """
    ##############
    #............#
    #.........##.#
    #.........##.#
    #............#
    #...##.......#
    #..####..#...#
    #.######.##..#
    ##############
    ##############
    ##############""")
icon("insert-object", Art().box(1, 1, 8, 8).ring(10.5, 10.5, 4.6).put(Art().ring(10.5, 10.5, 4.6), 0, 0, 1))
icon("find-location", Art().ring(7.5, 7.5, 5.3, 3.6).ring(7.5, 7.5, 1.6).box(7, 0, 2, 4).box(7, 12, 2, 4).box(0, 7, 4, 2).box(12, 7, 4, 2))
icon("mark-location location-services-active", """
    ...######...
    ..########..
    .###....###.
    .##......##.
    .##......##.
    .##......##.
    .###....###.
    ..########..
    ...######...
    ....####....
    ....####....
    .....##.....
    .....##.....""")
icon("contact-new", low(PERSON.moved(-2, -1).cut(Art().box(-1, 0, 1, 16)), SMALL_PLUS))
icon("system-shutdown", Art().ring(7.5, 8.5, 6.6, 4.8, "#", lambda dx, dy: not (abs(dx) < 3 and dy < 0)).box(7, 1, 2, 8))
icon("system-reboot", Art().ring(7.5, 7.5, 6.8, 5, "#", lambda dx, dy: not (dx > 0 and -6 < dy < 0.4 and dx > 2)).put(Art("""
    #.....
    ##....
    .#####
    ..####
    ..####
    .#####""", 9, 1)))
icon("system-log-out application-exit", """
    #########.....
    #.......#.....
    #.......#.....
    #.........#...
    #.........##..
    #....########.
    #....#########
    #....########.
    #.........##..
    #.........#...
    #.......#.....
    #.......#.....
    #########.....""")
icon("system-lock-screen changes-prevent channel-secure", LOCK)
icon("changes-allow channel-insecure", LOCK.cut(Art().box(3, 4, 5, 3)))
icon("system-run", Art("""
    ##############
    #............#
    #.#..........#
    #.##.........#
    #.###........#
    #.##.........#
    #.#..####....#
    #............#
    #............#
    #............#
    ##############""").put(SMALL_GEAR, 9, 9, 1))
icon("system-switch-user", Art().put(SMALL_PERSON, 1, 1).put(SMALL_PERSON.dyed("o"), 8, 1).put(Art("""
    ..#......#..
    .##......##.
    ############
    ############
    .##......##.
    ..#......#..""", 2, 10)))
icon("color-select", """
    .........###..
    ........#####.
    .......######.
    ....#.#######.
    ....#######...
    .....#####....
    ....#.####....
    ...#...#.##...
    ..#...#.......
    .#...#........
    #...#.........
    #..#..........
    ###...........""")
icon("tools-check-spelling", Art("""
    .##..###...##.
    #..#.#..#.#..#
    ####.###..#...
    #..#.#..#.#..#
    #..#.###...##.""", 1, 1).put(TICK, 0, 4))
icon("call-start", """
    .###..........
    ####..........
    #####.........
    #####.........
    ####..........
    ###...........
    .###..........
    .####.........
    ..####..##....
    ...##########.
    ....##########
    ......########
    ........#####.""")
icon("call-stop", """
    ....######....
    ..##########..
    .############.
    ##############
    #####....#####
    ####......####
    .##........##.""")
icon("mail-send", """
    ............##
    ..........####
    ........####.#
    ......####..##
    ....####...##.
    ..####....###.
    ####.....#.#..
    .####...#..#..
    ...###.#..##..
    .....##...#...
    .....#.##.#...
    .....##.###...
    .....#...##...""")
icon("mail-message-new", ENVELOPE.put(SPARK, 11, 0, 1))
icon("address-book-new x-office-address-book", """
    .###########..
    .#.........#..
    .#...###...###
    ###..###...###
    ###..###...#..
    .#.........###
    ###.#####..###
    ###.#####..#..
    .#..#####..###
    ###........###
    ###........#..
    .#.........#..
    .###########..""")
icon("appointment-new", low(CALENDAR.moved(-1, -1), SMALL_PLUS))

# ---------- places ----------

context = "places"
icon("folder inode-directory emblem-folder", FOLDER)


def folder(names, piece, x, y):
    icon(names, FOLDER.cut(piece, x, y))


folder("folder-documents", Art("""
    #####
    #...#
    #####
    #...#
    #####
    #####""", 0, 0), 6, 7)
folder("folder-music", Art("""
    ..#####
    ..#...#
    ..#...#
    .##..##
    ###.###
    ##..##.""", 0, 0), 5, 7)
folder("folder-videos", Art("""
    #...
    ###.
    ####
    ####
    ###.
    #...""", 0, 0), 6, 7)
folder("folder-templates", Art("""
    #.##.#
    #....#
    ......
    #....#
    #....#
    #.##.#""", 0, 0), 5, 7)
folder("folder-publicshare", Art("""
    .##..##.
    .##..##.
    ........
    ########
    ########""", 0, 0), 4, 7)
icon("folder-remote", Art().put(FOLDER.cut(Art().box(0, 12, 16, 4)), 0, -1).box(7, 11, 2, 2).box(1, 13, 14, 2).cut(Art().box(5, 13, 1, 2).box(10, 13, 1, 2)))
icon("user-desktop", SCREEN.box(3, 4, 2, 2).box(3, 7, 2, 2).box(2, 9, 12, 1))
icon("user-trash", BIN)
icon("user-trash-full", BIN.cut(Art().box(0, 0, 16, 4)).put(Art("""
    ....##..##..
    ..##..##.##.
    .#.##..#..##
    ############""", 2, 0)))
icon("network-workgroup", Art().put(SMALL_SCREEN, 1, 1).put(SMALL_SCREEN, 7, 8, 1))
icon("network-server", Art().frame(4, 1, 8, 14).box(6, 3, 4, 1).box(6, 5, 4, 1).box(6, 7, 4, 1).box(6, 11, 2, 2))

# ---------- devices ----------

context = "devices"
icon("computer", Art("""
    .############.
    .#..........#.
    .#..........#.
    .#..........#.
    .#..........#.
    .#..........#.
    .############.
    ..............
    ##############
    #........###.#
    ##############""", 1, 2))
icon("video-display preferences-desktop-display video-single-display", SCREEN)
icon("video-joined-displays", Art().put(SMALL_SCREEN, 0, 4).put(SMALL_SCREEN, 8, 4))
icon("phone", PHONE)
icon("tablet", Art().frame(2, 1, 12, 14).box(2, 12, 12, 2).cut(Art().box(7, 12, 2, 1)))
icon("scanner", """
    ##............
    .###..........
    ...###........
    .....###......
    .......###....
    .........###..
    ##############
    #............#
    #.########.#.#
    #............#
    ##############""")
icon("camera-photo", CAMERA)
VIDEO = Art("""
    #########.....
    #########....#
    #########..###
    ##############
    ##############
    ##############
    #########..###
    #########....#
    #########.....""")
icon("camera-video", VIDEO)
icon("camera-disabled", VIDEO.put(SLASH, 0, 0, 1))
icon("camera-web", Art().ring(7.5, 5.5, 5.4, 3.7).ring(7.5, 5.5, 2).box(6, 11, 4, 1).box(3, 12, 10, 2))
icon("input-keyboard preferences-desktop-keyboard", """
    ##############
    #............#
    #.#.#.#.#.##.#
    #............#
    #.##.#.#.#.#.#
    #............#
    #.#.######.#.#
    #............#
    ##############""")
icon("input-mouse", """
    ....####....
    ..##.##.##..
    .#...##...#.
    #....##....#
    #....##....#
    #....##....#
    ############
    #..........#
    #..........#
    #..........#
    #..........#
    #..........#
    .#........#.
    ..########..""")
icon("input-touchpad", Art().frame(1, 2, 14, 12).box(1, 10, 14, 1).box(7, 10, 2, 4))
icon("input-tablet", Art().frame(1, 3, 12, 11).put(SMALL_PENCIL, 9, 0, 1))
icon("input-gaming applications-games", """
    ..###....###..
    .############.
    .############.
    ###.#######.##
    ##...####.#.##
    ###.#######.##
    ##############
    ##############
    ####......####
    ###........###
    .#..........#.""")
icon("drive-harddisk drive-harddisk-system drive-harddisk-solidstate", DRIVE)
icon("drive-removable-media drive-harddisk-usb", DRIVE.moved(0, 2).put(Art("""
    ....##....
    ...####...
    ..######..""", 3, 1)))
icon("drive-multidisk", Art("""
    ##############
    #............#
    #.######..##.#
    #............#
    ##############
    #............#
    #.######..##.#
    #............#
    ##############
    #............#
    #.######..##.#
    #............#
    ##############"""))
CD = Art().ring(7.5, 7.5, 7.4, 6).ring(7.5, 7.5, 2.9, 1.7)
CD = CD.ring(7.5, 7.5, 5.9, 2.9, "o", lambda dx, dy: dx * dy < 0 and abs(abs(dx) - abs(dy)) < 2.5)
icon("media-optical media-optical-cd media-optical-cd-audio media-optical-dvd media-optical-bd", CD)
icon("drive-optical", Art().put(CD.cut(Art().box(0, 8, 16, 8))).put(Art().frame(1, 9, 14, 6).box(3, 11, 6, 1).box(11, 11, 2, 1)))
icon("media-removable", """
    ...######...
    ...#.##.#...
    ...#....#...
    ...######...
    ..########..
    ..########..
    ..########..
    ..########..
    ..########..
    ..########..
    ..########..
    ..########..
    ...######...""")
icon("media-flash", """
    ########..
    #.#.#.#.#.
    #.#.#.#.##
    #........#
    #........#
    #.######.#
    #.#....#.#
    #.#....#.#
    #.######.#
    #........#
    #........#
    ##########""")
icon("audio-card", """
    #.............
    #############.
    #............#
    #.####..#.#..#
    #.####..#.#..#
    #.####.......#
    #............#
    #############.
    #..#.#.#.#....
    #..#.#.#.#....""")
icon("audio-speakers", Art().frame(3, 1, 10, 14).ring(7.5, 10.5, 3.2, 1.8).ring(7.5, 10.5, 1).box(6, 3, 4, 2))
PHONES = Art("""
    ....######....
    ..####..####..
    .##........##.
    .#..........#.
    ##..........##
    #............#
    #............#
    ###........###
    ####......####
    ####......####
    ####......####
    ####......####
    .##........##.""")
icon("audio-headphones", PHONES)
icon("audio-headset", PHONES.moved(0, -1).box(13, 14, 1, 1).box(8, 14, 5, 1))
icon("audio-input-microphone", MIC)
icon("microphone-disabled", MIC.put(SLASH, 0, 0, 1))
icon("printer-network", low(PRINTER.moved(-1, -1), Art("""
    ...##...
    ########
    ...##...""", 0, 0)))
icon("modem", Art().frame(1, 9, 14, 5).box(3, 11, 2, 1).box(6, 11, 2, 1).box(9, 11, 4, 1).box(12, 2, 1, 7).box(3, 5, 1, 4))
icon("multimedia-player", Art().frame(4, 1, 8, 14).box(5, 2, 6, 5, "o").ring(7.5, 10.5, 2.3, 0.9))

# ---------- kinds of file ----------

context = "mimetypes"
icon("text-x-generic x-office-document emblem-documents", PAGE.box(4, 4, 3, 1).box(4, 6, 7, 1).box(4, 8, 7, 1).box(4, 10, 7, 1).box(4, 12, 4, 1))
icon("audio-x-generic emblem-music", NOTE)
FILM = Art("""
    ##############
    #.##.##.##.#.#
    ##############
    #............#
    #....#.......#
    #....###.....#
    #....####....#
    #....###.....#
    #....#.......#
    #............#
    ##############
    #.##.##.##.#.#
    ##############""")
icon("video-x-generic emblem-videos", FILM)
icon("package-x-generic", """
    ..##########..
    .#....##....#.
    #.....##.....#
    ##############
    #.....##.....#
    #.....##.....#
    #............#
    #............#
    #............#
    #............#
    ##############""")
icon("font-x-generic font-select preferences-desktop-font", """
    .....##.......
    .....##.......
    ....####......
    ....#.##......
    ...##..#......
    ...#...##.....
    ..########.###
    ..#.....#.#..#
    .##.....##.###
    .#......##...#
    ###....####.##""")
icon("application-x-executable", WINDOW.cut(Art().box(11, 3, 2, 1)).put(SMALL_GEAR, 4, 6))
icon("application-x-addon", """
    .....##.......
    ....####......
    ....####......
    .....##.......
    ###########...
    ###########...
    ##############
    ##############
    ###########...
    ####..#####...
    ###....####...
    ####..#####...
    ####..#####...""")
icon("x-office-calendar appointment-soon", CALENDAR)
icon("x-office-spreadsheet", Art().frame(1, 2, 14, 12).box(1, 2, 14, 3).box(1, 7, 14, 1).box(1, 10, 14, 1).box(5, 2, 1, 12).box(10, 2, 1, 12))
icon("x-office-presentation", Art().box(1, 1, 14, 2).frame(2, 2, 12, 9).box(5, 7, 1, 2).box(7, 5, 2, 4).box(10, 4, 1, 5).box(7, 11, 2, 2).box(5, 13, 2, 2).box(9, 13, 2, 2))
icon("x-office-drawing", Art().frame(1, 1, 9, 9).put(Art().ring(9.5, 9.5, 5.4, 4), 0, 0, 0))

# ---------- programs and settings ----------

context = "apps"
icon("preferences-system emblem-system applications-system", GEAR)
icon("preferences-other", Art().box(3, 1, 2, 14).box(7, 1, 2, 14).box(11, 1, 2, 14).put(Art().box(2, 9, 4, 3), 0, 0, 1).put(Art().box(6, 3, 4, 3), 0, 0, 1).put(Art().box(10, 7, 4, 3), 0, 0, 1))
icon("accessories-calculator", Art().frame(2, 1, 12, 14).box(4, 3, 8, 3).box(4, 8, 2, 1).box(7, 8, 2, 1).box(10, 8, 2, 1).box(4, 10, 2, 1).box(7, 10, 2, 1).box(10, 10, 2, 1).box(4, 12, 2, 1).box(7, 12, 2, 1).box(10, 12, 2, 1))
icon("accessories-text-editor text-editor", low(PAGE.moved(-2, 0).box(2, 4, 3, 1).box(2, 6, 7, 1).box(2, 8, 5, 1), SMALL_PENCIL))
icon("utilities-terminal", WINDOW.put(Art("""
    #....
    .#...
    ..#..
    .#...
    #..##""", 3, 7)))
GLOBE = Art().ring(7.5, 7.5, 7.4, 6).box(7, 1, 2, 14).box(1, 7, 14, 2).ring(7.5, 7.5, 7, 0, "#", lambda dx, dy: 3 <= abs(dx) - (0 if abs(dy) < 4 else -1.0) < 4)
icon("web-browser preferences-system-network", GLOBE)
icon("system-file-manager", Art().frame(1, 2, 14, 12).box(1, 2, 14, 3).box(6, 5, 1, 9).box(3, 7, 2, 1).box(3, 9, 2, 1).box(3, 11, 2, 1).box(8, 7, 2, 2).box(11, 7, 2, 2).box(8, 10, 2, 2).box(11, 10, 2, 2))
icon("system-users", Art().put(SMALL_PERSON, 0, 1).put(SMALL_PERSON, 9, 1).put(Art("""
    ..####..
    ..####..
    ..####..
    ........
    .######.
    ########
    ########
    ########""", 4, 7), 0, 0, 1))
QUESTION = Art("""
    .####.
    ##..##
    ....##
    ...##.
    ..##..
    ..##..
    ......
    ..##..
    ..##..""")
icon("help-browser system-help help-contents help-faq", """
    ...######...
    .##########.
    .###....###.
    ###......###
    ###......###
    ........###.
    .......###..
    .....####...
    .....###....
    .....###....
    ............
    .....###....
    .....###....
    .....###....""")
icon("preferences-desktop-wallpaper", SCREEN.put(Art("""
    .........##.
    ..#......##.
    .###..#.....
    #####.##....
    ############""", 2, 5)))
icon("preferences-desktop-screensaver", SCREEN.put(Art("""
    ..##..
    .##...
    ###...
    ###..#
    .#####
    ..###.""", 5, 3)))
icon("preferences-desktop-accessibility", """
    .....##.....
    ....####....
    .....##.....
    ............
    ############
    ############
    ....####....
    ....####....
    ....####....
    ...######...
    ...##..##...
    ..##....##..
    ..##....##..
    .##......##.""")
icon("preferences-desktop-locale", Art().box(2, 1, 2, 14).put(Art("""
    .####....###
    ############
    ############
    ############
    ############
    ############
    ###.....###.""", 3, 2)))
icon("preferences-system-time alarm", """
    .##......##.
    ##.######.##
    #.##....##.#
    .#...##...#.
    ##...##...##
    #....##....#
    #....##....#
    #....#####.#
    #..........#
    ##........##
    .#........#.
    .##......##.
    ..########..
    .##......##.""")

# ---------- how things are ----------

context = "status"
icon("dialog-error", signed(CROSS))
icon("dialog-warning emblem-important software-update-urgent", signed(BANG.moved(0, 2), Art("""
    ......##......
    ......##......
    .....####.....
    .....####.....
    ....######....
    ....######....
    ...########...
    ...########...
    ..##########..
    ..##########..
    .############.
    .############.
    ##############
    ##############""")))
icon("dialog-information help-about", signed(Art("""
    .##.
    .##.
    ....
    ###.
    .##.
    .##.
    .##.
    .##.
    ####""")))
icon("dialog-question", signed(QUESTION))
icon("dialog-password", """
    ..####........
    .######.......
    ##....##......
    ##.....#######
    ##.....#######
    ##....##.##.##
    .######..##.##
    ..####........""")
icon("security-high", signed(TICK, SHIELD))
icon("security-medium", SHIELD.cut(Art().box(9, 3, 4, 9).cut(Art().box(9, 11, 4, 1)).box(9, 11, 1, 1)))
icon("security-low", signed(CROSS.moved(0, -1), SHIELD))
icon("avatar-default user-info", PERSON)
wheel = Art()   # (GTK turns it round and round)
for _k, (_x, _y) in enumerate(((7, 0), (12, 2), (14, 7), (12, 12), (7, 14), (2, 12), (0, 7), (2, 2))):
    wheel = wheel.box(_x, _y, 2, 2, "o" if 1 <= _k <= 4 else "#")
icon("process-working", wheel)
icon("image-missing image-loading", PAGE.put(Art("""
    #...#
    .#.#.
    ..#..
    .#.#.
    #...#""", 5, 6)))
icon("computer-fail", SCREEN.put(SMALL_CROSS, 5, 5))
icon("mail-unread", ENVELOPE)
icon("mail-read", """
    ......##......
    ....##..##....
    ..##......##..
    ##..........##
    #.##......##.#
    #...##..##...#
    #.....##.....#
    #............#
    #............#
    #............#
    #............#
    ##############""")
icon("mail-attachment", """
    ....####..
    ...##..##.
    ..##....##
    ..#.....##
    .##.##..##
    .#..##..##
    .#.##..##.
    ##.##..##.
    ##.##..#..
    ##.##.##..
    ##.####...
    ##....##..
    .##..##...
    ..####....""")

wave = []
for _k, _r in enumerate((3.2, 5.7, 8.2)):
    wave.append(Art().ring(6.5, 7.5, _r, _r - 1.3, "#", lambda dx, dy: dx > 1 and abs(dy) <= dx * 1.05 + 0.3))
for _name, _n in (("low", 1), ("medium", 2), ("high", 3)):
    a = SPEAKER
    for _w in range(3):
        a = a.put(wave[_w] if _w < _n else wave[_w].dyed("o"))
    icon(f"audio-volume-{_name}" + (" multimedia-volume-control" if _n == 3 else ""), a)
icon("audio-volume-overamplified", SPEAKER.put(wave[0]).put(wave[1]).put(wave[2].dyed("!")))
icon("audio-volume-muted", SPEAKER.put(Art("""
    #.....#
    ##...##
    .##.##.
    ..###..
    .##.##.
    ##...##
    #.....#""", 8, 4)))
for _name, _n in (("muted", 0), ("low", 3), ("medium", 6), ("high", 9)):
    a = MIC.put(Art("""
        .####.
        ######
        ######
        ######
        ######
        ######
        ######
        .####.""", 5, 1).dyed("o"))
    icon(f"microphone-sensitivity-{_name}", a.put(MIC.cut(Art().box(5, 0, 6, 9 - _n)).cut(Art().box(0, 9, 16, 7))) if _n else a)


def battery(level, kind="#", charging=False):
    a = Art().frame(0, 4, 14, 8, kind).box(14, 6, 1, 4, kind)
    if level:
        a = a.box(2, 6, level, 4, kind)
    return a.put(BOLT.dyed("="), 4, 4, 1) if charging else a


for _k in range(11):
    _kind = "!" if _k < 1 else "*" if _k < 2 else "#"
    icon(f"battery-level-{_k * 10}", battery(_k, _kind))
    icon(f"battery-level-{_k * 10}-charg" + ("ed" if _k == 10 else "ing"), battery(_k, "#", True))
for _name, _n, _kind in (("empty", 0, "!"), ("caution", 2, "!"), ("low", 3, "*"), ("good", 7, "#"), ("full", 10, "#")):
    icon(f"battery-{_name}" + (" battery" if _n == 10 else ""), battery(_n, _kind))
    icon(f"battery-{_name}-charging" + (" battery-full-charged" if _n == 10 else ""), battery(_n, "#", True))
icon("battery-missing", battery(0).put(SMALL_CROSS, 4, 5))
icon("ac-adapter", """
    ...##..##...
    ...##..##...
    ...##..##...
    .##########.
    .##########.
    .##########.
    .##########.
    ..########..
    ...######...
    ....####....
    .....##.....
    .....##.....
    .....##.....""")
SUN = Art().ring(7.5, 7.5, 3.9).box(7, 0, 2, 3).box(7, 13, 2, 3).box(0, 7, 3, 2).box(13, 7, 3, 2)
for _x, _y in ((2, 2), (12, 2), (2, 12), (12, 12)):
    SUN = SUN.box(_x, _y, 2, 2)
icon("display-brightness", SUN)
MOON = Art().ring(7.5, 7.5, 7.2).cut(Art().ring(10.5, 5.5, 5.8))
icon("night-light", MOON)
icon("night-light-disabled", MOON.put(SLASH, 0, 0, 1))
icon("airplane-mode", """
    ......##......
    ......##......
    ......##......
    ......##......
    .....####.....
    ...########...
    .############.
    ##############
    ##....##....##
    ......##......
    ......##......
    .....####.....
    ....######....
    ....######....""")
BLUE = Art("""
    ....##....
    ....###...
    ....#.##..
    #...#..##.
    ##..#.##..
    .##.###...
    ..####....
    ..####....
    .##.###...
    ##..#.##..
    #...#..##.
    ....#.##..
    ....###...
    ....##....""")
icon("bluetooth bluetooth-active", BLUE)
icon("bluetooth-disabled bluetooth-hardware-disabled", BLUE.dyed("o").put(SLASH, 0, 0, 1))
icon("bluetooth-disconnected", BLUE.dyed("o"))
icon("bluetooth-acquiring", BLUE.moved(-2, 0).box(11, 13, 1, 2).box(13, 13, 1, 2).box(15, 13, 1, 2))
CABLE = Art("""
    ##############
    #............#
    #.#.#.#.#.#..#
    #.#.#.#.#.#..#
    #.#.#.#.#.#..#
    #............#
    #............#
    ###........###
    ..#........#..
    ..####..####..
    .....#..#.....
    .....####.....""")
icon("network-wired network-idle network-transmit-receive", CABLE)
icon("network-wired-disconnected network-offline", CABLE.dyed("o").put(Art("""
    #.....#
    ##...##
    .##.##.
    ..###..
    .##.##.
    ##...##
    #.....#""", 9, 9), 0, 0, 1))
icon("network-error network-wired-no-route network-no-route", CABLE.put(BANG.dyed("*"), 6, 4, 1))
icon("network-wired-acquiring", CABLE.dyed("o").box(3, 14, 2, 2).box(7, 14, 2, 2).box(11, 14, 2, 2))
icon("network-transmit", ARROW.turn().over())
icon("network-receive", ARROW.turn())
icon("network-vpn", CABLE.put(SMALL_LOCK, 11, 10, 1))
bands = [Art().ring(7.5, 12.5, r, r - 1.6 if r > 2 else 0, "#", lambda dx, dy: dy <= 0.6 and abs(dx) <= -dy + 0.6 or dx * dx + dy * dy < 4) for r in (1.6, 4.9, 8.1, 11.3)]


def signal(n, kind="#"):
    a = Art()
    for i, b in enumerate(bands):
        a = a.put(b.dyed(kind if i < n else "o"))
    return a


for _n, _name in enumerate(("none", "weak", "ok", "good", "excellent")):
    icon(f"network-wireless-signal-{_name}" + (" network-wireless network-wireless-connected" if _n == 4 else ""), signal(_n))
icon("network-wireless-offline", signal(0).put(Art("""
    #.....#
    ##...##
    .##.##.
    ..###..
    .##.##.
    ##...##
    #.....#""", 9, 9), 0, 0, 1))
icon("network-wireless-disabled network-wireless-hardware-disabled", signal(4).dyed("o").put(SLASH, 0, 0, 1))
icon("network-wireless-no-route", signal(4).put(BANG.dyed("*"), 6, 4, 1))
icon("network-wireless-acquiring", signal(2))
icon("network-wireless-encrypted", signal(4).put(SMALL_LOCK, 11, 10, 1))
icon("network-wireless-hotspot", Art().ring(7.5, 5.5, 1.6).ring(7.5, 5.5, 4.6, 3.3, "#", lambda dx, dy: abs(dx) > abs(dy)).ring(7.5, 5.5, 7.8, 6.5, "#", lambda dx, dy: abs(dx) > abs(dy)).box(7, 7, 2, 8).box(5, 14, 6, 1))
for _n, _name in enumerate(("none", "weak", "ok", "good", "excellent")):
    a = Art()
    for _k in range(4):
        a = a.box(1 + _k * 4, 11 - _k * 3, 3, 4 + _k * 3 - 1, "#" if _k < _n else "o")
    icon(f"network-cellular-signal-{_name}" + (" network-cellular network-cellular-connected" if _n == 4 else ""), a)
BELL = Art("""
    ......##......
    ....######....
    ...########...
    ...########...
    ...########...
    ...########...
    ...########...
    ..##########..
    .############.
    ##############
    ..............
    .....####.....
    ......##......""")
icon("preferences-system-notifications", BELL)
icon("notifications-disabled", BELL.put(SLASH, 0, 0, 1))
icon("user-available", Art().ring(7.5, 7.5, 5.3, 0, "="))
icon("user-busy", Art().ring(7.5, 7.5, 5.3, 0, "!").cut(Art().box(4, 7, 8, 2)))
icon("user-away user-idle", CLOCK.dyed("*"))
icon("user-offline user-invisible", Art().ring(7.5, 7.5, 5.3, 3.8))
icon("media-view-subtitles", Art().frame(1, 3, 14, 10).box(3, 8, 3, 1).box(7, 8, 6, 1).box(3, 10, 6, 1).box(10, 10, 3, 1))
icon("printer-error", low(PRINTER.moved(-1, -1), SMALL_CROSS.dyed("!")))
icon("printer-warning", PRINTER.moved(-1, -1).put(BANG.dyed("*"), 6, 4, 1))
icon("screen-shared", SCREEN.put(SMALL_ARROW, 5, 4))
# those that go the other way where one reads from right to left, as Adwaita's do (its would be taken for ours otherwise)
MIRRORED = """application-exit audio-speakers audio-volume-high audio-volume-low audio-volume-medium audio-volume-muted
    audio-volume-overamplified document-revert edit-clear edit-redo edit-undo format-indent-less format-indent-more go-first go-jump go-last go-next
    go-previous mail-forward mail-replied mail-reply-all mail-reply-sender media-seek-backward media-seek-forward media-skip-backward
    media-skip-forward network-receive network-transmit network-cellular-signal-excellent network-cellular-signal-good network-cellular-signal-none network-cellular-signal-ok
    network-cellular-signal-weak pan-end pan-start security-medium semi-starred sidebar-show sidebar-show-right system-log-out system-switch-user
    view-list view-list-bullet view-list-ordered view-paged view-sort-ascending view-sort-descending view-wrapped""".split()


def pictures(folder):
    """a folder's: name -> its SVG, or the name of the one it's a link to"""
    out = {}
    for name, art in ICONS[folder].items():
        first = art if isinstance(art, str) else name
        out[name + "-symbolic"] = first + "-symbolic" if first != name else art.svg()
        if name in MIRRORED:
            out[name + "-symbolic-rtl"] = ICONS[folder][first].flip().svg()
    return out
