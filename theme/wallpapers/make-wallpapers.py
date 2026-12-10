#!/usr/bin/env python3
"""Deskpad's wallpapers and tiles, drawn from scratch (numpy and Pillow). The results are shipped in
theme/wallpapers/deskpad; this script makes them again, the same every time.

The wallpapers are 1920 x 1080 JPEGs: landscapes and abstracts in the spirit of the turn of the century's desktops.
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


def main():
    os.makedirs(TILES, exist_ok=True)
    for name, f in [("Azure", azure), ("Rolling Hills", hills), ("Dunes", dunes), ("Aurora", aurora),
                    ("Ripples", ripples), ("Nebula", nebula), ("Morning Lake", lake), ("Waves", waves)]:
        save_jpg(f(), name)
        print(name)
    for name, f in [("Sandstone", sandstone), ("Linen", linen), ("Blue Weave", weave), ("Pebbles", pebbles),
                    ("Bubbles", bubbles), ("Marble", marble), ("Parquet", parquet), ("Stucco", stucco)]:
        save_png(f(), name)
        print(name)


if __name__ == "__main__":
    main()
