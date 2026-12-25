#!/usr/bin/env python3
"""make-emoji.py EMOJIBASE ANNOTATIONS DERIVED: data/emoji made again, from the npm packages emojibase-data (which emoji there are, in
what order, and which take a skin tone), cldr-annotations-full and cldr-annotations-derived-full (their names and words to find
them by, Unicode's CLDR), each unpacked in a folder of its own.

data/emoji/emoji.txt   "# N" begins a group; else a line for each: the emoji, the Emoji version it's from, and the places (its
                       characters', counted from 1) a skin tone goes after ("-": none)
data/emoji/LANG.txt    the same lines in a language: its name, then words, "|" between them"""
import json, os, sys

BASE, ANN, DER = sys.argv[1:4]
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'data', 'emoji')
LANGS = {'en': ['en'], 'de': ['de'], 'es': ['es'], 'fr': ['fr'], 'it': ['it'], 'pt_BR': ['pt'], 'pt_PT': ['pt-PT', 'pt'], 'pl': ['pl'], 'ru': ['ru'],
         'ar': ['ar'], 'ja': ['ja'], 'zh_CN': ['zh'], 'zh_TW': ['zh-Hant']}
TONES = range(0x1f3fb, 0x1f400)


def chars(hexcode):
    return [int(h, 16) for h in hexcode.split('-')]


def toned(cps, places, tone):   # (as the program does it: the tone after each place, instead of U+FE0F there)
    out = []
    for i, c in enumerate(cps, 1):
        if c == 0xfe0f and i - 1 in places:
            continue
        out.append(c)
        if i in places:
            out.append(tone)
    return out


groups = {}
for e in json.load(open(f'{BASE}/en/data.json')):
    if e.get('group') in (None, 2):
        continue
    cps, places = [ord(c) for c in e['emoji']], []
    want = next(([ord(c) for c in s['emoji']] for s in e.get('skins', []) if s.get('tone') == 1), None)
    if want:
        n = -1   # (where they are in the toned one, less the tones and U+FE0F: the places in this one)
        plain = [i for i, c in enumerate(cps, 1) if c != 0xfe0f]
        for c in want:
            if c in TONES:
                places.append(plain[n])
            elif c != 0xfe0f:
                n += 1
        if n + 1 != len(plain) or [c for c in toned(cps, places, 0x1f3fb) if c != 0xfe0f] != [c for c in want if c != 0xfe0f]:
            print('no tones for', e['emoji'], e['label'], file=sys.stderr)
            places = []
    groups.setdefault(e['group'], []).append((e['order'], e['emoji'], e['version'], places))
rows = [(g, r) for g in sorted(groups) for r in sorted(groups[g])]
os.makedirs(OUT, exist_ok=True)
with open(f'{OUT}/emoji.txt', 'w') as f:
    last = None
    for g, (_, em, ver, places) in rows:
        if g != last:
            f.write(f'# {len(set(x for x, _ in rows[:rows.index((g, (_, em, ver, places)))]))}\n')
            last = g
        f.write(f'{em}\t{ver}\t{"".join(map(str, places)) or "-"}\n')

for lang, tags in LANGS.items():
    maps = []
    for t in tags:
        for d, n in ((ANN, 'annotations'), (DER, 'annotationsDerived')):
            p = f'{d}/{n}/{t}/annotations.json'
            if os.path.exists(p):
                maps.append(json.load(open(p))[n]['annotations'])
    missing = 0
    with open(f'{OUT}/{lang}.txt', 'w') as f:
        for _, (_, em, _, _) in rows:
            bare = em.replace('\ufe0f', '')
            name, words = '', []
            for m in maps:
                for k in (em, bare):
                    a = m.get(k)
                    if a:
                        name = name or (a.get('tts') or [''])[0]
                        words = words or a.get('default', [])
            missing += not name
            seen, line = {name.casefold()}, [name]
            for w in words:
                w = w.replace('|', ' ').strip()
                if w and w.casefold() not in seen:
                    seen.add(w.casefold())
                    line.append(w)
            f.write('|'.join(x.replace('\n', ' ') for x in line) + '\n')
    print(lang, len(rows), 'missing', missing)
