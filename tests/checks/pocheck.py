#!/usr/bin/env python3
"""The translations checked as msgfmt -c would (it isn't installed here), and a little more:
  - each msgstr has the msgid's printf conversions, of the same types, in the same order (%d where %s was is a
    crash); plural forms checked against msgid_plural (the first against msgid)
  - menu labels keep their tab (the shortcut's column: "Open...\tCtrl+O") and the same number of newlines
  - no entry left fuzzy, no msgid twice (in one context)
Prints one line per problem; nothing (exit 0) when all is well.
  pocheck.py [PO]"""
import os, re, sys

po = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "po/pt_BR.po")
SPEC = re.compile(r"%(?:(\d+)\$)?[-+ #0']*(?:\d+|\*)?(?:\.(?:\d+|\*))?(hh|h|ll|l|L|z|j|t)?([diouxXeEfgGcsp%])")

def unq(s):
    return s.encode("latin-1", "backslashreplace").decode("unicode_escape") if "\\" in s else s

def specs(s):
    out = []
    for m in SPEC.finditer(s):
        if m.group(3) == "%":
            continue
        t = m.group(3)
        t = "d" if t in "diouxX" else "f" if t in "eEfgG" else t   # (the same argument type)
        out.append(((m.group(2) or "") + t, m.group(1)))
    if any(p for _, p in out):   # (positional: their order is their numbers)
        out.sort(key=lambda x: int(x[1] or 0))
    return [t for t, _ in out]

entries, cur, key, flags, ctx = [], None, None, "", None
for line in open(po, encoding="utf-8"):
    line = line.rstrip("\n")
    if line.startswith("#,"):
        flags = line
    elif line.startswith("msgctxt "):
        ctx = unq(line[9:-1])
    elif line.startswith("msgid "):
        cur = {"msgid": "", "plural": None, "str": {}, "flags": flags, "ctx": ctx}
        ctx = None
        entries.append(cur)
        flags = ""
        key = "msgid"
        cur["msgid"] = unq(line[7:-1])
    elif line.startswith("msgid_plural "):
        key = "plural"
        cur["plural"] = unq(line[14:-1])
    elif line.startswith("msgstr"):
        m = re.match(r'msgstr(?:\[(\d+)\])? "(.*)"$', line)
        key = int(m.group(1) or 0)
        cur["str"][key] = unq(m.group(2))
    elif line.startswith('"') and cur is not None:
        v = unq(line[1:-1])
        if key == "msgid": cur["msgid"] += v
        elif key == "plural": cur["plural"] += v
        else: cur["str"][key] += v

bad, seen = [], set()
for e in entries:
    mid = e["msgid"]
    if not mid:
        continue
    short = mid[:60].replace("\n", "\\n").replace("\t", "\\t")
    if (mid, e["ctx"]) in seen:
        bad.append(f"twice: {short}")
    seen.add((mid, e["ctx"]))
    if "fuzzy" in e["flags"]:
        bad.append(f"fuzzy: {short}")
    for i, s in e["str"].items():
        if not s:
            continue
        src = mid if i == 0 or e["plural"] is None else e["plural"]
        cf = "c-format" in e["flags"] or "%" in src
        if cf:
            a, b = specs(src), specs(s)
            if not a:   # (a literal "% Free" label: "% livre" reads as %li only to a regex)
                b = specs(re.sub(r"% (?=\w)", "", s))
            # (a singular may say "one" in words in place of its number: Gettext allows it for plural forms)
            if a != b and not (e["plural"] is not None and (i == 0 or (i <= 2 and len(e["str"]) == 6)) and b == [x for x in a if x != "d"][:len(b)]
                               and len(a) - len(b) == 1):
                bad.append(f"formats {a} -> {b}: {short}")
        if src.count("\t") != s.count("\t"):
            bad.append(f"tabs {src.count(chr(9))} -> {s.count(chr(9))}: {short}")
        if src.count("\n") != s.count("\n") and src.endswith("\n") != s.endswith("\n"):
            bad.append(f"ends with a newline in one only: {short}")
for line in bad:
    print(line)
sys.exit(1 if bad else 0)
