#!/usr/bin/env python3
"""Deskpad's polkit policy, as installed: the .policy.in with @LIBDIR@ filled in, and each description and message
followed by its translations (xml:lang), from po/<language>.po; polkit shows the user's.
usage: policy.py in.policy.in out.policy LIBDIR po/<language>.po..."""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from msgfmt import parse


def esc(s):
    return s.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def unesc(s):
    return s.replace('&lt;', '<').replace('&gt;', '>').replace('&quot;', '"').replace('&apos;', "'").replace('&amp;', '&')


def main():
    src, out, libdir, pos = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
    langs = []
    for p in pos:
        table = {m['msgid']: m['msgstr'] for m in parse(p) if m.get('msgstr') and 'msgid_plural' not in m and 'msgctxt' not in m}
        langs.append((os.path.basename(p)[:-3], table))
    text = open(src, encoding='utf-8').read().replace('@LIBDIR@', libdir)

    def add(m):
        indent, tag, body = m.group(1), m.group(2), m.group(3)
        lines = [m.group(0)]
        for lang, table in langs:
            t = table.get(unesc(body))
            if t:
                lines.append('%s<%s xml:lang="%s">%s</%s>' % (indent, tag, lang, esc(t), tag))
        return '\n'.join(lines)

    text = re.sub(r'^([ \t]*)<(description|message)>(.*?)</\2>', add, text, flags=re.M)
    with open(out, 'w', encoding='utf-8') as f:
        f.write(text)


main()
