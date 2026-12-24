#!/usr/bin/env python3
"""Help's topics (help/*.txt), as deskpad-help reads them:
  - every language has English's books and topics, in its order, each topic with the same marked lines (headings, items,
    steps, links, commands, tables' rows)
  - a link goes to a topic there is, and so do the topics the programs open (ui_help(), and common/ui_menu.c's table)
  - a table's row has its two parts; a key English says does what a menu does (Ctrl+S: Save) has that menu's name and
    its shortcut in each language, as po/ has them
Prints one line per problem; nothing (exit 0) when all is well.
  helpcheck.py [SOURCE]"""
import ast, glob, os, re, sys

root = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
bad = 0


def say(*a):
    global bad
    bad = 1
    print(*a)


def topics(path):
    """[(id, book's number, title, [lines])]"""
    out, book = [], 0
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        if line.startswith("= "):
            book += 1
        elif line.startswith("@ "):
            part = [p.strip() for p in line[2:].split("|")]
            if len(part) != 3 or not all(part):
                say(f"{path}: not id | title | words: {line}")
            out.append((part[0], book, part[1] if len(part) > 1 else "", []))
        elif out and line:
            out[-1][3].append(line)
    return out


def mark(line):
    return line[0] if re.match(r"[-#>!+] ", line) else "1" if re.match(r"\d+\. ", line) else ""


def words(path):
    """a .po file's translations"""
    out, cur, field = {}, {}, None
    for line in open(path, encoding="utf-8"):
        m = re.match(r'(msgid|msgstr) (".*")$', line)
        if m:
            field = m.group(1)
            if field == "msgid":
                cur = {"msgid": ""}
            cur[field] = ast.literal_eval(m.group(2))
        elif line.startswith('"') and field:
            cur[field] += ast.literal_eval(line)
        elif not line.strip():
            field = None
        if cur.get("msgstr"):
            out[cur["msgid"]] = cur["msgstr"]
    return out


def name(label):
    return re.sub(r"(\.\.\.|…)$", "", label)


english = topics(os.path.join(root, "help/en.txt"))
ids = [t[0] for t in english]
for i in {i for i in ids if ids.count(i) > 1}:
    say(f"en: two topics named {i}")
for t in english:
    for line in t[3]:
        if mark(line) == ">" and line[2:] not in ids:
            say(f"en: {t[0]}: a link to no topic: {line[2:]}")
        if mark(line) == "+" and line.count(" | ") != 1 or mark(line) == "!" and "|" not in line:
            say(f"en: {t[0]}: not two parts: {line}")

menu = open(os.path.join(root, "common/ui_menu.c"), encoding="utf-8").read()
opened = set(re.findall(r'\{"deskpad-[a-z]+", "([a-z-]+)", ', menu)) | set(re.findall(r'\{"deskpad-[a-z]+", "[a-z-]+", "([a-z-]+)"\}', menu))
if not opened:
    say("common/ui_menu.c: its table of topics wasn't found")
for c in glob.glob(os.path.join(root, "apps/**/*.c"), recursive=True):
    opened |= set(re.findall(r'ui_help\("([a-z-]+)"\)', open(c, encoding="utf-8").read()))
for t in sorted(opened - set(ids)):
    say(f"a program opens a topic there isn't: {t}")

for path in sorted(glob.glob(os.path.join(root, "help/*.txt"))):
    lang = os.path.basename(path)[:-4]
    if lang == "en":
        continue
    here, po = topics(path), words(os.path.join(root, f"po/{lang}.po"))
    if [t[:2] for t in here] != [t[:2] for t in english]:
        say(f"{lang}: not English's topics, in its books and its order")
        continue
    for (tid, _, _, want), (_, _, _, got) in zip(english, here):
        if [mark(x) for x in want] != [mark(x) for x in got]:
            say(f"{lang}: {tid}: its lines aren't marked as English's are")
            continue
        for a, b in zip(want, got):
            if mark(a) == ">" and a != b or mark(a) == "!" and a.split("|")[0] != b.split("|")[0]:
                say(f"{lang}: {tid}: {b}, not {a}")
            if mark(a) != "+":
                continue
            if b.count(" | ") != 1:
                say(f"{lang}: {tid}: not two parts: {b}")
                continue
            keys, what = a[2:].split(" | ")
            keys_here, what_here = b[2:].split(" | ")
            for k in keys.split(", "):   # (New and New..., in two programs: either's name will do)
                menus = [po[m].split("\t") for m in (f"{what}\t{k}", f"{what}...\t{k}") if m in po]
                if menus and what_here not in [name(m[0]) for m in menus]:
                    say(f"{lang}: {tid}: {k}: {what_here}, but the menu says {name(menus[0][0])}")
                if menus and not {m[-1] for m in menus} & set(re.split(r"[,、،] ?", keys_here)):
                    say(f"{lang}: {tid}: {keys_here}, but the menu says {menus[0][-1]}")
sys.exit(bad)
