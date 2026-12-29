"""makefont.font(FILE, FAMILY, STYLE, ...): a font file of a few hundred bytes: each of its letters a block as tall as asked for."""
import struct


def font(path, family, style, weight=400, letters=range(0x21, 0x7f), tall=700, wide=lambda c: 500 + c % 7 * 40):
    letters = list(letters)
    pad = lambda b: b + b'\0' * (-len(b) % 4)
    n, widths = len(letters) + 2, [500, 300] + [wide(c) for c in letters]   # (.notdef, the space, the letters)
    glyf, loca = b'', [0, 0, 0]
    for w in widths[2:]:
        glyf += pad(struct.pack('>hhhhhHH', 1, 40, 0, w - 40, tall, 3, 0) + bytes([1] * 4) +
                    struct.pack('>hhhh', 40, 0, w - 80, 0) + struct.pack('>hhhh', 0, tall, 0, -tall))
        loca.append(len(glyf))
    chars = [(0x20, 1)] + [(c, i + 2) for i, c in enumerate(letters)]
    ends = [c for c, _ in chars] + [0xffff]
    cmap = b''.join(struct.pack('>H', c) for c in ends) + b'\0\0' + b''.join(struct.pack('>H', c) for c in ends) + \
        b''.join(struct.pack('>H', (g - c) & 0xffff) for c, g in chars) + struct.pack('>H', 1) + b'\0\0' * len(ends)
    cmap = struct.pack('>HHHHLHHHHHHH', 0, 1, 3, 1, 12, 4, 14 + len(cmap), 0, len(ends) * 2, 2, 0, 0) + cmap
    italic = 'Italic' in style
    names = {1: family, 2: style, 3: f'{family} {style} made up', 4: f'{family} {style}', 6: f'{family}-{style}'.replace(' ', '')}
    recs, text = b'', b''
    for k, v in names.items():
        v = v.encode('utf-16-be')
        recs += struct.pack('>HHHHHH', 3, 1, 0x409, k, len(v), len(text))
        text += v
    os2 = struct.pack('>HhHHHhhhhhhhhhhh10sLLLL4sHHHhhhHH', 3, 500, weight, 5, 0, *[0] * 10, 0, b'\0' * 10, 1, 0, 0, 0, b'made',
                      (1 if italic else 0) | (32 if weight > 600 else 0) or 64, 0x20, 0x7e, 800, -200, 0, 800, 200) + \
        struct.pack('>LLhhHHH', 1, 0, 500, 700, 0, 0x20, 1)
    tables = {
        b'OS/2': os2, b'cmap': cmap, b'glyf': glyf, b'loca': b''.join(struct.pack('>L', o) for o in loca),
        b'head': struct.pack('>LLLLHHQQhhhhHHhhh', 0x10000, 0x10000, 0, 0x5f0f3cf5, 3, 1000, 0, 0, 0, 0, 800, 800,
                             (1 if weight > 600 else 0) | (2 if italic else 0), 6, 2, 1, 0),
        b'hhea': struct.pack('>LhhhHhhhhhhhhhhhH', 0x10000, 800, -200, 0, max(widths), 0, 0, 800, 1, *[0] * 7, n)[:36],
        b'hmtx': b''.join(struct.pack('>Hh', w, 40) for w in widths),
        b'maxp': struct.pack('>LHHHHHHHHHHHHHH', 0x10000, n, 4, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
        b'name': struct.pack('>HHH', 0, len(names), 6 + len(recs)) + recs + text,
        b'post': struct.pack('>LLhhLLLLL', 0x30000, 0, 0, 0, 0, 0, 0, 0, 0)}
    sums = lambda b: sum(struct.unpack(f'>{len(pad(b)) // 4}L', pad(b))) & 0xffffffff
    at, head, body = 12 + 16 * len(tables), struct.pack('>LHHHH', 0x10000, len(tables), 128, 3, len(tables) * 16 - 128), b''
    for tag in sorted(tables):
        head += struct.pack('>4sLLL', tag, sums(tables[tag]), at + len(body), len(tables[tag]))
        body += pad(tables[tag])
    open(path, 'wb').write(head + body)
