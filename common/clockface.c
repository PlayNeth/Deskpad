/* An analog clock, as Windows 2000's: teal squares for the hours and teal hands, straight on the window, lit from the top
 * left. Its pixels are worked out here, each by how much of a shape covers it (X's lines and polygons have
 * stairs for edges); the marks are kept, so a tick of the clock only draws the hands. */
#include "clockface.h"
#include "icons.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { float r, g, b; } Ink;
typedef struct { float x, y; } Pt;

/* (premultiplied ARGB, n x n: the marks alone, at the sizes drawn last (the calendar has two), and one with its hands) */
static struct { uint32_t *px; int n; } faces[2];
static uint32_t *shot;
static int shot_n, last_face;

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static Ink mix(Ink a, Ink b, float t) { return (Ink){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

/* c over a pixel, a of it covered */
static void over(uint32_t *p, Ink c, float a)
{
	if (a <= 0.002f)
		return;
	float k = 1 - a;
	uint32_t A = (uint32_t)(255 * a + (float)(*p >> 24) * k + 0.5f), R = (uint32_t)(c.r * a + (float)(*p >> 16 & 255) * k + 0.5f);
	uint32_t G = (uint32_t)(c.g * a + (float)(*p >> 8 & 255) * k + 0.5f), B = (uint32_t)(c.b * a + (float)(*p & 255) * k + 0.5f);
	*p = A << 24 | R << 16 | G << 8 | B;
}

/* the pixels a shape can touch: from a to b, and `more` round it */
static void span(float a, float b, float more, int n, int *i0, int *i1)
{
	*i0 = (int)floorf(a - more), *i1 = (int)ceilf(b + more);
	*i0 = *i0 < 0 ? 0 : *i0, *i1 = *i1 > n ? n : *i1;
}

/* a disc, its colour going from a at the top left to b at the bottom right */
static void disc(uint32_t *px, int n, float cx, float cy, float r, Ink a, Ink b)
{
	int x0, x1, y0, y1;
	span(cx - r, cx + r, 1, n, &x0, &x1), span(cy - r, cy + r, 1, n, &y0, &y1);
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, in = clamp01(r - sqrtf(dx * dx + dy * dy) + 0.5f);
			if (in > 0)
				over(px + y * n + x, mix(a, b, clamp01(0.5f + (dx + dy) / (2.83f * r))), in);
		}
}

/* a shape whose corners all point outwards, given clockwise; soft: how many pixels its edge fades over (1: only the
   edge's own), strong: how much of the colour shows */
static void shape(uint32_t *px, int n, const Pt *p, int np, Ink a, Ink b, float soft, float strong)
{
	float l = p[0].x, r = l, t = p[0].y, u = t;
	for (int i = 1; i < np; i++)
		l = fminf(l, p[i].x), r = fmaxf(r, p[i].x), t = fminf(t, p[i].y), u = fmaxf(u, p[i].y);
	int x0, x1, y0, y1;
	span(l, r, soft, n, &x0, &x1), span(t, u, soft, n, &y0, &y1);
	float size = fmaxf(r - l + u - t, 1);
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			float qx = (float)x + 0.5f, qy = (float)y + 0.5f, out = -1e9f;
			for (int i = 0; i < np; i++) {   /* (how far it's outside the side it's furthest outside of) */
				Pt c = p[i], d = p[(i + 1) % np];
				float ex = d.x - c.x, ey = d.y - c.y, len = sqrtf(ex * ex + ey * ey);
				if (len > 0.001f)
					out = fmaxf(out, ((qx - c.x) * ey - (qy - c.y) * ex) / len);
			}
			float in = clamp01(0.5f - out / soft) * strong;
			if (in > 0)
				over(px + y * n + x, mix(a, b, clamp01((qx - l + qy - t) / size)), in);
		}
}

/* a bar from `from` to `to` out from the middle, turned by a (0 at twelve, clockwise), w0 wide there and w1 at its end */
static void bar(uint32_t *px, int n, float ox, float oy, double a, float from, float to, float w0, float w1, Ink c, Ink d,
                float soft, float strong)
{
	float s = (float)sin(a), k = (float)cos(a), m = (float)n / 2;
	w0 /= 2, w1 /= 2;
	const Pt p[4] = {{m + ox + s * from - k * w0, m + oy - k * from - s * w0}, {m + ox + s * to - k * w1, m + oy - k * to - s * w1},
	                 {m + ox + s * to + k * w1, m + oy - k * to + s * w1}, {m + ox + s * from + k * w0, m + oy - k * from + s * w0}};
	shape(px, n, p, 4, c, d, soft, strong);
}

static const Ink BLACK = {0, 0, 0};

/* a raised square with a light edge and a dark one, w across */
static void stud(uint32_t *px, int n, float x, float y, float w, float edge)
{
	const Ink hi = {150, 226, 222}, lo = {0, 58, 60}, a = {24, 156, 152}, b = {0, 112, 112};
	for (int in = 0; in < 2; in++) {
		float h = w / 2 - (in ? edge : 0);
		const Pt p[4] = {{x - h, y - h}, {x + h, y - h}, {x + h, y + h}, {x - h, y + h}};
		const Pt light[3] = {p[0], p[1], p[3]}, dark[3] = {p[1], p[2], p[3]};
		if (in)
			shape(px, n, p, 4, a, b, 1, 1);
		else {
			shape(px, n, dark, 3, lo, lo, 1, 1);
			shape(px, n, light, 3, hi, hi, 1, 1);
		}
	}
}

/* no face: the marks stand on the window itself, as Windows 2000's do. Squares at the hours, bigger at the
   quarters, dots at the minutes */
static void draw_face(uint32_t *px, int n)
{
	float m = (float)n / 2, u = m / 66, edge = fmaxf(1, u);
	memset(px, 0, (size_t)n * (size_t)n * sizeof *px);
	for (int i = 0; i < 60; i++) {
		double a = i * M_PI / 30;
		float x = m + (float)sin(a) * 60 * u, y = m - (float)cos(a) * 60 * u;
		if (i % 5) {
			disc(px, n, x + 0.6f * u, y + 0.6f * u, 1.0f * u, (Ink){255, 255, 255}, (Ink){255, 255, 255});
			disc(px, n, x, y, 0.95f * u, (Ink){104, 104, 100}, (Ink){104, 104, 100});
		} else {
			float w = (i % 15 ? 5.4f : 7.6f) * u, o = 1.3f * u, h = w / 2;
			const Pt p[4] = {{x + o - h, y + o - h}, {x + o + h, y + o - h}, {x + o + h, y + o + h}, {x + o - h, y + o + h}};
			shape(px, n, p, 4, BLACK, BLACK, 2.5f * u, 0.3f);
			stud(px, n, x, y, w, edge);
		}
	}
}

/* a hand: widest near the middle, a point at the far end, a short tail; one side in the light, the other not */
static void hand(uint32_t *px, int n, float o, double a, float len, float wide, float soft, float strong)
{
	float s = (float)sin(a), k = (float)cos(a), m = (float)n / 2 + o;
	const Pt tip = {m + s * len, m - k * len}, tail = {m - s * len * 0.25f, m + k * len * 0.25f};
	const Pt left = {m - s * len * 0.12f - k * wide, m + k * len * 0.12f - s * wide};
	const Pt right = {m - s * len * 0.12f + k * wide, m + k * len * 0.12f + s * wide};
	const Pt all[4] = {left, tip, right, tail};
	const Ink base = {0, 84, 84}, lit = {40, 142, 140}, dim = {0, 58, 60};
	shape(px, n, all, 4, strong < 1 ? BLACK : base, strong < 1 ? BLACK : base, soft, strong);
	if (strong < 1)
		return;
	/* (the side facing the top left lit, the more the straighter it does) */
	float to = clamp01(0.5f + (k + s) * 0.36f);
	const Pt l[3] = {left, tip, tail}, r[3] = {tail, tip, right};
	shape(px, n, l, 3, mix(dim, lit, to), mix(dim, lit, to), 1, 1);
	shape(px, n, r, 3, mix(lit, dim, to), mix(lit, dim, to), 1, 1);
}

static void draw_hands(uint32_t *px, int n, int hour, int min, int sec)
{
	float m = (float)n / 2, u = m / 66;
	double mt = (min + sec / 60.0) * M_PI / 30, ht = (hour % 12 + min / 60.0) * M_PI / 6, st = sec * M_PI / 30;
	for (int shadow = 1; shadow >= 0; shadow--) {   /* (their shadows first, down and to the right) */
		float o = shadow ? 1.6f * u : 0, soft = shadow ? fmaxf(1, 3 * u) : 1, strong = shadow ? 0.32f : 1;
		hand(px, n, o, ht, 33 * u, 4.4f * u, soft, strong);
		hand(px, n, o, mt, 49 * u, 3.6f * u, soft, strong);
	}
	const Ink ink = {20, 20, 20};
	bar(px, n, 1.2f * u, 1.2f * u, st, 0, 53 * u, 1.2f * u, 1.2f * u, BLACK, BLACK, fmaxf(1, 2 * u), 0.2f);
	bar(px, n, 0, 0, st, 0, 53 * u, fmaxf(1.1f * u, 1), fmaxf(1.1f * u, 1), ink, ink, 1, 1);
	disc(px, n, m, m, 3.2f * u, (Ink){96, 96, 96}, (Ink){0, 0, 0});
}

void clockface_draw(Surface *s, int cx, int cy, int r, int hour, int min, int sec)
{
	int n = dpx(2 * r);
	if (n < 8 || n > 1024)
		return;
	size_t bytes = (size_t)n * (size_t)n * sizeof *shot;
	if (n > shot_n) {
		uint32_t *more = realloc(shot, bytes);
		if (!more)
			return;
		shot = more, shot_n = n;
	}
	if (faces[last_face].n != n)
		last_face = !last_face;
	if (faces[last_face].n != n) {
		free(faces[last_face].px);
		faces[last_face].px = malloc(bytes), faces[last_face].n = 0;
		if (!faces[last_face].px)
			return;
		draw_face(faces[last_face].px, n), faces[last_face].n = n;
	}
	memcpy(shot, faces[last_face].px, bytes);
	draw_hands(shot, n, hour, min, sec);
	Picture p = icons_picture(shot, n);
	icons_draw(s, p, cx - r, cy - r, 2 * r);
	if (p)
		XRenderFreePicture(draw_display(), p);
}
