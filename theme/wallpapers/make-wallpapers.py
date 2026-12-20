#!/usr/bin/env python3
"""Deskpad's wallpapers and tiles, drawn from scratch (numpy and Pillow). The results are shipped in
theme/wallpapers/deskpad; this script makes them again, the same every time.

The wallpapers are 1920 x 1080 JPEGs: landscapes and abstracts in the spirit of the turn of the century's desktops.
Deskpad's own (Ruled page, its default, Geometry and Notepad in soft focus) come in two shapes: "Name.jpg" for wide
screens and "Name (4x3).jpg" (1600 x 1200) for 4:3 ones, which Deskpad picks by the monitor's shape. Those need
cairocffi too, and Liberation Sans Bold for the name.
The tiles are small seamless PNGs, as Windows 2000's tiled bitmaps were: textures that repeat across the screen
without a seam (their noise is periodic, their cells wrap round)."""
import os
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "deskpad")
TILES = os.path.join(OUT, "Tiles")
W, H = 1920, 1080


def rng(seed):
    return np.random.default_rng(seed)


# ---------- helpers ----------

def periodic_noise(h, w, beta, seed, lo=1):
    """noise that wraps round both ways: white noise with its spectrum tilted by 1/f^beta; -1..1"""
    r = rng(seed)
    spec = np.fft.fft2(r.standard_normal((h, w)))
    fy = np.fft.fftfreq(h)[:, None] * h
    fx = np.fft.fftfreq(w)[None, :] * w
    f = np.sqrt(fx * fx + fy * fy)
    f[0, 0] = 1
    amp = 1 / f ** beta
    amp[f < lo] = 0
    n = np.real(np.fft.ifft2(spec * amp))
    n -= n.mean()
    return n / (np.abs(n).max() + 1e-9)


def noise(h, w, beta, seed):
    """the same, for a picture that doesn't repeat (made bigger and cut, so its edges don't match)"""
    return periodic_noise(h + h // 2, w + w // 2, beta, seed)[:h, :w]


def lerp(a, b, t):
    t = np.asarray(t)[..., None] if np.ndim(t) else t
    return np.asarray(a, float) + (np.asarray(b, float) - np.asarray(a, float)) * t


def ramp(t, stops):
    """t 0..1 through colour stops [(pos, (r, g, b)), ...]"""
    t = np.clip(t, 0, 1)
    out = np.zeros(t.shape + (3,))
    for (p0, c0), (p1, c1) in zip(stops, stops[1:]):
        m = (t >= p0) & (t <= p1)
        k = ((t - p0) / max(p1 - p0, 1e-9))[m]
        out[m] = np.asarray(c0, float) + (np.asarray(c1, float) - np.asarray(c0, float)) * k[:, None]
    return out


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def save_jpg(img, name):
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(os.path.join(OUT, name + ".jpg"), quality=92,
                                                                  optimize=True, progressive=True)


def save_jpg_sharp(img, name):
    """the same, colour kept at full resolution (for thin coloured lines and lettering)"""
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(os.path.join(OUT, name + ".jpg"), quality=92,
                                                                  optimize=True, progressive=True, subsampling=0)


def save_png(img, name):
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(os.path.join(TILES, name + ".png"), optimize=True)


def dither(img, seed):
    """a little noise against banding in the smooth skies"""
    return img + rng(seed).uniform(-1.2, 1.2, img.shape)


yy, xx = np.mgrid[0:H, 0:W].astype(float)
u, v = xx / W, yy / H


# ---------- wallpapers ----------

def azure():
    """deep blue, lit from the top left: Deskpad's own"""
    d = np.sqrt((u * 1.25 + 0.05) ** 2 + (v + 0.15) ** 2)
    img = ramp(d / 1.35, [(0, (88, 150, 214)), (0.35, (34, 92, 170)), (0.75, (14, 42, 104)), (1, (8, 22, 64))])
    swirl = 0.5 + 0.5 * np.sin(u * 7 + v * 3 + 2.2 * noise(H, W, 2.4, 11) * 3)
    img = img * (0.94 + 0.08 * swirl[..., None])
    # (a soft arc of light across)
    arc = np.exp(-((v - (0.78 - 0.55 * (u - 0.55) ** 2)) / 0.035) ** 2) * smooth(0.0, 0.6, u)
    img += arc[..., None] * np.array([70, 110, 150]) * 0.55
    return dither(img, 1)


def hills():
    """rolling green hills under a summer sky"""
    sky = ramp(v / 0.62, [(0, (70, 130, 210)), (0.7, (150, 195, 235)), (1, (215, 232, 245))])
    clouds = np.clip(noise(H, W, 2.0, 21) * 1.8 + 0.25 - v * 0.9, 0, 1)
    img = sky + clouds[..., None] * (np.array([255, 255, 255]) - sky) * 0.85
    layers = [(0.58, 0.05, 2.1, 1, (120, 170, 95)), (0.66, 0.06, 1.6, 2, (88, 150, 64)),
              (0.76, 0.07, 1.2, 3, (64, 128, 44)), (0.88, 0.06, 0.9, 4, (46, 104, 34))]
    for base, amp, freq, seed, col in layers:
        r = rng(30 + seed)
        ph = r.uniform(0, 6.28, 3)
        ridge = base - amp * (np.sin(u * 6.28 * freq + ph[0]) * 0.6 + np.sin(u * 6.28 * freq * 2.3 + ph[1]) * 0.3
                              + np.sin(u * 6.28 * freq * 5.1 + ph[2]) * 0.1)
        m = smooth(-0.002, 0.002, v - ridge)
        shade = 1.06 - 0.25 * np.clip((v - ridge) / 0.25, 0, 1) + 0.05 * noise(H, W, 1.2, 40 + seed)
        img = img * (1 - m[..., None]) + (np.array(col) * shade[..., None]) * m[..., None]
    return dither(img, 2)


def dunes():
    """sand dunes at dusk"""
    sky = ramp(v / 0.55, [(0, (60, 70, 130)), (0.55, (200, 120, 120)), (1, (250, 190, 120))])
    sun = np.exp(-(((u - 0.68) / 0.05) ** 2 + ((v - 0.47) / 0.09) ** 2)) * 1.0
    img = sky + sun[..., None] * np.array([90, 60, 20])
    for i, (base, amp, col) in enumerate([(0.52, 0.05, (190, 120, 80)), (0.62, 0.06, (210, 140, 85)),
                                          (0.75, 0.07, (225, 160, 95)), (0.9, 0.05, (236, 176, 108))]):
        r = rng(50 + i)
        ph = r.uniform(0, 6.28, 2)
        crest = base - amp * (0.5 + 0.5 * np.sin(u * 6.28 * (1.1 + i * 0.35) + ph[0])) ** 2.2 \
            - amp * 0.3 * np.sin(u * 6.28 * 3.3 + ph[1])
        m = smooth(-0.002, 0.002, v - crest)
        lit = 0.5 + 0.5 * np.sin(u * 6.28 * (1.1 + i * 0.35) + ph[0] + 1.2)
        shade = 0.72 + 0.32 * lit - 0.18 * np.clip((v - crest) / 0.3, 0, 1)
        ripples = 0.012 * np.sin((v * 260 + np.sin(u * 23 + i) * 4 + noise(H, W, 2.0, 60 + i) * 8))
        img = img * (1 - m[..., None]) + (np.array(col) * (shade + ripples)[..., None]) * m[..., None]
    return dither(img, 3)


def aurora():
    """the northern lights over a dark ridge, under the stars"""
    img = ramp(v, [(0, (4, 8, 26)), (0.6, (8, 22, 48)), (1, (10, 30, 50))])
    r = rng(61)
    stars = np.zeros((H, W))
    n = 2600
    sx, sy, sb = r.integers(0, W, n), r.integers(0, H, n), r.uniform(0.2, 1, n) ** 3
    stars[sy, sx] = sb
    img += stars[..., None] * 255
    for k, (col, phase, center) in enumerate([((60, 255, 150), 0.0, 0.46), ((90, 200, 255), 1.7, 0.40),
                                               ((180, 120, 255), 3.1, 0.33)]):
        curve = center + 0.09 * np.sin(u * 4.2 + phase) + 0.05 * noise(H, W, 2.2, 70 + k)
        band = np.exp(-((v - curve) / 0.035) ** 2)
        curtain = np.clip(0.6 + 0.4 * np.sin(u * 90 + noise(H, W, 2.0, 80 + k) * 12), 0, 1)
        rays = np.exp(-np.clip(curve - v, 0, None) / 0.22) * (v < curve) * curtain
        glow = band * 0.9 + rays * 0.5
        img += glow[..., None] * np.array(col) * (0.55 - 0.1 * k)
    ridge = 0.82 - 0.05 * np.abs(np.sin(u * 4.1 + 1)) - 0.03 * noise(H, W, 1.5, 90)
    m = smooth(-0.002, 0.002, v - ridge)
    img = img * (1 - m[..., None]) + np.array([6, 10, 16]) * m[..., None]
    return dither(img, 4)


def ripples():
    """water seen from above: light caught in its ripples"""
    n1, n2 = noise(H, W, 2.2, 101), noise(H, W, 2.2, 102)
    a = np.sin((u * 9 + n1 * 2.2) * 3.14) * np.sin((v * 5 + n2 * 2.2) * 3.14)
    caustic = np.clip(1 - np.abs(a) * 5, 0, 1) ** 2
    img = ramp(v * 0.6 + u * 0.4, [(0, (12, 96, 128)), (1, (6, 52, 92))])
    img += caustic[..., None] * np.array([110, 200, 210]) * 0.7
    return dither(img, 5)


def nebula():
    """clouds of gas and stars, far away"""
    n = noise(H, W, 1.7, 111)
    m = noise(H, W, 2.2, 112)
    t = np.clip(n * 1.3 + 0.35, 0, 1)
    img = ramp(t, [(0, (4, 4, 14)), (0.4, (40, 16, 70)), (0.7, (150, 50, 110)), (0.9, (240, 150, 120)),
                   (1, (255, 230, 200))])
    img = img * (0.6 + 0.4 * np.clip(m + 0.6, 0, 1))[..., None]
    r = rng(113)
    k = 1800
    stars = np.zeros((H, W))
    stars[r.integers(0, H, k), r.integers(0, W, k)] = r.uniform(0.3, 1, k) ** 2
    img += stars[..., None] * 255
    return dither(img, 6)


def lake():
    """mountains in the morning, mirrored in a still lake"""
    horizon = 0.62
    sky = ramp(v / horizon, [(0, (110, 150, 205)), (0.75, (240, 200, 170)), (1, (250, 225, 190))])
    img = sky.copy()
    for i, (amp, col, rough) in enumerate([(0.30, (120, 135, 165), 0.6), (0.22, (80, 98, 128), 0.9),
                                            (0.12, (48, 64, 80), 1.2)]):
        n = noise(H, W, 1.9, 120 + i)
        prof = horizon - amp * (0.55 + 0.45 * np.sin(u * 3.4 + i * 1.7)) - 0.05 * rough * n[0]
        prof = np.broadcast_to(prof, (H, W)) if np.ndim(prof) == 1 else prof
        m = smooth(-0.002, 0.002, v - prof) * (v < horizon)
        haze = 1 - 0.35 * (2 - i) / 2
        c = np.array(col) * haze + sky * (1 - haze)
        img = img * (1 - m[..., None]) + c * m[..., None]
    # the lake: the picture above, upside down, darker and rippled
    rows = np.clip((2 * horizon - v) * H, 0, H - 1).astype(int)
    wob = (np.sin(v * 900) * 3 * (v - horizon)).astype(int)
    cols = np.clip(xx.astype(int) + wob, 0, W - 1)
    refl = img[rows, cols] * 0.78 + np.array([10, 30, 40])
    water = v >= horizon
    img[water] = refl[water]
    return dither(img, 7)


def waves():
    """ribbons of colour flowing across"""
    img = ramp(u * 0.7 + v * 0.3, [(0, (20, 60, 140)), (1, (10, 120, 160))])
    for k in range(5):
        c = 0.25 + k * 0.13 + 0.09 * np.sin(u * 4.2 + k * 1.3) + 0.04 * np.sin(u * 9 + k)
        width = 0.03 + 0.012 * k
        band = np.exp(-((v - c) / width) ** 2)
        edge = np.exp(-((v - c + width * 0.6) / (width * 0.25)) ** 2)
        img += band[..., None] * np.array([40, 80, 90]) * 0.45 + edge[..., None] * np.array([160, 210, 220]) * 0.35
    return dither(img, 8)


# ---------- tiles ----------

T = 192
ty, tx = np.mgrid[0:T, 0:T].astype(float)


def lit(height, strength=1.0):
    """light from the top left on a periodic height field"""
    gx = np.roll(height, -1, 1) - np.roll(height, 1, 1)
    gy = np.roll(height, -1, 0) - np.roll(height, 1, 0)
    return 1 + strength * (-gx - gy)


def sandstone():
    n = periodic_noise(T, T, 1.4, 201) * 0.6 + periodic_noise(T, T, 0.4, 202, lo=20) * 0.4
    layers = 0.5 + 0.5 * np.sin(ty / T * 6.28 * 5 + periodic_noise(T, T, 2.0, 203) * 4)
    base = ramp(0.5 + 0.35 * n, [(0, (178, 132, 92)), (0.5, (214, 172, 124)), (1, (236, 204, 160))])
    return base * (0.92 + 0.08 * layers)[..., None] * lit(n * 0.6)[..., None]


def linen():
    r = rng(211)
    warp = 0.5 + 0.5 * np.sin(tx / T * 6.28 * 48) * (0.8 + 0.2 * periodic_noise(T, T, 0.8, 212))
    weft = 0.5 + 0.5 * np.sin(ty / T * 6.28 * 48) * (0.8 + 0.2 * periodic_noise(T, T, 0.8, 213))
    slub = periodic_noise(T, T, 1.0, 214, lo=6) * 0.08
    t = 0.55 * warp + 0.45 * weft + slub
    return ramp(t, [(0, (196, 186, 164)), (1, (238, 232, 216))]) + r.uniform(-3, 3, (T, T, 1))


def weave():
    """a basket weave, blue"""
    cell = T // 8
    cx, cy = (tx // cell).astype(int), (ty // cell).astype(int)
    horiz = (cx + cy) % 2 == 0
    fx, fy = (tx % cell) / cell, (ty % cell) / cell
    across = np.where(horiz, fy, fx)
    along = np.where(horiz, fx, fy)
    strand = np.sin(across * 3.14159 * 3) ** 2 * 0.7 + 0.3
    bow = np.sin(along * 3.14159) ** 0.5
    t = strand * (0.55 + 0.45 * bow)
    col = ramp(t, [(0, (16, 40, 92)), (0.6, (52, 96, 170)), (1, (130, 170, 225))])
    return col * (0.95 + 0.05 * periodic_noise(T, T, 1.0, 221))[..., None]


def pebbles():
    """river stones: cells that wrap round the tile's edges"""
    r = rng(231)
    n = 26
    px, py = r.uniform(0, T, n), r.uniform(0, T, n)
    cols = r.uniform(0, 1, n)
    d1 = np.full((T, T), 1e9)
    d2 = np.full((T, T), 1e9)
    idx = np.zeros((T, T), int)
    for i in range(n):
        dx = np.abs(tx - px[i])
        dx = np.minimum(dx, T - dx)
        dy = np.abs(ty - py[i])
        dy = np.minimum(dy, T - dy)
        d = np.sqrt(dx * dx + dy * dy)
        closer = d < d1
        d2 = np.where(closer, d1, np.minimum(d2, d))
        idx = np.where(closer, i, idx)
        d1 = np.where(closer, d, d1)
    edge = d2 - d1
    height = np.clip(edge / 9, 0, 1) ** 0.5
    base = ramp(cols[idx], [(0, (120, 112, 100)), (0.5, (160, 150, 132)), (1, (196, 178, 150))])
    grain = periodic_noise(T, T, 0.7, 232, lo=12) * 0.06
    shade = lit(height * 3.0, 0.5) * (0.35 + 0.65 * height) + grain
    mortar = np.array([70, 64, 56])
    m = smooth(0.5, 2.0, edge)
    return mortar * (1 - m[..., None]) + base * shade[..., None] * m[..., None]


def bubbles():
    r = rng(241)
    img = ramp(0.5 + 0.2 * np.cos(ty / T * 6.28) + 0.15 * periodic_noise(T, T, 1.8, 242),
               [(0, (20, 120, 150)), (1, (40, 160, 180))])
    for _ in range(18):
        cx, cy, rad = r.uniform(0, T), r.uniform(0, T), r.uniform(6, 26)
        dx = np.abs(tx - cx)
        dx = np.minimum(dx, T - dx)
        dy = np.abs(ty - cy)
        dy = np.minimum(dy, T - dy)
        d = np.sqrt(dx * dx + dy * dy) / rad
        rim = np.exp(-((d - 1) / 0.07) ** 2) * 0.8
        inside = (d < 1) * 0.12
        dxs = (tx - cx + rad * 0.35)
        dxs = np.where(dxs > T / 2, dxs - T, np.where(dxs < -T / 2, dxs + T, dxs))
        dys = (ty - cy + rad * 0.35)
        dys = np.where(dys > T / 2, dys - T, np.where(dys < -T / 2, dys + T, dys))
        shine = np.exp(-((dxs ** 2 + dys ** 2) / (rad * 0.22) ** 2)) * 0.9
        img = img + (rim + inside + shine)[..., None] * (np.array([255, 255, 255]) - img) * 0.6
    return img


def marble():
    n = periodic_noise(T, T, 1.6, 251)
    veins = np.abs(np.sin((tx / T + ty / T) * 6.28 * 2 + n * 6))
    t = veins ** 0.35
    img = ramp(t, [(0, (90, 96, 104)), (0.25, (190, 194, 198)), (1, (240, 240, 236))])
    return img * (0.97 + 0.05 * periodic_noise(T, T, 0.9, 252))[..., None]


def parquet():
    """oak in a herringbone"""
    plank_w, plank_l = T // 8, T // 2
    # (herringbone: blocks of two planks, one turned)
    k = ((tx // plank_l) + (ty // plank_l)).astype(int) % 2
    lx, ly = tx % plank_l, ty % plank_l
    across = np.where(k == 0, ly, lx)
    along = np.where(k == 0, lx, ly)
    plank = (across // plank_w).astype(int)
    r = rng(261)
    tone = r.uniform(0.85, 1.1, (2, 2, 4))
    t = tone[(tx // plank_l).astype(int) % 2, (ty // plank_l).astype(int) % 2, plank % 4]
    grain = 0.5 + 0.5 * np.sin(across * 1.7 + np.sin(along * 0.08 + plank) * 3 + periodic_noise(T, T, 1.2, 262) * 3)
    base = ramp(grain * 0.6 + 0.2, [(0, (120, 72, 36)), (1, (196, 140, 84))]) * t[..., None]
    gap = (across % plank_w < 1) | (along < 1)
    base[gap] *= 0.45
    return base


def stucco():
    n = periodic_noise(T, T, 1.1, 271) + 0.5 * periodic_noise(T, T, 0.5, 272, lo=24)
    shade = lit(n * 0.9, 0.9)
    return np.array([226, 212, 186]) * np.clip(shade, 0.6, 1.3)[..., None]


# ---------- Deskpad's own pictures (3.0): drawn from their designs, at 16:9 and at 4:3 ----------
#
# Each is laid out in a frame 1080 units high: 1920 wide for wide screens, 1440 for 4:3 ones (the design's own
# coordinates, which move things about a little for the narrower frame rather than cutting them off), then drawn at
# the file's size. "Name.jpg" is the 16:9 one; "Name (4x3).jpg" beside it is the one Deskpad picks for a monitor
# nearer 4:3 (Display Properties lists only the first). Shapes are drawn by cairo (antialiased); blurs, shadows
# and the soft focus are numpy's.

WIDE, SQUARE = (1920, 1080, 1920), (1600, 1200, 1440)   # (the file's size, the frame's width)
FONT_BOLD = "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"   # (the design's Tahoma, metrically)


def hexc(s):
    return tuple(int(s[i:i + 2], 16) for i in (1, 3, 5))


def blur(a, sigma):
    """a Gaussian blur (sigma in pixels) of an H x W (x C) array, zero beyond its edges; by FFT, one axis at a time"""
    if sigma <= 0:
        return a
    pad = int(sigma * 4) + 1
    x = np.arange(-pad, pad + 1)
    k = np.exp(-x * x / (2.0 * sigma * sigma))
    k /= k.sum()
    for axis in (0, 1):
        n = a.shape[axis]
        m = 1 << int(np.ceil(np.log2(n + 2 * pad + 1)))
        kf = np.fft.rfft(np.roll(np.pad(k, (0, m - k.size)), -pad), m)
        shape = [1] * a.ndim
        shape[axis] = kf.size
        a = np.fft.irfft(np.fft.rfft(a, m, axis=axis) * kf.reshape(shape), m, axis=axis)
        a = np.take(a, np.arange(n), axis=axis)
    return a


def over(img, rgb, alpha):
    """a colour (or picture) with its coverage, laid over img (straight alpha)"""
    a = np.asarray(alpha, float)[..., None]
    return img * (1 - a) + np.asarray(rgb, float) * a


def over_pm(img, layer):
    """a premultiplied RGBA layer (0..1) over img (0..255)"""
    return img * (1 - layer[..., 3:4]) + layer[..., :3] * 255


class Cairo:
    """a transparent layer the size of the file, drawn on in frame units (cairo, antialiased)"""

    def __init__(self, w, h):
        import cairocffi
        self.cairo = cairocffi
        self.w, self.h, self.k = w, h, h / 1080
        self.surf = cairocffi.ImageSurface(cairocffi.FORMAT_ARGB32, w, h)
        self.cr = cairocffi.Context(self.surf)
        self.cr.scale(self.k, self.k)

    def rect(self, x, y, w, h, col, alpha=1.0):
        c = hexc(col)
        self.cr.set_source_rgba(c[0] / 255, c[1] / 255, c[2] / 255, alpha)
        self.cr.rectangle(x, y, w, h)
        self.cr.fill()

    def frame(self, x, y, w, h, line, col, alpha=1.0):
        """a box's border, `line` thick, inside its edges (CSS's border-box)"""
        c = hexc(col)
        self.cr.set_source_rgba(c[0] / 255, c[1] / 255, c[2] / 255, alpha)
        self.cr.set_fill_rule(self.cairo.FILL_RULE_EVEN_ODD)
        self.cr.rectangle(x, y, w, h)
        self.cr.rectangle(x + line, y + line, w - 2 * line, h - 2 * line)
        self.cr.fill()
        self.cr.set_fill_rule(self.cairo.FILL_RULE_WINDING)

    def gradient_rect(self, x, y, w, h, x0, y0, x1, y1, stops):
        """a box filled with a linear gradient from (x0, y0) to (x1, y1): stops [(pos, '#rrggbb', alpha), ...]"""
        g = self.cairo.LinearGradient(x0, y0, x1, y1)
        for pos, col, a in stops:
            c = hexc(col)
            g.add_color_stop_rgba(pos, c[0] / 255, c[1] / 255, c[2] / 255, a)
        self.cr.set_source(g)
        self.cr.rectangle(x, y, w, h)
        self.cr.fill()

    def layer(self):
        """premultiplied RGBA, 0..1"""
        self.surf.flush()
        a = np.frombuffer(self.surf.get_data(), np.uint8).reshape(self.h, self.surf.get_stride() // 4, 4)
        a = a[:, :self.w, [2, 1, 0, 3]].astype(float) / 255   # (BGRA in memory, on little-endian machines)
        return a


def frame_grid(w, h):
    """each pixel's centre in frame units"""
    k = h / 1080
    y, x = np.mgrid[0:h, 0:w].astype(float)
    return (x + 0.5) / k, (y + 0.5) / k


def logo_layer(c, x, y, k):
    """Deskpad's mark, the icon theme's "deskpad" (theme/icons/make-icons.py: a writing pad, ruled, with its rings)
    drawn from its own 32-unit grid, `k` frame units a unit, its grid's corner at (x, y)"""
    def box(gx, gy, gw, gh, col):
        c.rect(x + gx * k, y + gy * k, gw * k, gh * k, col)
    box(6, 4, 21, 27, "#000028")              # (its shadow)
    box(5, 3, 21, 27, "#404040")              # (the sheet's outline, then the sheet)
    box(6, 4, 19, 25, "#fffae1")
    for i in range(5):
        box(8, 12 + i * 4, 16, 1, "#78a0dc")  # (the rules)
    box(10, 6, 1, 23, "#dc5050")              # (the margin)
    for i in range(4):
        box(8 + i * 5, 1, 2, 5, "#404040")    # (the rings)


def brand(img, fw, s):
    """the mark and "Deskpad" at the bottom right, as the designs place them: right 190, bottom 150 (frame units),
    the mark 80 x 96 with a soft shadow, a gap of 20, then the name, 72 bold, letters 2 closer, with its own
    shadow"""
    from PIL import ImageDraw, ImageFont
    h, w = img.shape[:2]
    size, spacing = 72 * s, -2 * s
    font = ImageFont.truetype(FONT_BOLD, int(round(size)))
    text = "Deskpad"
    advance = [font.getlength(text[:i]) + i * spacing for i in range(len(text) + 1)]
    tw = advance[-1] / s                               # (frame units, the last letter's spacing included, as CSS)
    left = fw - 190 - (80 + 20 + tw)
    top = 1080 - 150 - 96
    # the mark: whole pixels where its units are (so it's crisp at 1920 x 1080), with drop-shadow(2px 3px 3px)
    mx, my = round((left - 8) * s) / s, round(top * s) / s
    c = Cairo(w, h)
    c.cr.set_antialias(c.cairo.ANTIALIAS_NONE if abs(3 * s - round(3 * s)) < 1e-6 else c.cairo.ANTIALIAS_DEFAULT)
    logo_layer(c, mx, my, 3)
    mark = c.layer()
    sh = np.roll(blur(mark[..., 3], 3 * s), (int(round(3 * s)), int(round(2 * s))), (0, 1))
    img = over(img, (0, 20, 70), sh * 0.45)
    img = over_pm(img, mark)
    # the name: white, text-shadow 2px 3px 5px (a blur of 2.5), baseline where a line-height of 1 puts it
    asc, desc = font.getmetrics()
    base = (top + 12) * s + (size - (asc + desc)) / 2 + asc
    m = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(m)
    tx = (left + 100) * s
    for i, ch in enumerate(text):
        d.text((tx + advance[i], base), ch, font=font, fill=255, anchor="ls")
    a = np.asarray(m, float) / 255
    sh = np.roll(blur(a, 2.5 * s), (int(round(3 * s)), int(round(2 * s))), (0, 1))
    img = over(img, (0, 20, 70), sh * 0.4)
    return over(img, (255, 255, 255), a)


def css_gradient(w, h, fw, angle, stops):
    """CSS's linear-gradient(angle, stops) over the frame: its line as long as the box needs for the corners to
    get the end colours"""
    x, y = frame_grid(w, h)
    a = np.radians(angle)
    dx, dy = np.sin(a), -np.cos(a)
    length = abs(fw * dx) + abs(1080 * dy)
    t = 0.5 + ((x - fw / 2) * dx + (y - 540) * dy) / length
    return ramp(t, [(p, hexc(c)) for p, c in stops])


def ruled(size):
    """Ruled page (Deskpad's own): a sheet of ruled paper turned a little on the desktop's blue, its rules faint, its
    margin red; two squares, and Deskpad's mark and name"""
    w, h, fw = size
    s = h / 1080
    img = css_gradient(w, h, fw, 180, [(0, "#2f62a0"), (0.55, "#3a6ea5"), (1, "#4a7fb6")])
    c = Cairo(w, h)
    cr = c.cr
    cr.save()
    cr.translate(fw / 2, 540)   # (the sheet turned 7 degrees about the frame's middle)
    cr.rotate(np.radians(-7))
    cr.translate(-fw / 2, -540)
    x0, x1 = fw / 2 - 1160, fw / 2 + 1160    # (the rules: past both edges, fading at their ends)
    for i in range(9):
        c.gradient_rect(x0, 150 + 100 * i, x1 - x0, 6, x0, 0, x1, 0,
                        [(0, "#a6caf0", 0), (0.25, "#a6caf0", 0.32), (0.8, "#a6caf0", 0.32), (1, "#a6caf0", 0)])
    mx = 560 - (1920 - fw) / 2              # (the margin: the 4:3 frame is the 16:9 one's middle)
    red = [(0, "#e0564a", 0), (0.2, "#e0564a", 0.75), (0.85, "#e0564a", 0.75), (1, "#e0564a", 0)]
    c.gradient_rect(mx, -200, 10, 1480, 0, -200, 0, 1280, red)
    c.gradient_rect(mx + 15, -200, 3, 1480, 0, -200, 0, 1280, [(p, col, a * 0.6) for p, col, a in red])
    cr.restore()
    if fw == 1920:
        c.rect(1120, 430, 420, 300, "#2a5684", 0.7)
        c.frame(1011, 331, 418, 308, 18, "#a6caf0", 0.6)
    else:   # (the 4:3 design: its squares moved in; its page seen through a narrower window)
        c.rect(970 - 240, 360, 420, 300, "#2a5684", 0.7)
        c.frame(861 - 240, 261, 418, 308, 18, "#a6caf0", 0.6)
    img = over_pm(img, c.layer())
    return dither(brand(img, fw, s), 9)


def geometry(size):
    """Geometry: flat boxes on the desktop's blue, as Windows 2000's own pictures had them, a yellow pad among them"""
    w, h, fw = size
    wide = fw == 1920
    img = np.zeros((h, w, 3)) + hexc("#3a6ea5")
    c = Cairo(w, h)
    # (each box where its design puts it: (16:9 x, 4:3 x), y, ...)
    X = (lambda a, b: a if wide else b)
    c.rect(X(330, 120), 120, 420, 150, "#4f83bb")
    c.frame(X(990, 760), 175, 300, 300, 22, "#8fb4e0", 0.7)
    px = X(1090, 860)   # (the pad: yellow, its sheet paler, a red margin and four rules)
    c.rect(px, 270, 360, 360, "#f2d36e")
    c.rect(px + 46, 316, 268, 268, "#f8e5a6")
    c.rect(px + 46, 316, 6, 268, "#d8574a")
    for i in range(4):
        c.rect(px + 70, 370 + 50 * i, 220, 5, "#a7bde6")
    rw = X(400, 260)    # (a red bar fading out to the right)
    c.gradient_rect(X(1520, 1180), 205, rw, 96, X(1520, 1180), 0, X(1520, 1180) + rw, 0,
                    [(0, "#d8574a", 1), (0.55, "#d8574a", 1), (1, "#d8574a", 0)])
    c.rect(X(380, 150), 700, 470, 140, "#4f83bb")
    lw = X(640, 480)    # (a pale bar coming in from the left)
    c.gradient_rect(0, 800, lw, 130, 0, 0, lw, 0, [(0, "#a6caf0", 0), (0.4, "#a6caf0", 1), (1, "#a6caf0", 1)])
    c.rect(X(560, 350), 760, 420, 110, "#2f5d93", 0.75)
    if wide:
        c.rect(1500, 590, 290, 320, "#2f5d93", 0.65)
    else:
        c.rect(1130, 660, 290, 280, "#2f5d93", 0.65)
    c.frame(X(1330, 1000), 740, 330, 230, 22, "#8fb4e0", 0.7)
    return over_pm(img, c.layer())


def rounded(a, b, x0, y0, x1, y1, r):
    """inside a box with rounded corners (local units)"""
    dx = np.maximum(np.maximum(x0 + r - a, a - (x1 - r)), 0)
    dy = np.maximum(np.maximum(y0 + r - b, b - (y1 - r)), 0)
    return (a >= x0) & (a <= x1) & (b >= y0) & (b <= y1) & (dx * dx + dy * dy <= r * r)


def erf(x):
    """the error function (Abramowitz and Stegun's 7.1.26: within 1.5e-7), for numpy arrays"""
    t = 1 / (1 + 0.3275911 * np.abs(x))
    y = 1 - t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429)))) \
        * np.exp(-x * x)
    return np.sign(x) * y


def pad_layer(w, h, s, left, top):
    """the notepad of "Notepad in soft focus", in perspective (premultiplied RGBA, 0..1): its design's CSS 3D (a
    1700-unit box at (left, -330) with a perspective of 2600, the pad 900 x 1150 at (380, 280) in it, turned
    rotateX(48deg) rotateZ(-34deg); 13 pages 6 apart, a cover, a margin, eight rings) drawn plane by plane, nearest
    on top (a depth buffer, as a browser sorts them). (left, top): the box's corner in the picture, frame units"""
    def rot(axis, deg):
        c_, s_ = np.cos(np.radians(deg)), np.sin(np.radians(deg))
        if axis == "x":
            return np.array([[1, 0, 0], [0, c_, -s_], [0, s_, c_]])
        return np.array([[c_, -s_, 0], [s_, c_, 0], [0, 0, 1]])
    R = rot("x", 48) @ rot("z", -34)
    O, off = np.array([450.0, 575, 0]), np.array([380.0, 280, 0])
    po, d = np.array([850.0, 850]), 2600.0
    py_, px_ = np.mgrid[0:h, 0:w].astype(float)
    Xc, Yc = (px_ + 0.5) / s - left, (py_ + 0.5) / s - top   # (each pixel in the box's units)
    layer = np.zeros((h, w, 4))
    zbuf = np.full((h, w), -1e9)
    col = np.zeros((h, w, 3))

    def plane(A, U, V, a0, b0, a1, b1):
        """a flat thing: its points A + a U + b V (the pad's own units), a0..a1 by b0..b1; the pixels it may cover
        (a window into the image), with each one's (a, b) and nearness"""
        A3, U3, V3 = R @ (np.asarray(A, float) - O) + O + off, R @ np.asarray(U, float), R @ np.asarray(V, float)
        hom = lambda q, one: np.array([q[0] - po[0] * q[2] / d, q[1] - po[1] * q[2] / d, one - q[2] / d])
        Hm = np.stack([hom(U3, 0), hom(V3, 0), hom(A3, 1)], 1)
        corners = Hm @ np.array([[a0, a1, a0, a1], [b0, b0, b1, b1], [1, 1, 1, 1]])
        sx, sy = (corners[0] / corners[2] + left) * s, (corners[1] / corners[2] + top) * s
        x0, x1 = max(int(sx.min()) - 2, 0), min(int(sx.max()) + 3, w)
        y0, y1 = max(int(sy.min()) - 2, 0), min(int(sy.max()) + 3, h)
        if x0 >= x1 or y0 >= y1:
            return None
        win = (slice(y0, y1), slice(x0, x1))
        q = np.linalg.inv(Hm) @ np.stack([Xc[win].ravel(), Yc[win].ravel(), np.ones(Xc[win].size)])
        a, b = (q[0] / q[2]).reshape(Xc[win].shape), (q[1] / q[2]).reshape(Xc[win].shape)
        return win, a, b, A3[2] + a * U3[2] + b * V3[2]

    def solid(p, mask, rgb):
        win, a, b, z = p
        m = mask & (z > zbuf[win])
        zbuf[win][m] = z[m]
        col[win][m] = np.broadcast_to(np.asarray(rgb, float), z.shape + (3,))[m]

    # its shadow, under it all: a box 60 down and right, blurred 30 (in its own plane), 55% of a dark navy
    p = plane((60, 60, -10), (1, 0, 0), (0, 1, 0), -90, -90, 990, 1240)
    if p:
        win, a, b, _ = p
        k = 30 * np.sqrt(2)
        fa = 0.5 * (erf(a / k) - erf((a - 900) / k))
        fb = 0.5 * (erf(b / k) - erf((b - 1150) / k))
        al = (0.55 * fa * fb)[..., None]
        layer[win] = layer[win] * (1 - al) + np.concatenate([np.array(hexc("#081c50")) / 255 * al, al], -1)
    # the back board, the pages, the cover
    p = plane((0, 0, -6), (1, 0, 0), (0, 1, 0), -14, -14, 914, 1164)
    solid(p, rounded(p[1], p[2], -14, -14, 914, 1164, 18), hexc("#1d4190"))
    for i in range(13):
        p = plane((0, 0, i * 6), (1, 0, 0), (0, 1, 0), 0, 0, 900, 1150)
        win, a, b, z = p
        outer = rounded(a, b, 0, 0, 900, 1150, 8)
        inner = rounded(a, b, 3, 3, 897, 1147, 5)
        rgb = np.where(inner[..., None], np.array(hexc("#4f7fd2" if i % 2 else "#4574c8"), float), hexc("#2c5bb0"))
        solid(p, outer, rgb)
    p = plane((0, 0, 80), (1, 0, 0), (0, 1, 0), 0, 0, 900, 1150)
    win, a, b, z = p
    t = 0.5 + ((a - 450) + (b - 575)) * np.sqrt(0.5) / ((900 + 1150) * np.sqrt(0.5))
    rgb = ramp(t, [(0, hexc("#6f9be6")), (0.6, hexc("#3f6fc6")), (1, hexc("#2e5cb3"))])
    stripe = ((b - 120) % 1150) % 142 >= 128   # (its rules: 14 dark in every 142, from 120 down, repeating)
    rgb[stripe] = hexc("#1f4797")
    solid(p, rounded(a, b, 0, 0, 900, 1150, 8), rgb)
    # the rings: standing up through the pad's top edge (46 x 200, a 15-unit band, rounded), 40 above its middle
    for rx in range(70, 771, 100):
        p = plane((rx, 0, -60), (1, 0, 0), (0, 0, 1), 0, 0, 46, 200)
        if p:
            win, a, b, z = p
            ring = rounded(a, b, 0, 0, 46, 200, 23) & ~rounded(a, b, 15, 15, 31, 185, 8)
            solid(p, ring, hexc("#10295e"))
    drawn = zbuf > -1e8
    layer[drawn] = np.concatenate([col[drawn] / 255, np.ones((drawn.sum(), 1))], -1)
    # the margin, pale and a little see-through, just above the cover
    p = plane((0, 0, 81), (1, 0, 0), (0, 1, 0), 150, 0, 166, 1150)
    win, a, b, z = p
    m = ((a >= 150) & (a <= 166) & (b >= 0) & (b <= 1150) & (z >= zbuf[win] - 1e-6))[..., None] * 0.8
    layer[win] = layer[win] * (1 - m) + np.concatenate([np.broadcast_to(np.array(hexc("#9fc0f2")) / 255, m.shape[:2] + (3,)), np.ones(m.shape)], -1) * m
    return layer


def notepad(size):
    """Notepad in soft focus: Deskpad's pad, big and out of focus, on a blue that lightens to the bottom right, with
    Deskpad's mark and name sharp in front of it"""
    w, h, fw = size
    s = h / 1080
    wide = fw == 1920
    img = css_gradient(w, h, fw, 160, [(0, "#2f5fb3"), (0.35, "#2a56a6"), (0.7, "#3b6fc2"), (1, "#6f9de0")])
    # (a pale light at the bottom left: an ellipse blurred 40, worked out past the edges so they don't darken it)
    m = int(160 * s)
    y, x = np.mgrid[-m:h + m, -m:w + m].astype(float)
    x, y = (x + 0.5) / s, (y + 0.5) / s
    cx = 260 if wide else 20
    ell = ((((x - cx) / 620) ** 2 + ((y - 980) / 300) ** 2) <= 1).astype(float)
    img = over(img, hexc("#cfe0ff"), blur(ell, 40 * s)[m:m + h, m:m + w] * 0.55)
    m = int(30 * s)   # (and the pad worked out past the edges too, for its blur of 9)
    pad = pad_layer(w + 2 * m, h + 2 * m, s, (-60 if wide else -200) + m / s, -330 + m / s)
    img = over_pm(img, blur(pad, 9 * s)[m:m + h, m:m + w])
    return dither(brand(img, fw, s), 10)


def main():
    os.makedirs(TILES, exist_ok=True)
    for name, f in [("Azure", azure), ("Rolling Hills", hills), ("Dunes", dunes), ("Aurora", aurora),
                    ("Ripples", ripples), ("Nebula", nebula), ("Morning Lake", lake), ("Waves", waves)]:
        save_jpg(f(), name)
        print(name)
    for name, f in [("Ruled page", ruled), ("Geometry", geometry), ("Notepad in soft focus", notepad)]:
        save_jpg_sharp(f(WIDE), name)
        save_jpg_sharp(f(SQUARE), name + " (4x3)")
        print(name)
    for name, f in [("Sandstone", sandstone), ("Linen", linen), ("Blue Weave", weave), ("Pebbles", pebbles),
                    ("Bubbles", bubbles), ("Marble", marble), ("Parquet", parquet), ("Stucco", stucco)]:
        save_png(f(), name)
        print(name)


if __name__ == "__main__":
    main()
