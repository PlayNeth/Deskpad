#!/usr/bin/env python3
"""Deskpad's wallpapers and tiles, drawn from scratch (numpy and Pillow). The results are shipped in
theme/wallpapers/deskpad; this script makes them again, the same every time.

The wallpapers are 1920 x 1080 JPEGs: landscapes and abstracts in the spirit of the turn of the century's desktops.
The landscapes are lit 3D ground (a voxel landscape, drawn slice by slice, two by two samples a pixel) under
painted skies.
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


class Field:
    """a smooth random field that wraps round (noise with its spectrum tilted by 1/f^beta), read anywhere: smooth
    between its points (Catmull-Rom), so its slopes are smooth too; about -1..1"""

    def __init__(self, n, beta, seed, lo=1):
        self.g = periodic_noise(n, n, beta, seed, lo).astype(np.float32)
        self.n = n

    def __call__(self, x, y):
        n = self.n
        x = np.asarray(x, np.float32)
        y = np.asarray(y, np.float32)
        x0, y0 = np.floor(x), np.floor(y)
        tx, ty = x - x0, y - y0
        xi, yi = x0.astype(np.int64), y0.astype(np.int64)

        def w(t):   # (Catmull-Rom's four weights)
            t2, t3 = t * t, t * t * t
            return (-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1, -1.5 * t3 + 2 * t2 + 0.5 * t,
                    0.5 * t3 - 0.5 * t2)
        wx, wy = w(tx), w(ty)
        out = np.zeros(x.shape, np.float32)
        for j in range(4):
            row = (yi + j - 1) % n
            acc = np.zeros(x.shape, np.float32)
            for i in range(4):
                acc += wx[i] * self.g[row, (xi + i - 1) % n]
            out += wy[j] * acc
        return out


def terrain(w, h, horizon, cam, focal, near, far, height, shade, sky, slices=2000, ss=2):
    """a landscape in perspective over `sky` (h x w x 3): ground height(x, d) (x across, d away, z up; the
    camera at height `cam`, looking level, `focal` pixels), coloured by shade(x, d, z, (nx, ny, nz)) -> rgb, from
    `near` to `far`. Drawn as slices of the ground from near to far, each showing where it rises above those in
    front (a voxel landscape), `ss` x `ss` samples a pixel"""
    W2, H2 = w * ss, h * ss
    d = np.geomspace(near, far, slices).astype(np.float32)   # (each a step further by the same share)
    sx = ((np.arange(W2) + 0.5) / ss - w / 2).astype(np.float32)
    D = np.broadcast_to(d[:, None], (slices, W2))
    X = sx[None, :] * D / focal
    Z = height(X, D).astype(np.float32)
    Y = (horizon + (cam - Z) * focal / D) * ss   # (each slice's top, in samples)
    # (slopes: across the columns, and from slice to slice)
    dzx = np.gradient(Z, axis=1) / (D / focal / ss)
    dzd = np.gradient(Z, d, axis=0)
    nz = 1 / np.sqrt(1 + dzx * dzx + dzd * dzd)
    col = shade(X, D, Z, (-dzx * nz, -dzd * nz, nz)).astype(np.float32)
    m = np.minimum.accumulate(Y, axis=0)
    rows = np.arange(H2, dtype=np.float32) + 0.5
    idx = np.empty((H2, W2), np.int32)
    for c in range(W2):   # (each sample row: the nearest slice that reaches up to it)
        idx[:, c] = np.searchsorted(-m[:, c], -rows, side="left")
    ground = idx < slices
    i = np.minimum(idx, slices - 1)
    ip = np.maximum(i - 1, 0)
    cc = np.broadcast_to(np.arange(W2), (H2, W2))
    y0, y1 = Y[i, cc], Y[ip, cc]
    f = np.clip((rows[:, None] - y0) / np.maximum(y1 - y0, 1e-3), 0, 1)[..., None]
    f[idx == 0] = 0
    g = col[i, cc] * (1 - f) + col[ip, cc] * f
    big = np.repeat(np.repeat(sky, ss, 0), ss, 1)
    out = np.where(ground[..., None], g, big)
    out = out.reshape(h, ss, w, ss, 3).mean((1, 3))
    return out, ground.reshape(h, ss, w, ss).mean((1, 3))


def cumulus(sky, seed, n, top, bottom, scale=1.0):
    """fair-weather clouds over a sky: each a heap of soft round puffs on a flat base, their edges frayed by noise,
    lit from above (bright where there's little cloud over them, greyer underneath); smaller and flatter nearer
    the horizon (top..bottom: the band of the picture, 0..1, they're in)"""
    r = rng(seed)
    dens = np.zeros((H, W))
    fray = Field(256, 1.7, seed, 8)(u * 120, v * 70) + 0.5 * Field(256, 1.5, seed + 1, 24)(u * 240, v * 140)
    for k in range(n):
        cy = top + (bottom - top) * r.uniform(0.0, 1) ** 1.5   # (more of them high up, where they're bigger)
        persp = 1 - 0.7 * (cy - top) / (bottom - top)
        cw = r.uniform(0.06, 0.13) * persp * scale                # (half its width, of the picture's)
        cx = r.uniform(0.04, 0.96)
        flat = 0.55 + 0.45 * persp                                # (further off: flatter)
        base = cy
        one = np.zeros((H, W))
        for _ in range(int(r.integers(9, 16))):
            off = r.uniform(-1, 1)
            px = cx + off * cw
            rad = cw * r.uniform(0.22, 0.42) * (1.15 - abs(off) * 0.55)
            py = base - rad * W / H * flat * r.uniform(0.2, 1.1)
            dx, dy = (u - px) * W / H, (v - py) / flat
            dd = np.sqrt(dx * dx + dy * dy) / (rad * W / H)
            one = np.maximum(one, smooth(1.0, 0.86, dd + 0.12 * fray))
        dens = np.maximum(dens, one * smooth(base + 0.01 * persp, base - 0.004, v))
    dens = np.clip(dens, 0, 1)
    over = np.roll(blur(dens, 10), 14, 0)                     # (the cloud above each point)
    lit = np.clip(1.12 - 0.42 * over, 0.62, 1)
    c = lerp(lerp(sky, (226, 232, 244), 0.85) * 0.78, (255, 255, 255), lit)
    return lerp(sky, c, dens * 0.97)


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
    """rolling green hills under a summer sky: a long green rise in front, gentler ones going off into the haze"""
    horizon = 0.56 * H
    sky = ramp(v / 0.56, [(0, (38, 98, 192)), (0.55, (92, 152, 224)), (1, (190, 218, 242))])
    sky = cumulus(sky, 23, 8, 0.08, 0.5)
    big, mid, small = Field(128, 3.0, 31, 4), Field(128, 3.0, 32, 4), Field(256, 2.0, 33, 8)
    tone = Field(128, 2.5, 34, 4)

    def height(x, d):
        crest = 230 + 60 * big(x / 30, 3.0)   # (the rise in front: its crest wanders across, dipping right of middle)
        top = 30 * (1 + 0.5 * mid(x / 12, 9.0)) * (1 - 0.9 * np.exp(-((x - 120) / 80) ** 2)) \
            * (1 + 0.5 * np.exp(-((x + 260) / 160) ** 2))
        rise = top * np.where(d < crest, np.exp(-((d - crest) / 150) ** 2), np.exp(-((d - crest) / 260) ** 2))
        far = (20 + d * 0.035) * (0.75 + big(x / 25 + 40, d / 25)) * smooth(250, 700, d)
        return rise + far + mid(x / 6, d / 6) * 2.5 + small(x / 2, d / 2) * 0.3

    L = np.array([-0.6, -0.35, 0.72])
    L /= np.linalg.norm(L)

    def shade(x, d, z, n):
        nx, ny, nz = n
        diff = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1)
        t = 0.5 + 0.5 * tone(x / 5, d / 5)
        grass = lerp((62, 124, 26), (124, 176, 46), t) * (1 + 0.05 * small(x * 3, d * 3)[..., None])
        c = grass * (0.38 + 0.75 * diff)[..., None]
        haze = 1 - np.exp(-d / 1400)
        return lerp(c, (176, 206, 236), haze * 0.9)

    img, _ = terrain(W, H, horizon, 6, 900, 3, 9000, height, shade, sky)
    return dither(img, 2)


def dunes():
    """sand dunes at sundown: long ridges with sharp crests, their faces to the sun lit gold and the others in
    violet shadow, rippled by the wind, going off to a hazy horizon under a glowing sky"""
    horizon = 0.5 * H
    sx0, sy0 = 0.26, 0.42   # (the sun, low over the dunes)
    sky = ramp(v / 0.5, [(0, (52, 60, 120)), (0.45, (150, 104, 140)), (0.8, (236, 150, 112)), (1, (252, 204, 140))])
    dsun = np.sqrt(((u - sx0) * W / H) ** 2 + (v - sy0) ** 2)
    sky = sky + np.exp(-dsun / 0.12)[..., None] * np.array([90, 60, 30]) \
        + np.exp(-(dsun / 0.32) ** 2)[..., None] * np.array([40, 26, 10])
    sky = lerp(sky, (255, 246, 214), smooth(0.034, 0.028, dsun))
    warp, warp2, swell = Field(128, 3.0, 51, 4), Field(128, 3.0, 52, 4), Field(128, 3.0, 53, 3)
    fine = Field(256, 2.0, 54, 16)

    def profile(t):
        """a dune across its ridge, 0..1: a long gentle climb, then a steep slip face (rounded at the foot)"""
        f = t - np.floor(t)
        climb = np.sin(np.clip(f / 0.72, 0, 1) * np.pi / 2) ** 1.6
        fall = (1 - np.clip((f - 0.72) / 0.28, 0, 1)) ** 2
        return np.where(f < 0.72, climb, fall)

    def phase(x, d, wave, ang, seed_off):
        a = np.radians(ang)
        return (x * np.cos(a) + d * np.sin(a)) / wave + 0.9 * warp(x / wave * 3 + seed_off, d / wave * 3) \
            + 0.3 * warp2(x / wave * 9, d / wave * 9 + seed_off)

    def ridge(x, d, wave, ang, amp, seed_off):
        # (far off, gentler: finer than the slices there, a sharp crest would only flicker)
        soft = np.exp(-d / (wave * 9))
        p = profile(phase(x, d, wave, ang, seed_off))
        return amp * (p * soft + 0.5 * (1 - soft)) * (0.75 + 0.35 * swell(x / wave * 2 + seed_off, d / wave * 2))

    def height(x, d):
        return ridge(x, d, 420, 155, 70, 0) + ridge(x, d, 150, 125, 4, 31) + 0.05 * fine(x / 1.5, d / 4)

    L = np.array([-0.8, 0.45, 0.3])   # (toward the sun: to the left, ahead, low)
    L /= np.linalg.norm(L)

    def shade(x, d, z, n):
        nx, ny, nz = n
        # (the wind's ripples: a little tilt to the surface, finer up close)
        rip = np.sin(phase(x, d, 9, 140, 7) * 6.283) * 0.035 * np.exp(-d / 260)
        diff = np.clip((nx + rip) * L[0] + ny * L[1] + nz * L[2], 0, 1)
        lit = ramp(np.clip(diff * 1.7, 0, 1), [(0, (140, 92, 118)), (0.45, (214, 140, 108)), (1, (255, 206, 132))])
        c = lit * (0.97 + 0.03 * fine(x / 3, d / 3))[..., None]
        haze = 1 - np.exp(-d / 5000)
        return lerp(c, (240, 170, 130), haze * 0.85)

    img, _ = terrain(W, H, horizon, 60, 1000, 20, 20000, height, shade, sky)
    return dither(img, 3)


def aurora():
    """the northern lights over snowy hills at night: green curtains, their rays reaching up into violet, over a
    dark wooded ridge, the snow below catching their light"""
    horizon = 0.66 * H
    sky = ramp(v / 0.66, [(0, (3, 6, 20)), (0.55, (8, 20, 46)), (1, (18, 44, 70))])
    r = rng(61)
    # stars: many faint, a few bright with a soft glow
    n = 1400
    sx, sy, sb = r.uniform(0, W, n), r.uniform(0, H * 0.66, n), r.uniform(0, 1, n) ** 4
    stars = np.zeros((H, W))
    np.add.at(stars, (sy.astype(int), sx.astype(int)), 60 + 195 * sb)
    stars = stars + blur(stars * (stars > 200), 2.0) * 3
    img = sky + stars[..., None] * np.array([0.9, 0.95, 1.0])
    # the curtains: each a ribbon wandering across; bright and sharp along its lower edge, fading upward in rays
    glow = np.zeros((H, W, 3))
    for k, (y0, amp, ph, height, bright) in enumerate([(0.36, 0.08, 0.4, 0.22, 1.0), (0.24, 0.06, 2.3, 0.16, 0.65)]):
        f = Field(256, 2.6, 70 + k, 3)
        fold = Field(256, 2.0, 80 + k, 12)
        edge = y0 + amp * np.sin(u * 3.1 + ph) + 0.05 * f(u * 40, k * 9.0)
        above = edge - v                                   # (how far above the lower edge, of the picture)
        ray = Field(1024, 1.0, 90 + k, 40)
        rays = np.clip(0.5 + 0.9 * ray(u * 700 + 40 * fold(u * 6, v * 1.2), v * 6), 0, 1) ** 1.5   # (rays, standing up)
        rays = 0.35 + 0.65 * rays
        reach = height * (0.6 + 0.4 * (1 + f(u * 25 + 3, 1.0)))   # (how far up its rays go, here)
        body = np.where(above > 0, np.exp(-above / reach) * (1 + 1.2 * smooth(0.25, 0.9, above / height)), 0)
        lower = smooth(-0.012, 0.004, above)              # (its lower edge: soft below, crisp above)
        inten = (body + 1.4 * np.exp(-np.clip(above, 0, None) / 0.01)) * lower * rays * bright \
            * (0.3 + 0.9 * smooth(-0.4, 0.3, f(u * 10 + 7, 2.0)))
        t = np.clip(above / height, 0, 1.6) / 1.6          # (colour: green low, teal, then violet up high)
        col = ramp(t, [(0, (110, 255, 170)), (0.3, (60, 235, 160)), (0.6, (70, 170, 210)), (1, (190, 90, 230))])
        glow += col * inten[..., None]
    img = img + glow * 1.1 + blur(glow, 24) * 0.7
    # the land: snowy slopes lit faintly by the lights, rising to a ridge
    base = Field(128, 3.0, 91, 4)

    def height(x, d):
        return 10 * base(x / 16, d / 16) + smooth(380, 600, d) * (44 + 34 * base(x / 26, d / 26))

    def shade(x, d, z, n):
        nx, ny, nz = n
        light = np.clip(0.35 + 0.75 * (-0.25 * nx + 0.45 * ny + 0.85 * nz), 0, 1.2)
        c = np.array([34, 54, 76.0]) * light[..., None] \
            + np.array([12, 46, 40.0]) * (light ** 4 * smooth(1200, 100, d))[..., None]   # (the lights' green)
        return lerp(c, (16, 34, 56), 1 - np.exp(-d / 5000))

    land, cover = terrain(W, H, horizon, 10, 1200, 6, 9000, height, shade, img)
    # pines along the ridge: dark firs standing on its skyline, drawn as stacked triangles
    top = np.argmax(cover > 0.5, axis=0).astype(float)
    c = Cairo(W, H)
    c.cr.scale(1 / c.k, 1 / c.k)   # (pixels, here)
    c.cr.set_source_rgba(4 / 255, 9 / 255, 16 / 255, 1)
    x = 0.0
    while x < W:
        th = r.uniform(16, 52)
        tw = th * r.uniform(0.32, 0.42)
        by = top[int(min(x, W - 1))] + 4
        for t in range(4):   # (tiers, smaller up the tree)
            yb = by - th * t * 0.22
            ww = tw * (1 - t * 0.2)
            c.cr.move_to(x - ww / 2, yb)
            c.cr.line_to(x + ww / 2, yb)
            c.cr.line_to(x, yb - th * 0.42)
            c.cr.close_path()
        c.cr.rectangle(x - 1, by - 2, 2, 6)
        c.cr.fill()
        x += r.uniform(2, 9) if r.uniform() < 0.9 else r.uniform(16, 60)
    land = over_pm(land, c.layer())
    return dither(land, 4)


def ripples():
    """clear blue water seen from above: the light its ripples gather into bright wandering lines on the bottom"""
    # (caustics: each point's light pushed about by the surface's slopes, again and again, and gathered where many
    # paths meet; the well-known "tileable water caustic" iteration, its pattern warped so it doesn't repeat)
    k = 1.6
    px, py = (u - 0.5) * W / H * k + 2, v * k + 0.3
    warp1, warp2 = Field(128, 2.4, 101, 3), Field(128, 2.4, 102, 3)
    px = px + 0.3 * warp1(px * 5, py * 5)
    py = py + 0.3 * warp2(px * 5, py * 5)
    p_x, p_y = px * 6.2832 - 250, py * 6.2832 - 250
    c = np.ones((H, W))
    ix, iy = p_x.copy(), p_y.copy()
    for n in range(5):
        t = 7.3 * (1 - 3.5 / (n + 1))
        ix, iy = p_x + np.cos(t - ix) + np.sin(t + iy), p_y + np.sin(t - iy) + np.cos(t + ix)
        c += 1 / np.sqrt((p_x * 0.005 / (np.sin(ix + t) + 1e-6)) ** 2 + (p_y * 0.005 / (np.cos(iy + t) + 1e-6)) ** 2)
    c = c / 5
    c = np.clip(np.abs(1.17 - c ** 1.4), 0, 1) ** 10
    depth = 0.5 + 0.5 * Field(64, 3.0, 103, 2)(u * 12, v * 8)
    water = ramp(np.clip(v * 0.5 + u * 0.3 + 0.35 * depth, 0, 1),
                 [(0, (40, 170, 190)), (0.5, (18, 118, 160)), (1, (10, 72, 128))])
    img = water * (0.9 + 0.1 * depth[..., None])
    img = img + (c * (1 - 0.35 * depth))[..., None] * np.array([150, 220, 215]) * 0.75
    img = img + blur(c, 6)[..., None] * np.array([40, 90, 90]) * 0.6
    vig = 1 - 0.25 * ((u - 0.5) ** 2 + (v - 0.5) ** 2)
    return dither(img * vig[..., None], 5)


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
    """mountains in the morning, snow on their tops and mist in their valleys, mirrored in a still lake below a
    dark wooded shore"""
    horizon = 0.5 * H
    shore = 900.0                       # (the far shore, this far off; nearer: water)
    sky = ramp(v / 0.5, [(0, (92, 138, 200)), (0.55, (176, 190, 214)), (0.85, (240, 206, 176)), (1, (252, 226, 190))])
    sun = np.exp(-(((u - 0.3) * W / H) ** 2 + ((v - 0.47) / 0.6) ** 2) / 0.05)
    sky = sky + sun[..., None] * np.array([18, 14, 4])
    rid, rid2, base, tree = Field(256, 2.2, 122, 6), Field(256, 2.0, 123, 20), Field(128, 3.0, 124, 3), \
        Field(512, 1.4, 125, 60)

    def ridged(x, y):
        """mountain ridges: noise folded sharp at its zero (three octaves, the finer ones where it's high)"""
        out, amp, w = 0.0, 1.0, 1.0
        for f, k in ((rid, 1.0), (rid2, 2.3), (rid, 3.7)):
            r = 1 - np.abs(f(x * k + 17 * k, y * k))
            r = r * r
            out = out + r * amp * w
            w = np.clip(r * 1.6, 0, 1)
            amp *= 0.33
        return out

    def height(x, d):
        env = np.exp(-((d - 3000) / 1100) ** 2) + 0.6 * np.exp(-((d - 5200) / 1500) ** 2)
        mass = 0.5 + 0.35 * base(x / 90, 1.0) + 0.5 * np.exp(-((x + 700) / 900) ** 2)   # (highest left of middle)
        mtn = 470 * ridged(x / 160, d / 160) * env * mass
        near = smooth(shore, shore + 60, d)
        hills = (4 + 7 * (0.5 + 0.5 * base(x / 12 + 9, d / 12))) * near * smooth(2200, 1300, d)
        trees = 6 * np.clip(0.5 + 0.9 * tree(x / 0.8, d / 0.8), 0, 1) ** 2 * near * smooth(1600, 1300, d)
        return np.where(d < shore, -2.0, hills + trees + mtn)

    L = np.array([-0.6, -0.2, 0.5])
    L /= np.linalg.norm(L)

    def shade(x, d, z, n):
        nx, ny, nz = n
        diff = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1)
        snow = smooth(290, 360, z + 80 * rid2(x / 30, d / 30)) * smooth(0.4, 0.7, nz)
        rock = lerp((62, 70, 92), (92, 92, 100), smooth(0.4, 0.9, nz))
        forest = np.array([28, 50, 40.0])
        alb = np.where(((z < 90 + 40 * rid2(x / 20, d / 20)) & (d < 3600))[..., None], forest, rock)
        alb = lerp(alb, (246, 244, 250), snow)
        c = alb * (np.array([0.52, 0.58, 0.72]) + diff[..., None] * np.array([0.78, 0.7, 0.56]))
        mist = smooth(60, 0, z) * 0.18 * (d > 1500)     # (morning mist low down, over the water and in the valleys)
        haze = 1 - np.exp(-d / 11000)
        c = lerp(c, (182, 196, 222), np.clip(haze * 0.9 + mist, 0, 1))
        return np.where((d < shore)[..., None], np.array([28, 50, 40.0]), c)   # (the water: drawn later)

    img, _ = terrain(W, H, horizon, 8, 1300, 20, 9000, height, shade, sky, slices=2600)
    # the lake: what's above its far shore, upside down, a little darker and bluer, rippled across
    water_top = horizon + 10 * 1300 / shore
    wy = int(np.ceil(water_top))
    rows = np.arange(wy, H)
    src = np.clip(2 * water_top - rows - 1, 0, H - 1)
    wob = (np.sin(rows * 0.31) * 0.5 + np.sin(rows * 0.11 + 1) * 0.7) * np.clip((rows - wy) / 120, 0, 1.5)
    xs = np.clip(np.arange(W)[None, :] + wob[:, None], 0, W - 1)
    y0 = np.floor(src).astype(int)
    fy = (src - y0)[:, None, None]
    x0 = np.floor(xs).astype(int)
    fx = (xs - x0)[..., None]
    x1 = np.minimum(x0 + 1, W - 1)
    y1 = np.minimum(y0 + 1, H - 1)
    refl = (img[y0[:, None], x0] * (1 - fx) + img[y0[:, None], x1] * fx) * (1 - fy) \
        + (img[y1[:, None], x0] * (1 - fx) + img[y1[:, None], x1] * fx) * fy
    t = np.clip((rows - wy) / (H - wy), 0, 1)[:, None, None]
    water = refl * (0.82 - 0.2 * t) + np.array([8, 22, 34]) * (0.5 + t)
    # (the breeze: faint lighter streaks across, here and there)
    breeze = smooth(0.55, 0.9, Field(256, 1.6, 126, 4)(*np.meshgrid(np.arange(W) / 40.0, rows / 3.0)))
    water = water + (breeze * (1 - t[..., 0]) * 14)[..., None]
    img[wy:] = water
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


def tile_field(beta, seed, lo=1):
    return periodic_noise(T, T, beta, seed, lo)


def wrap_d(a, b):
    """distance between positions on the tile, the short way round"""
    d = np.abs(a - b)
    return np.minimum(d, T - d)


def sandstone():
    """sandstone: soft bands laid down in layers, gently wavy, fine-grained"""
    warp = tile_field(2.4, 201, 1)
    t = ty / T * 4 + warp * 0.45 + tile_field(2.0, 202, 2) * 0.15
    bands = 0.5 + 0.5 * np.sin(t * 6.2832) * 0.6 + 0.2 * np.sin(t * 6.2832 * 3 + 1)
    grain = tile_field(0.3, 203, 30) * 0.5 + tile_field(1.0, 204, 8) * 0.5
    base = ramp(0.45 + 0.3 * bands + 0.1 * grain, [(0, (176, 118, 76)), (0.5, (212, 160, 108)), (1, (238, 200, 150))])
    h = bands * 0.4 + grain * 0.25
    return base * lit(h, 0.7)[..., None] + rng(205).uniform(-2, 2, (T, T, 1))


def linen():
    """linen: a plain weave of slightly uneven threads, warm off-white"""
    n = 48                                      # (threads each way)
    cell = T / n
    r = rng(211)
    tone_w, tone_h = r.uniform(-1, 1, n), r.uniform(-1, 1, n)
    ix, iy = (tx // cell).astype(int) % n, (ty // cell).astype(int) % n
    fx, fy = (tx % cell) / cell, (ty % cell) / cell
    over = (ix + iy) % 2 == 0                   # (where the warp lies over the weft)
    warp = np.sin(fx * np.pi) ** 0.7           # (each thread's roundness across)
    weft = np.sin(fy * np.pi) ** 0.7
    hgt = np.where(over, warp * (0.6 + 0.4 * np.sin(fy * np.pi)), weft * (0.6 + 0.4 * np.sin(fx * np.pi)))
    tone = np.where(over, tone_w[ix], tone_h[iy]) * 0.05 + tile_field(1.0, 212, 6) * 0.04
    t = 0.35 + 0.6 * hgt + tone
    return ramp(t, [(0, (176, 166, 144)), (0.6, (226, 218, 198)), (1, (244, 238, 224))])


def weave():
    """a basket weave, blue: pairs of flat strands, over two and under two, a little shadow where they dip"""
    cell = T // 8
    cx, cy = (tx // cell).astype(int), (ty // cell).astype(int)
    horiz = (cx + cy) % 2 == 0
    fx, fy = (tx % cell) / cell, (ty % cell) / cell
    across = np.where(horiz, fy, fx)            # (across the strands)
    along = np.where(horiz, fx, fy)
    strand = (across * 2) % 1                   # (two strands a cell)
    round_ = np.sin(strand * np.pi) ** 0.6
    dip = 0.55 + 0.45 * np.sin(along * np.pi) ** 0.8   # (lower at the cell's ends, where they go under)
    gap = smooth(0.0, 0.08, strand) * smooth(1.0, 0.92, strand)
    h = round_ * dip * gap
    col = ramp(h, [(0, (12, 28, 72)), (0.45, (40, 84, 160)), (0.8, (88, 140, 214)), (1, (150, 190, 240))])
    sheen = 1 + 0.06 * np.where(horiz, 1, -1)   # (the two ways catch the light differently)
    return col * (sheen * (0.96 + 0.04 * tile_field(1.0, 221, 4)))[..., None]


def pebbles():
    """river pebbles, rounded and smooth, in greys, slate and tan, lying close in sand"""
    r = rng(231)
    placed = []
    for _ in range(3000):                       # (packed close, none much over another)
        if len(placed) >= 40:
            break
        cx, cy, a = r.uniform(0, T), r.uniform(0, T), r.uniform(11, 21)
        if all(np.hypot(min(abs(cx - x), T - abs(cx - x)), min(abs(cy - y), T - abs(cy - y))) > (a + b) * 0.72
               for x, y, b in placed):
            placed.append((cx, cy, a))
    hgt = np.zeros((T, T))
    col = np.zeros((T, T, 3))
    for cx, cy, a in placed:
        ang, asp = r.uniform(0, np.pi), r.uniform(0.62, 0.95)
        dx = (tx - cx + T / 2) % T - T / 2
        dy = (ty - cy + T / 2) % T - T / 2
        u_ = (dx * np.cos(ang) + dy * np.sin(ang)) / a
        v_ = (-dx * np.sin(ang) + dy * np.cos(ang)) / (a * asp)
        q = np.sqrt(u_ * u_ + v_ * v_)
        dome = np.sqrt(np.clip(1 - q * q, 0, 1)) * a * 0.45
        top = dome > hgt
        hgt = np.where(top, dome, hgt)
        c = ramp(np.array(r.uniform()), [(0, (96, 100, 110)), (0.3, (140, 138, 132)), (0.6, (178, 162, 136)),
                                         (0.8, (118, 110, 104)), (1, (204, 192, 172))])
        col = np.where(top[..., None], c * r.uniform(0.92, 1.06), col)
    shade = np.clip(lit(hgt, 0.2), 0.62, 1.3)
    spec = smooth(1.18, 1.36, shade)[..., None] * 60
    stone = col * (0.95 + 0.05 * tile_field(0.8, 232, 10))[..., None] * shade[..., None] + spec
    sand = np.array([156, 138, 108.0]) * (0.86 + 0.14 * tile_field(0.2, 233, 40))[..., None]
    near = blur(np.tile((hgt > 0).astype(float), (3, 3)), 3)[T:2 * T, T:2 * T]   # (sand darker in the stones' shade)
    sand = sand * (1 - 0.35 * near)[..., None]
    m = smooth(0, 0.8, hgt)[..., None]
    return sand * (1 - m) + stone * m


def bubbles():
    """bubbles rising in clear blue-green water: thin bright rims and a gleam each"""
    r = rng(241)
    img = ramp(0.5 + 0.25 * np.cos(ty / T * 6.2832) + 0.12 * tile_field(1.8, 242, 1),
               [(0, (16, 104, 140)), (1, (40, 156, 178))])
    placed = []
    tries = 0
    while len(placed) < 16 and tries < 4000:   # (none overlapping)
        tries += 1
        cx, cy, rad = r.uniform(0, T), r.uniform(0, T), r.uniform(5, 24) if len(placed) > 3 else r.uniform(18, 26)
        if all(np.hypot(min(abs(cx - a), T - abs(cx - a)), min(abs(cy - b), T - abs(cy - b))) > rad + c + 3
               for a, b, c in placed):
            placed.append((cx, cy, rad))
    for cx, cy, rad in placed:
        dx = (tx - cx + T / 2) % T - T / 2
        dy = (ty - cy + T / 2) % T - T / 2
        d = np.sqrt(dx * dx + dy * dy) / rad
        rim = np.exp(-((d - 0.97) / 0.05) ** 2) * (0.55 + 0.45 * smooth(0.3, -0.6, (dx + dy) / rad / 1.4))
        inside = (d < 1) * (0.06 + 0.18 * d ** 4)
        gleam = np.exp(-(((dx + rad * 0.42) ** 2 + (dy + rad * 0.42) ** 2) / (rad * 0.18) ** 2)) * 0.95
        lower = np.exp(-((d - 0.78) / 0.08) ** 2) * smooth(0.2, 0.8, (dx + dy) / rad / 1.4) * 0.25
        a = np.clip(rim + inside + gleam + lower, 0, 1)
        img = img + a[..., None] * (np.array([235, 250, 255]) - img) * 0.8
    return img


def marble():
    """white marble, faintly clouded, with a few fine grey veins wandering across it"""
    cloud = 0.5 + 0.5 * tile_field(1.6, 253, 2)
    base = lerp((226, 226, 224), (246, 245, 242), cloud)
    vein = np.zeros((T, T))
    for seed, w, strength in ((251, 0.018, 0.85), (252, 0.012, 0.5), (255, 0.03, 0.25)):
        n = tile_field(2.4, seed, 1) + 0.15 * tile_field(1.4, seed + 10, 6)
        vein = np.maximum(vein, np.exp(-(n / w) ** 2) * strength)
    soft = np.tile(vein, (3, 3))
    vein = np.maximum(vein, blur(soft, 2.5)[T:2 * T, T:2 * T] * 0.8)
    return lerp(base, (110, 116, 126), np.clip(vein, 0, 1)) + rng(254).uniform(-1.2, 1.2, (T, T, 1))


def parquet():
    """oak parquet: squares of three planks each, every other square turned, each plank its own shade and grain,
    their edges bevelled"""
    sq = T // 4                                 # (a square of planks)
    pw = sq / 3
    k = ((tx // sq) + (ty // sq)).astype(int) % 2
    lx, ly = tx % sq, ty % sq
    across = np.where(k == 0, ly, lx)
    along = np.where(k == 0, lx, ly)
    plank = (across // pw).astype(int)
    sid = ((tx // sq).astype(int) * 7 + (ty // sq).astype(int) * 13 + plank * 3) % 23
    r = rng(261)
    tone = r.uniform(0.82, 1.12, 23)[sid]
    phase = r.uniform(0, 6.28, 23)[sid]
    wob = tile_field(1.6, 262, 2)
    grain = 0.5 + 0.5 * np.sin(across * 2.4 + np.sin(along * 0.11 + phase) * 2.5 + wob * 3 + phase)
    fine = tile_field(0.4, 263, 30) * 0.5
    base = ramp(0.35 + 0.35 * grain + 0.1 * fine, [(0, (122, 74, 36)), (0.5, (170, 112, 60)), (1, (206, 152, 92))])
    base = base * tone[..., None]
    fa, fl = across % pw, along
    bevel = np.minimum(np.minimum(fa, pw - fa), np.minimum(fl, sq - fl))
    edge = smooth(0, 1.6, bevel)
    light = np.where((fa < 1.2) | (fl < 1.2), 1.12, np.where((pw - fa < 1.2) | (sq - fl < 1.2), 0.7, 1.0))
    return base * (0.5 + 0.5 * edge)[..., None] * light[..., None]


def stucco():
    """stucco: warm cream plaster, softly lumpy, lit from the top left"""
    n = tile_field(1.5, 271, 2) * 0.6 + tile_field(0.8, 272, 12) * 0.4
    trowel = np.abs(tile_field(2.2, 273, 2))
    h = n * 1.2 + smooth(0.1, 0.0, trowel) * 0.3
    shade = np.clip(lit(h, 0.55), 0.75, 1.2)
    base = np.array([230, 216, 190.0]) * (0.97 + 0.05 * tile_field(1.2, 274, 3))[..., None]
    return base * shade[..., None]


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
    pale = np.broadcast_to(np.array(hexc("#9fc0f2")) / 255, m.shape[:2] + (3,))
    layer[win] = layer[win] * (1 - m) + np.concatenate([pale, np.ones(m.shape)], -1) * m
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
