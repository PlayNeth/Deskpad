/* Charts drawn: on the cells, in a box's sample, and on paper, all the same way. */
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { POINTS = 4000, SERIES = 64 };
static const RGB INK = {50, 50, 50}, RULE = {214, 214, 214}, AXIS = {120, 120, 120}, WHITE = {255, 255, 255};

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

/* ---------- what it shows ---------- */

typedef struct { double *v; char **cat; double *x; int n, m; const char *fmt, *xfmt; double lo, hi, xlo, xhi; } Data;   /* (v: m series of n points; NAN: none) */

static int place_n(const Place *p)
{
	return p->slot < 0 || p->slot >= book->nslot || !book->tab[p->slot] ? 0 : (p->q.r1 - p->q.r0 + 1) * (p->q.c1 - p->q.c0 + 1);
}

/* the i-th of its cells, those of hidden rows left out (their places aren't) */
static Cell place_cell(const Place *p, int i, int *hidden)
{
	int w = p->q.c1 - p->q.c0 + 1, r = p->q.r0 + i / w;
	*hidden = row_hidden(book->tab[p->slot], r) != 0;
	return book_get(book, GC(p->slot, p->q.c0 + i % w), r);
}

void series_name(const Series *s, int i, char *out, size_t n)
{
	int hid;
	*out = 0;
	if (place_n(&s->name)) {
		Cell k = place_cell(&s->name, 0, &hid);
		fmt_value(book, k.v, book->fmt[book->style[k.st].fmt], out, n, NULL);
	} else if (s->text)
		snprintf(out, n, "%s", s->text);
	if (!*out)
		snprintf(out, n, _("Series %d"), i + 1);
}

static void data_free(Data *d)
{
	for (int i = 0; d->cat && i < d->n; i++)
		free(d->cat[i]);
	free(d->v), free(d->cat), free(d->x);
}

/* which of so many points are drawn, when there are more than can be told apart: of each few together, the lowest and the highest */
static int picked(const Chart *c, int m, int all, int *at)
{
	int step = c->kind == CH_PIE || c->kind == CH_RING || all <= POINTS ? 1 : (all + POINTS / 2 - 1) / (POINTS / 2), n = 0;
	for (int j = 0; j < all; j += step) {
		int lo = j, hi = j, hid;
		double l = INFINITY, h = -INFINITY;
		for (int z = j; step > 1 && z < all && z < j + step; z++)
			for (int i = 0; i < m; i++) {
				Val v = z < place_n(&c->s[i].vals) ? place_cell(&c->s[i].vals, z, &hid).v : (Val){0};
				if (v.t != T_NUM || hid)
					continue;
				if (v.d < l) l = v.d, lo = z;
				if (v.d > h) h = v.d, hi = z;
			}
		at[n++] = lo < hi ? lo : hi;
		if (lo != hi)
			at[n++] = lo < hi ? hi : lo;
	}
	return n;
}

static Data data_of(const Chart *c)
{
	Data d = {.lo = INFINITY, .hi = -INFINITY, .xlo = INFINITY, .xhi = -INFINITY, .fmt = "", .xfmt = ""};
	int all = 0;
	d.m = c->n > SERIES ? SERIES : c->n;
	for (int i = 0; i < d.m; i++) {
		int n = place_n(&c->s[i].vals);
		all = n > all ? n : all;
	}
	int *at = malloc(((size_t)all + 1) * sizeof *at);
	if (!at)
		abort();
	int points = picked(c, d.m, all, at);
	d.v = malloc(((size_t)points * (size_t)d.m + 1) * sizeof *d.v), d.x = malloc(((size_t)points * (size_t)d.m + 1) * sizeof *d.x), d.cat = calloc((size_t)points + 1, sizeof *d.cat);
	if (!d.v || !d.x || !d.cat)
		abort();
	const Place *cp = NULL;
	for (int i = 0; i < d.m && !cp; i++)
		cp = place_n(&c->s[i].cats) ? &c->s[i].cats : NULL;
	int fmt_known = 0;
	for (int p = 0; p < points; p++) {
		int hid = 0, gone = 0, j = at[p];
		for (int i = 0; i < d.m; i++) {
			const Series *s = &c->s[i];
			double v = NAN, x = points < all ? j + 1 : d.n + 1;
			if (j < place_n(&s->vals)) {
				Cell k = place_cell(&s->vals, j, &hid);
				gone |= hid;
				v = k.v.t == T_NUM ? k.v.d : NAN;
				if (k.v.t == T_NUM && !fmt_known)
					d.fmt = book->fmt[book->style[k.st].fmt], fmt_known = 1;
			}
			if (c->kind == CH_SCATTER && j < place_n(&s->cats)) {
				Cell k = place_cell(&s->cats, j, &hid);
				x = k.v.t == T_NUM ? k.v.d : x;
				if (!i && !j)
					d.xfmt = book->fmt[book->style[k.st].fmt];
			}
			d.v[d.n * d.m + i] = v, d.x[d.n * d.m + i] = x;
		}
		if (gone)
			continue;
		char b[256] = "";
		if (cp && j < place_n(cp)) {
			Cell k = place_cell(cp, j, &hid);
			fmt_value(book, k.v, book->fmt[book->style[k.st].fmt], b, sizeof b, NULL);
		} else if (!cp)
			snprintf(b, sizeof b, "%d", j + 1);
		d.cat[d.n++] = strdup(b);
	}
	free(at);
	for (int j = 0; j < d.n; j++) {
		double up = 0, down = 0;
		for (int i = 0; i < d.m; i++) {
			double v = d.v[j * d.m + i], x = d.x[j * d.m + i];
			if (isnan(v))
				continue;
			if (c->stack && c->kind <= CH_AREA)
				*(v < 0 ? &down : &up) += v;
			else
				d.lo = fmin(d.lo, v), d.hi = fmax(d.hi, v);
			d.xlo = fmin(d.xlo, x), d.xhi = fmax(d.xhi, x);
		}
		if (c->stack && c->kind <= CH_AREA)
			d.lo = fmin(d.lo, down), d.hi = fmax(d.hi, up);
	}
	if (c->stack == CH_FULL && c->kind <= CH_AREA) {
		for (int j = 0; j < d.n; j++) {
			double t = 0;
			for (int i = 0; i < d.m; i++)
				t += isnan(d.v[j * d.m + i]) ? 0 : fabs(d.v[j * d.m + i]);
			for (int i = 0; i < d.m; i++)
				d.v[j * d.m + i] /= t > 0 ? t : 1;
		}
		d.lo = d.lo < 0 ? -1 : 0, d.hi = d.hi > 0 ? 1 : 0, d.fmt = "0%";
	}
	return d;
}

/* ---------- axes ---------- */

typedef struct { double lo, hi, step; } Axis;

static Axis axis_of(double lo, double hi, int most, int zero)
{
	if (!(hi >= lo))
		return (Axis){0, 1, 0.2};
	if (zero || (lo > 0 && lo < hi * 5 / 6) || (hi < 0 && hi > lo * 5 / 6))
		lo = fmin(lo, 0), hi = fmax(hi, 0);
	if (hi - lo < 1e-300)
		lo -= lo != 0 ? fabs(lo) / 2 : 0, hi += hi != 0 ? fabs(hi) / 2 : 1;
	double raw = (hi - lo) / (most < 2 ? 2 : most), mag = pow(10, floor(log10(raw))), f = raw / mag, step = (f <= 1 ? 1 : f <= 2 ? 2 : f <= 2.5 ? 2.5 : f <= 5 ? 5 : 10) * mag;
	step = fmax(step, fmax(fabs(lo), fabs(hi)) * 1e-14);   /* (nearer than numbers that large can be told apart) */
	Axis a = {floor(lo / step + 1e-9) * step, ceil(hi / step - 1e-9) * step, step};
	if (a.hi - hi < step * 0.02 && hi > 0 && hi != 1)   /* (a little room over the highest) */
		a.hi += step;
	return a;
}

static int tick_text(double v, double step, const char *fmt, char *out, size_t n)
{
	v = fabs(v) < step * 1e-9 ? 0 : v;
	if (*fmt && !strchr(fmt, '@'))
		return fmt_value(book, val_num(v), fmt, out, n, NULL);
	return fmt_general(v, out, n, loc_dec(), 10);
}

/* ---------- drawing ---------- */

typedef struct { Paper *p; Face *f, *b; double k, size; } Pen;   /* (k: the scale of all that isn't the chart's own size) */

static void text(const Pen *q, Face *f, double size, double x, double y, int al, RGB c, const char *s)   /* (al: 0 from x, 1 round it, 2 to it) */
{
	double w = al ? face_width(f, size, s, -1) : 0;
	paper_text(q->p, f, size, x - w * al / 2, y, c, s, -1);
}

static void cut(Face *f, double size, char *s, double w)   /* ("...": as much as there's room for) */
{
	size_t n = strlen(s);
	if (face_width(f, size, s, -1) <= w)
		return;
	while (n > 0) {
		while (n > 0 && ((unsigned char)s[--n] & 0xc0) == 0x80)
			;
		strcpy(s + n, "\xe2\x80\xa6");
		if (face_width(f, size, s, -1) <= w)
			return;
		s[n] = 0;
	}
}

static void dot(const Pen *q, double x, double y, double r, RGB c)
{
	double v[32];
	for (int i = 0; i < 16; i++)
		v[2 * i] = x + r * cos(i * M_PI / 8), v[2 * i + 1] = y + r * sin(i * M_PI / 8);
	paper_poly(q->p, v, 16, c);
}

static void slice(const Pen *q, double x, double y, double r, double in, double a, double z, RGB c)
{
	double v[4 * 130];
	int n = 0, steps = (int)((z - a) / (M_PI * 2) * 120) + 2;
	for (int i = 0; i <= steps; i++) {
		double t = a + (z - a) * i / steps;
		v[n++] = x + r * sin(t), v[n++] = y - r * cos(t);
	}
	if (in > 0)
		for (int i = steps; i >= 0; i--) {
			double t = a + (z - a) * i / steps;
			v[n++] = x + in * sin(t), v[n++] = y - in * cos(t);
		}
	else if (z - a < M_PI * 2 - 1e-6)
		v[n++] = x, v[n++] = y;
	paper_poly(q->p, v, n / 2, c);
	if (z - a < M_PI * 2 - 1e-6)
		paper_lines(q->p, v, n / 2, 1, 1 * q->k, WHITE);
}

static void pie(const Pen *q, const Chart *c, const Data *d, double x, double y, double w, double h)
{
	double sum = 0, at = 0, z = 0, r = fmin(w, h) / 2 - 2 * q->k, cx = x + w / 2, cy = y + h / 2, in = c->kind == CH_RING ? r * 0.55 : 0;
	if (r < 3 || !d->m)
		return;
	for (int j = 0; j < d->n; j++)
		sum += d->v[j * d->m] > 0 ? d->v[j * d->m] : 0;
	for (int j = 0; j < d->n && sum > 0; j++) {
		double v = d->v[j * d->m] > 0 ? d->v[j * d->m] : 0;
		z += v / sum * M_PI * 2;
		if (v <= 0 || (z - at < 0.004 && j + 1 < d->n))   /* (too thin to be seen: with the next) */
			continue;
		slice(q, cx, cy, r, in, at, z, rgb(chart_color(NULL, j)));
		at = z;
	}
	at = 0;
	for (int j = 0; j < d->n && sum > 0 && c->labels; j++) {
		double v = d->v[j * d->m] > 0 ? d->v[j * d->m] : 0, z = at + v / sum * M_PI * 2, m = (at + z) / 2, rr = in > 0 ? (r + in) / 2 : r * 0.68;
		char b[40];
		if (v / sum >= 0.03) {
			snprintf(b, sizeof b, "%.0f%%", v / sum * 100);
			text(q, q->b, q->size, cx + rr * sin(m), cy - rr * cos(m) + q->size * 0.35, 1, WHITE, b);
		}
		at = z;
	}
}

static double value_at(const Axis *a, double v, double from, double len) { return from + (v - a->lo) / (a->hi - a->lo) * len; }

static void plotted(const Pen *q, const Chart *c, const Data *d, double x, double y, double w, double h)
{
	Paper *p = q->p;
	int bars = c->kind == CH_BAR, xy = c->kind == CH_SCATTER, room = (int)((bars ? w / 60 : h / 26) / q->k);
	double size = q->size, lh = face_height(q->f, size), pad = 4 * q->k, x1 = x + w, y1 = y + h;
	char b[300];
	if (c->yname && *c->yname) {
		double tw = face_width(q->b, size, c->yname, -1);
		if (bars)
			text(q, q->b, size, (x + x1) / 2, y1 - lh * 0.25, 1, INK, c->yname), y1 -= lh * 1.3;
		else
			paper_turned(p, q->b, size, x + size, (y + y1) / 2 + tw / 2, INK, c->yname, -1), x += lh * 1.3;
	}
	if (c->xname && *c->xname) {
		double tw = face_width(q->b, size, c->xname, -1);
		if (bars)
			paper_turned(p, q->b, size, x + size, (y + y1) / 2 + tw / 2, INK, c->xname, -1), x += lh * 1.3;
		else
			text(q, q->b, size, (x + x1) / 2, y1 - lh * 0.25, 1, INK, c->xname), y1 -= lh * 1.3;
	}
	Axis a = axis_of(d->lo, d->hi, room < 2 ? 2 : room > 10 ? 10 : room, c->kind != CH_LINE && !xy), ax = {0};
	if (c->stack == CH_FULL && c->kind <= CH_AREA)
		a = (Axis){d->lo, d->hi > d->lo ? d->hi : 1, 0.2};
	/* the values' room, and the names' */
	double vw = 0, nw = 0;
	for (double v = a.lo; v <= a.hi + a.step / 2; v += a.step)
		tick_text(v, a.step, d->fmt, b, sizeof b), vw = fmax(vw, face_width(q->f, size, b, -1));
	for (int j = 0; j < d->n; j++)
		nw = fmax(nw, face_width(q->f, size, d->cat[j], -1));
	if (bars) {
		nw = fmin(nw, (x1 - x) * 0.35);
		x += nw + pad, y1 -= lh + pad, x1 -= vw / 2;
	} else
		x += vw + pad, y += lh / 2, x1 -= xy ? vw / 2 : 0;
	int turned = 0, every = 1;
	if (xy) {
		ax = axis_of(d->xlo, d->xhi, (int)((x1 - x) / 60 / q->k) < 2 ? 2 : (int)((x1 - x) / 60 / q->k) > 10 ? 10 : (int)((x1 - x) / 60 / q->k), 0);
		y1 -= lh + pad;
	} else if (!bars && d->n) {
		double each = (x1 - x) / d->n;
		if (nw + 4 * q->k > each) {   /* (no room for them side by side: turned, and some left out) */
			turned = nw > each * 1.8 || each < lh * 2;
			double need = turned ? lh * 1.05 : nw + 6 * q->k;
			every = (int)ceil(need / each);
			nw = turned ? fmin(nw, (y1 - y) * 0.35) : nw;
		}
		y1 -= (turned ? nw : lh) + pad;
	}
	double W = x1 - x, H = y1 - y;
	if (W < 8 * q->k || H < 8 * q->k)
		return;
	/* the lines across and the values */
	for (double v = a.lo; v <= a.hi + a.step / 2; v += a.step) {
		double t = value_at(&a, v, bars ? x : y1, bars ? W : -H);
		if (c->grid)
			bars ? paper_line(p, t, y, t, y1, 0.6 * q->k, LINE_SOLID, RULE) : paper_line(p, x, t, x1, t, 0.6 * q->k, LINE_SOLID, RULE);
		tick_text(v, a.step, d->fmt, b, sizeof b);
		bars ? text(q, q->f, size, t, y1 + pad + face_ascent(q->f, size), 1, INK, b) : text(q, q->f, size, x - pad, t + size * 0.35, 2, INK, b);
	}
	for (double v = ax.lo; xy && v <= ax.hi + ax.step / 2; v += ax.step) {
		double t = value_at(&ax, v, x, W);
		if (c->grid)
			paper_line(p, t, y, t, y1, 0.6 * q->k, LINE_SOLID, RULE);
		tick_text(v, ax.step, d->xfmt, b, sizeof b);
		text(q, q->f, size, t, y1 + pad + face_ascent(q->f, size), 1, INK, b);
	}
	double zero = value_at(&a, a.lo > 0 ? a.lo : a.hi < 0 ? a.hi : 0, bars ? x : y1, bars ? W : -H), each = (bars ? H : W) / (d->n ? d->n : 1);
	int edge = c->kind == CH_AREA && d->n > 1;   /* (an area goes from side to side) */
	double base[2] = {0, 0};
	/* what's shown */
	if (c->kind == CH_COLUMN || c->kind == CH_BAR) {
		int beside = c->stack ? 1 : d->m;
		double gap = each * 0.3, bw = (each - gap) / (beside ? beside : 1);
		for (int j = 0; j < d->n; j++) {
			base[0] = base[1] = 0;
			for (int i = 0; i < d->m; i++) {
				double v = d->v[j * d->m + i];
				if (isnan(v))
					continue;
				double *up = &base[v < 0], v0 = c->stack ? *up : fmax(fmin(0, a.hi), a.lo), v1 = c->stack ? *up + v : v;
				*up = v1;
				double t0 = value_at(&a, v0, bars ? x : y1, bars ? W : -H), t1 = value_at(&a, v1, bars ? x : y1, bars ? W : -H), at = (bars ? y : x) + j * each + gap / 2 + (c->stack ? 0 : i * bw), lo = fmin(t0, t1), len = fabs(t1 - t0);
				RGB co = rgb(chart_color(&c->s[i], i));
				double thick = bw * (beside > 1 ? 0.94 : 1);
				bars ? paper_fill(p, lo, at, len, thick, co) : paper_fill(p, at, lo, thick, len, co);
				if (c->labels) {
					tick_text(v, 0, d->fmt, b, sizeof b);
					if (c->stack)
						text(q, q->f, size, bars ? lo + len / 2 : at + bw / 2, bars ? at + bw / 2 + size * 0.35 : lo + len / 2 + size * 0.35, 1, WHITE, b);
					else if (bars)
						text(q, q->f, size, v < 0 ? lo - pad / 2 : lo + len + pad / 2, at + bw / 2 + size * 0.35, v < 0 ? 2 : 0, INK, b);
					else
						text(q, q->f, size, at + bw / 2, v < 0 ? lo + len + lh * 0.8 : lo - lh * 0.2, 1, INK, b);
				}
			}
		}
	} else {
		double *under = calloc((size_t)d->n + 1, sizeof *under), *v = malloc(((size_t)d->n * 2 + 4) * 2 * sizeof *v);
		for (int i = 0; under && v && i < d->m; i++) {
			RGB co = rgb(chart_color(&c->s[i], i));
			int n = 0;
			for (int j = 0; j <= d->n; j++) {
				double val = j < d->n ? d->v[j * d->m + i] : NAN;
				if (c->kind == CH_AREA && j < d->n && isnan(val))
					val = 0;
				if (!isnan(val)) {
					double top = c->stack && !xy ? under[j] + val : val;
					v[2 * n] = xy ? value_at(&ax, d->x[j * d->m + i], x, W) : edge ? x + W * j / (d->n - 1) : x + (j + 0.5) * each;
					v[2 * n + 1] = value_at(&a, top, y1, -H), n++;
					continue;
				}
				if (n && c->kind == CH_AREA) {   /* (back along what's under it) */
					int m = n;
					for (int z = n - 1; z >= 0; z--, m++)
						v[2 * m] = v[2 * z], v[2 * m + 1] = c->stack ? value_at(&a, under[z], y1, -H) : zero;
					paper_poly(p, v, m, co);
				} else if (n && (!xy || !c->points))
					n > 1 ? paper_lines(p, v, n, 0, 2 * q->k, co) : dot(q, v[0], v[1], 2 * q->k, co);
				for (int z = 0; z < n && c->kind != CH_AREA && (xy || c->points); z++)
					dot(q, v[2 * z], v[2 * z + 1], 3 * q->k, co);
				n = 0;
			}
			for (int j = 0; j < d->n; j++) {
				double val = d->v[j * d->m + i];
				if (isnan(val))
					continue;
				double top = c->stack && !xy ? under[j] + val : val;
				if (c->labels) {
					tick_text(val, 0, d->fmt, b, sizeof b);
					text(q, q->f, size, xy ? value_at(&ax, d->x[j * d->m + i], x, W) : edge ? x + W * j / (d->n - 1) : x + (j + 0.5) * each, value_at(&a, top, y1, -H) - 5 * q->k, 1, INK, b);
				}
				under[j] = c->stack ? under[j] + val : 0;
			}
		}
		free(under), free(v);
	}
	bars ? paper_line(p, zero, y, zero, y1, 0.8 * q->k, LINE_SOLID, AXIS) : paper_line(p, x, zero, x1, zero, 0.8 * q->k, LINE_SOLID, AXIS);
	/* the names */
	int shown = bars ? (int)ceil(lh * 0.95 / each) : every;
	for (int j = 0; j < d->n && !xy; j += shown < 1 ? 1 : shown) {
		double t = edge ? x + W * j / (d->n - 1) : (bars ? y : x) + (j + 0.5) * each;
		snprintf(b, sizeof b, "%s", d->cat[j]);
		if (bars)
			cut(q->f, size, b, nw), text(q, q->f, size, x - pad, t + size * 0.35, 2, INK, b);
		else if (turned)
			cut(q->f, size, b, nw), paper_turned(p, q->f, size, t + size * 0.35, y1 + pad + face_width(q->f, size, b, -1), INK, b, -1);
		else
			text(q, q->f, size, t, y1 + pad + face_ascent(q->f, size), 1, INK, b);
	}
}

void chart_draw(Paper *p, const Chart *c, double x, double y, double w, double h, double k)
{
	Pen q = {p, face_of("", 0, 0), face_of("", 1, 0), k, 9 * k};
	Data d = data_of(c);
	double pad = 8 * k, x0 = x + pad, y0 = y + pad, x1 = x + w - pad, y1 = y + h - pad, lh = face_height(q.f, q.size);
	const double r[] = {x, y, x + w, y, x + w, y + h, x, y + h};
	char b[300];
	paper_fill(p, x, y, w, h, WHITE), paper_lines(p, r, 4, 1, 0.75 * k, (RGB){170, 170, 170});
	if (c->title && *c->title) {
		double s = 13 * k;
		snprintf(b, sizeof b, "%s", c->title);
		cut(q.b, s, b, x1 - x0);
		text(&q, q.b, s, x + w / 2, y0 + face_ascent(q.b, s), 1, (RGB){20, 20, 20}, b);
		y0 += face_height(q.b, s) + pad * 0.6;
	}
	int round = c->kind == CH_PIE || c->kind == CH_RING, n = round ? d.n : d.m;
	n = n > 40 ? 40 : n;
	if (!d.m || !d.n || (!round && !(d.hi >= d.lo))) {
		text(&q, q.f, q.size, x + w / 2, y + h / 2, 1, AXIS, _("There's nothing to show in these cells."));
		data_free(&d);
		return;
	}
	if (c->legend && n) {
		double box = 7 * k, most = 0, wide[40], tot = 0;
		for (int i = 0; i < n; i++) {
			if (round) snprintf(b, sizeof b, "%s", d.cat[i]); else series_name(&c->s[i], i, b, sizeof b);
			wide[i] = face_width(q.f, q.size, b, -1), most = fmax(most, wide[i]), tot += wide[i] + box + 16 * k;
		}
		if (c->legend == CH_RIGHT) {
			most = fmin(most, (x1 - x0) * 0.35);
			int fit = (int)((y1 - y0) / (lh * 1.25)), m = n < fit ? n : fit;
			double ly = y0 + (y1 - y0 - m * lh * 1.25) / 2, lx = x1 - most - box - 5 * k;
			for (int i = 0; i < m; i++, ly += lh * 1.25) {
				if (round) snprintf(b, sizeof b, "%s", d.cat[i]); else series_name(&c->s[i], i, b, sizeof b);
				cut(q.f, q.size, b, most + 0.5);
				paper_fill(p, lx, ly + (lh - box) / 2, box, box, rgb(chart_color(round ? NULL : &c->s[i], i)));
				text(&q, q.f, q.size, lx + box + 5 * k, ly + face_ascent(q.f, q.size), 0, INK, b);
			}
			x1 = lx - pad * 1.2;
		} else {   /* (as many lines of them as it takes, three at most) */
			int rows = (int)ceil(tot / (x1 - x0)), i = 0;
			rows = rows > 3 ? 3 : rows < 1 ? 1 : rows;
			double ly = c->legend == CH_ABOVE ? y0 : y1 - rows * lh * 1.25;
			for (int row = 0; row < rows && i < n; row++, ly += lh * 1.25) {
				double lw = 0;
				int z = i;
				while (z < n && (z == i || lw + wide[z] + box + 16 * k <= x1 - x0))
					lw += wide[z++] + box + 16 * k;
				double lx = (x0 + x1 - lw + 11 * k) / 2;
				for (; i < z; i++) {
					if (round) snprintf(b, sizeof b, "%s", d.cat[i]); else series_name(&c->s[i], i, b, sizeof b);
					paper_fill(p, lx, ly + (lh - box) / 2, box, box, rgb(chart_color(round ? NULL : &c->s[i], i)));
					text(&q, q.f, q.size, lx + box + 5 * k, ly + face_ascent(q.f, q.size), 0, INK, b);
					lx += wide[i] + box + 16 * k;
				}
			}
			*(c->legend == CH_ABOVE ? &y0 : &y1) += (c->legend == CH_ABOVE ? 1 : -1) * (rows * lh * 1.25 + pad * 0.5);
		}
	}
	round ? pie(&q, c, &d, x0, y0, x1 - x0, y1 - y0) : plotted(&q, c, &d, x0, y0, x1 - x0, y1 - y0);
	data_free(&d);
}
