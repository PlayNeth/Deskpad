#!/usr/bin/env python3
"""Compiles a .po file into a .mo (GNU gettext's format: what glibc's gettext() reads).
(Our own small msgfmt, like tools/xgettext.py.)  usage: msgfmt.py in.po out.mo
Untranslated and fuzzy entries are left out, so those strings stay in English."""
import re, struct, sys

ESC = {'n': '\n', 't': '\t', '"': '"', '\\': '\\', 'r': '\r', 'a': '\a', 'b': '\b', 'f': '\f', 'v': '\v'}


def unquote(s):
    # a .po string is a C string: undo its escapes (UTF-8 text stays as it is)
    return re.sub(r'\\(.)', lambda m: ESC.get(m.group(1), m.group(1)), s.strip()[1:-1])


def parse(path):
    msgs, cur, field, fuzzy = [], {}, None, False

    def flush():
        nonlocal cur, fuzzy
        if 'msgid' in cur and not (fuzzy and cur['msgid']):
            msgs.append(cur)
        cur, fuzzy = {}, False

    for raw in open(path, encoding='utf-8'):
        line = raw.strip()
        if not line:
            continue
        if line.startswith('#'):
            if line.startswith('#,') and 'fuzzy' in line:
                if 'msgid' in cur:
                    flush()
                fuzzy = True
            continue
        if line.startswith('"'):
            cur[field] += unquote(line)
            continue
        key, _, rest = line.partition(' ')
        if key in ('msgctxt', 'msgid') and 'msgid' in cur:
            f = fuzzy; fuzzy = False; flush(); fuzzy = f
        field = key
        cur[field] = unquote(rest)
    flush()
    return msgs


def main():
    src, out = sys.argv[1], sys.argv[2]
    table = {}
    for m in parse(src):
        if 'msgctxt' in m:
            m['msgid'] = m['msgctxt'] + '\4' + m['msgid']
        if 'msgid_plural' in m:
            forms = [m[k] for k in sorted(k for k in m if k.startswith('msgstr['))]
            if not all(forms):
                continue
            table[(m['msgid'] + '\0' + m['msgid_plural']).encode()] = '\0'.join(forms).encode()
        elif m.get('msgstr'):
            table[m['msgid'].encode()] = m['msgstr'].encode()
    keys = sorted(table)
    n = len(keys)
    ids = strs = b''
    offs = []
    for k in keys:
        offs.append((len(k), len(ids), len(table[k]), len(strs)))
        ids += k + b'\0'
        strs += table[k] + b'\0'
    start = 7 * 4 + 16 * n
    ids_at = start
    strs_at = ids_at + len(ids)
    head = struct.pack('<7I', 0x950412de, 0, n, 7 * 4, 7 * 4 + 8 * n, 0, 0)
    t1 = b''.join(struct.pack('<2I', l, ids_at + o) for l, o, _, _ in offs)
    t2 = b''.join(struct.pack('<2I', l, strs_at + o) for _, _, l, o in offs)
    open(out, 'wb').write(head + t1 + t2 + ids + strs)
    print('%s: %d of the messages translated' % (out, n - (1 if b'' in table else 0)))


if __name__ == '__main__':
    main()
