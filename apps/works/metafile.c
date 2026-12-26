/* Windows' drawings, played on a picture: see metafile.h. */
#include "metafile.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <iconv.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

#define MOST 1600          /* (dots along its longer side) */
#define WORK 1500000000L   /* (dots painted in all: a damaged file could ask for more than there's time for) */
#define AWAY 1e6

typedef struct { double x, y; } Pt;
typedef struct { double a, b, c, d, e, f; } Mat;   /* (x' = ax + cy + e, y' = bx + dy + f) */

/* ---- shapes: outlines of straight lines, filled ---- */

typedef struct { Pt *p; int n, room; int *end; int nend, rend; } Path;   /* (end: where each of its figures ends) */

static void path_free(Path *q) { free(q->p), free(q->end), *q = (Path){0}; }
static void path_clear(Path *q) { q->n = q->nend = 0; }
static void path_add(Path *q, Pt a)
{
	if (q->n == q->room) {
		int room = q->room ? q->room * 2 : 64;
		Pt *p = realloc(q->p, (size_t)room * sizeof *p);
		if (!p)
			return;
		q->p = p, q->room = room;
	}
	a.x = !(fabs(a.x) < AWAY) ? (a.x > 0 ? AWAY : -AWAY) : a.x, a.y = !(fabs(a.y) < AWAY) ? (a.y > 0 ? AWAY : -AWAY) : a.y;
	q->p[q->n++] = a;
}
static int path_from(const Path *q) { return q->nend ? q->end[q->nend - 1] : 0; }   /* (where the figure being made begins) */
static void path_cut(Path *q)
{
	if (q->n == path_from(q))
		return;
	if (q->nend == q->rend) {
		int room = q->rend ? q->rend * 2 : 16;
		int *p = realloc(q->end, (size_t)room * sizeof *p);
		if (!p)
			return;
		q->end = p, q->rend = room;
	}
	q->end[q->nend++] = q->n;
}
static void path_close(Path *q)
{
	int a = path_from(q);
	if (q->n > a)
		path_add(q, q->p[a]);
	path_cut(q);
}
static void path_curve(Path *q, Pt b, Pt c, Pt d)   /* (from its last point) */
{
	if (q->n == path_from(q))
		path_add(q, b);
	Pt a = q->n ? q->p[q->n - 1] : b;
	double l = hypot(b.x - a.x, b.y - a.y) + hypot(c.x - b.x, c.y - b.y) + hypot(d.x - c.x, d.y - c.y);
	int n = (int)(sqrt(l < 10000 ? l : 10000) * 0.8) + 2;
	for (int i = 1; i <= n; i++) {
		double t = (double)i / n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
		path_add(q, (Pt){k0 * a.x + k1 * b.x + k2 * c.x + k3 * d.x, k0 * a.y + k1 * b.y + k2 * c.y + k3 * d.y});
	}
}

enum { B_SOLID, B_NONE, B_HATCH, B_TILE };
typedef struct { int kind, hatch; uint32_t color; Image tile; } Brush;
typedef struct { int style, cosmetic, cap, join; double width; uint32_t color; int ndash; double dash[16]; } Pen;   /* (style: 0 a line, 5 none; dash: in its widths) */
typedef struct { char name[64]; double height, width, turn; int weight, italic, under, strike, charset; } Type;
enum { O_FREE, O_BRUSH, O_PEN, O_FONT, O_REGION, O_OTHER };
typedef struct { int kind; union { Brush brush; Pen pen; Type font; Path region; } u; } Object;

typedef struct {
	Mat world;
	double wx, wy, ww, wh, vx, vy, vw, vh;   /* (the window on the drawing, and where it goes) */
	int map;
	uint32_t ink, ground;                    /* (text's colour, and what's behind text and hatches) */
	int opaque, winding, align, rop, clockwise;
	double extra, miter;                     /* (space added after each letter) */
	Pt at;
	Brush brush;                             /* (its tile is the object's: gone with it, so the DC has its own copy) */
	Pen pen;
	Type font;
	uint8_t *clip;                           /* (how much of each dot may be drawn on; NULL: all) */
} State;

typedef struct {
	Image *im;                               /* (premultiplied, as every Image) */
	int emf;
	Mat page;                                /* (from the device it was made for to the picture) */
	double dot;                              /* (a 96th of an inch, in the picture's dots) */
	double perx, pery;                       /* (that device's dots in a millimetre) */
	State s, kept[32];
	int nkept;
	Object *obj;
	int nobj;
	Path path;                               /* (one the file makes: BeginPath) */
	int making;
	Path tmp;
	FT_Library ft;
	struct Used { char name[64]; int bold, italic; uint32_t need; FT_Face face; } used[24];
	int nused;
	long work;
	int drew;
} Play;

/* ---- painting ---- */

static uint32_t over(uint32_t d, uint32_t c, uint32_t k)   /* (c, straight, as much as k of 255, on d) */
{
	k = k * (c >> 24) / 255;
	uint32_t n = 255 - k, r = 0;
	for (int s = 0; s < 24; s += 8)
		r |= ((c >> s & 255) * k + (d >> s & 255) * n + 127) / 255 << s;
	return r | ((255 * k + (d >> 24) * n + 127) / 255) << 24;
}
static uint32_t brush_at(const Play *P, const Brush *b, int x, int y)   /* (what a brush has at a dot: 0: nothing) */
{
	if (b->kind == B_TILE) {
		int u = (int)(x / P->dot) % b->tile.w, v = (int)(y / P->dot) % b->tile.h;
		return b->tile.px[(size_t)v * (size_t)b->tile.w + (size_t)u];
	}
	if (b->kind != B_HATCH)
		return b->color;
	double u = fmod(x / P->dot, 8), v = fmod(y / P->dot, 8), d = fmod(u + v, 8), e = fmod(u - v + 8, 8);
	int on = b->hatch == 0 ? v < 1 : b->hatch == 1 ? u < 1 : b->hatch == 2 ? e < 1.4 : b->hatch == 3 ? d < 1.4 : b->hatch == 4 ? u < 1 || v < 1 : d < 1.4 || e < 1.4;
	return on ? b->color : P->s.opaque ? P->s.ground : 0;
}

typedef struct { double x, top, bottom, step; int way; } Edge;   /* (x: at its top) */
static int higher(const void *a, const void *b)
{
	double p = ((const Edge *)a)->top, q = ((const Edge *)b)->top;
	return p < q ? -1 : p > q;
}

#define SUB 5   /* (rows looked at for each of the picture's; 255 / 5 of a dot's cover from each) */
/* a path filled: with a brush; or as a mask of its own (mask: the picture's size), which it's added to */
static void fill(Play *P, const Path *q, int winding, const Brush *b, uint8_t *mask)
{
	int W = P->im->w, H = P->im->h, n = 0, on = 0, next = 0, last = 0;
	if (!q->nend || (b && b->kind == B_NONE))
		return;
	Edge *e = malloc((size_t)q->n * sizeof *e);
	int *live = malloc((size_t)q->n * sizeof *live), *cover = calloc((size_t)W + 2, sizeof *cover);
	struct Cross { double x; int way; } *hit = malloc((size_t)q->n * sizeof *hit);
	double low = H, high = 0;
	for (int f = 0, i = 0; e && f < q->nend; f++)
		for (int from = i; i < q->end[f]; i++) {
			Pt s = q->p[i], t = q->p[i + 1 < q->end[f] ? i + 1 : from];
			int way = s.y < t.y ? 1 : -1;
			if (way < 0) {
				Pt u = s;
				s = t, t = u;
			}
			if (s.y == t.y || t.y <= 0 || s.y >= H)
				continue;
			e[n++] = (Edge){s.x, s.y, t.y, (t.x - s.x) / (t.y - s.y), way};
			low = s.y < low ? s.y : low, high = t.y > high ? t.y : high;
		}
	if (!e || !live || !cover || !hit || !n)
		goto out;
	qsort(e, (size_t)n, sizeof *e, higher);
	last = high < H ? (int)ceil(high) : H;
	for (int y = low > 0 ? (int)low : 0; y < last && P->work < WORK; y++) {
		int from = W, to = 0;
		P->work += on * 8L;
		for (int k = 0; k < SUB; k++) {
			double at = y + (k + 0.5) / SUB;
			int m = 0, in = 0;
			while (next < n && e[next].top <= at)
				live[on++] = next++;
			for (int i = 0; i < on && P->work < WORK; i++) {
				const Edge *g = &e[live[i]];
				if (g->bottom <= at) {
					live[i--] = live[--on];
					continue;
				}
				struct Cross c = {g->x + (at - g->top) * g->step, g->way};
				int j = m++;
				for (; j > 0 && hit[j - 1].x > c.x; j--)
					hit[j] = hit[j - 1];
				hit[j] = c, P->work += m - 1 - j;   /* (each that was moved: with very many, that's most of it) */
			}
			for (int i = 0; i + 1 < m; i++) {
				in += winding ? hit[i].way : 1;
				if (winding ? !in : !(in & 1))
					continue;
				double a = hit[i].x > 0 ? hit[i].x : 0, z = hit[i + 1].x < W ? hit[i + 1].x : W;
				if (a >= z)
					continue;
				int l = (int)a, r = (int)z, whole = 255 / SUB;   /* (cover: what's added from each dot on) */
				from = l < from ? l : from, to = r + 1 > to ? r + 1 : to;
				if (l == r) {
					int v = (int)((z - a) * whole + 0.5);
					cover[l] += v, cover[l + 1] -= v;
				} else {
					int v = (int)((l + 1 - a) * whole + 0.5), o = (int)((z - r) * whole + 0.5);
					cover[l] += v, cover[l + 1] += whole - v, cover[r] += o - whole, cover[r + 1] -= o;
				}
			}
		}
		to = to < W ? to : W;
		P->work += to > from ? to - from : 0;
		uint32_t *px = P->im->px + (size_t)y * (size_t)W;
		const uint8_t *clip = P->s.clip ? P->s.clip + (size_t)y * (size_t)W : NULL;
		int sum = 0;
		for (int x = from; x < to; x++) {
			int c = sum += cover[x];
			cover[x] = 0;
			c = c > 255 ? 255 : c;
			if (c <= 0)
				continue;
			if (mask) {
				uint8_t *t = &mask[(size_t)y * (size_t)W + (size_t)x];
				*t = (uint8_t)(c > *t ? c : *t);
				continue;
			}
			c = clip ? c * clip[x] / 255 : c;
			uint32_t k = c ? brush_at(P, b, x, y) : 0;
			if (k >> 24)
				px[x] = c == 255 && k >> 24 == 255 ? k : over(px[x], k, (uint32_t)c), P->drew = 1;
		}
		if (from <= to)
			memset(cover + from, 0, (size_t)(W + 2 - from) * sizeof *cover);
	}
out:
	free(e), free(live), free(cover), free(hit);
}

/* ---- lines ---- */

static void figure(Path *q, const Pt *p, int n)   /* (always turning the same way, so that they add up) */
{
	double area = 0;
	for (int i = 0; i < n; i++)
		area += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
	for (int i = 0; i < n; i++)
		path_add(q, p[area < 0 ? n - 1 - i : i]);
	path_cut(q);
}
static void dot(Path *q, Pt c, double r)
{
	Pt p[40];
	int n = r < 1 ? 8 : r < 6 ? 16 : 40;
	for (int i = 0; i < n; i++)
		p[i] = (Pt){c.x + r * cos(i * 2 * M_PI / n), c.y + r * sin(i * 2 * M_PI / n)};
	figure(q, p, n);
}
static void corner(Path *q, Pt a, Pt b, Pt c, double r, int join, double miter)   /* (where two of a line's parts meet) */
{
	double l = hypot(b.x - a.x, b.y - a.y), m = hypot(c.x - b.x, c.y - b.y);
	if (l < 1e-9 || m < 1e-9 || r < 0.6)
		return;
	if (!join) {
		dot(q, b, r);
		return;
	}
	Pt u = {(b.x - a.x) / l, (b.y - a.y) / l}, v = {(c.x - b.x) / m, (c.y - b.y) / m};
	double turn = u.x * v.y - u.y * v.x, s = turn > 0 ? -r : r, along = 1 + u.x * v.x + u.y * v.y;   /* (s: its outer side) */
	Pt e = {b.x - u.y * s, b.y + u.x * s}, f = {b.x - v.y * s, b.y + v.x * s}, p[4] = {b, e, f};
	int n = 3;
	if (join == 2 && along > 1e-6 && 2 / along <= miter * miter)   /* (a sharp one, unless it'd go too far) */
		p[2] = (Pt){b.x + (e.x - b.x + f.x - b.x) / along, b.y + (e.y - b.y + f.y - b.y) / along}, p[3] = f, n = 4;
	figure(q, p, n);
}
static void run(Path *q, const Pt *p, int n, int shut, double r, const Pen *k, double miter)   /* (a line with no gaps) */
{
	for (int i = 0; i + 1 < n; i++) {
		Pt a = p[i], b = p[i + 1];
		double l = hypot(b.x - a.x, b.y - a.y), x = l > 1e-9 ? (b.x - a.x) / l * r : r, y = l > 1e-9 ? (b.y - a.y) / l * r : 0;
		if (!shut && k->cap == 1 && r >= 0.6) {   /* (square ends go half its width further) */
			if (!i)
				a.x -= x, a.y -= y;
			if (i + 2 == n)
				b.x += x, b.y += y;
		}
		if (l > 1e-9 || (!shut && k->cap == 1))
			figure(q, (Pt[]){{a.x - y, a.y + x}, {b.x - y, b.y + x}, {b.x + y, b.y - x}, {a.x + y, a.y - x}}, 4);
		if (i + 2 < n)
			corner(q, p[i], p[i + 1], p[i + 2], r, k->join, miter);
	}
	if (shut && n > 2)
		corner(q, p[n - 2], p[0], p[1], r, k->join, miter);
	else if (!k->cap && r >= 0.6 && n > 0)
		dot(q, p[0], r), dot(q, p[n - 1], r);
}

static double scale_of(const Play *P);
static void stroke(Play *P, const Path *q, const Pen *k)
{
	if (k->style == 5)
		return;
	double w = k->cosmetic ? 0 : k->width * scale_of(P), least = P->dot * 0.75;
	Path out = {0}, bit = {0};
	Brush b = {.color = k->color};
	w = w > least ? w : least;
	for (int f = 0, i = 0; f < q->nend; i = q->end[f++]) {
		const Pt *p = q->p + i;
		int n = q->end[f] - i, shut = n > 2 && p[0].x == p[n - 1].x && p[0].y == p[n - 1].y;
		double whole = 0, left, len = 0;
		for (int j = 0; j < k->ndash; j++)
			whole += k->dash[j] * w;
		for (int j = 0; j + 1 < n; j++)
			len += hypot(p[j + 1].x - p[j].x, p[j + 1].y - p[j].y);
		if (!k->ndash || whole < 0.5 || len / whole > 20000) {
			run(&out, p, n, shut, w / 2, k, P->s.miter);
			continue;
		}
		Pen flat = *k;
		flat.cap = k->cap == 0 && !k->cosmetic && k->width > 1 ? 0 : 2;
		int d = 0;
		left = k->dash[0] * w;
		path_clear(&bit), path_add(&bit, p[0]);
		for (int j = 0; j + 1 < n; j++) {
			Pt a = p[j], z = p[j + 1];
			double l = hypot(z.x - a.x, z.y - a.y), at = 0;
			while (l - at > left) {
				at += left;
				Pt m = {a.x + (z.x - a.x) * at / l, a.y + (z.y - a.y) * at / l};
				if (!(d & 1))
					path_add(&bit, m), run(&out, bit.p, bit.n, 0, w / 2, &flat, P->s.miter);
				path_clear(&bit);
				d = (d + 1) % k->ndash, left = k->dash[d] * w;
				left = left > 0.05 ? left : 0.05;
				if (!(d & 1))
					path_add(&bit, m);
			}
			left -= l - at;
			if (!(d & 1))
				path_add(&bit, z);
		}
		if (!(d & 1) && bit.n > 1)
			run(&out, bit.p, bit.n, 0, w / 2, &flat, P->s.miter);
	}
	fill(P, &out, 1, &b, NULL);
	path_free(&out), path_free(&bit);
}

/* ---- where things are ---- */

static Pt put(const Mat *m, Pt p) { return (Pt){m->a * p.x + m->c * p.y + m->e, m->b * p.x + m->d * p.y + m->f}; }
static Mat times(const Mat *a, const Mat *b)   /* (a, then b) */
{
	return (Mat){a->a * b->a + a->b * b->c, a->a * b->b + a->b * b->d, a->c * b->a + a->d * b->c, a->c * b->b + a->d * b->d,
	             a->e * b->a + a->f * b->c + b->e, a->e * b->b + a->f * b->d + b->f};
}
static Mat all_of(const Play *P)   /* (from the drawing's own places to the picture's) */
{
	const State *s = &P->s;
	double x = 1, y = 1;
	Mat m;
	if (s->map == 7 || s->map == 8 || !P->emf) {
		x = s->ww ? s->vw / s->ww : 1, y = s->wh ? s->vh / s->wh : 1;
		if (s->map == 7 && P->emf) {   /* (the same both ways: the smaller) */
			double k = fabs(x) < fabs(y) ? fabs(x) : fabs(y);
			x = x < 0 ? -k : k, y = y < 0 ? -k : k;
		}
	} else if (s->map > 1) {   /* (in tenths and hundredths of a millimetre, hundredths and thousandths of an inch, twentieths of a point; upwards) */
		static const double mm[] = {0.1, 0.01, 0.254, 0.0254, 25.4 / 1440};
		x = P->perx * mm[s->map - 2], y = -P->pery * mm[s->map - 2];
	}
	m = (Mat){x, 0, 0, y, s->vx - s->wx * x, s->vy - s->wy * y};
	m = times(&s->world, &m);
	return times(&m, &P->page);
}
static double scale_of(const Play *P)
{
	Mat m = all_of(P);
	double k = sqrt(fabs(m.a * m.d - m.b * m.c));
	return k < AWAY ? k : AWAY;
}
static Pt spot(const Play *P, double x, double y)
{
	Mat m = all_of(P);
	return put(&m, (Pt){x, y});
}

/* ---- the clip: a mask as big as the picture ---- */

static uint8_t *mask_new(const Play *P, int full)
{
	size_t n = (size_t)P->im->w * (size_t)P->im->h;
	uint8_t *m = malloc(n);
	if (m)
		memset(m, full ? 255 : 0, n);
	return m;
}
enum { C_AND = 1, C_OR, C_XOR, C_DIFF, C_COPY };
static void clip_to(Play *P, const Path *q, int winding, int how)
{
	size_t n = (size_t)P->im->w * (size_t)P->im->h;
	uint8_t *m = mask_new(P, 0), *old = P->s.clip;
	if (!m)
		return;
	P->work += (long)n;
	fill(P, q, winding, NULL, m);
	for (size_t i = 0; how != C_COPY && i < n; i++) {
		int a = old ? old[i] : 255, b = m[i];
		m[i] = (uint8_t)(how == C_AND ? a * b / 255 : how == C_OR ? (a > b ? a : b) : how == C_XOR ? abs(a - b) : a * (255 - b) / 255);
	}
	free(old), P->s.clip = m;
}
static void box_path(const Play *P, Path *q, double l, double t, double r, double b)
{
	path_add(q, spot(P, l, t)), path_add(q, spot(P, r, t)), path_add(q, spot(P, r, b)), path_add(q, spot(P, l, b));
	path_close(q);
}

/* ---- what's drawn: into the file's path when it's making one, else at once ---- */

static void show(Play *P, Path *q, int filled, int lined)
{
	if (P->making) {
		for (int f = 0, i = 0; f < q->nend; f++) {
			for (; i < q->end[f]; i++)
				path_add(&P->path, q->p[i]);
			path_cut(&P->path);
		}
	} else if (P->s.rop != 11) {   /* (11: leave it as it is) */
		if (filled)
			fill(P, q, P->s.winding, &P->s.brush, NULL);
		if (lined)
			stroke(P, q, &P->s.pen);
	}
	path_clear(q);
}

/* an ellipse in a box, or the part of it from one direction to another; as: 0 all of it, 1 the arc, 2 shut straight, 3 shut through the middle, 4 the arc, on from where the pen is */
static void oval(Play *P, double l, double t, double r, double b, Pt from, Pt to, int as)
{
	Mat m = all_of(P);
	double cx = (l + r) / 2, cy = (t + b) / 2, rx = fabs(r - l) / 2, ry = fabs(b - t) / 2, a = 0, z = 2 * M_PI;
	Path *q = &P->tmp;
	if (rx <= 0 || ry <= 0)
		return;
	if (as) {
		a = atan2((from.y - cy) / ry, (from.x - cx) / rx), z = atan2((to.y - cy) / ry, (to.x - cx) / rx);
		int down = P->s.clockwise != (m.a * m.d - m.b * m.c < 0);   /* (which way the angles go on the picture) */
		if (down)
			z += z <= a ? 2 * M_PI : 0;
		else
			z -= z >= a ? 2 * M_PI : 0;
	}
	int n = (int)(sqrt(rx > ry ? rx * scale_of(P) : ry * scale_of(P)) * 4) + 12;
	n = n > 400 ? 400 : n;
	if (as == 4)
		path_add(q, put(&m, P->s.at));
	for (int i = 0; i <= n; i++) {
		double w = a + (z - a) * i / n;
		path_add(q, put(&m, (Pt){cx + rx * cos(w), cy + ry * sin(w)}));
	}
	if (as == 4)
		P->s.at = (Pt){cx + rx * cos(z), cy + ry * sin(z)};
	if (as == 3)
		path_add(q, put(&m, (Pt){cx, cy}));
	if (as == 1 || as == 4)
		path_cut(q);
	else
		path_close(q);
	show(P, q, as != 1 && as != 4, 1);
}
static void round_box(Play *P, double l, double t, double r, double b, double ew, double eh)
{
	Mat m = all_of(P);
	double k = 0.4477, x = fabs(ew) / 2, y = fabs(eh) / 2;   /* (k: what's left of a corner to its curve's handles) */
	Path *q = &P->tmp;
	if (l > r)
		k = l, l = r, r = k, k = 0.4477;
	if (t > b)
		k = t, t = b, b = k, k = 0.4477;
	x = x < (r - l) / 2 ? x : (r - l) / 2, y = y < (b - t) / 2 ? y : (b - t) / 2;
#define AT(X, Y) put(&m, (Pt){X, Y})
	path_add(q, AT(l + x, t)), path_add(q, AT(r - x, t)), path_curve(q, AT(r - x * k, t), AT(r, t + y * k), AT(r, t + y));
	path_add(q, AT(r, b - y)), path_curve(q, AT(r, b - y * k), AT(r - x * k, b), AT(r - x, b));
	path_add(q, AT(l + x, b)), path_curve(q, AT(l + x * k, b), AT(l, b - y * k), AT(l, b - y));
	path_add(q, AT(l, t + y)), path_curve(q, AT(l, t + y * k), AT(l + x * k, t), AT(l + x, t));
#undef AT
	path_close(q);
	show(P, q, 1, 1);
}

/* ---- pictures in it ---- */

typedef struct { const uint8_t *p; size_t n; } Rec;   /* (a record: what's past its end is read as 0) */
static uint32_t r16(const Rec *r, size_t at) { return at + 2 <= r->n && at + 2 > at ? (uint32_t)(r->p[at] | r->p[at + 1] << 8) : 0; }
static uint32_t r32(const Rec *r, size_t at) { return r16(r, at) | r16(r, at + 2) << 16; }
static double i16(const Rec *r, size_t at) { return (int16_t)r16(r, at); }
static double i32(const Rec *r, size_t at) { return (int32_t)r32(r, at); }
static double f32(const Rec *r, size_t at)
{
	uint32_t v = r32(r, at);
	float f;
	memcpy(&f, &v, 4);
	return isfinite(f) ? (double)f : 0;
}
static uint32_t color_of(uint32_t c) { return 0xff000000u | (c & 255) << 16 | (c & 0xff00) | (c >> 16 & 255); }

/* a bitmap in a record (its head, then its dots), read as the BMP file it'd be */
static int dib(const Rec *r, size_t head, size_t nhead, size_t bits, size_t nbits, Image *im)
{
	uint8_t *f;
	int ok = -1;
	if (head > r->n || nhead > r->n - head || bits > r->n || nhead < 12)
		return -1;
	nbits = nbits < r->n - bits ? nbits : r->n - bits;
	if (!nbits || !(f = calloc(1, 14 + nhead + nbits)))
		return -1;
	uint32_t at = (uint32_t)(14 + nhead);
	f[0] = 'B', f[1] = 'M', f[10] = at & 255, f[11] = at >> 8 & 255, f[12] = at >> 16 & 255, f[13] = at >> 24;
	memcpy(f + 14, r->p + head, nhead), memcpy(f + 14 + nhead, r->p + bits, nbits);
	uint32_t pack = nhead >= 40 ? r32(r, head + 16) : 0;
	ok = pack == 4 || pack == 5 ? image_read(f + 14 + nhead, nbits, im) : image_read(f, 14 + nhead + nbits, im);   /* (a JPEG or a PNG in it, whole) */
	free(f);
	return ok;
}
static size_t dib_head(const Rec *r, size_t at)   /* (how long its head is, with its colours) */
{
	uint32_t n = r32(r, at), bits, used, pack = 0;
	if (n == 12)
		return 12 + ((bits = r16(r, at + 10)) <= 8 ? (size_t)3 << bits : 0);
	bits = r16(r, at + 14), used = r32(r, at + 32), pack = r32(r, at + 16);
	if (n < 40 || n > 1000 || used > 256)
		return n < 40 || n > 1000 ? 0 : n;
	return n + 4 * (size_t)(used ? used : bits <= 8 ? 1u << bits : 0) + (pack == 3 && n == 40 ? 12 : 0);
}

enum { COPY = 0xcc0020, AND = 0x8800c6, PAINT = 0xee0086, INVERT = 0x660046, PATCOPY = 0xf00021, BLACK = 0x42, WHITE = 0xff0062 };
/* a part of a picture (sx, sy, sw, sh) on the place that m makes of the square from 0, 0 to 1, 1 */
static void picture(Play *P, const Image *s, double sx, double sy, double sw, double sh, const Mat *m, uint32_t rop, int alpha, long key)
{
	int W = P->im->w, H = P->im->h;
	double det = m->a * m->d - m->b * m->c, l = 1e9, t = 1e9, r = -1e9, b = -1e9;
	if (fabs(det) < 1e-6 || !sw || !sh)
		return;
	for (int i = 0; i < 4; i++) {
		Pt p = put(m, (Pt){i & 1, i >> 1});
		l = p.x < l ? p.x : l, r = p.x > r ? p.x : r, t = p.y < t ? p.y : t, b = p.y > b ? p.y : b;
	}
	int x0 = l > 0 ? (int)(l < W ? l + 0.01 : W) : 0, y0 = t > 0 ? (int)(t < H ? t + 0.01 : H) : 0, x1 = r < W ? (int)ceil(r - 0.01) : W, y1 = b < H ? (int)ceil(b - 0.01) : H;
	double du = m->d / det, dv = -m->b / det, wide = hypot(du * sw, dv * sh);
	int box = wide > 1.2 ? (wide < 8 ? (int)ceil(wide) : 8) : 1;   /* (smaller than it is: each dot the middle of a few of its own) */
	int smooth = wide < 0.95 && s->w > 16 && s->h > 16 && key < 0 && rop == COPY;   /* (not a mask, nor squares meant to be seen) */
	for (int y = y0; y < y1 && P->work < WORK; y++) {
		P->work += (long)(x1 - x0) * box * box;
		for (int x = x0; x < x1; x++) {
			uint32_t sum[4] = {0}, n = 0;
			for (int j = 0; j < box * box; j++) {
				double px = x + (j % box + 0.5) / box - m->e, py = y + (j / box + 0.5) / box - m->f;
				double u = (px * m->d - py * m->c) / det, v = (py * m->a - px * m->b) / det;
				n++;
				if (!(u >= 0 && v >= 0 && u < 1 && v < 1))   /* (nor when a damaged file's sums came to no number) */
					continue;
				u = sx + u * sw, v = sy + v * sh;
				if (smooth) {   /* (bigger than it is: between its dots) */
					double fu = u - 0.5, fv = v - 0.5;
					fu = fu < 0 ? 0 : fu > s->w - 1.001 ? s->w - 1.001 : fu, fv = fv < 0 ? 0 : fv > s->h - 1.001 ? s->h - 1.001 : fv;
					int a = (int)fu, c = (int)fv, ku = (int)((fu - a) * 256), kv = (int)((fv - c) * 256);
					const uint32_t *q = s->px + (size_t)c * (size_t)s->w + (size_t)a;
					for (int k = 0; k < 4; k++) {
						int z = 8 * k, up = (int)(q[0] >> z & 255) * (256 - ku) + (int)(q[1] >> z & 255) * ku, lo = (int)(q[s->w] >> z & 255) * (256 - ku) + (int)(q[s->w + 1] >> z & 255) * ku;
						sum[k] += (uint32_t)((up * (256 - kv) + lo * kv + 32768) >> 16);
					}
					continue;
				}
				if (u < 0 || v < 0 || u >= s->w || v >= s->h)
					continue;
				uint32_t c = s->px[(size_t)(int)v * (size_t)s->w + (size_t)(int)u];
				if (key >= 0 && (c & 0xffffff) == (uint32_t)key)
					continue;
				sum[0] += c & 255, sum[1] += c >> 8 & 255, sum[2] += c >> 16 & 255, sum[3] += c >> 24;
			}
			uint32_t a = sum[3] / n, k = (uint32_t)alpha;
			if (!a)
				continue;
			if (P->s.clip)
				k = k * P->s.clip[(size_t)y * (size_t)W + (size_t)x] / 255;
			uint32_t *d = &P->im->px[(size_t)y * (size_t)W + (size_t)x], old = *d;
			uint32_t c = a << 24 | sum[2] / n << 16 | sum[1] / n << 8 | sum[0] / n;
			if (!k)
				continue;
			if (rop == AND || rop == PAINT || rop == INVERT) {   /* (what isn't drawn on yet is paper: white) */
				uint32_t was = old >> 24 ? over(0xffffffffu, old, 255) : 0xffffffffu, now = rop == AND ? was & c : rop == PAINT ? was | c : was ^ c;
				now |= 0xff000000u;
				if (now == was)
					continue;
				*d = now, P->drew = 1;
				continue;
			}
			uint32_t left = 255 - a * k / 255, out = 0;   /* (it's premultiplied, as what's under it is) */
			for (int z = 0; z < 32; z += 8)
				out |= ((c >> z & 255) * k + (old >> z & 255) * left + 127) / 255 << z;
			*d = out, P->drew = 1;
		}
	}
}
static Mat place(const Play *P, double x, double y, double w, double h)
{
	Mat m = all_of(P), s = {w, 0, 0, h, x, y};
	return times(&s, &m);
}
/* a block: a picture in it, or only the brush */
static void block(Play *P, const Rec *r, double x, double y, double w, double h, uint32_t rop, size_t head, size_t nhead, size_t bits, size_t nbits, double sx, double sy, double sw, double sh)
{
	Image im = {0};
	Mat m = place(P, x, y, w, h);
	if (rop == BLACK || rop == WHITE || !nhead) {
		Brush b = rop == BLACK ? (Brush){.color = 0xff000000u} : rop == WHITE ? (Brush){.color = 0xffffffffu} : P->s.brush;
		if (rop == BLACK || rop == WHITE || rop == PATCOPY)
			box_path(P, &P->tmp, x, y, x + w, y + h), fill(P, &P->tmp, 1, &b, NULL), path_clear(&P->tmp);
		return;
	}
	if (dib(r, head, nhead, bits, nbits, &im) != 0)
		return;
	picture(P, &im, sx, sy, sw, sh, &m, rop, 255, -1);
	free(im.px);
}

/* ---- text ---- */

int symbol_char(int c, const char *font)
{
	static const uint16_t low[] = {   /* (Symbol's, from 0x20; and from 0xa0) */
		0x20, 0x21, 0x2200, 0x23, 0x2203, 0x25, 0x26, 0x220b, 0x28, 0x29, 0x2217, 0x2b, 0x2c, 0x2212, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36,
		0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x2245, 0x391, 0x392, 0x3a7, 0x394, 0x395, 0x3a6, 0x393, 0x397, 0x399, 0x3d1, 0x39a, 0x39b,
		0x39c, 0x39d, 0x39f, 0x3a0, 0x398, 0x3a1, 0x3a3, 0x3a4, 0x3a5, 0x3c2, 0x3a9, 0x39e, 0x3a8, 0x396, 0x5b, 0x2234, 0x5d, 0x22a5, 0x5f, 0x203e, 0x3b1,
		0x3b2, 0x3c7, 0x3b4, 0x3b5, 0x3c6, 0x3b3, 0x3b7, 0x3b9, 0x3d5, 0x3ba, 0x3bb, 0x3bc, 0x3bd, 0x3bf, 0x3c0, 0x3b8, 0x3c1, 0x3c3, 0x3c4, 0x3c5, 0x3d6,
		0x3c9, 0x3be, 0x3c8, 0x3b6, 0x7b, 0x7c, 0x7d, 0x223c}, high[] = {
		0x20ac, 0x3d2, 0x2032, 0x2264, 0x2044, 0x221e, 0x192, 0x2663, 0x2666, 0x2665, 0x2660, 0x2194, 0x2190, 0x2191, 0x2192, 0x2193, 0xb0, 0xb1, 0x2033,
		0x2265, 0xd7, 0x221d, 0x2202, 0x2022, 0xf7, 0x2260, 0x2261, 0x2248, 0x2026, 0x23d0, 0x23af, 0x21b5, 0x2135, 0x2111, 0x211c, 0x2118, 0x2297, 0x2295,
		0x2205, 0x2229, 0x222a, 0x2283, 0x2287, 0x2284, 0x2282, 0x2286, 0x2208, 0x2209, 0x2220, 0x2207, 0xae, 0xa9, 0x2122, 0x220f, 0x221a, 0x22c5, 0xac,
		0x2227, 0x2228, 0x21d4, 0x21d0, 0x21d1, 0x21d2, 0x21d3, 0x25ca, 0x3008, 0xae, 0xa9, 0x2122, 0x2211, 0x239b, 0x239c, 0x239d, 0x23a1, 0x23a2, 0x23a3,
		0x23a7, 0x23a8, 0x23a9, 0x23aa, 0, 0x3009, 0x222b, 0x2320, 0x23ae, 0x2321, 0x239e, 0x239f, 0x23a0, 0x23a4, 0x23a5, 0x23a6, 0x23ab, 0x23ac, 0x23ad};
	static const struct { uint8_t c; uint16_t is; } wing[] = {{0x4a, 0x263a}, {0x4c, 0x2639}, {0x6c, 0x25cf}, {0x6e, 0x25a0}, {0x6f, 0x25a1}, {0x71, 0x2751}, {0x72, 0x2752}, {0x75, 0x25c6}, {0x76, 0x2756}, {0x9f, 0x2022},
		{0xa7, 0x25aa}, {0xa8, 0x25fb}, {0xd8, 0x27a2}, {0xdf, 0x2190}, {0xe0, 0x2192}, {0xe1, 0x2191}, {0xe2, 0x2193}, {0xe8, 0x2794}, {0xfb, 0x2717}, {0xfc, 0x2713}, {0xfd, 0x2612}, {0xfe, 0x2611}};
	int k = c & 0xff, to = 0;
	if (c > 0xff && (c < 0xf000 || c > 0xf0ff))
		return c;
	if (!strcasecmp(font, "Symbol"))
		to = k >= 0x20 && k < 0x7f ? low[k - 0x20] : k >= 0xa0 && k < 0xff ? high[k - 0xa0] : 0;
	else if (!strcasecmp(font, "Wingdings"))
		for (size_t i = 0; i < sizeof wing / sizeof *wing; i++)
			to = wing[i].c == k ? wing[i].is : to;
	return to ? to : c;
}

static FT_Face face_for(Play *P, const Type *f, uint32_t c)   /* (the font, or one that has the character; NULL: none) */
{
	int bold = f->weight > 550, italic = f->italic != 0;
	struct Used *u;
	for (int i = 0; i < P->nused; i++) {
		u = &P->used[i];
		if (u->bold == bold && u->italic == italic && !strcmp(u->name, f->name) && u->face && (u->need == c || FT_Get_Char_Index(u->face, c)))
			return u->face;
	}
	if ((!P->ft && FT_Init_FreeType(&P->ft)) || P->nused == (int)(sizeof P->used / sizeof *P->used))
		return P->nused ? P->used[0].face : NULL;
	int first = 1;
	for (int i = 0; i < P->nused; i++)
		first &= P->used[i].bold != bold || P->used[i].italic != italic || strcmp(P->used[i].name, f->name);
	FcPattern *q = FcPatternCreate(), *m;
	FcCharSet *cs = FcCharSetCreate();
	FcResult res;
	FcPatternAddString(q, FC_FAMILY, (const FcChar8 *)(*f->name && strcasecmp(f->name, "System") ? f->name : "Arial"));
	FcPatternAddInteger(q, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR), FcPatternAddInteger(q, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
	FcPatternAddBool(q, FC_SCALABLE, FcTrue), FcPatternAddBool(q, FC_COLOR, FcFalse);
	if (!first)
		FcCharSetAddChar(cs, c), FcPatternAddCharSet(q, FC_CHARSET, cs);
	FcConfigSubstitute(NULL, q, FcMatchPattern), FcDefaultSubstitute(q);
	m = FcFontMatch(NULL, q, &res);
	FcChar8 *file = NULL;
	int index = 0;
	FT_Face face = NULL;
	if (m && FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch) {
		FcPatternGetInteger(m, FC_INDEX, 0, &index);
		if (FT_New_Face(P->ft, (const char *)file, index, &face))
			face = NULL;
	}
	if (m)
		FcPatternDestroy(m);
	FcPatternDestroy(q), FcCharSetDestroy(cs);
	u = &P->used[P->nused++];
	*u = (struct Used){.bold = bold, .italic = italic, .need = first ? 0 : c, .face = face};
	memcpy(u->name, f->name, sizeof u->name);
	if (first && face && !FT_Get_Char_Index(face, c)) {   /* (it hasn't this one: another for it, if there is) */
		FT_Face g = face_for(P, f, c);
		return g ? g : face;
	}
	return face;
}

typedef struct { Path *q; Mat m; Pt last; } Trace;
static Pt pen_at(const Trace *t, const FT_Vector *v) { return put(&t->m, (Pt){(double)v->x, (double)v->y}); }
static int go_move(const FT_Vector *v, void *d) { Trace *t = d; path_cut(t->q), path_add(t->q, t->last = pen_at(t, v)); return 0; }
static int go_line(const FT_Vector *v, void *d) { Trace *t = d; path_add(t->q, t->last = pen_at(t, v)); return 0; }
static int go_cubic(const FT_Vector *a, const FT_Vector *b, const FT_Vector *c, void *d)
{
	Trace *t = d;
	path_curve(t->q, pen_at(t, a), pen_at(t, b), t->last = pen_at(t, c));
	return 0;
}
static int go_conic(const FT_Vector *a, const FT_Vector *c, void *d)
{
	Trace *t = d;
	Pt s = t->last, k = pen_at(t, a), e = pen_at(t, c);
	path_curve(t->q, (Pt){s.x + (k.x - s.x) * 2 / 3, s.y + (k.y - s.y) * 2 / 3}, (Pt){e.x + (k.x - e.x) * 2 / 3, e.y + (k.y - e.y) * 2 / 3}, e);
	t->last = e;
	return 0;
}

/* letters, each a character's number; dx: how far each goes (NULL: as the font says); clipped to a box and on a filled one when flags say (4, 2) */
static void letters(Play *P, double x, double y, const uint32_t *c, const double *dx, int n, int flags, const double box[4])
{
	State *s = &P->s;
	const Type *f = &s->font;
	Mat m = all_of(P);
	uint8_t *kept = NULL;
	Path *q = &P->tmp;
	Brush b = {.color = s->ink}, back = {.color = s->ground};
	if (flags & 2)
		box_path(P, q, box[0], box[1], box[2], box[3]), fill(P, q, 1, &back, NULL), path_clear(q);
	FT_Face face = face_for(P, f, n > 0 ? c[0] : ' ');
	if (n < 1 || !face || !face->units_per_EM)
		return;
	if (s->align & 1)   /* (from where the pen is) */
		x = s->at.x, y = s->at.y;
	/* (a height below 0 is the letters' own; above it, a line's; 0: the machine's) */
	double up = face->ascender, down = -face->descender, em, wide = 0, tall = up + down > 0 ? up + down : face->units_per_EM;
	em = f->height < 0 ? -f->height : f->height > 0 ? f->height * face->units_per_EM / tall : 12 * P->dot / (scale_of(P) > 0 ? scale_of(P) : 1);
	up *= em / face->units_per_EM, down *= em / face->units_per_EM;
	double flip = m.a * m.d - m.b * m.c < 0 ? -1 : 1, turn = f->turn * M_PI / 1800, co = cos(turn), si = sin(turn) * flip, stretch = 1;
	double *go = malloc((size_t)n * sizeof *go);
	if (!go)
		return;
	if (f->width > 0 && !FT_Load_Char(face, 'x', FT_LOAD_NO_SCALE) && face->glyph->metrics.horiAdvance > 0) {
		stretch = f->width * face->units_per_EM / (em * (double)face->glyph->metrics.horiAdvance);
		stretch = stretch < 0.2 || stretch > 5 ? 1 : stretch;
	}
	for (int i = 0; i < n; i++) {
		FT_Face g = face_for(P, f, c[i]);
		go[i] = dx ? dx[i] : (g && !FT_Load_Char(g, c[i], FT_LOAD_NO_SCALE) ? (double)g->glyph->metrics.horiAdvance * em * stretch / g->units_per_EM : 0) + s->extra;
		wide += go[i];
	}
	double along = (s->align & 6) == 6 ? -wide / 2 : s->align & 2 ? -wide : 0, drop = (s->align & 24) == 24 ? 0 : s->align & 8 ? -down : up;   /* (from where it's put to its letters' foot) */
	if (flags & 4) {   /* (only in its box) */
		size_t many = (size_t)P->im->w * (size_t)P->im->h;
		kept = s->clip, s->clip = NULL;
		if (kept && (s->clip = malloc(many)))
			memcpy(s->clip, kept, many);
		box_path(P, q, box[0], box[1], box[2], box[3]), clip_to(P, q, 1, C_AND), path_clear(q);
	}
	/* (its own ways, along the line and down from it, turned) */
	Pt a = {co, -si}, d = {si, co};
	d.x *= flip, d.y *= flip;
#define ON(U, V) put(&m, (Pt){x + a.x * (U) + d.x * (V), y + a.y * (U) + d.y * (V)})
	if (s->opaque && !(flags & 2)) {
		path_add(q, ON(along, drop - up)), path_add(q, ON(along + wide, drop - up)), path_add(q, ON(along + wide, drop + down)), path_add(q, ON(along, drop + down));
		path_close(q), fill(P, q, 1, &back, NULL), path_clear(q);
	}
	double at = along;
	for (int i = 0; i < n; at += go[i++]) {
		FT_Face g = face_for(P, f, c[i]);
		if (!g || c[i] <= ' ' || FT_Load_Char(g, c[i], FT_LOAD_NO_SCALE) || g->glyph->format != FT_GLYPH_FORMAT_OUTLINE)
			continue;
		static const FT_Outline_Funcs funcs = {go_move, go_line, go_conic, go_cubic, 0, 0};
		double k = em / g->units_per_EM, w = k * stretch;
		Mat l = {a.x * w, a.y * w, -d.x * k, -d.y * k, x + a.x * at + d.x * drop, y + a.y * at + d.y * drop};
		Trace t = {q, times(&l, &m), {0, 0}};
		FT_Outline_Decompose(&g->glyph->outline, &funcs, &t);
		path_cut(q);
	}
	for (int i = 0; i < 2; i++)
		if (i ? f->strike : f->under) {
			double v = i ? drop - up * 0.32 : drop + down * 0.4, h = em / 18;
			Pt p[4] = {ON(along, v), ON(along + wide, v), ON(along + wide, v + h), ON(along, v + h)};
			figure(q, p, 4);
		}
#undef ON
	if (P->making)
		show(P, q, 0, 0);
	else
		fill(P, q, 1, &b, NULL), path_clear(q);
	if (flags & 4)
		free(s->clip), s->clip = kept;
	if (s->align & 1)
		s->at.x = x + a.x * (wide + ((s->align & 6) == 2 ? -2 * wide : 0)), s->at.y = y + a.y * (wide + ((s->align & 6) == 2 ? -2 * wide : 0));
	free(go);
}

#define LETTERS 2048
/* bytes in a font's own character set, as characters; each keeps how far it goes */
static int widen(const Play *P, const uint8_t *t, int n, const double *in, uint32_t *c, double *dx)
{
	static const struct { int set; const char *name; } sets[] = {{0, "CP1252"}, {77, "MACINTOSH"}, {128, "CP932"}, {129, "CP949"}, {134, "CP936"}, {136, "CP950"}, {161, "CP1253"}, {162, "CP1254"},
	    {163, "CP1258"}, {177, "CP1255"}, {178, "CP1256"}, {186, "CP1257"}, {204, "CP1251"}, {222, "CP874"}, {238, "CP1250"}, {255, "CP437"}};
	const Type *f = &P->s.font;
	const char *name = "CP1252";
	int many = 0;
	n = n < LETTERS ? n : LETTERS;
	if (f->charset == 2 || !strcasecmp(f->name, "Symbol")) {
		for (int i = 0; i < n; i++)
			c[i] = (uint32_t)symbol_char(t[i], f->name), dx[i] = in ? in[i] : 0;
		return n;
	}
	for (size_t i = 0; i < sizeof sets / sizeof *sets; i++)
		name = sets[i].set == f->charset ? sets[i].name : name;
	iconv_t v = iconv_open("UCS-4LE", name);
	if (v == (iconv_t)-1)
		v = iconv_open("UCS-4LE", "CP1252");
	if (v == (iconv_t)-1)
		return 0;
	for (int i = 0; i < n;) {
		int len = 1;
		for (; len <= 2 && i + len <= n; len++) {   /* (a character is one byte or two) */
			char *a = (char *)(uintptr_t)(t + i), *b = (char *)&c[many];
			size_t la = (size_t)len, lb = 4;
			iconv(v, NULL, NULL, NULL, NULL);
			if (iconv(v, &a, &la, &b, &lb) != (size_t)-1 && !lb)
				break;
		}
		if (len > 2 || i + len > n)
			c[many] = '?', len = 1;
		dx[many] = 0;
		for (int k = 0; k < len; k++)
			dx[many] += in ? in[i + k] : 0;
		many++, i += len;
	}
	iconv_close(v);
	return many;
}
static int from16(const Play *P, const Rec *r, size_t at, int n, const double *in, uint32_t *c, double *dx)
{
	int many = 0;
	const Type *f = &P->s.font;
	n = n < LETTERS ? n : LETTERS;
	for (int i = 0; i < n; i++, many++) {
		uint32_t u = r16(r, at + 2 * (size_t)i), v = i + 1 < n ? r16(r, at + 2 * (size_t)i + 2) : 0;
		dx[many] = in ? in[i] : 0;
		if (u >= 0xd800 && u < 0xdc00 && v >= 0xdc00 && v < 0xe000)
			u = 0x10000 + ((u - 0xd800) << 10) + (v - 0xdc00), i++, dx[many] += in ? in[i] : 0;
		c[many] = u >= 0xf000 && u < 0xf100 ? (uint32_t)symbol_char((int)u, f->name) : f->charset == 2 && u < 256 ? (uint32_t)symbol_char((int)u, f->name) : u;
	}
	return many;
}

/* ---- its pens, brushes and fonts ---- */

static void brush_free(Brush *b) { free(b->tile.px), b->tile.px = NULL; }
static Brush brush_copy(const Brush *b)
{
	Brush c = *b;
	if (b->kind == B_TILE) {
		size_t n = (size_t)b->tile.w * (size_t)b->tile.h * 4;
		if ((c.tile.px = malloc(n)))
			memcpy(c.tile.px, b->tile.px, n);
		else
			c.kind = B_NONE;
	}
	return c;
}
static void object_free(Object *o)
{
	if (o->kind == O_BRUSH)
		brush_free(&o->u.brush);
	if (o->kind == O_REGION)
		path_free(&o->u.region);
	*o = (Object){0};
}
static void state_free(State *s) { brush_free(&s->brush), free(s->clip), s->clip = NULL; }

static void dashes(Pen *k, int style)   /* (Windows' own patterns, in widths) */
{
	static const double own[4][6] = {{18, 6}, {3, 3}, {9, 6, 3, 6}, {9, 3, 3, 3, 3, 3}}, wide[4][6] = {{3, 1}, {1, 1}, {3, 1, 1, 1}, {3, 1, 1, 1, 1, 1}};
	static const int many[] = {2, 2, 4, 6};
	k->style = style == 5 ? 5 : 0;
	if (style < 1 || style > 4)
		return;
	k->ndash = many[style - 1];
	memcpy(k->dash, k->width > 1 ? wide[style - 1] : own[style - 1], 6 * sizeof *k->dash);
}
static Object pen_of(uint32_t style, double width, uint32_t color)
{
	Object o = {.kind = O_PEN};
	Pen *k = &o.u.pen;
	k->width = fabs(width), k->color = color_of(color), k->cosmetic = !width, k->cap = 0, k->join = 0;
	dashes(k, style & 15);
	return o;
}
static Object brush_of(uint32_t style, uint32_t color, uint32_t hatch)
{
	Object o = {.kind = O_BRUSH};
	o.u.brush = (Brush){.kind = style == 1 ? B_NONE : style == 2 ? B_HATCH : B_SOLID, .hatch = (int)(hatch % 6), .color = color_of(color)};
	return o;
}
static Object tile_of(const Rec *r, size_t head, size_t nhead, size_t bits, size_t nbits)
{
	Object o = {.kind = O_BRUSH};
	o.u.brush.kind = dib(r, head, nhead, bits, nbits, &o.u.brush.tile) == 0 ? B_TILE : B_SOLID, o.u.brush.color = 0xffc0c0c0u;
	return o;
}
static void select_object(Play *P, const Object *o)
{
	State *s = &P->s;
	if (o->kind == O_PEN)
		s->pen = o->u.pen;
	else if (o->kind == O_FONT)
		s->font = o->u.font;
	else if (o->kind == O_BRUSH)
		brush_free(&s->brush), s->brush = brush_copy(&o->u.brush);
	else if (o->kind == O_REGION)
		clip_to(P, &o->u.region, 1, C_COPY);
}
static void save(Play *P)
{
	if (P->nkept == (int)(sizeof P->kept / sizeof *P->kept))
		return;
	State *k = &P->kept[P->nkept++];
	*k = P->s, k->brush = brush_copy(&P->s.brush);
	if (P->s.clip && (k->clip = mask_new(P, 1)))
		memcpy(k->clip, P->s.clip, (size_t)P->im->w * (size_t)P->im->h), P->work += (long)P->im->w * P->im->h;
}
static void restore(Play *P, int to)   /* (below 0: so many back; else which one) */
{
	int k = to < 0 ? P->nkept + to : to - 1;
	if (k < 0 || k >= P->nkept)
		return;
	state_free(&P->s);
	P->s = P->kept[k];
	while (--P->nkept > k)
		state_free(&P->kept[P->nkept]);
}

/* ---- what both kinds of file have ---- */

typedef double (*Num)(const Rec *, size_t);
static Pt point(const Rec *r, size_t at, Num num, size_t size) { return (Pt){num(r, at), num(r, at + size)}; }
static void many_lines(Play *P, const Rec *r, size_t at, int n, Num num, size_t size, int shut)   /* (a figure's points, added to the path) */
{
	Mat m = all_of(P);
	for (int i = 0; i < n && at + 2 * size <= r->n; i++, at += 2 * size)
		path_add(&P->tmp, put(&m, point(r, at, num, size)));
	if (shut)
		path_close(&P->tmp);
	else
		path_cut(&P->tmp);
}
static void to_here(Play *P)   /* (the pen, before a line that goes on from it) */
{
	Pt p = spot(P, P->s.at.x, P->s.at.y);
	Path *q = P->making ? &P->path : &P->tmp;
	if (q->n == path_from(q) || q->p[q->n - 1].x != p.x || q->p[q->n - 1].y != p.y)
		path_cut(q), path_add(q, p);
}
static void line_done(Play *P)
{
	if (P->making)   /* (the figure's still being made) */
		return;
	path_cut(&P->tmp), show(P, &P->tmp, 0, 1);
}
static void line_to(Play *P, Pt p)
{
	to_here(P);
	path_add(P->making ? &P->path : &P->tmp, spot(P, p.x, p.y)), P->s.at = p;
	line_done(P);
}
static void curves(Play *P, const Rec *r, size_t at, int n, Num num, size_t size, int on)   /* (on: from the pen) */
{
	Mat m = all_of(P);
	Path *q = P->making ? &P->path : &P->tmp;
	if (!on)
		P->s.at = point(r, at, num, size), at += 2 * size, n--;
	to_here(P);
	for (; n >= 3 && at + 6 * size <= r->n; n -= 3, at += 6 * size) {
		Pt a = point(r, at, num, size), b = point(r, at + 2 * size, num, size), c = point(r, at + 4 * size, num, size);
		path_curve(q, put(&m, a), put(&m, b), put(&m, c)), P->s.at = c;
	}
	line_done(P);
}
static void box_drawn(Play *P, double l, double t, double r, double b) { box_path(P, &P->tmp, l, t, r, b), show(P, &P->tmp, 1, 1); }
static void clip_box(Play *P, double l, double t, double r, double b, int how) { box_path(P, &P->tmp, l, t, r, b), clip_to(P, &P->tmp, 1, how), path_clear(&P->tmp); }
static void fresh(Play *P)
{
	P->s = (State){.world = {1, 0, 0, 1, 0, 0}, .map = 1, .ww = 1, .wh = 1, .vw = 1, .vh = 1, .ink = 0xff000000u, .ground = 0xffffffffu, .opaque = 1, .miter = 10,
	               .brush = {.color = 0xffffffffu}, .pen = {.cosmetic = 1, .color = 0xff000000u}, .font = {.name = "Arial"}};
}
static void font_name(Type *f, const uint8_t *t, size_t n)   /* (UTF-8) */
{
	size_t k = 0;
	while (k < n && k + 1 < sizeof f->name && t[k])
		f->name[k] = (char)t[k], k++;
	f->name[k] = 0;
}

/* ---- WMF: 16 bits, each record its length, what it is, and the numbers last first ---- */

static void wmf_new(Play *P, const Object *o)   /* (in the first place that's free) */
{
	int i = 0;
	while (i < P->nobj && P->obj[i].kind)
		i++;
	if (i == P->nobj) {
		Object *b = i < 65536 ? realloc(P->obj, (size_t)(i + 16) * sizeof *b) : NULL;
		if (!b) {
			Object lost = *o;
			object_free(&lost);
			return;
		}
		memset(b + i, 0, 16 * sizeof *b), P->obj = b, P->nobj = i + 16;
	}
	P->obj[i] = *o;
}
static void wmf_text(Play *P, const Rec *r, size_t text, int n, size_t dx, double x, double y, int flags, const double box[4])
{
	static _Thread_local uint32_t c[LETTERS];
	static _Thread_local double go[LETTERS], in[LETTERS];
	if (n < 1 || text >= r->n) {
		letters(P, x, y, NULL, NULL, 0, flags, box);
		return;
	}
	n = (size_t)n > r->n - text ? (int)(r->n - text) : n, n = n < LETTERS ? n : LETTERS;
	int own = dx && dx + 2 * (size_t)n <= r->n;
	for (int i = 0; own && i < n; i++)
		in[i] = i16(r, dx + 2 * (size_t)i);
	n = widen(P, r->p + text, n, own ? in : NULL, c, go);
	letters(P, x, y, c, own ? go : NULL, n, flags, box);
}
static void wmf_record(Play *P, uint32_t what, const Rec *r)
{
	State *s = &P->s;
	Object o = {0};
	size_t n, at;
	switch (what) {
	case 0x201: s->ground = color_of(r32(r, 0)); break;
	case 0x209: s->ink = color_of(r32(r, 0)); break;
	case 0x102: s->opaque = r16(r, 0) == 2; break;
	case 0x104: s->rop = (int)r16(r, 0); break;
	case 0x106: s->winding = r16(r, 0) == 2; break;
	case 0x108: s->extra = i16(r, 0); break;
	case 0x12e: s->align = (int)r16(r, 0); break;
	case 0x20b: s->wy = i16(r, 0), s->wx = i16(r, 2); break;
	case 0x20c:
		if (i16(r, 0) && i16(r, 2))
			s->wh = i16(r, 0), s->ww = i16(r, 2);
		break;
	case 0x20f: s->wy += i16(r, 0), s->wx += i16(r, 2); break;
	case 0x410:
		if (i16(r, 0) && i16(r, 2) && i16(r, 4) && i16(r, 6))
			s->wh = s->wh * i16(r, 2) / i16(r, 0), s->ww = s->ww * i16(r, 6) / i16(r, 4);
		break;
	case 0x1e: save(P); break;
	case 0x127: restore(P, (int)i16(r, 0)); break;
	case 0x214: s->at = (Pt){i16(r, 2), i16(r, 0)}; break;
	case 0x213: line_to(P, (Pt){i16(r, 2), i16(r, 0)}); break;
	case 0x41b: box_drawn(P, i16(r, 6), i16(r, 4), i16(r, 2), i16(r, 0)); break;
	case 0x61c: round_box(P, i16(r, 10), i16(r, 8), i16(r, 6), i16(r, 4), i16(r, 2), i16(r, 0)); break;
	case 0x418: oval(P, i16(r, 6), i16(r, 4), i16(r, 2), i16(r, 0), (Pt){0, 0}, (Pt){0, 0}, 0); break;
	case 0x817: case 0x830: case 0x81a:
		oval(P, i16(r, 14), i16(r, 12), i16(r, 10), i16(r, 8), (Pt){i16(r, 6), i16(r, 4)}, (Pt){i16(r, 2), i16(r, 0)}, what == 0x817 ? 1 : what == 0x830 ? 2 : 3);
		break;
	case 0x324: many_lines(P, r, 2, (int)r16(r, 0), i16, 2, 1), show(P, &P->tmp, 1, 1); break;
	case 0x325: many_lines(P, r, 2, (int)r16(r, 0), i16, 2, 0), show(P, &P->tmp, 0, 1); break;
	case 0x538:
		n = r16(r, 0), at = 2 + 2 * n;
		for (size_t i = 0; i < n && at < r->n; i++) {
			int k = (int)r16(r, 2 + 2 * i);
			many_lines(P, r, at, k, i16, 2, 1), at += 4 * (size_t)k;
		}
		show(P, &P->tmp, 1, 1);
		break;
	case 0x41f: {
		double x = i16(r, 6), y = i16(r, 4);
		Brush b = {.color = color_of(r32(r, 0))};
		box_path(P, &P->tmp, x, y, x + 1, y + 1), fill(P, &P->tmp, 1, &b, NULL), path_clear(&P->tmp);
		break;
	}
	case 0x415: clip_box(P, i16(r, 6), i16(r, 4), i16(r, 2), i16(r, 0), C_DIFF); break;
	case 0x416: clip_box(P, i16(r, 6), i16(r, 4), i16(r, 2), i16(r, 0), C_AND); break;
	case 0x12c:
		if (r16(r, 0) < (uint32_t)P->nobj && P->obj[r16(r, 0)].kind == O_REGION)
			select_object(P, &P->obj[r16(r, 0)]);
		else
			free(s->clip), s->clip = NULL;
		break;
	case 0x521: {   /* (its text, padded to pairs, then where) */
		int k = (int)r16(r, 0);
		at = 2 + (size_t)((k + 1) & ~1);
		wmf_text(P, r, 2, k, 0, i16(r, at + 2), i16(r, at), 0, NULL);
		break;
	}
	case 0xa32: {
		int k = (int)i16(r, 4), flags = (int)r16(r, 6) & 6;
		double box[4] = {i16(r, 8), i16(r, 10), i16(r, 12), i16(r, 14)};
		at = flags ? 16 : 8;
		wmf_text(P, r, at, k, at + (size_t)((k + 1) & ~1), i16(r, 2), i16(r, 0), flags, box);
		break;
	}
	case 0x2fa: o = pen_of(r16(r, 0), i16(r, 2), r32(r, 6)), wmf_new(P, &o); break;
	case 0x2fc: o = brush_of(r16(r, 0), r32(r, 2), r16(r, 6)), wmf_new(P, &o); break;
	case 0x2fb: {
		Type *f = &o.u.font;
		o.kind = O_FONT;
		f->height = i16(r, 0), f->width = fabs(i16(r, 2)), f->turn = i16(r, 4), f->weight = (int)r16(r, 8);
		uint32_t a = r16(r, 10), b = r16(r, 12);
		f->italic = (a & 255) != 0, f->under = a >> 8 != 0, f->strike = (b & 255) != 0, f->charset = (int)(b >> 8);
		if (r->n > 18)
			font_name(f, r->p + 18, r->n - 18);
		wmf_new(P, &o);
		break;
	}
	case 0x142: n = dib_head(r, 4), o = tile_of(r, 4, n, 4 + n, r->n), wmf_new(P, &o); break;
	case 0xf7: case 0x1f9: o.kind = O_OTHER, wmf_new(P, &o); break;
	case 0x6ff:   /* (a region: rows of it, each from one height to another, with its pieces) */
		o.kind = O_REGION, at = 22;
		for (int i = 0, k = (int)r16(r, 10); i < k && at + 6 <= r->n; i++) {
			int m = (int)r16(r, at);
			double t = i16(r, at + 2), b = i16(r, at + 4);
			for (int j = 0; j + 1 < m && at + 10 + 2 * (size_t)j <= r->n; j += 2)
				box_path(P, &o.u.region, i16(r, at + 6 + 2 * (size_t)j), t, i16(r, at + 8 + 2 * (size_t)j), b);
			at += 8 + 2 * (size_t)m;
		}
		wmf_new(P, &o);
		break;
	case 0x228:
		if (r16(r, 0) < (uint32_t)P->nobj && r16(r, 2) < (uint32_t)P->nobj && P->obj[r16(r, 0)].kind == O_REGION && P->obj[r16(r, 2)].kind == O_BRUSH)
			fill(P, &P->obj[r16(r, 0)].u.region, 1, &P->obj[r16(r, 2)].u.brush, NULL);
		break;
	case 0x12d:
		if (r16(r, 0) < (uint32_t)P->nobj)
			select_object(P, &P->obj[r16(r, 0)]);
		break;
	case 0x1f0:
		if (r16(r, 0) < (uint32_t)P->nobj)
			object_free(&P->obj[r16(r, 0)]);
		break;
	case 0x61d: block(P, r, i16(r, 10), i16(r, 8), i16(r, 6), i16(r, 4), r32(r, 0), 0, 0, 0, 0, 0, 0, 0, 0); break;
	case 0x940:   /* (with no picture its numbers move up one) */
		if (r->n <= 18)
			block(P, r, i16(r, 16), i16(r, 14), i16(r, 12), i16(r, 10), r32(r, 0), 0, 0, 0, 0, 0, 0, 0, 0);
		else
			n = dib_head(r, 16), block(P, r, i16(r, 14), i16(r, 12), i16(r, 10), i16(r, 8), r32(r, 0), 16, n, 16 + n, r->n, i16(r, 6), i16(r, 4), i16(r, 10), i16(r, 8));
		break;
	case 0xb41:
		if (r->n <= 22)
			block(P, r, i16(r, 20), i16(r, 18), i16(r, 16), i16(r, 14), r32(r, 0), 0, 0, 0, 0, 0, 0, 0, 0);
		else
			n = dib_head(r, 20), block(P, r, i16(r, 18), i16(r, 16), i16(r, 14), i16(r, 12), r32(r, 0), 20, n, 20 + n, r->n, i16(r, 10), i16(r, 8), i16(r, 6), i16(r, 4));
		break;
	case 0xf43:
		n = dib_head(r, 22), block(P, r, i16(r, 20), i16(r, 18), i16(r, 16), i16(r, 14), r32(r, 0), 22, n, 22 + n, r->n, i16(r, 12), i16(r, 10), i16(r, 8), i16(r, 6));
		break;
	case 0xd33:
		n = dib_head(r, 18), block(P, r, i16(r, 16), i16(r, 14), i16(r, 12), i16(r, 10), COPY, 18, n, 18 + n, r->n, i16(r, 8), i16(r, 6), i16(r, 12), i16(r, 10));
		break;
	}
}

/* ---- EMF: 32 bits, with paths and places of its own ---- */

/* what every Windows has, by number */
static int stock(uint32_t k, Object *o)
{
	static const uint32_t gray[] = {0xffffff, 0xc0c0c0, 0x808080, 0x404040, 0};
	*o = k < 5 ? brush_of(0, gray[k], 0) : k == 5 ? brush_of(1, 0, 0) : k == 6 ? pen_of(0, 0, 0xffffff) : k == 7 ? pen_of(0, 0, 0) : k == 8 ? pen_of(5, 0, 0) : (Object){.kind = O_FONT, .u.font = {.name = "Arial"}};
	if (k == 10 || k == 11 || k == 16)
		strcpy(o->u.font.name, "Courier New");
	return k < 9 || (k >= 10 && k <= 14) || k == 16 || k == 17;
}
static Mat matrix(const Rec *r, size_t at) { return (Mat){f32(r, at), f32(r, at + 4), f32(r, at + 8), f32(r, at + 12), f32(r, at + 16), f32(r, at + 20)}; }
static void emf_text(Play *P, const Rec *r, size_t at, int wide)   /* (at: its place, how many, where they are, how they're clipped, how far each goes) */
{
	static _Thread_local uint32_t c[LETTERS];
	static _Thread_local double go[LETTERS], in[LETTERS];
	double box[4] = {i32(r, at + 20), i32(r, at + 24), i32(r, at + 28), i32(r, at + 32)};
	uint32_t n = r32(r, at + 8), text = r32(r, at + 12), flags = r32(r, at + 16), dx = r32(r, at + 36);
	size_t size = wide ? 2 : 1;
	if (text < 8 || (text -= 8) > r->n)   /* (counted from the record's start, 8 before what's here) */
		n = 0;
	n = n > (r->n - (n ? text : 0)) / size ? (uint32_t)((r->n - (n ? text : 0)) / size) : n, n = n < LETTERS ? n : LETTERS;
	size_t step = flags & 0x2000 ? 8 : 4;   /* (0x2000: each has a way down as well) */
	int own = dx >= 8 && (size_t)dx - 8 + step * n <= r->n, m = 0;
	for (uint32_t i = 0; own && i < n; i++)
		in[i] = i32(r, dx - 8 + step * i);
	if (flags & 0x10)   /* (numbers of the font's shapes, not letters: nothing says which) */
		n = 0;
	if (n)
		m = wide ? from16(P, r, text, (int)n, own ? in : NULL, c, go) : widen(P, r->p + text, (int)n, own ? in : NULL, c, go);
	letters(P, i32(r, at), i32(r, at + 4), c, own ? go : NULL, m, flags & 6, box);
}
static void emf_region(Play *P, const Rec *r, size_t at, Path *q)   /* (its boxes, in the device's dots) */
{
	uint32_t n = r32(r, at + 8);
	at += 32;
	for (uint32_t i = 0; i < n && at + 16 <= r->n; i++, at += 16) {
		double l = i32(r, at), t = i32(r, at + 4), b = i32(r, at + 12), w = i32(r, at + 8);
		path_add(q, put(&P->page, (Pt){l, t})), path_add(q, put(&P->page, (Pt){w, t})), path_add(q, put(&P->page, (Pt){w, b})), path_add(q, put(&P->page, (Pt){l, b}));
		path_close(q);
	}
}
static void emf_new(Play *P, uint32_t k, Object *o)
{
	if (k && k < (uint32_t)P->nobj)
		object_free(&P->obj[k]), P->obj[k] = *o;
	else
		object_free(o);
}
static void emf_polys(Play *P, const Rec *r, Num num, size_t size, int shut)
{
	uint32_t n = r32(r, 16);
	size_t at = 24 + 4 * (size_t)n;
	for (uint32_t i = 0; i < n && at < r->n; i++) {
		uint32_t k = r32(r, 24 + 4 * (size_t)i);
		if (k > r->n)
			break;
		many_lines(P, r, at, (int)k, num, size, shut), at += 2 * size * k;
	}
	show(P, &P->tmp, shut, 1);
}
static void emf_gradient(Play *P, const Rec *r)   /* (boxes from one colour to another; three-cornered ones: their middle colour) */
{
	uint32_t nv = r32(r, 16), nm = r32(r, 20), mode = r32(r, 24);
	size_t v = 28, m = 28 + 16 * (size_t)nv;
	for (uint32_t i = 0; i < nm && m + 8 <= r->n && P->work < WORK; i++, m += mode == 2 ? 12 : 8) {
		size_t c[3];
		int many = mode == 2 ? 3 : 2;
		uint32_t rgb[3][3];
		for (int j = 0; j < many; j++) {
			uint32_t k = r32(r, m + 4 * (size_t)j);
			if (k >= nv)
				return;
			c[j] = v + 16 * (size_t)k;
			for (size_t z = 0; z < 3; z++)
				rgb[j][z] = r16(r, c[j] + 8 + 2 * z) >> 8;
		}
		if (many == 3) {
			uint32_t mid[3];
			for (int z = 0; z < 3; z++)
				mid[z] = (rgb[0][z] + rgb[1][z] + rgb[2][z]) / 3;
			Brush b = {.color = 0xff000000u | mid[0] << 16 | mid[1] << 8 | mid[2]};
			for (int j = 0; j < 3; j++)
				path_add(&P->tmp, spot(P, i32(r, c[j]), i32(r, c[j] + 4)));
			path_close(&P->tmp), fill(P, &P->tmp, 1, &b, NULL), path_clear(&P->tmp);
			continue;
		}
		uint32_t px[256];
		Image im = {mode ? 1 : 256, mode ? 256 : 1, px};
		for (uint32_t k = 0; k < 256; k++)
			px[k] = 0xff000000u | ((rgb[0][0] * (255 - k) + rgb[1][0] * k) / 255) << 16 | ((rgb[0][1] * (255 - k) + rgb[1][1] * k) / 255) << 8 | (rgb[0][2] * (255 - k) + rgb[1][2] * k) / 255;
		double x = i32(r, c[0]), y = i32(r, c[0] + 4);
		Mat to = place(P, x, y, i32(r, c[1]) - x, i32(r, c[1] + 4) - y);
		picture(P, &im, 0, 0, im.w, im.h, &to, COPY, 255, -1);
	}
}
static void emf_mixed(Play *P, const Rec *r, Num num, size_t size, int n)   /* (points, then what each is: 6 goes there, 2 a line, 4 a curve's; and 1: shut after it) */
{
	State *s = &P->s;
	size_t kinds = 20 + 2 * size * (size_t)n;
	Path *to = P->making ? &P->path : &P->tmp;
	for (int i = 0; i < n && kinds + (size_t)i < r->n; i++) {
		int k = r->p[kinds + (size_t)i];
		Pt p = point(r, 20 + 2 * size * (size_t)i, num, size);
		if ((k & 6) == 6)
			path_cut(to), s->at = p;
		else if ((k & 6) == 4 && i + 2 < n) {
			Pt b = point(r, 20 + 2 * size * (size_t)(i + 1), num, size), c = point(r, 20 + 2 * size * (size_t)(i + 2), num, size);
			i += 2, k = kinds + (size_t)i < r->n ? r->p[kinds + (size_t)i] : 0;
			to_here(P), path_curve(to, spot(P, p.x, p.y), spot(P, b.x, b.y), spot(P, c.x, c.y)), s->at = c;
		} else
			to_here(P), path_add(to, spot(P, p.x, p.y)), s->at = p;
		if (k & 1)
			path_close(to);
	}
	line_done(P);
}
static void emf_world(State *s, const Rec *r)   /* (its matrix, and how it goes with the one there was) */
{
	Mat m = matrix(r, 0);
	uint32_t how = r32(r, 24);
	s->world = how == 1 ? (Mat){1, 0, 0, 1, 0, 0} : how == 2 ? times(&m, &s->world) : how == 3 ? times(&s->world, &m) : how == 4 ? m : s->world;
}
static void emf_pen(Play *P, const Rec *r)   /* (with ends, corners and dashes of its own) */
{
	uint32_t style = r32(r, 20);
	Object o = pen_of(style & 15, i32(r, 24), r32(r, 32));
	Pen *k = &o.u.pen;
	k->cosmetic = !(style & 0x10000), k->cap = (int)(style >> 8 & 3), k->join = (int)(style >> 12 & 3);
	if (r32(r, 28) == 1)
		k->style = 5;
	if ((style & 15) == 7) {   /* (dashes of its own, in the drawing's lengths) */
		k->ndash = (int)(r32(r, 40) < 16 ? r32(r, 40) & ~1u : 16);
		for (int i = 0; i < k->ndash; i++)
			k->dash[i] = r32(r, 44 + 4 * (size_t)i) / (k->cosmetic || k->width < 1 ? 1 : k->width);
	}
	emf_new(P, r32(r, 0), &o);
}
static void emf_font(Play *P, const Rec *r)
{
	Object o = {.kind = O_FONT};
	Type *f = &o.u.font;
	char name[33];
	int k = 0;
	f->height = i32(r, 4), f->width = fabs(i32(r, 8)), f->turn = i32(r, 12), f->weight = (int)(r32(r, 20) & 1023);
	if (r->n >= 28)
		f->italic = r->p[24], f->under = r->p[25], f->strike = r->p[26], f->charset = r->p[27];
	for (uint32_t u; k < 32 && (u = r16(r, 32 + 2 * (size_t)k)); k++)   /* (fonts' names are plain letters, all but always) */
		name[k] = (char)(u < 128 ? u : '?');
	font_name(f, (const uint8_t *)name, (size_t)k);
	emf_new(P, r32(r, 0), &o);
}
static void emf_arc(Play *P, const Rec *r)   /* (a middle, how far, from what angle, and how much) */
{
	State *s = &P->s;
	double x = i32(r, 0), y = i32(r, 4), d = r32(r, 8), a = f32(r, 12) * M_PI / 180, z = a + f32(r, 16) * M_PI / 180;
	int was = s->clockwise;
	s->clockwise = f32(r, 16) < 0;
	oval(P, x - d, y - d, x + d, y + d, (Pt){x + d * cos(a), y - d * sin(a)}, (Pt){x + d * cos(z), y - d * sin(z)}, 4), s->clockwise = was;
}
static void emf_block(Play *P, const Rec *r, int stretched)
{
	uint32_t h = r32(r, 76), hn = r32(r, 80), b = r32(r, 84);
	if (h < 8 || b < 8)
		hn = 0;
	block(P, r, i32(r, 16), i32(r, 20), i32(r, 24), i32(r, 28), r32(r, 32), h - 8, hn, b - 8, r32(r, 88), i32(r, 36), i32(r, 40), stretched ? i32(r, 92) : i32(r, 24), stretched ? i32(r, 96) : i32(r, 28));
}
static void emf_dots(Play *P, const Rec *r, int stretched)
{
	uint32_t h = r32(r, 40), b = r32(r, 48);
	double w = i32(r, 32), t = i32(r, 36);
	if (h >= 8 && b >= 8)
		block(P, r, i32(r, 16), i32(r, 20), stretched ? i32(r, 64) : w, stretched ? i32(r, 68) : t, stretched ? r32(r, 60) : COPY, h - 8, r32(r, 44), b - 8, r32(r, 52), i32(r, 24), i32(r, 28), w, t);
}
static void emf_blend(Play *P, const Rec *r, int keyed)   /* (see-through: as much as it says, by each dot's own; or (keyed) but for a colour) */
{
	uint32_t h = r32(r, 76), b = r32(r, 84), how = r32(r, 32);
	Image im = {0};
	if (h < 8 || b < 8 || dib(r, h - 8, r32(r, 80), b - 8, r32(r, 88), &im) != 0)
		return;
	Mat m = place(P, i32(r, 16), i32(r, 20), i32(r, 24), i32(r, 28));
	if (!keyed && how >> 24 & 1 && r16(r, h - 8 + 14) == 32) {   /* (its own see-through dots, already multiplied: a BMP's reader leaves them out) */
		size_t at = b - 8, w = (size_t)im.w, t = (size_t)im.h;
		int up = i32(r, h) > 0;
		for (size_t y = 0; y < t && at + 4 * w * (y + 1) <= r->n; y++)
			for (size_t x = 0; x < w; x++)
				im.px[(up ? t - 1 - y : y) * w + x] = r32(r, at + 4 * (w * y + x));
	}
	uint32_t key = color_of(how) & 0xffffff;
	picture(P, &im, i32(r, 36), i32(r, 40), i32(r, 92), i32(r, 96), &m, COPY, keyed ? 255 : (int)(how >> 16 & 255), keyed ? (long)key : -1);
	free(im.px);
}
static void emf_record(Play *P, uint32_t what, const Rec *r)
{
	State *s = &P->s;
	Object o = {0};
	Path *q = &P->tmp;
	int small = what >= 85 && what <= 92;   /* (the same records with 16 bits a number) */
	Num num = small ? i16 : i32;
	size_t size = small ? 2 : 4;
	int n = (int)(r32(r, 16) < 0x1000000 ? r32(r, 16) : 0);
	switch (what) {
	case 2: case 85: curves(P, r, 20, n, num, size, 0); break;
	case 3: case 86: many_lines(P, r, 20, n, num, size, 1), show(P, q, 1, 1); break;
	case 4: case 87: many_lines(P, r, 20, n, num, size, 0), show(P, q, 0, 1); break;
	case 5: case 88: curves(P, r, 20, n, num, size, 1); break;
	case 6: case 89:
		to_here(P);
		for (int i = 0; i < n && 20 + 2 * size * (size_t)(i + 1) <= r->n; i++)
			s->at = point(r, 20 + 2 * size * (size_t)i, num, size), path_add(P->making ? &P->path : q, spot(P, s->at.x, s->at.y));
		line_done(P);
		break;
	case 7: case 90: emf_polys(P, r, num, size, 0); break;
	case 8: case 91: emf_polys(P, r, num, size, 1); break;
	case 56: case 92: emf_mixed(P, r, num, size, n); break;
	case 9: s->ww = i32(r, 0), s->wh = i32(r, 4); break;
	case 10: s->wx = i32(r, 0), s->wy = i32(r, 4); break;
	case 11: s->vw = i32(r, 0), s->vh = i32(r, 4); break;
	case 12: s->vx = i32(r, 0), s->vy = i32(r, 4); break;
	case 31: case 32:
		if (i32(r, 4) && i32(r, 12)) {
			double x = i32(r, 0) / i32(r, 4), y = i32(r, 8) / i32(r, 12);
			if (what == 31)
				s->vw *= x, s->vh *= y;
			else
				s->ww *= x, s->wh *= y;
		}
		break;
	case 17: s->map = r32(r, 0) >= 1 && r32(r, 0) <= 8 ? (int)r32(r, 0) : 1; break;
	case 18: s->opaque = r32(r, 0) == 2; break;
	case 19: s->winding = r32(r, 0) == 2; break;
	case 20: s->rop = (int)(r32(r, 0) & 31); break;
	case 22: s->align = (int)(r32(r, 0) & 31); break;
	case 24: s->ink = color_of(r32(r, 0)); break;
	case 25: s->ground = color_of(r32(r, 0)); break;
	case 57: s->clockwise = r32(r, 0) == 2; break;
	case 58: s->miter = f32(r, 0) >= 1 ? f32(r, 0) : i32(r, 0) >= 1 && i32(r, 0) < 1000 ? i32(r, 0) : 10; break;   /* (some write a whole number) */
	case 27:
		s->at = (Pt){i32(r, 0), i32(r, 4)};
		if (P->making)
			path_cut(&P->path);
		break;
	case 54: line_to(P, (Pt){i32(r, 0), i32(r, 4)}); break;
	case 15: {
		double x = i32(r, 0), y = i32(r, 4);
		Brush b = {.color = color_of(r32(r, 8))};
		box_path(P, q, x, y, x + 1, y + 1), fill(P, q, 1, &b, NULL), path_clear(q);
		break;
	}
	case 33: save(P); break;
	case 34: restore(P, (int)i32(r, 0)); break;
	case 35: s->world = matrix(r, 0); break;
	case 36: emf_world(s, r); break;
	case 37: {
		uint32_t k = r32(r, 0);
		if (k >> 31 ? stock(k & 0xff, &o) : k < (uint32_t)P->nobj)
			select_object(P, k >> 31 ? &o : &P->obj[k]);
		break;
	}
	case 40:
		if (r32(r, 0) < (uint32_t)P->nobj)
			object_free(&P->obj[r32(r, 0)]);
		break;
	case 38: o = pen_of(r32(r, 4), i32(r, 8), r32(r, 16)), emf_new(P, r32(r, 0), &o); break;
	case 95: emf_pen(P, r); break;
	case 39: o = brush_of(r32(r, 4), r32(r, 8), r32(r, 12)), emf_new(P, r32(r, 0), &o); break;
	case 93: case 94:
		if (r32(r, 8) >= 8 && r32(r, 16) >= 8)
			o = tile_of(r, r32(r, 8) - 8, r32(r, 12), r32(r, 16) - 8, r32(r, 20));
		emf_new(P, r32(r, 0), &o);
		break;
	case 49: case 98: case 99: case 122: o.kind = O_OTHER, emf_new(P, r32(r, 0), &o); break;
	case 82: emf_font(P, r); break;
	case 83: case 84: emf_text(P, r, 28, what == 84); break;
	case 96: case 97:   /* (many of them) */
		for (uint32_t i = 0, k = r32(r, 28); i < k && 32 + 40 * (size_t)i < r->n; i++)
			emf_text(P, r, 32 + 40 * (size_t)i, what == 97);
		break;
	case 42: oval(P, i32(r, 0), i32(r, 4), i32(r, 8), i32(r, 12), (Pt){0, 0}, (Pt){0, 0}, 0); break;
	case 43: box_drawn(P, i32(r, 0), i32(r, 4), i32(r, 8), i32(r, 12)); break;
	case 44: round_box(P, i32(r, 0), i32(r, 4), i32(r, 8), i32(r, 12), i32(r, 16), i32(r, 20)); break;
	case 45: case 46: case 47: case 55:
		oval(P, i32(r, 0), i32(r, 4), i32(r, 8), i32(r, 12), (Pt){i32(r, 16), i32(r, 20)}, (Pt){i32(r, 24), i32(r, 28)}, what == 55 ? 4 : (int)what - 44);
		break;
	case 41: emf_arc(P, r); break;
	case 59: path_clear(&P->path), P->making = 1; break;
	case 60: path_cut(&P->path), P->making = 0; break;
	case 61: path_close(&P->path); break;
	case 68: path_clear(&P->path), P->making = 0; break;
	case 62: case 63: case 64:
		if (what != 64)
			fill(P, &P->path, s->winding, &s->brush, NULL);
		if (what != 62)
			stroke(P, &P->path, &s->pen);
		path_clear(&P->path);
		break;
	case 67: clip_to(P, &P->path, s->winding, r32(r, 0) >= 1 && r32(r, 0) <= 5 ? (int)r32(r, 0) : C_COPY), path_clear(&P->path); break;
	case 29: clip_box(P, i32(r, 0), i32(r, 4), i32(r, 8), i32(r, 12), C_DIFF); break;
	case 30: clip_box(P, i32(r, 0), i32(r, 4), i32(r, 8), i32(r, 12), C_AND); break;
	case 75:
		if (r32(r, 0) < 32)   /* (none: all of it again) */
			free(s->clip), s->clip = NULL;
		else
			emf_region(P, r, 8, q), clip_to(P, q, 1, r32(r, 4) >= 1 && r32(r, 4) <= 5 ? (int)r32(r, 4) : C_COPY), path_clear(q);
		break;
	case 71:
		if (r32(r, 20) < (uint32_t)P->nobj && P->obj[r32(r, 20)].kind == O_BRUSH)
			emf_region(P, r, 24, q), fill(P, q, 1, &P->obj[r32(r, 20)].u.brush, NULL), path_clear(q);
		break;
	case 74: emf_region(P, r, 20, q), fill(P, q, 1, &s->brush, NULL), path_clear(q); break;
	case 76: case 77: emf_block(P, r, what == 77); break;
	case 80: case 81: emf_dots(P, r, what == 81); break;
	case 114: case 116: emf_blend(P, r, what == 116); break;
	case 118: emf_gradient(P, r); break;
	}
}

/* ---- the files ---- */

static uint8_t *unzipped(const uint8_t *p, size_t n, size_t *out)   /* (gzip's, up to 64 MB: free's) */
{
	z_stream z = {.next_in = (Bytef *)(uintptr_t)p, .avail_in = (uInt)(n < 1u << 30 ? n : 1u << 30)};
	size_t room = 0, have = 0;
	uint8_t *b = NULL;
	int r = Z_OK;
	if (inflateInit2(&z, 31) != Z_OK)
		return NULL;
	while (r == Z_OK && have < (size_t)64 << 20) {
		if (have == room) {
			uint8_t *more = realloc(b, room = room ? room * 2 : 65536);
			if (!more)
				break;
			b = more;
		}
		z.next_out = b + have, z.avail_out = (uInt)(room - have);
		r = inflate(&z, Z_NO_FLUSH), have = room - z.avail_out;
	}
	inflateEnd(&z);
	*out = have;
	return b;
}
static int plain_kind(const uint8_t *p, size_t n)   /* (1 an EMF, 2 a WMF with its place before it, 3 one without) */
{
	Rec r = {p, n};
	if (n >= 88 && r32(&r, 0) == 1 && r32(&r, 40) == 0x464d4520)
		return 1;
	if (n >= 40 && r32(&r, 0) == 0x9ac6cdd7)
		return 2;
	return n >= 18 && (r16(&r, 0) == 1 || r16(&r, 0) == 2) && r16(&r, 2) == 9 && (r16(&r, 4) == 0x300 || r16(&r, 4) == 0x100) ? 3 : 0;
}
const char *metafile_kind(const void *data, size_t n)
{
	const uint8_t *p = data;
	if (n > 18 && p[0] == 0x1f && p[1] == 0x8b) {   /* (only its start, to know) */
		uint8_t b[128];
		z_stream z = {.next_in = (Bytef *)(uintptr_t)p, .avail_in = (uInt)(n < 4096 ? n : 4096), .next_out = b, .avail_out = sizeof b};
		if (inflateInit2(&z, 31) != Z_OK)
			return NULL;
		inflate(&z, Z_SYNC_FLUSH), inflateEnd(&z);
		int k = plain_kind(b, sizeof b - z.avail_out);
		return k == 1 ? "emz" : k ? "wmz" : NULL;
	}
	int k = n > 18 ? plain_kind(p, n) : 0;
	return k == 1 ? "emf" : k ? "wmf" : NULL;
}

typedef struct { double l, t, w, h, inw, inh; } Extent;   /* (its place, in its own numbers; and in inches) */
static int extent(const Rec *r, int kind, Extent *e)
{
	*e = (Extent){0};
	if (kind == 1) {
		double pw = i32(r, 72), ph = i32(r, 76), mw = i32(r, 80), mh = i32(r, 84);   /* (the device it was made for: dots, millimetres) */
		double l = i32(r, 24), t = i32(r, 28), w = i32(r, 32) - l, h = i32(r, 36) - t;   /* (its frame: hundredths of a millimetre) */
		if (pw <= 0 || ph <= 0 || mw <= 0 || mh <= 0)
			return -1;
		if (w <= 0 || h <= 0)   /* (none: what it drew on) */
			l = i32(r, 8) * 100 * mw / pw, t = i32(r, 12) * 100 * mh / ph, w = (i32(r, 16) + 1) * 100 * mw / pw - l, h = (i32(r, 20) + 1) * 100 * mh / ph - t;
		*e = (Extent){l / 100 * pw / mw, t / 100 * ph / mh, w / 100 * pw / mw, h / 100 * ph / mh, w / 2540, h / 2540};
	} else if (kind == 2) {
		double per = r16(r, 14) ? r16(r, 14) : 1440;
		*e = (Extent){i16(r, 6), i16(r, 8), i16(r, 10) - i16(r, 6), i16(r, 12) - i16(r, 8), 0, 0};
		e->inw = fabs(e->w) / per, e->inh = fabs(e->h) / per;
	} else   /* (its first window is all there is to say; twentieths of a point, or it's as good as any) */
		for (size_t at = 18; at + 6 <= r->n && r32(r, at) >= 3 && (!e->w || !e->h); at += 2 * (size_t)r32(r, at)) {
			uint32_t what = r16(r, at + 4);
			if (what == 0x20b)
				e->t = i16(r, at + 6), e->l = i16(r, at + 8);
			if (what == 0x20c)
				e->h = i16(r, at + 6), e->w = i16(r, at + 8), e->inw = fabs(e->w) / 1440, e->inh = fabs(e->h) / 1440;
		}
	return e->w && e->h && e->inw > 0 && e->inh > 0 ? 0 : -1;
}

int metafile_size(const void *data, size_t n, int *w, int *h)
{
	size_t m = n;
	uint8_t *own = n > 18 && *(const uint8_t *)data == 0x1f ? unzipped(data, n, &m) : NULL;
	const uint8_t *p = own ? own : data;
	Rec r = {p, m};
	Extent e;
	int kind = plain_kind(p, m), bad = !kind || extent(&r, kind, &e) != 0;
	free(own);
	if (bad)
		return -1;
	*w = (int)fmin(fmax(e.inw * 96 + 0.5, 1), 16384), *h = (int)fmin(fmax(e.inh * 96 + 0.5, 1), 16384);
	return 0;
}

int metafile_read(const void *data, size_t n, Image *img)
{
	size_t m = n;
	uint8_t *own = n > 18 && *(const uint8_t *)data == 0x1f ? unzipped(data, n, &m) : NULL;
	const uint8_t *p = own ? own : data;
	Rec all = {p, m};
	Extent e;
	int kind = plain_kind(p, m);
	Play *P = NULL;
	memset(img, 0, sizeof *img);
	if (!kind || extent(&all, kind, &e) != 0 || !(P = calloc(1, sizeof *P)))
		goto out;
	double k = 192, longer = e.inw > e.inh ? e.inw : e.inh;
	k = longer * k > MOST ? MOST / longer : longer * k < 400 ? 400 / longer : k;   /* (a small one more finely: it may be shown larger) */
	img->w = (int)fmax(e.inw * k + 0.5, 1), img->h = (int)fmax(e.inh * k + 0.5, 1);
	if (!(img->px = calloc((size_t)img->w * (size_t)img->h, 4)))
		goto out;
	P->im = img, P->emf = kind == 1, P->dot = fmax(fmin(k / 96, 2), 1e-4);
	fresh(P);
	if (kind == 1) {
		P->perx = i32(&all, 72) / i32(&all, 80), P->pery = i32(&all, 76) / i32(&all, 84);
		P->page = (Mat){img->w / e.w, 0, 0, img->h / e.h, -e.l * img->w / e.w, -e.t * img->h / e.h};
		P->nobj = (int)r16(&all, 56) + 1;
		if (!(P->obj = calloc((size_t)P->nobj, sizeof *P->obj)))
			P->nobj = 0;
		for (size_t at = 0; at + 8 <= m && P->work < WORK;) {
			uint32_t what = r32(&all, at), size = r32(&all, at + 4);
			if (size < 8 || size > m - at || what == 14)
				break;
			Rec r = {p + at + 8, size - 8};
			if (at)
				emf_record(P, what, &r);
			at += size, P->work += 200;
		}
	} else {
		P->page = (Mat){1, 0, 0, 1, 0, 0};
		P->s.wx = e.l, P->s.wy = e.t, P->s.ww = e.w, P->s.wh = e.h, P->s.vw = img->w, P->s.vh = img->h;
		for (size_t at = kind == 2 ? 40 : 18; at + 6 <= m && P->work < WORK;) {
			size_t size = 2 * (size_t)r32(&all, at);
			uint32_t what = r16(&all, at + 4);
			if (size < 6 || size > m - at || !what)
				break;
			Rec r = {p + at + 6, size - 6};
			wmf_record(P, what, &r);
			at += size, P->work += 200;
		}
	}
out:;
	int drew = P && P->drew;
	if (P) {
		state_free(&P->s);
		while (P->nkept)
			state_free(&P->kept[--P->nkept]);
		for (int i = 0; i < P->nobj; i++)
			object_free(&P->obj[i]);
		for (int i = 0; i < P->nused; i++)
			if (P->used[i].face)
				FT_Done_Face(P->used[i].face);
		if (P->ft)
			FT_Done_FreeType(P->ft);
		free(P->obj), path_free(&P->path), path_free(&P->tmp), free(P);
	}
	free(own);
	if (drew)
		return 0;
	free(img->px), *img = (Image){0};
	return -1;
}
