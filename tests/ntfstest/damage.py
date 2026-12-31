#!/usr/bin/env python3
"""damage.py IMAGE SEED: an NTFS volume's own records damaged here and there: some bytes of the MFT's records in use, mostly of
the first ones, of the boot sector, or of anywhere. (Never the last two of 512: those would only say that it's half written)"""
import random, struct, sys

R = random.Random(int(sys.argv[2]))
with open(sys.argv[1], "r+b") as f:
    boot = f.read(512)
    mft = struct.unpack_from("<Q", boot, 48)[0] * boot[13] * struct.unpack_from("<H", boot, 11)[0]
    end = f.seek(0, 2)
    for _ in range(R.choice((1, 1, 2, 5, 20, 100))):
        k = R.random()
        if k < 0.75:
            at = mft + R.choice((R.randrange(24), R.randrange(3000))) * 1024
            f.seek(at)
            head = f.read(28)
            if head[:4] != b"FILE":
                continue
            at += R.randrange(16, max(17, min(1024, struct.unpack_from("<I", head, 24)[0])))
        else:
            at = R.randrange(512) if k < 0.8 else R.randrange(end)
        if at % 512 >= 506:
            continue
        f.seek(at)
        was = f.read(1)
        f.seek(at)
        f.write(R.choice((bytes([R.randrange(256)]), bytes([was[0] ^ 1 << R.randrange(8)]), bytes([R.choice((0, 1, 127, 128, 255))]),
                          struct.pack("<I", R.choice((0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFF, 0))))))
