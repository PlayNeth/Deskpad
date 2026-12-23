#!/usr/bin/env python3
"""Pulls the strings marked _(), N_(), P_() and C_() out of Deskpad's sources into po/deskpad.pot, and a polkit
policy's descriptions and messages (a .policy.in: tools/policy.py puts their translations back in).
(Our own small xgettext: the build doesn't need GNU gettext's tools.)  usage: xgettext.py out.pot files..."""
import re, sys

LIT = r'"(?:[^"\\\n]|\\.)*"'
SEQ = r'(?:%s(?:\s|\\\n)*)+' % LIT   # (a macro's string may go on over a backslash-newline)
CALL = re.compile(r'(?<![A-Za-z0-9_])(N_|P_|C_|_)\(\s*(%s)(?:,\s*(%s))?' % (SEQ, SEQ))


POLICY = re.compile(r'<(description|message)>(.*?)</\1>', re.S)


def xml_text(s):
    """a policy's text as a .po file writes it: XML's escapes undone, C's put in"""
    s = s.replace('&lt;', '<').replace('&gt;', '>').replace('&quot;', '"').replace('&apos;', "'").replace('&amp;', '&')
    return s.replace('\\', '\\\\').replace('"', '\\"')


def join(seq):
    """the C string literals of seq, concatenated, still escaped as in C (which is how .po files write them)"""
    return ''.join(m[1:-1] for m in re.findall(LIT, seq))


def strip_comments(src):
    # blank out comments (keeping newlines, so line numbers hold) and leave strings alone
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if c == '"':
            j = i + 1
            while j < n and src[j] != '"':
                j += 2 if src[j] == '\\' else 1
            out.append(src[i:j + 1]); i = j + 1
        elif c == "'":
            j = i + 1
            while j < n and src[j] != "'":
                j += 2 if src[j] == '\\' else 1
            out.append(src[i:j + 1]); i = j + 1
        elif src.startswith('/*', i):
            j = src.find('*/', i + 2); j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', src[i:j])); i = j
        elif src.startswith('//', i):
            j = src.find('\n', i); j = n if j < 0 else j
            out.append(' ' * (j - i)); i = j
        else:
            out.append(c); i += 1
    return ''.join(out)


def po_str(s):
    if '\\n' in s and not s.endswith('\\n') or s.count('\\n') > 1:
        parts = re.split(r'(?<=\\n)', s)
        return '""\n' + '\n'.join('"%s"' % p for p in parts if p)
    return '"%s"' % s


def main():
    out, files = sys.argv[1], sys.argv[2:]
    entries, order = {}, []
    for f in files:
        if f.endswith('.policy.in'):
            src = open(f, encoding='utf-8').read()
            for m in POLICY.finditer(src):
                key = (xml_text(m.group(2)), None, None)
                if key not in entries:
                    entries[key] = []
                    order.append(key)
                entries[key].append('%s:%d' % (f, src.count('\n', 0, m.start()) + 1))
            continue
        src = strip_comments(open(f, encoding='utf-8').read())
        for m in CALL.finditer(src):
            kind, one, many = m.group(1), join(m.group(2)), m.group(3)
            ctx = None
            if kind == 'C_' and many:   # (C_("disk", "Volume"): what tells it from the same word elsewhere, then the word)
                ctx, one = one, join(many)
            key = (one, join(many) if kind == 'P_' and many else None, ctx)
            line = src.count('\n', 0, m.start()) + 1
            if key not in entries:
                entries[key] = []
                order.append(key)
            entries[key].append('%s:%d' % (f, line))
    with open(out, 'w', encoding='utf-8') as o:
        o.write('# Deskpad\'s messages.\n#, fuzzy\nmsgid ""\nmsgstr ""\n'
                '"Project-Id-Version: deskpad\\n"\n"Content-Type: text/plain; charset=UTF-8\\n"\n'
                '"Content-Transfer-Encoding: 8bit\\n"\n"Plural-Forms: nplurals=INTEGER; plural=EXPRESSION;\\n"\n')
        for key in order:
            one, many, ctx = key
            o.write('\n#: %s\n' % ' '.join(entries[key]))
            if '%' in one:
                o.write('#, c-format\n')
            if ctx is not None:
                o.write('msgctxt %s\n' % po_str(ctx))
            o.write('msgid %s\n' % po_str(one))
            if many is not None:
                o.write('msgid_plural %s\nmsgstr[0] ""\nmsgstr[1] ""\n' % po_str(many))
            else:
                o.write('msgstr ""\n')
    print('%s: %d messages' % (out, len(order)))


main()
