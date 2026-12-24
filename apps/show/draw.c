/* A slide drawn (deck.h): what's behind it, its shapes, and the text in them; on the screen or in a PDF. */
#include "../../common/i18n.h"
#include "deck.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

extern const uint32_t *pic_pixels(Pic *p);

static RGB rgb(uint32_t c) { return c == AUTO_COLOR ? (RGB){0, 0, 0} : (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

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
	RGB a = rgb(f->stop[i].c), b = rgb(f->stop[i + 1 < f->nstop ? i + 1 : i].c);
	double d = i + 1 < f->nstop ? f->stop[i + 1].at - f->stop[i].at : 0, k = d > 0 ? (t - f->stop[i].at) / d : 0;
	k = k < 0 ? 0 : k > 1 ? 1 : k;
	return (RGB){(unsigned char)(a.r + (b.r - a.r) * k + 0.5), (unsigned char)(a.g + (b.g - a.g) * k + 0.5), (unsigned char)(a.b + (b.b - a.b) * k + 0.5)};
}

static int steps(const Paint *f)   /* (as many as its colours are apart) */
{
	int far = 0;
	for (int i = 0; i + 1 < f->nstop; i++) {
		RGB a = rgb(f->stop[i].c), b = rgb(f->stop[i + 1].c);
		int d = abs(a.r - b.r);
		d = abs(a.g - b.g) > d ? abs(a.g - b.g) : d, d = abs(a.b - b.b) > d ? abs(a.b - b.b) : d;
		far += d;
	}
	return far < 4 ? 4 : far > 96 ? 96 : far;
}

/* a polygon painted; w, h: the box its shade goes across, from x, y */
static void poly_paint(Paper *p, Deck *d, const double *xy, int n, const Paint *f, double x, double y, double w, double h)
{
	if (!f->kind || n < 3)
		return;
	if (f->clear)
		paper_alpha(p, 1 - f->clear / 100.0);
	if (f->kind == PAINT_SOLID || f->nstop < 1)
		paper_poly(p, xy, n, rgb(f->c));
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
	(void)d;
	if (f->clear)
		paper_alpha(p, 1);
}

void paint_rect(Paper *p, Deck *d, const Paint *f, double x, double y, double w, double h)
{
	if (f->kind == PAINT_PIC && f->pic > 0 && f->pic <= d->pool->npic) {
		Pic *im = &d->pool->pic[f->pic - 1];
		const uint32_t *px = pic_pixels(im);
		if (px)
			paper_image(p, x, y, w, h, px, im->w, im->h);
		return;
	}
	if (f->kind == PAINT_SOLID && !f->clear) {
		paper_fill(p, x, y, w, h, rgb(f->c));
		return;
	}
	const double q[] = {x, y, x + w, y, x + w, y + h, x, y + h};
	poly_paint(p, d, q, 4, f, x, y, w, h);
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
static void inside(Paper *p, Deck *d, const Shape *s, const Path *g, const Paint *f, double dx, double dy)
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
		poly_paint(p, d, q, n, f, dx, dy, s->w, s->h);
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
	RGB c = rgb(s->fill.c), up = {(unsigned char)(c.r + (255 - c.r) / 4), (unsigned char)(c.g + (255 - c.g) / 4), (unsigned char)(c.b + (255 - c.b) / 4)}, down = {(unsigned char)(c.r * 3 / 4), (unsigned char)(c.g * 3 / 4), (unsigned char)(c.b * 3 / 4)};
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
	Shape k = shape_new(SH_PIC, 0, 0, cut_ ? s->w : 1, cut_ ? s->h : 1);   /* (what it goes by) */
	memcpy(k.crop, s->crop, sizeof k.crop), k.flipx = s->flipx, k.flipy = s->flipy, k.pic = s->kind == SH_PIC;
	if (cut_)
		memset(k.geom, 0, sizeof k.geom), strcpy(k.geom, s->geom), k.nadj = s->nadj, memcpy(k.adj, s->adj, sizeof k.adj);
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

static void picture(Paper *p, Deck *d, const Shape *s, int pic)   /* (one in its box; as the shape's outline has it) */
{
	Pic *im = pic > 0 && pic <= d->pool->npic ? &d->pool->pic[pic - 1] : NULL;
	const uint32_t *px = im ? pic_pixels(im) : NULL;
	int cut_ = s->npath || (*s->geom && strcmp(s->geom, "rect")), w, h;
	if (!px) {
		const double q[] = {0, 0, s->w, 0, s->w, s->h, 0, s->h};
		paper_lines(p, q, 4, 1, 0.75, rgb(0xa0a0a0)), paper_line(p, 0, 0, s->w, s->h, 0.75, LINE_SOLID, rgb(0xa0a0a0)), paper_line(p, s->w, 0, 0, s->h, 0.75, LINE_SOLID, rgb(0xa0a0a0));
		return;
	}
	w = im->w, h = im->h;
	if (cut_ || s->crop[0] != 0 || s->crop[1] != 0 || s->crop[2] != 0 || s->crop[3] != 0 || (s->kind == SH_PIC && (s->flipx || s->flipy)))
		px = picture_made(px, im, s, cut_, &w, &h);
	if (px)
		paper_image(p, 0, 0, s->w, s->h, px, w, h);
}

/* ---------- text ---------- */

static void lines_push(TextLay *t, TextLine l)
{
	if (t->n == t->cap && !(t->l = realloc(t->l, (size_t)(t->cap = t->cap ? t->cap * 2 : 32) * sizeof *t->l)))
		abort();
	t->l[t->n++] = l;
}

/* paragraphs a to z in a column: how tall they are */
static double column(Deck *d, const Shape *s, int a, int z, double x, double y, double w, int page, TextLay *t)
{
	double from = y;
	label_begin();
	for (int i = a; i < z; i++) {
		Para *p = &s->text.p[i];
		char label[32];
		label_next(d->pool, &d->pool->set[p->set], label, sizeof label);
		const Laid *l = lay_alone(d->pool, p, (float)w, page, p->n ? label : "");
		y += i > a ? lay_gap(d->pool, &s->text.p[i - 1], p) : 0;
		for (int k = 0; k < l->nline; k++) {
			if (t)
				lines_push(t, (TextLine){i, k, (float)x, (float)y});
			y += l->line[k].h;
		}
	}
	return y - from;
}

static int side_of(const Set *s)   /* (which edge: at the left A_START) */
{
	return !s->rtl ? s->align : s->align == A_END ? A_START : s->align == A_CENTER ? A_CENTER : A_END;
}

static int shut(const Deck *d, const Shape *s)   /* (all its paragraphs' side, for text that isn't wrapped) */
{
	return s->text.n ? side_of(&d->pool->set[s->text.p[0].set]) : A_START;
}

static int fitted(const Shape *s, double w, double room)   /* (nothing's changed since: each paragraph has its lines still) */
{
	if (s->fits.k <= 0 || s->fits.n != s->text.n || fabs(s->fits.w - w) > 0.01 || fabs(s->fits.room - room) > 0.01)
		return 0;
	for (int i = 0; i < s->text.n; i++) {
		const Laid *l = s->text.p[i].laid;
		if (!l || fabs(l->width - w / s->fits.k) > 0.02)
			return 0;
	}
	return 1;
}

void text_lay(Deck *d, const Shape *s, int page, TextLay *t)
{
	double r[4];
	t->n = 0, t->k = 1, t->h = 0;
	if (s->table) {
		double *row = malloc((size_t)s->table->rows * sizeof *row), q[4];
		if (!row)
			abort();
		table_heights(d, s, page, row);
		for (int i = 0; i < s->text.n;) {
			int k = i, r0 = s->text.p[i].row, c = s->text.p[i].col;
			while (k < s->text.n && s->text.p[k].row == r0 && s->text.p[k].col == c)
				k++;
			if (r0 < s->table->rows && c < s->table->cols) {
				cell_rect(s, row, r0, c, q);
				double pad = s->table->pad / 20.0, w = fmax(q[2] - 2 * pad, 6), h = column(d, s, i, k, 0, 0, w, page, NULL), y = q[1] + 3.6;
				int v = cell_of(s->table, r0, c)->valign;
				y += v ? (q[3] - 7.2 - h) / (v == 1 ? 2 : 1) : 0;
				column(d, s, i, k, q[0] + pad, y, w, page, t);
			}
			i = k;
		}
		free(row);
		t->x = t->y = 0, t->w = s->w, t->h = s->h;
		return;
	}
	geom_text(s, r);
	double w = fmax(r[2] - s->in[0] - s->in[2], 6), room = r[3] - s->in[1] - s->in[3], h, x = r[0] + s->in[0];
	if (!s->wrap) {   /* (as wide as its longest line) */
		double most = 6;
		for (int i = 0; i < s->text.n; i++) {
			const Laid *l = lay_alone(d->pool, &s->text.p[i], 20000, page, "");
			const Set *st = &d->pool->set[s->text.p[i].set];
			for (int k = 0; k < l->nline; k++)
				most = fmax(most, l->line[k].w + (float)(st->left + (st->first > 0 ? st->first : 0)) / 20);
		}
		most += 1;
		int a = shut(d, s);
		x += a == A_CENTER ? (w - most) / 2 : a == A_END ? w - most : 0;
		w = most;
	}
	if (s->fit == FIT_SHRINK && fitted(s, w, room))   /* (as it was found last time: finding it lays it all out again and again) */
		t->k = s->fits.k;
	else {
		h = column(d, s, 0, s->text.n, 0, 0, w, page, NULL);
		if (s->fit == FIT_SHRINK && h > room + 1 && room > 4)   /* (smaller, a step at a time, till it goes in) */
			while (t->k > 0.26 && h * t->k > room + 1)
				t->k -= 0.04, h = column(d, s, 0, s->text.n, 0, 0, w / t->k, page, NULL);
	}
	h = column(d, s, 0, s->text.n, 0, 0, w / t->k, page, t);
	if (s->fit == FIT_SHRINK)   /* (kept with it, as its paragraphs' lines are) */
		((Shape *)s)->fits.w = (float)w, ((Shape *)s)->fits.room = (float)room, ((Shape *)s)->fits.k = (float)t->k, ((Shape *)s)->fits.n = s->text.n;
	t->x = x, t->y = r[1] + s->in[1] + (s->valign ? (room - h * t->k) / (s->valign == 1 ? 2 : 1) : 0);
	t->w = w / t->k, t->h = h;
}

double table_heights(Deck *d, const Shape *s, int page, double *row)
{
	const Table *t = s->table;
	double sum = 0;
	for (int r = 0; r < t->rows; r++)
		row[r] = fmax(t->height[r] / 20.0, 8);
	for (int i = 0; i < s->text.n;) {
		int k = i, r = s->text.p[i].row, c = s->text.p[i].col;
		while (k < s->text.n && s->text.p[k].row == r && s->text.p[k].col == c)
			k++;
		if (r < t->rows && c < t->cols) {
			const CellLook *l = cell_of(t, r, c);
			double w = 0, h, had = 0;
			for (int q = c; q < c + l->across && q < t->cols; q++)
				w += t->width[q];
			h = column(d, s, i, k, 0, 0, fmax(w / 20 - 2 * t->pad / 20.0, 6), page, NULL) + 7.2;
			int last = r + l->down > t->rows ? t->rows - 1 : r + (l->down ? l->down : 1) - 1;
			for (int q = r; q <= last; q++)
				had += row[q];
			if (h > had)
				row[last] += h - had;
		}
		i = k;
	}
	for (int r = 0; r < t->rows; r++)
		sum += row[r];
	return sum;
}

void cell_rect(const Shape *s, const double *row, int r, int c, double q[4])
{
	const Table *t = s->table;
	const CellLook *l = cell_of(t, r, c);
	memset(q, 0, 4 * sizeof *q);
	for (int i = 0; i < c; i++)
		q[0] += t->width[i] / 20.0;
	for (int i = 0; i < r; i++)
		q[1] += row[i];
	for (int i = c; i < c + (l->across ? l->across : 1) && i < t->cols; i++)
		q[2] += t->width[i] / 20.0;
	for (int i = r; i < r + (l->down ? l->down : 1) && i < t->rows; i++)
		q[3] += row[i];
}

void shape_settle(Deck *d, Shape *s)
{
	if (s->table) {
		double *row = malloc((size_t)s->table->rows * sizeof *row), w = 0;
		if (!row)
			abort();
		s->h = table_heights(d, s, 0, row);
		for (int c = 0; c < s->table->cols; c++)
			w += s->table->width[c] / 20.0;
		s->w = w;
		free(row);
		return;
	}
	if (s->fit != FIT_GROW || s->kind != SH_SHAPE)
		return;
	static TextLay t;
	double r[4];
	text_lay(d, s, 0, &t), geom_text(s, r);
	double need = t.h + s->in[1] + s->in[3] + (s->h - r[3]);
	if (!s->wrap) {
		double w = t.w + s->in[0] + s->in[2] + (s->w - r[2]);
		int a = shut(d, s);
		s->x += a == A_CENTER ? (s->w - w) / 2 : a == A_END ? s->w - w : 0, s->w = w;
	}
	s->h = fmax(need, 8);
}

static void prompt(Paper *p, Deck *d, const Shape *s)   /* (what an empty one's for) */
{
	static const char *const say[] = {"", N_("Click to add a title"), N_("Click to add a subtitle"), N_("Click to add text")};
	const double q[] = {0, 0, s->w, 0, s->w, s->h, 0, s->h};
	RGB c = {140, 140, 140};
	if (s->hold > HOLD_BODY || !s->hold)
		return;
	for (int i = 0; i < 4; i++)
		paper_line(p, q[2 * i], q[2 * i + 1], q[2 * ((i + 1) % 4)], q[2 * ((i + 1) % 4) + 1], 0.75, LINE_DASHED, c);
	const Look *l = &d->pool->look[s->text.p[0].look];
	const Set *st = &d->pool->set[s->text.p[0].set];
	Face *f = face_of(l->font, l->flags & L_BOLD, l->flags & L_ITALIC);
	const char *t = _(say[s->hold]);
	double size = l->size / 2.0, w = face_width(f, size, t, -1 + (int)strlen(t) + 1), room = s->w - s->in[0] - s->in[2], h = face_height(f, size);
	if (w > room)
		size *= room / w, w = room, h = face_height(f, size);
	int side = side_of(st);
	double x = side == A_CENTER ? (s->w - w) / 2 : side == A_END ? s->w - s->in[2] - w : s->in[0] + (st->list ? st->left / 20.0 : 0);
	double y = s->valign == 1 ? (s->h - h) / 2 : s->valign ? s->h - s->in[3] - h : s->in[1];
	paper_text(p, f, size, x, y + face_ascent(f, size), c, t, (int)strlen(t));
}

static void table_draw(Paper *p, Deck *d, const Shape *s, int page)
{
	const Table *t = s->table;
	double *row = malloc((size_t)t->rows * sizeof *row), q[4];
	if (!row)
		abort();
	table_heights(d, s, page, row);
	for (int pass = 0; pass < 2; pass++)
		for (int r = 0; r < t->rows; r++)
			for (int c = 0; c < t->cols; c++) {
				const CellLook *l = cell_of(t, r, c);
				if (l->gone)
					continue;
				cell_rect(s, row, r, c, q);
				if (!pass && l->fill != AUTO_COLOR)
					paper_fill(p, q[0], q[1], q[2], q[3], rgb(l->fill));
				if (pass && t->line) {
					double w = t->line / 8.0, x1 = q[0] + q[2], y1 = q[1] + q[3];
					RGB k = rgb(t->color);
					paper_line(p, q[0], q[1], x1, q[1], w, LINE_SOLID, k), paper_line(p, q[0], y1, x1, y1, w, LINE_SOLID, k), paper_line(p, q[0], q[1], q[0], y1, w, LINE_SOLID, k), paper_line(p, x1, q[1], x1, y1, w, LINE_SOLID, k);
				}
			}
	free(row);
}

void shape_draw(Paper *p, Deck *d, const Shape *s, int page, int how)
{
	static TextLay t;
	Path g = {0};
	paper_push(p, s->x, s->y, 1, s->turn, s->w, s->h);
	if (s->kind == SH_TABLE && s->table)
		table_draw(p, d, s, page);
	else if (s->chart)
		plot_draw(p, &s->chart->plot, 0, 0, s->w, s->h, 1);
	else {
		geom_path(s, &g);
		if (s->shadow && (s->fill.kind || s->kind == SH_PIC)) {
			Paint k = {.kind = PAINT_SOLID, .c = 0, .clear = 65};
			inside(p, d, s, &g, &k, 3, 3);
		}
		if (s->kind == SH_PIC)
			picture(p, d, s, s->pic);
		else if (s->fill.kind == PAINT_PIC && !geom_open(s->geom))
			picture(p, d, s, s->fill.pic);
		else if (s->fill.kind && !geom_open(s->geom))
			inside(p, d, s, &g, &s->fill, 0, 0);
		faces(p, s);
		if (s->line != AUTO_COLOR)
			outline(p, s, &g, rgb(s->line));
		free(g.xy);
	}
	if (s->text.n && shape_blank(s) && !s->table) {
		if (how & DRAW_EDIT)
			prompt(p, d, s);
	} else if (s->text.n) {
		text_lay(d, s, page, &t);
		paper_push(p, t.x, t.y, t.k, 0, 0, 0);
		for (int i = 0; i < t.n; i++) {
			Para *q = &s->text.p[t.l[i].p];
			lay_line_draw(p, d->pool, q, q->laid, t.l[i].line, t.l[i].x, t.l[i].y, page, 0);
		}
		paper_pop(p);
	}
	paper_pop(p);
	if (s->link && !paper_on_screen(p))
		paper_link(p, s->x, s->y, s->w, s->h, d->pool->word[s->link]);
}

void slide_draw(Paper *p, Deck *d, const Slide *s, int page, int how)
{
	const Design *g = s->design < d->ndesign ? &d->design[s->design] : NULL;
	lay.pages = d->n;
	Paint white = paint_solid(0xffffff);
	paint_rect(p, d, s->back.kind ? &s->back : g && g->back.kind ? &g->back : &white, 0, 0, d->w, d->h);
	for (int i = 0; g && i < g->n && !s->plain; i++)
		shape_draw(p, d, &g->s[i], page, 0);
	for (int i = 0; i < s->n; i++)
		shape_draw(p, d, &s->s[i], page, how);
}
