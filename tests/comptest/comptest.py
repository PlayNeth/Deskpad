#!/usr/bin/env python3
"""The blend modes of common/comp.c checked against a reference written here from the W3C Compositing and
Blending spec (and Photoshop's own definitions for the modes the spec hasn't: linear burn and dodge, vivid, linear
and pin light, hard mix, subtract, divide, darker and lighter colour), on random premultiplied pixels; then the
engine's own checks (threads, damage, Normal's SSE2). Prints problems; nothing (exit 0) when all agree within 2.
  comptest.py [REPO]"""
import os, random, subprocess, sys, tempfile

repo = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
here = os.path.dirname(os.path.abspath(__file__))
exe = os.path.join(os.environ.get("WORK") or tempfile.mkdtemp(prefix="deskpad-tests-"), "comptest")
r = subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-O2", "-g", "-fsanitize=address,undefined", "-pthread",
                    "-I", os.path.join(repo, "common"), os.path.join(here, "comptest.c"), os.path.join(repo, "common/comp.c"),
                    "-lm", "-o", exe], capture_output=True, text=True)
if r.returncode:
    print("comptest didn't build:\n" + r.stderr)
    sys.exit(1)

MODES = ["normal", "dissolve", "darken", "multiply", "colorburn", "linearburn", "darkercolor", "lighten", "screen",
         "colordodge", "lineardodge", "lightercolor", "overlay", "softlight", "hardlight", "vividlight", "linearlight",
         "pinlight", "hardmix", "difference", "exclusion", "subtract", "divide", "hue", "saturation", "color", "luminosity"]

def burn(b, s): return 1.0 if b >= 1 else 0.0 if s <= 0 else 1 - min(1, (1 - b) / s)
def dodge(b, s): return 0.0 if b <= 0 else 1.0 if s >= 1 else min(1, b / (1 - s))
def softlight(b, s):
    if s <= 0.5:
        return b - (1 - 2 * s) * b * (1 - b)
    d = ((16 * b - 12) * b + 4) * b if b <= 0.25 else b ** 0.5
    return b + (2 * s - 1) * (d - b)
SEP = {
 "normal": lambda b, s: s, "darken": min, "multiply": lambda b, s: b * s, "colorburn": burn,
 "linearburn": lambda b, s: max(0, b + s - 1), "lighten": max, "screen": lambda b, s: b + s - b * s, "colordodge": dodge,
 "lineardodge": lambda b, s: min(1, b + s), "overlay": lambda b, s: 2 * b * s if b <= 0.5 else 1 - 2 * (1 - b) * (1 - s),
 "hardlight": lambda b, s: 2 * b * s if s <= 0.5 else 1 - 2 * (1 - b) * (1 - s), "softlight": softlight,
 "vividlight": lambda b, s: burn(b, 2 * s) if s <= 0.5 else dodge(b, 2 * s - 1),
 "linearlight": lambda b, s: min(1, max(0, b + 2 * s - 1)),
 "pinlight": lambda b, s: min(b, 2 * s) if s <= 0.5 else max(b, 2 * s - 1),
 "hardmix": lambda b, s: 1.0 if b + s >= 1 else 0.0, "difference": lambda b, s: abs(b - s),
 "exclusion": lambda b, s: b + s - 2 * b * s, "subtract": lambda b, s: max(0, b - s),
 "divide": lambda b, s: (0.0 if b <= 0 else 1.0) if s <= 0 else min(1, b / s)}

def lum(c): return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]
def clipc(c):
    l = lum(c); n = min(c); x = max(c)
    if n < 0: c = [l + (v - l) * l / (l - n) for v in c]
    if x > 1: c = [l + (v - l) * (1 - l) / (x - l) for v in c]
    return c
def setlum(c, l):
    d = l - lum(c)
    return clipc([v + d for v in c])
def satv(c): return max(c) - min(c)
def setsat(c, s):
    c = list(c)
    order = sorted(range(3), key=lambda i: c[i])
    mn, md, mx = order
    if c[mx] > c[mn]:
        c[md] = (c[md] - c[mn]) * s / (c[mx] - c[mn]); c[mx] = s
    else:
        c[md] = c[mx] = 0
    c[mn] = 0
    return c
NONSEP = {
 "hue": lambda b, s: setlum(setsat(s, satv(b)), lum(b)), "saturation": lambda b, s: setlum(setsat(b, satv(s)), lum(b)),
 "color": lambda b, s: setlum(s, lum(b)), "luminosity": lambda b, s: setlum(b, lum(s)),
 "darkercolor": lambda b, s: s if lum(s) < lum(b) else b, "lightercolor": lambda b, s: s if lum(s) > lum(b) else b}

def chans(p): return [(p >> 24) & 255, (p >> 16) & 255, (p >> 8) & 255, p & 255]

def ref(mode, b, s, op):
    ba, *bc = chans(b); sa, *sc = chans(s)
    if sa == 0 or op == 0:
        return b
    a_s = sa / 255 * op / 255; a_b = ba / 255
    cs = [v / sa for v in sc]                        # (plain: premultiplied over alpha)
    cb = [v / ba if ba else 0 for v in bc]
    m = MODES[mode]
    bs = NONSEP[m](cb, cs) if m in NONSEP else [SEP[m](x, y) for x, y in zip(cb, cs)]
    ao = a_s + a_b * (1 - a_s)
    out = [round(ao * 255)]
    for i in range(3):
        mixed = (1 - a_b) * cs[i] + a_b * bs[i]
        c = a_s * mixed + (1 - a_s) * bc[i] / 255
        out.append(min(out[0], max(0, round(c * 255))))
    return out[0] << 24 | out[1] << 16 | out[2] << 8 | out[3]

def premul(p):
    a, r, g, b = chans(p)
    return a << 24 | round(r * a / 255) << 16 | round(g * a / 255) << 8 | round(b * a / 255)

random.seed(4)
cases = []
for mode in range(len(MODES)):
    if MODES[mode] == "dissolve":
        continue   # (noise by position: checked by eye)
    for _ in range(400):
        def px():
            a = random.choice([0, 255, 255, random.randint(1, 254), random.randint(1, 254)])
            return premul(a << 24 | random.getrandbits(24))
        cases.append((mode, px(), px(), random.choice([255, 255, random.randint(0, 255)])))
inp = "".join(f"{m} {b:08x} {s:08x} {op}\n" for m, b, s, op in cases)
out = subprocess.run([exe, "blends"], input=inp, capture_output=True, text=True).stdout.split()
bad = 0
shown = {}
for (m, b, s, op), got in zip(cases, out):
    g = int(got, 16); e = ref(m, b, s, op)
    if any(abs(x - y) > 2 for x, y in zip(chans(g), chans(e))):
        bad += 1
        if shown.get(m, 0) < 2:
            shown[m] = shown.get(m, 0) + 1
            print(f"{MODES[m]}: backdrop {b:08x} source {s:08x} at {op}: engine {g:08x}, reference {e:08x}")
if len(out) != len(cases):
    print(f"the engine answered {len(out)} of {len(cases)}"); bad += 1
r = subprocess.run([exe, "self"], capture_output=True, text=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=1"))
if r.returncode or r.stdout or "ERROR" in r.stderr:
    print(r.stdout + r.stderr[-2000:]); bad += 1
sys.exit(1 if bad else 0)
