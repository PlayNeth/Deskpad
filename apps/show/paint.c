/* Shapes painted (art.h): what fills them, their lines and pictures, on the screen or in a PDF. */
#include "art.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

extern const uint32_t *pic_pixels(Pic *p);

Paint paint_solid(uint32_t c) { return (Paint){.kind = PAINT_SOLID, .c = c}; }
RGB rgb_of(uint32_t c) { return c == AUTO_COLOR ? (RGB){0, 0, 0} : (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

/* ---------- paint ---------- */

/* the part of a polygon past a line: a*x + b*y >= c */
static int cut(const double *in, int n, double a, double b, double c, double *out)
{
	int k = 0;
	for (int i = 0; i < n; i++) {
		const double *p = &in[2 * i], *q = &in[2 * ((i + 1) % n)];
		double u = a * p[0] + b * p[1] - c, v = a * q[0] + b * q[1] - c;
		if (u >= 0)
			out[2 * k] = p[0], out[2 * k++ + 1] = p[1];
		if ((u >= 0) != (v >= 0)) {
			double t = u / (u - v);
			out[2 * k] = p[0] + (q[0] - p[0]) * t, out[2 * k++ + 1] = p[1] + (q[1] - p[1]) * t;
		}
	}
	return k;
}

static RGB between(const Paint *f, double t)
{
	int i = 0;
	t *= 100;
	while (i < f->nstop - 1 && f->stop[i + 1].at < t)
		i++;
	RGB a = rgb_of(f->stop[i].c), b = rgb_of(f->stop[i + 1 < f->nstop ? i + 1 : i].c);
	double d = i + 1 < f->nstop ? f->stop[i + 1].at - f->stop[i].at : 0, k = d > 0 ? (t - f->stop[i].at) / d : 0;
	k = k < 0 ? 0 : k > 1 ? 1 : k;
	return (RGB){(unsigned char)(a.r + (b.r - a.r) * k + 0.5), (unsigned char)(a.g + (b.g - a.g) * k + 0.5), (unsigned char)(a.b + (b.b - a.b) * k + 0.5)};
}

static int steps(const Paint *f)   /* (as many as its colours are apart) */
{
	int far = 0;
	for (int i = 0; i + 1 < f->nstop; i++) {
		RGB a = rgb_of(f->stop[i].c), b = rgb_of(f->stop[i + 1].c);
		int d = abs(a.r - b.r);
		d = abs(a.g - b.g) > d ? abs(a.g - b.g) : d, d = abs(a.b - b.b) > d ? abs(a.b - b.b) : d;
		far += d;
	}
	return far < 4 ? 4 : far > 96 ? 96 : far;
}

/* a polygon painted; w, h: the box its shade goes across, from x, y */
static void poly_paint(Paper *p, const double *xy, int n, const Paint *f, double x, double y, double w, double h)
{
	if (!f->kind || n < 3)
		return;
	if (f->clear)
		paper_alpha(p, 1 - f->clear / 100.0);
	if (f->kind == PAINT_SOLID || f->nstop < 1)
		paper_poly(p, xy, n, rgb_of(f->c));
	else if (f->kind == PAINT_SHADE) {
		double a = f->angle * M_PI / 180, c = cos(a), s = sin(a), far = fabs(w * c) + fabs(h * s), mid = (x + w / 2) * c + (y + h / 2) * s;
		int k = steps(f);
		if (!paper_on_screen(p)) {   /* (a PDF: its outline once, and bands across it) */
			double far2 = far / 2, L = w + h;
			paper_clip_poly(p, xy, n);
			for (int i = 0; i < k; i++) {
				double a0 = i ? mid - far2 + far * i / k : mid - far2 - 3 * L, a1 = mid + far2 + 3 * L;   /* (past its box: a callout's tail) */
				const double q[] = {c * a0 - s * L * 4, s * a0 + c * L * 4, c * a1 - s * L * 4, s * a1 + c * L * 4, c * a1 + s * L * 4, s * a1 - c * L * 4, c * a0 + s * L * 4, s * a0 - c * L * 4};
				paper_poly(p, q, 4, between(f, (i + 0.5) / k));
			}
			paper_unclip(p);
			if (f->clear)
				paper_alpha(p, 1);
			return;
		}
		double *out = malloc((size_t)(2 * n + 4) * 2 * sizeof *out);
		if (!out)
			abort();
		paper_poly(p, xy, n, between(f, 0.5 / k));
		for (int i = 1; i < k; i++) {   /* (each from where it begins to the end, over the last: no seams) */
			int m = cut(xy, n, c, s, mid - far / 2 + far * i / k, out);
			if (m < 3)
				continue;
			paper_poly(p, out, m, between(f, (i + 0.5) / k));
		}
		free(out);
	} else {
		int k = steps(f);
		double *out = malloc((size_t)n * 2 * sizeof *out), cx = x + w / 2, cy = y + h / 2;
		if (!out)
			abort();
		for (int i = 0; i < k; i++) {   /* (from its edges in: each a smaller one of it) */
			double t = 1 - (double)i / k;
			for (int j = 0; j < n; j++)
				out[2 * j] = cx + (xy[2 * j] - cx) * t, out[2 * j + 1] = cy + (xy[2 * j + 1] - cy) * t;
			paper_poly(p, out, n, between(f, 1 - (i + 0.5) / k));
		}
		free(out);
	}
	if (f->clear)
		paper_alpha(p, 1);
}

void paint_rect(Paper *p, Doc *d, const Paint *f, double x, double y, double w, double h)
{
	if (f->kind == PAINT_PIC && f->pic > 0 && f->pic <= d->npic) {
		Pic *im = &d->pic[f->pic - 1];
		const uint32_t *px = pic_pixels(im);
		if (px)
			paper_image(p, x, y, w, h, px, im->w, im->h);
		return;
	}
	if (f->kind == PAINT_SOLID && !f->clear) {
		paper_fill(p, x, y, w, h, rgb_of(f->c));
		return;
	}
	const double q[] = {x, y, x + w, y, x + w, y + h, x, y + h};
	poly_paint(p, q, 4, f, x, y, w, h);
}

/* ---------- a shape ---------- */

/* where a line ends: its tip, from b on toward e; how far back the line itself stops */
static double tip(Paper *p, int kind, const double *b, const double *e, double lw, RGB c)
{
	double dx = e[0] - b[0], dy = e[1] - b[1], len = hypot(dx, dy), s = fmax(lw * 3, 5);
	if (len < 1e-6)
		return 0;
	dx /= len, dy /= len;
	double bx = e[0] - dx * s, by = e[1] - dy * s, nx = -dy * s / 2, ny = dx * s / 2;
	if (kind == TIP_ARROW) {
		const double q[] = {e[0], e[1], bx + nx, by + ny, bx - nx, by - ny};
		paper_poly(p, q, 3, c);
		return s * 0.8;
	}
	if (kind == TIP_OPEN) {
		const double q[] = {bx + nx * 1.2, by + ny * 1.2, e[0], e[1], bx - nx * 1.2, by - ny * 1.2};
		paper_lines(p, q, 3, 0, lw, c);
		return lw / 2;
	}
	if (kind == TIP_ROUND) {
		double q[48];
		for (int i = 0; i < 24; i++)
			q[2 * i] = e[0] + cos(i * M_PI / 12) * s / 2, q[2 * i + 1] = e[1] + sin(i * M_PI / 12) * s / 2;
		paper_poly(p, q, 24, c);
		return 0;
	}
	const double q[] = {e[0] + dx * s / 2, e[1] + dy * s / 2, e[0] + nx, e[1] + ny, e[0] - dx * s / 2, e[1] - dy * s / 2, e[0] - nx, e[1] - ny};
	paper_poly(p, q, 4, c);
	return 0;
}

static void outline(Paper *p, const Shape *s, const Path *g, RGB c)
{
	double w = s->line_w > 0 ? s->line_w : 0.75;
	for (int i = 0; i < g->nsub; i++) {
		int from = g->sub[i].from, n = (i + 1 < g->nsub ? g->sub[i + 1].from : g->n) - from, closed = g->sub[i].closed != 0;
		if (n < 2)
			continue;
		double *q = malloc((size_t)n * 2 * sizeof *q);
		if (!q)
			abort();
		memcpy(q, g->xy + 2 * from, (size_t)n * 2 * sizeof *q);
		for (int e = 0; e < 2 && !closed && i == 0; e++) {
			int kind = e ? s->tip1 : s->tip0;
			double *a = e ? &q[2 * (n - 1)] : q, *b = e ? &q[2 * (n - 2)] : &q[2], len = hypot(a[0] - b[0], a[1] - b[1]);
			if (!kind)
				continue;
			double back = tip(p, kind, b, a, w, c);
			if (len > back)
				a[0] += (b[0] - a[0]) * back / len, a[1] += (b[1] - a[1]) * back / len;
		}
		if (!s->dash)
			paper_lines(p, q, n, closed, w, c);
		else
			for (int k = 0; k + 1 < n + closed; k++)
				paper_line(p, q[2 * k], q[2 * k + 1], q[2 * ((k + 1) % n)], q[2 * ((k + 1) % n) + 1], w, s->dash == 2 ? LINE_DOTTED : LINE_DASHED, c);
		free(q);
	}
}

/* its closed pieces filled, each with the holes that follow it */
static void inside(Paper *p, const Shape *s, const Path *g, const Paint *f, double dx, double dy)
{
	for (int i = 0; i < g->nsub; i++) {
		int k = i + 1;
		if (g->sub[i].closed != 1 && !(s->npath && !geom_open(s->geom)))
			continue;
		while (k < g->nsub && g->sub[k].closed == 2)
			k++;
		int from = g->sub[i].from, to = k < g->nsub ? g->sub[k].from : g->n, holes = k - i - 1, n = 0;
		double *q = malloc((size_t)(to - from + 2 * holes + 2) * 2 * sizeof *q);
		if (!q)
			abort();
		for (int j = i; j < k; j++) {
			int a = g->sub[j].from, z = j + 1 < g->nsub ? g->sub[j + 1].from : g->n;
			for (int m = a; m < z; m++)
				q[2 * n] = g->xy[2 * m] + dx, q[2 * n++ + 1] = g->xy[2 * m + 1] + dy;
			if (holes)   /* (closed, so that what goes from it to the hole and back is one line) */
				q[2 * n] = g->xy[2 * a] + dx, q[2 * n++ + 1] = g->xy[2 * a + 1] + dy;
			if (j > i)
				q[2 * n] = q[0], q[2 * n++ + 1] = q[1];
		}
		poly_paint(p, q, n, f, dx, dy, s->w, s->h);
		free(q);
		i = k - 1;
	}
}

/* the parts of a few that are lighter or darker than the rest: a cube's sides, a can's lid, a face's eyes */
static void faces(Paper *p, const Shape *s)
{
	int adj[8] = {0};
	if (!s->fill.kind || s->fill.clear || s->fill.kind == PAINT_PIC || s->npath)
		return;
	RGB c = rgb_of(s->fill.c), up = {(unsigned char)(c.r + (255 - c.r) / 4), (unsigned char)(c.g + (255 - c.g) / 4), (unsigned char)(c.b + (255 - c.b) / 4)}, down = {(unsigned char)(c.r * 3 / 4), (unsigned char)(c.g * 3 / 4), (unsigned char)(c.b * 3 / 4)};
	double w = s->w, h = s->h, q[100], fx = s->flipx ? -1 : 1, fy = s->flipy ? -1 : 1, ox = s->flipx ? w : 0, oy = s->flipy ? h : 0;
	geom_adj(s->geom, adj);
	double r = fmin(w, h) * (s->nadj ? s->adj[0] : adj[0]) / 100000;
	if (!strcmp(s->geom, "cube")) {
		const double a[] = {ox, oy + fy * r, ox + fx * r, oy, ox + fx * w, oy, ox + fx * (w - r), oy + fy * r}, b[] = {ox + fx * w, oy, ox + fx * w, oy + fy * (h - r), ox + fx * (w - r), oy + fy * h, ox + fx * (w - r), oy + fy * r};
		paper_poly(p, a, 4, up), paper_poly(p, b, 4, down);
	} else if (!strcmp(s->geom, "can")) {
		r = fmin(r, h) / 2;
		for (int i = 0; i < 48; i++)
			q[2 * i] = w / 2 + cos(i * M_PI / 24) * w / 2, q[2 * i + 1] = oy + fy * (r + sin(i * M_PI / 24) * r);
		paper_poly(p, q, 48, up);
	} else if (!strcmp(s->geom, "smileyFace"))
		for (int e = 0; e < 2; e++) {
			for (int i = 0; i < 24; i++)
				q[2 * i] = w * (e ? 0.65 : 0.35) + cos(i * M_PI / 12) * w * 0.045, q[2 * i + 1] = oy + fy * (h * 0.37 + sin(i * M_PI / 12) * h * 0.045);
			paper_poly(p, q, 24, down);
		}
}

/* a part of a picture, turned over, or cut to an outline: made once, and kept while it's drawn again and again */
static struct { const uint32_t *from; Shape as; uint32_t *px; int w, h; } made[8];
static int made_at;

void pictures_forget(void)
{
	for (int i = 0; i < 8; i++)
		free(made[i].px), made[i].px = NULL;
}

static const uint32_t *picture_made(const uint32_t *px, const Pic *im, const Shape *s, int cut_, int *w, int *h)
{
	int x0 = (int)(s->crop[0] * (float)im->w), y0 = (int)(s->crop[1] * (float)im->h), W = im->w - (int)(s->crop[2] * (float)im->w) - x0, H = im->h - (int)(s->crop[3] * (float)im->h) - y0;
	if (W < 1 || H < 1 || (long)W * H > 100000000)
		return NULL;
	*w = W, *h = H;
	Shape k;   /* (what it goes by) */
	memset(&k, 0, sizeof k), k.kind = SH_PIC, k.w = cut_ ? s->w : 1, k.h = cut_ ? s->h : 1;
	memcpy(k.crop, s->crop, sizeof k.crop), k.flipx = s->flipx, k.flipy = s->flipy, k.pic = s->kind == SH_PIC;
	if (cut_)
		strcpy(k.geom, s->geom), k.nadj = s->nadj, memcpy(k.adj, s->adj, sizeof k.adj);
	for (int i = 0; i < 8 && !s->npath; i++)
		if (made[i].px && made[i].from == px && !memcmp(&made[i].as, &k, sizeof k))
			return made[i].px;
	uint32_t *o = malloc((size_t)W * (size_t)H * 4);
	if (!o)
		return NULL;
	int overx = s->flipx && s->kind == SH_PIC, overy = s->flipy && s->kind == SH_PIC;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			int u = x0 + (overx ? W - 1 - x : x), v = y0 + (overy ? H - 1 - y : y);
			o[(size_t)y * (size_t)W + (size_t)x] = u >= 0 && v >= 0 && u < im->w && v < im->h ? px[(size_t)v * (size_t)im->w + (size_t)u] : 0;
		}
	if (cut_) {   /* (what's outside the outline: gone) */
		Path g = {0};
		geom_path(s, &g);
		for (int y = 0; y < H; y++) {
			double at = (y + 0.5) * s->h / H, xs[64];
			int nx = 0;
			for (int q = 0; q < g.nsub; q++) {
				int f = g.sub[q].from, n = (q + 1 < g.nsub ? g.sub[q + 1].from : g.n) - f;
				for (int i = 0; i < n && nx < 64 && (g.sub[q].closed || !q || s->npath); i++) {
					const double *a = &g.xy[2 * (f + i)], *b = &g.xy[2 * (f + (i + 1) % n)];
					if ((a[1] <= at) != (b[1] <= at))
						xs[nx++] = (a[0] + (at - a[1]) / (b[1] - a[1]) * (b[0] - a[0])) * W / s->w;
				}
			}
			for (int x = 0; x < W; x++) {
				int in = 0;
				for (int i = 0; i < nx; i++)
					in ^= xs[i] <= x + 0.5;
				if (!in)
					o[(size_t)y * (size_t)W + (size_t)x] = 0;
			}
		}
		free(g.xy);
	}
	made_at = (made_at + 1) % 8;
	long all = (long)W * H;
	for (int i = 0; i < 8; i++)   /* (few big ones, or many small) */
		if (made[i].px && (i == made_at || (all += (long)made[i].w * made[i].h) > 50000000))
			free(made[i].px), made[i].px = NULL;
	made[made_at].px = o, made[made_at].from = s->npath ? NULL : px, made[made_at].w = W, made[made_at].h = H;
	memcpy(&made[made_at].as, &k, sizeof k);
	return o;
}

static void picture(Paper *p, Doc *d, const Shape *s, int pic)   /* (one in its box; as the shape's outline has it) */
{
	Pic *im = pic > 0 && pic <= d->npic ? &d->pic[pic - 1] : NULL;
	const uint32_t *px = im ? pic_pixels(im) : NULL;
	int cut_ = s->npath || (*s->geom && strcmp(s->geom, "rect")), w, h;
	if (!px) {
		const double q[] = {0, 0, s->w, 0, s->w, s->h, 0, s->h};
		paper_lines(p, q, 4, 1, 0.75, rgb_of(0xa0a0a0)), paper_line(p, 0, 0, s->w, s->h, 0.75, LINE_SOLID, rgb_of(0xa0a0a0)), paper_line(p, s->w, 0, 0, s->h, 0.75, LINE_SOLID, rgb_of(0xa0a0a0));
		return;
	}
	w = im->w, h = im->h;
	if (cut_ || s->crop[0] != 0 || s->crop[1] != 0 || s->crop[2] != 0 || s->crop[3] != 0 || (s->kind == SH_PIC && (s->flipx || s->flipy)))
		px = picture_made(px, im, s, cut_, &w, &h);
	if (px)
		paper_image(p, 0, 0, s->w, s->h, px, w, h);
}

void shape_paint(Paper *p, Doc *d, const Shape *s)
{
	Path g = {0};
	geom_path(s, &g);
	if (s->shadow && (s->fill.kind || s->kind == SH_PIC)) {
		Paint k = {.kind = PAINT_SOLID, .c = 0, .clear = 65};
		inside(p, s, &g, &k, 3, 3);
	}
	if (s->kind == SH_PIC)
		picture(p, d, s, s->pic);
	else if (s->fill.kind == PAINT_PIC && !geom_open(s->geom))
		picture(p, d, s, s->fill.pic);
	else if (s->fill.kind && !geom_open(s->geom))
		inside(p, s, &g, &s->fill, 0, 0);
	faces(p, s);
	if (s->line != AUTO_COLOR)
		outline(p, s, &g, rgb_of(s->line));
	free(g.xy);
}
