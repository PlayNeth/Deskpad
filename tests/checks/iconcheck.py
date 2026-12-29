#!/usr/bin/env python3
"""The icon names the code asks for, checked against Deskpad's icon theme: a name it hasn't is drawn as a stand-in
(or as whatever another installed theme has), which nobody notices until it's on someone else's machine.
Names are the string literals shaped like icon names ("folder", "text-x-generic", "dialog-warning") on lines that
speak of icons, and those in tables of them; names the programs make themselves (icons_register, "#..."), and
those deliberately looked for in other themes (ALLOW below: the programs Deskpad offers to open things with), are
left out. One line per name missing, with where it's asked for; nothing (exit 0) when all are there. And the classic
icons against the others: each picture is in both sets, at every size the classic ones have (one that's missing there is
taken from the other set, and stands out beside its neighbours). And the programs: one whose windows never say their icon
has Deskpad's own logo on the taskbar. And the small ones of one colour, that newer GTK programs
ask for: those in the folder are those symbolic.py draws, in both sets, of what GTK can colour, and no picture
has the name of one. And none of the modern ones is cut off at its edge (with python-cairocffi).
And the Control Panel's items, each in one of its categories.
  iconcheck.py [REPO]"""
import os, re, sys
import xml.etree.ElementTree as ET

repo = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
theme = os.path.join(repo, "theme/icons/deskpad")
have = set()
for root, _, files in os.walk(theme):
    for f in files:
        if f.endswith(".png"):   # (all that icons.c reads)
            have.add(f.rsplit(".", 1)[0])
# (the names icons.c falls back on when the theme hasn't one: its own drawings)
ALLOW = set()
allow_file = os.path.join(os.path.dirname(os.path.abspath(__file__)), "iconcheck.allow")
if os.path.exists(allow_file):
    ALLOW = {l.split("#")[0].strip() for l in open(allow_file) if l.split("#")[0].strip()}

NAME = re.compile(r'"([a-z][a-z0-9]*(?:[-.+][a-z0-9+]+)+)"')
ICONY = re.compile(r"icon|Icon|ICON")
made = set()
asked = {}
for root, _, files in os.walk(repo):
    if os.path.relpath(root, repo).split(os.sep)[0] in (".git", "theme", "tests"):   # (the tests' own programs aren't Deskpad's)
        continue
    for f in files:
        if not f.endswith(".c"):
            continue
        p = os.path.join(root, f)
        src = open(p, encoding="utf-8", errors="replace").read()
        for m in re.finditer(r'icons_register\("([^"]+)"', src):
            made.add(m.group(1))
        in_table = 0
        for no, line in enumerate(src.split("\n"), 1):
            # (a table of icons: from a line that names one to the table's end)
            if re.search(r"icons?\s*(\[\])?\s*=\s*\{|icon[s_a-z]*\[\]\s*=", line):
                in_table = 1
            if not (ICONY.search(line) or in_table):
                continue
            if line.lstrip().startswith(("/*", "*", "//")):
                continue
            for m in NAME.finditer(line):
                n = m.group(1)
                if re.match(r"\s*\.name = ", line) and n.startswith("deskpad-"):   # (a tray icon's window's name, no picture's)
                    continue
                if n.endswith((".desktop", ".png", ".svg", ".conf", ".so", ".txt", ".theme")) or "." in n and not n.startswith("application-vnd"):
                    continue
                asked.setdefault(n, f"{os.path.relpath(p, repo)}:{no}")
            if in_table and "};" in line:
                in_table = 0

missing = sorted(n for n in asked if n.removesuffix("-symbolic") not in have and n not in made and n not in ALLOW)
for n in missing:
    print(f"{n}: not in Deskpad's icons ({asked[n]})")
classic = os.path.join(repo, "theme/icons/deskpad-classic")
lacking = {}
for size in sorted((d for d in os.listdir(classic) if d[0].isdigit()), key=lambda d: int(d.split("x")[0])):
    for ctx in os.listdir(os.path.join(theme, size)):
        there = os.path.join(classic, size, ctx)
        for f in set(os.listdir(os.path.join(theme, size, ctx))) - set(os.listdir(there) if os.path.isdir(there) else ()):
            lacking.setdefault(f.rsplit(".", 1)[0], []).append(size)
for n in sorted(lacking):
    print(f"{n}: no classic icon ({', '.join(lacking[n])})")
# (these have no window on the taskbar: the lock and login screens, notifications)
plain = []
for top in ("apps", "daemons"):
    for d in sorted(os.listdir(os.path.join(repo, top))):
        where = os.path.join(repo, top, d)
        text = "".join(open(os.path.join(where, f), encoding="utf-8").read() for f in os.listdir(where) if f.endswith(".c")) if os.path.isdir(where) else ""
        if "ui_set_class(" in text and "ui_window(" in text and "ui_window_icon_named(" not in text and "traypop_open(" not in text and d not in ("greeter", "lock", "notify"):
            plain.append(f"{top}/{d}")
for d in plain:
    print(f"{d}: its windows have no icon")

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(repo, "theme/icons"))
import symbolic
wrong = [f"{n}: a picture by the name of a small icon of one colour" for n in sorted(have) if n.endswith("-symbolic")]
kinds = {"error", "warning", "success", None}
for set_ in (theme, classic):
    here, small = os.path.basename(set_), os.path.join(set_, "symbolic")
    index = open(os.path.join(set_, "index.theme")).read()
    listed = re.search(r"^Directories=(.*)", index, re.M).group(1).split(",")
    wrong += [f"{here}: {d} isn't there, or index.theme doesn't say what's in it" for d in listed if not os.path.isdir(os.path.join(set_, d)) or f"[{d}]" not in index]
    there = {(ctx, f) for ctx in (os.listdir(small) if os.path.isdir(small) else ()) for f in os.listdir(os.path.join(small, ctx))}
    drawn = {(ctx, n + ".svg"): svg for ctx in symbolic.ICONS for n, svg in symbolic.pictures(ctx).items()}
    wrong += [f"{here}: {'/'.join(p)} is only in {'symbolic.py' if p in drawn else 'the folder'} (make-icons.py wasn't run)" for p in sorted(there ^ set(drawn))]
    wrong += [f"{here}: symbolic/{ctx} isn't in index.theme" for ctx in sorted({c for c, _ in there}) if f"symbolic/{ctx}" not in listed]
    for ctx, f in sorted(there & set(drawn)):
        path = os.path.join(small, ctx, f)
        if not os.path.exists(path):
            wrong.append(f"{here}: {ctx}/{f} is a link to nothing")
            continue
        text, svg = open(path).read(), drawn[ctx, f]
        if text != (svg if svg.startswith("<") else drawn[ctx, svg + ".svg"]):
            wrong.append(f"{here}: {ctx}/{f} isn't as symbolic.py draws it (make-icons.py wasn't run)")
        root = ET.fromstring(text)
        shapes = list(root)
        if root.get("viewBox") != "0 0 16 16" or not shapes or any(e.tag != "{http://www.w3.org/2000/svg}path" or e.get("class") not in kinds for e in shapes):
            wrong.append(f"{here}: {ctx}/{f} has what GTK can't colour, or nothing")
for n in symbolic.MIRRORED:
    if not any(n in v for v in symbolic.ICONS.values()):
        wrong.append(f"{n}: turned for who reads from right to left, but not drawn")
try:   # (the larger ones: what they're drawn with is only needed to make them)
    import smooth
except ImportError:
    smooth = None
if smooth:
    for fn in dict.fromkeys(smooth.PICTURES.values()):
        n = next(n for n, f in smooth.PICTURES.items() if f is fn)
        cut = [s for s in (16, 20, 22, 24, 32, 48, 64, 96, 128) if smooth.cut_off(n, s)]
        if cut:
            wrong.append(f"{n}: cut off at the picture's edge, at {', '.join(map(str, cut))} pixels")
# the Control Panel's categories: every item in one, and in no other
cpl = open(os.path.join(repo, "apps/cpl/main.c")).read()
cats = re.search(r"static Category cats\[\] = \{(.*?)\n\};", cpl, re.S)[1]
placed = [i for ids in re.findall(r'^\t\{N_\("[^"]*"\), "[^"]*", "([^"]*)"', cats, re.M) for i in ids.split()]
applets = re.findall(r'X\(N_\("[^"]*"\), "([^"]*)"', open(os.path.join(repo, "common/applets.h")).read())
wrong += [f"Control Panel: {i} is in {placed.count(i)} categories, not one" for i in sorted({*applets, *placed}) if placed.count(i) != 1]
for w in wrong:
    print(w)
sys.exit(1 if missing or lacking or plain or wrong else 0)
