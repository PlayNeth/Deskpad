#!/usr/bin/env python3
"""The icon names the code asks for, checked against Deskpad's icon theme: a name it hasn't is drawn as a stand-in
(or as whatever another installed theme has), which nobody notices until it's on someone else's machine.
Names are the string literals shaped like icon names ("folder", "text-x-generic", "dialog-warning") on lines that
speak of icons, and those in tables of them; names the programs make themselves (icons_register, "#..."), and
those deliberately looked for in other themes (ALLOW below: the programs Deskpad offers to open things with), are
left out. One line per name missing, with where it's asked for; nothing (exit 0) when all are there. And the classic
icons against the others: each picture is in both sets, at every size the classic ones have (one that's missing there is
taken from the other set, and stands out beside its neighbours). And the programs: one whose windows never say their icon
has Deskpad's own logo on the taskbar.
  iconcheck.py [REPO]"""
import os, re, sys

repo = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
theme = os.path.join(repo, "theme/icons/deskpad")
have = set()
for root, _, files in os.walk(theme):
    for f in files:
        if f.endswith((".png", ".svg")):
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

missing = sorted(n for n in asked if n not in have and n not in made and n not in ALLOW)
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
        if "ui_set_class(" in text and "ui_window(" in text and "ui_window_icon_named(" not in text and d not in ("greeter", "lock", "notify"):
            plain.append(f"{top}/{d}")
for d in plain:
    print(f"{d}: its windows have no icon")
sys.exit(1 if missing or lacking or plain else 0)
