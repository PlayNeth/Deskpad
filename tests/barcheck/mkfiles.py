#!/usr/bin/env python3
"""The bar check's documents that needn't be kept: a long text, a wide and long table, and a big picture of noise
(3000x3000: anything that shows when it's scrolled). long.pdf, s.pptx and pic.pptx are kept beside this.
  mkfiles.py DIR"""
import os, random, sys, zlib, struct
d = sys.argv[1]
os.makedirs(d, exist_ok=True)
open(os.path.join(d, "long.txt"), "w").write("".join(f"Paragraph {i} the quick brown fox jumps over the lazy dog and so on.\n" for i in range(300)))
open(os.path.join(d, "t.csv"), "w").write("\n".join(",".join(str(i * j) for j in range(60)) for i in range(500)))
# (the PNG written by hand: grey noise, each row its own, hardly compressed)
W = H = 3000
r = random.Random(7)
def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
rows = bytearray()
for y in range(H):
    grey = r.randbytes(W)
    row = bytearray(W * 3)
    row[0::3] = row[1::3] = row[2::3] = grey
    rows += b"\0" + row
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(rows), 1)) + chunk(b"IEND", b"")
open(os.path.join(d, "n.png"), "wb").write(png)
