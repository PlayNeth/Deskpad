/* Charts drawn: on a sheet's cells, on a slide, in a box's sample and on paper, all the same way. */
#include "../../common/i18n.h"
#include "paper.h"
#include "plot.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const RGB WHITE = {255, 255, 255};

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

void plot_name(const Plot *p, int i, char *out, size_t n)
{
	if (p->s[i].name && *p->s[i].name)
		snprintf(out, n, "%s", p->s[i].name);
	else
		snprintf(out, n, _("Series %d"), i + 1);
}

/* ---------- how far its numbers go ---------- */

typedef struct { double lo, hi, xlo, xhi, *whole; const char *fmt; } Reach;   /* (whole: what each point's are parts of, NULL when they aren't) */

static double val(const Plot *c, const Reach *d, int i, int j) { return d->whole ? c->s[i].v[j] / d->whole[j] : c->s[i].v[j]; }
static double across(const Plot *c, int i, int j) { return c->s[i].x && !isnan(c->s[i].x[j]) ? c->s[i].x[j] : j + 1; }

static Reach reach(const Plot *c)
{
	Reach d = {INFINITY, -INFINITY, INFINITY, -INFINITY, NULL, c->fmt ? c->fmt : ""};
	int piled = c->stack && c->kind <= CH_AREA;
	if (piled && c->stack == CH_FULL && !(d.whole = malloc((size_t)(c->n + 1) * sizeof *d.whole)))
		abort();
	for (int j = 0; j < c->n; j++) {
		double up = 0, down = 0;
		for (int i = 0; i < c->m; i++) {
			double v = c->s[i].v[j], x = across(c, i, j);
			if (isnan(v))
				continue;
			if (piled)
				*(v < 0 ? &down : &up) += v;
			else
				d.lo = fmin(d.lo, v), d.hi = fmax(d.hi, v);
			d.xlo = fmin(d.xlo, x), d.xhi = fmax(d.xhi, x);
		}
		if (piled)
			d.lo = fmin(d.lo, down), d.hi = fmax(d.hi, up);
		if (d.whole)
			d.whole[j] = up - down > 0 ? up - down : 1;
	}
	if (d.whole)
		d.lo = d.lo < 0 ? -1 : 0, d.hi = d.hi > 0 ? 1 : 0, d.fmt = "0%";
	return d;
}

/* ---------- axes ---------- */

typedef struct { double lo, hi, step; } Axis;

static double round_step(double raw)
{
	double mag = pow(10, floor(log10(raw))), f = raw / mag;
	return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 2.5 ? 2.5 : f <= 5 ? 5 : 10) * mag;
}

/* set: the axis' own ends and steps, those of them that fixed says (1 low, 2 high, 4 the steps) */
static Axis axis_of(double lo, double hi, int most, int zero, const double *set, int fixed)
{
	most = most < 2 ? 2 : most > 10 ? 10 : most;
	Axis a = {0, 1, 0.2};
	lo = fmax(lo, -1e300), hi = fmin(hi, 1e300);
	if (hi >= lo) {
		if (zero || (lo > 0 && lo < hi * 5 / 6) || (hi < 0 && hi > lo * 5 / 6))
			lo = fmin(lo, 0), hi = fmax(hi, 0);
		if (hi - lo < 1e-300)
			lo -= lo != 0 ? fabs(lo) / 2 : 0, hi += hi != 0 ? fabs(hi) / 2 : 1;
		double step = fmax(round_step((hi - lo) / most), fmax(fabs(lo), fabs(hi)) * 1e-14);   /* (nearer than numbers that large can be told apart) */
		a = (Axis){floor(lo / step + 1e-9) * step, ceil(hi / step - 1e-9) * step, step};
		if (a.hi - hi < step * 0.02 && hi > 0 && hi != 1)   /* (a little room over the highest) */
			a.hi += step;
	}
	if (!fixed)
		return a;
	Axis b = {fixed & 1 ? set[0] : a.lo, fixed & 2 ? set[1] : a.hi, 0};
	if (!(b.hi > b.lo)) {   /* (all there is lies outside the end that's set) */
		double by = fmax(fabs(fixed & 1 ? b.lo : b.hi) / 2, 1);
		fixed & 1 ? (b.hi = b.lo + by) : (b.lo = b.hi - by);
	}
	b.step = fmax(round_step((b.hi - b.lo) / most), fmax(fabs(b.lo), fabs(b.hi)) * 1e-14);
	if (fixed & 4 && set[2] > 0 && (b.hi - b.lo) / set[2] <= 3 * most)   /* (more of them than there's room for: ours) */
		b.step = set[2];
	if (!(fixed & 1))
		b.lo = floor(b.lo / b.step + 1e-9) * b.step;
	if (!(fixed & 2))
		b.hi = b.lo + ceil((b.hi - b.lo) / b.step - 1e-9) * b.step;
	return b;
}

static int tick_text(const Plot *c, double v, double step, const char *fmt, char *out, size_t n)
{
	v = fabs(v) < step * 1e-9 ? 0 : v;
	return fmt_number(v, fmt && *fmt && !strchr(fmt, '@') ? fmt : NULL, c->days, out, n);
}

/* ---------- drawing ---------- */

typedef struct { Paper *p; Face *f, *b; double k, size, pen; RGB ink, rule, axis, gap; } Pen;   /* (k: the scale of all that isn't the chart's own size; pen: its lines') */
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
		paper_lines(q->p, v, n / 2, 1, q->pen, q->gap);
}

static RGB slice_color(const Plot *c, int j) { return rgb(c->slice && c->slice[j] ? c->slice[j] : plot_color(c, j)); }
static RGB series_color(const Plot *c, int i) { return rgb(c->s[i].color ? c->s[i].color : plot_color(c, i)); }

static void pie(const Pen *q, const Plot *c, const Reach *d, double x, double y, double w, double h)
{
	double sum = 0, at = 0, z = 0, r = fmin(w, h) / 2 - 2 * q->k, cx = x + w / 2, cy = y + h / 2, in = c->kind == CH_RING ? r * 0.55 : 0;
	const double *v = c->s[0].v;
	if (r < 3)
		return;
	for (int j = 0; j < c->n; j++)
		sum += v[j] > 0 ? v[j] : 0;
	for (int j = 0; j < c->n && sum > 0; j++) {
		z += v[j] > 0 ? v[j] / sum * M_PI * 2 : 0;
		if (!(v[j] > 0) || (z - at < 0.004 && j + 1 < c->n))   /* (too thin to be seen: with the next) */
			continue;
		slice(q, cx, cy, r, in, at, z, slice_color(c, j));
		at = z;
	}
	at = 0;
	for (int j = 0; j < c->n && sum > 0 && c->labels; j++) {
		double part = v[j] > 0 ? v[j] / sum : 0, z = at + part * M_PI * 2, m = (at + z) / 2, rr = in > 0 ? (r + in) / 2 : r * 0.68;
		char b[300] = "";
		size_t n = 0;
		if (c->labels & SAY_NAME && c->cat && face_width(q->b, q->size, c->cat[j], -1) + q->size * 3 < (in > 0 ? r - in : r))   /* (where there's room for it) */
			n = (size_t)snprintf(b, 200, "%s ", c->cat[j]), n = n > 199 ? 199 : n;
		if (c->labels & SAY_VALUE)
			n += (size_t)tick_text(c, v[j], 0, d->fmt, b + n, 60), n += (size_t)snprintf(b + n, 3, " ");
		if (c->labels & SAY_PART)
			snprintf(b + n, 20, "%.0f%%", part * 100);
		else if (n)
			b[n - 1] = 0;
		if (part >= 0.03)
			text(q, q->b, q->size, cx + rr * sin(m), cy - rr * cos(m) + q->size * 0.35, 1, WHITE, b);
		at = z;
	}
}

/* a line through so many points: what's of it within the room there is, when an axis' ends are set */
static void trail(const Pen *q, const double *v, int n, const double *room, RGB c)
{
	double *r = room ? malloc((size_t)n * 2 * sizeof *r) : NULL, width = 2 * q->pen;
	int m = 0;
	if (!r) {
		paper_lines(q->p, v, n, 0, width, c);
		return;
	}
	for (int i = 1; i < n; i++) {
		const double *a = v + 2 * i - 2, dx = a[2] - a[0], dy = a[3] - a[1], to[4] = {-dx, dx, -dy, dy}, by[4] = {a[0] - room[0], room[2] - a[0], a[1] - room[1], room[3] - a[1]};
		double t0 = 0, t1 = 1;
		for (int k = 0; k < 4; k++)
			if (to[k] < 0)
				t0 = fmax(t0, by[k] / to[k]);
			else if (to[k] > 0)
				t1 = fmin(t1, by[k] / to[k]);
			else if (by[k] < 0)
				t1 = -1;
		if (t0 > t1)
			continue;
		if (!m || t0 > 0) {
			if (m > 1)
				paper_lines(q->p, r, m, 0, width, c);
			r[0] = a[0] + dx * t0, r[1] = a[1] + dy * t0, m = 1;
		}
		r[2 * m] = a[0] + dx * t1, r[2 * m + 1] = a[1] + dy * t1, m++;
	}
	if (m > 1)
		paper_lines(q->p, r, m, 0, width, c);
	free(r);
}

static double value_at(const Axis *a, double v, double from, double len) { return from + (v - a->lo) / (a->hi - a->lo) * len; }

static const char *category(const Plot *c, int j, char *b, size_t n)
{
	if (c->cat)
		snprintf(b, n, "%s", c->cat[j]);
	else
		snprintf(b, n, "%d", j + 1);
	return b;
}

static double within(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static void plotted(const Pen *q, const Plot *c, const Reach *d, double x, double y, double w, double h)
{
	Paper *p = q->p;
	int bars = c->kind == CH_BAR, xy = c->kind == CH_SCATTER, piled = c->stack && c->kind <= CH_AREA, names = !(c->hide & 1), values = !(c->hide & 2);
	double size = q->size, lh = face_height(q->f, size), pad = 4 * q->k, x1 = x + w, y1 = y + h;
	char b[300];
	if (c->yname && *c->yname) {
		double tw = face_width(q->b, size, c->yname, -1);
		if (bars)
			text(q, q->b, size, (x + x1) / 2, y1 - lh * 0.25, 1, q->ink, c->yname), y1 -= lh * 1.3;
		else
			paper_turned(p, q->b, size, x + size, (y + y1) / 2 + tw / 2, q->ink, c->yname, -1), x += lh * 1.3;
	}
	if (c->xname && *c->xname) {
		double tw = face_width(q->b, size, c->xname, -1);
		if (bars)
			paper_turned(p, q->b, size, x + size, (y + y1) / 2 + tw / 2, q->ink, c->xname, -1), x += lh * 1.3;
		else
			text(q, q->b, size, (x + x1) / 2, y1 - lh * 0.25, 1, q->ink, c->xname), y1 -= lh * 1.3;
	}
	Axis a = axis_of(d->lo, d->hi, (int)((bars ? w / 60 : h / 26) / q->k), c->kind != CH_LINE && !xy, c->lim + Y_LOW, c->fixed >> Y_LOW & 7), ax = {0};
	if (d->whole && !(c->fixed >> Y_LOW))
		a = (Axis){d->lo, d->hi > d->lo ? d->hi : 1, 0.2};
	/* the values' room, and the names' */
	double vw = 0, nw = 0;
	for (int i = 0; values && a.lo + i * a.step <= a.hi + a.step * 1e-6; i++)
		tick_text(c, a.lo + i * a.step, a.step, d->fmt, b, sizeof b), vw = fmax(vw, face_width(q->f, size, b, -1));
	for (int j = 0; names && !xy && j < c->n; j++)
		nw = fmax(nw, face_width(q->f, size, category(c, j, b, sizeof b), -1));
	if (bars) {
		nw = fmin(nw, (x1 - x) * 0.35);
		x += names ? nw + pad : 0, y1 -= values ? lh + pad : 0, x1 -= vw / 2;
	} else
		x += values ? vw + pad : 0, y += values ? lh / 2 : 0, x1 -= xy ? vw / 2 : 0;
	int turned = 0, every = 1;
	if (xy) {
		ax = axis_of(d->xlo, d->xhi, (int)((x1 - x) / 60 / q->k), 0, c->lim + X_LOW, c->fixed & 7);
		y1 -= names ? lh + pad : 0;
	} else if (!bars && c->n && names) {
		double each = (x1 - x) / c->n;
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
	/* the lines across and the values: some of those side by side left out, when they'd run into each other */
	double xw = 0;
	for (int i = 0; xy && names && ax.lo + i * ax.step <= ax.hi + ax.step * 1e-6; i++)
		tick_text(c, ax.lo + i * ax.step, ax.step, c->xfmt, b, sizeof b), xw = fmax(xw, face_width(q->f, size, b, -1));
	int skip = bars ? (int)ceil((vw + pad) / (W * a.step / (a.hi - a.lo))) : 1, xskip = xy ? (int)ceil((xw + pad) / (W * ax.step / (ax.hi - ax.lo))) : 1;
	for (int i = 0; a.lo + i * a.step <= a.hi + a.step * 1e-6; i++) {
		double v = a.lo + i * a.step, t = value_at(&a, v, bars ? x : y1, bars ? W : -H);
		if (c->grid)
			bars ? paper_line(p, t, y, t, y1, 0.6 * q->pen, LINE_SOLID, q->rule) : paper_line(p, x, t, x1, t, 0.6 * q->pen, LINE_SOLID, q->rule);
		if (!values || i % (skip > 0 ? skip : 1))
			continue;
		tick_text(c, v, a.step, d->fmt, b, sizeof b);
		bars ? text(q, q->f, size, t, y1 + pad + face_ascent(q->f, size), 1, q->ink, b) : text(q, q->f, size, x - pad, t + size * 0.35, 2, q->ink, b);
	}
	for (int i = 0; xy && ax.lo + i * ax.step <= ax.hi + ax.step * 1e-6; i++) {
		double v = ax.lo + i * ax.step, t = value_at(&ax, v, x, W);
		if (c->grid)
			paper_line(p, t, y, t, y1, 0.6 * q->pen, LINE_SOLID, q->rule);
		if (!names || i % (xskip > 0 ? xskip : 1))
			continue;
		tick_text(c, v, ax.step, c->xfmt, b, sizeof b);
		text(q, q->f, size, t, y1 + pad + face_ascent(q->f, size), 1, q->ink, b);
	}
	double zero = value_at(&a, within(0, a.lo, a.hi), bars ? x : y1, bars ? W : -H), each = (bars ? H : W) / (c->n ? c->n : 1);
	int edge = c->kind == CH_AREA && c->n > 1;   /* (an area goes from side to side) */
	/* what's shown */
	if (c->kind == CH_COLUMN || c->kind == CH_BAR) {
		int beside = piled ? 1 : c->m;
		double gap = each * 0.3, bw = (each - gap) / (beside ? beside : 1);
		for (int j = 0; j < c->n; j++) {
			double base[2] = {0, 0};
			for (int i = 0; i < c->m; i++) {
				double v = val(c, d, i, j);
				if (isnan(v))
					continue;
				double *up = &base[v < 0], v0 = piled ? *up : 0, v1 = v0 + v;
				*up = v1, v0 = within(v0, a.lo, a.hi), v1 = within(v1, a.lo, a.hi);
				double t0 = value_at(&a, v0, bars ? x : y1, bars ? W : -H), t1 = value_at(&a, v1, bars ? x : y1, bars ? W : -H), at = (bars ? y : x) + j * each + gap / 2 + (piled ? 0 : i * bw), lo = fmin(t0, t1), len = fabs(t1 - t0);
				double thick = bw * (beside > 1 ? 0.94 : 1);
				bars ? paper_fill(p, lo, at, len, thick, series_color(c, i)) : paper_fill(p, at, lo, thick, len, series_color(c, i));
				if (c->labels) {
					tick_text(c, v, 0, d->fmt, b, sizeof b);
					if (piled && (bars ? face_width(q->f, size, b, -1) : size) > len)   /* (no room for it) */
						continue;
					if (piled)
						text(q, q->f, size, bars ? lo + len / 2 : at + bw / 2, bars ? at + bw / 2 + size * 0.35 : lo + len / 2 + size * 0.35, 1, WHITE, b);
					else if (bars)
						text(q, q->f, size, v < 0 ? lo - pad / 2 : lo + len + pad / 2, at + bw / 2 + size * 0.35, v < 0 ? 2 : 0, q->ink, b);
					else
						text(q, q->f, size, at + bw / 2, v < 0 ? lo + len + lh * 0.8 : lo - lh * 0.2, 1, q->ink, b);
				}
			}
		}
	} else {
		int marks = c->points || (xy && !c->joined);
		const double room[4] = {x, y, x1, y1}, *clip = c->fixed ? room : NULL;
		double *under = calloc((size_t)c->n + 1, sizeof *under), *v = malloc(((size_t)c->n * 2 + 4) * 2 * sizeof *v);
		if (!under || !v)
			abort();
#define X_OF(i, j) (xy ? value_at(&ax, across(c, i, j), x, W) : edge ? x + W * (j) / (c->n - 1) : x + ((j) + 0.5) * each)
		for (int i = 0; i < c->m; i++) {
			RGB co = series_color(c, i);
			int n = 0, from = 0;   /* (n points since that one) */
			for (int j = 0; j <= c->n; j++) {
				double k = j < c->n ? val(c, d, i, j) : NAN;
				if (c->kind == CH_AREA && j < c->n && isnan(k))
					k = 0;
				if (!isnan(k)) {
					double top = piled ? under[j] + k : k;
					from = n ? from : j;
					v[2 * n] = X_OF(i, j), v[2 * n + 1] = value_at(&a, c->kind == CH_AREA ? within(top, a.lo, a.hi) : top, y1, -H), n++;
					continue;
				}
				if (n && c->kind == CH_AREA) {   /* (back along what's under it) */
					int m = n;
					for (int z = n - 1; z >= 0; z--, m++)
						v[2 * m] = v[2 * z], v[2 * m + 1] = piled ? value_at(&a, within(under[from + z], a.lo, a.hi), y1, -H) : zero;
					paper_poly(p, v, m, co);
				} else if (n > 1 && (!xy || c->joined))
					trail(q, v, n, clip, co);
				for (int z = 0; z < n && c->kind != CH_AREA && (marks || n == 1); z++)
					if (!clip || (v[2 * z] >= x - 0.01 && v[2 * z] <= x1 + 0.01 && v[2 * z + 1] >= y - 0.01 && v[2 * z + 1] <= y1 + 0.01))
						dot(q, v[2 * z], v[2 * z + 1], (marks ? 3 : 2) * q->pen, co);
				n = 0;
			}
			for (int j = 0; j < c->n; j++) {
				double k = val(c, d, i, j);
				if (isnan(k))
					continue;
				double top = piled ? under[j] + k : k;
				if (c->labels && top >= a.lo && top <= a.hi) {
					tick_text(c, k, 0, d->fmt, b, sizeof b);
					text(q, q->f, size, X_OF(i, j), value_at(&a, top, y1, -H) - 5 * q->k, 1, q->ink, b);
				}
				under[j] = piled ? top : 0;
			}
		}
#undef X_OF
		free(under), free(v);
	}
	bars ? paper_line(p, zero, y, zero, y1, 0.8 * q->pen, LINE_SOLID, q->axis) : paper_line(p, x, zero, x1, zero, 0.8 * q->pen, LINE_SOLID, q->axis);
	/* the names */
	int step = bars ? (int)ceil(lh * 0.95 / each) : every;
	for (int j = 0; names && !xy && j < c->n; j += step < 1 ? 1 : step) {
		double t = edge ? x + W * j / (c->n - 1) : (bars ? y : x) + (j + 0.5) * each;
		category(c, j, b, sizeof b);
		if (bars)
			cut(q->f, size, b, nw), text(q, q->f, size, x - pad, t + size * 0.35, 2, q->ink, b);
		else if (turned)
			cut(q->f, size, b, nw), paper_turned(p, q->f, size, t + size * 0.35, y1 + pad + face_width(q->f, size, b, -1), q->ink, b, -1);
		else
			text(q, q->f, size, t, y1 + pad + face_ascent(q->f, size), 1, q->ink, b);
	}
}

static RGB between(RGB a, RGB b, double k)   /* (k of a) */
{
	return (RGB){(unsigned char)lround(a.r * k + b.r * (1 - k)), (unsigned char)lround(a.g * k + b.g * (1 - k)), (unsigned char)lround(a.b * k + b.b * (1 - k))};
}

static const char *key_name(const Plot *c, int round, int i, char *b, size_t n)
{
	if (round)
		return category(c, i, b, n);
	plot_name(c, i, b, n);
	return b;
}

void plot_draw(Paper *p, const Plot *c, double x, double y, double w, double h, double k)
{
	RGB back = c->back ? rgb(c->back) : WHITE, ink = rgb(c->ink);
	if (!c->back && c->ink >> 8 & 0x80)   /* (light letters on what's behind it, which is dark then) */
		back = (RGB){0, 0, 0};
	Pen q = {p, face_of(c->font, 0, 0), face_of(c->font, 1, 0), k * c->size / 9, k * c->size, k * c->pen, ink, between(ink, back, 0.2), between(ink, back, 0.66), back};
	double pad = 8 * q.k, x0 = x + pad, y0 = y + pad, x1 = x + w - pad, y1 = y + h - pad, lh = face_height(q.f, q.size);
	const double r[] = {x, y, x + w, y, x + w, y + h, x, y + h};
	char b[300];
	if (c->back)
		paper_fill(p, x, y, w, h, back);
	if (c->edge)
		paper_lines(p, r, 4, 1, 0.75 * q.pen, rgb(c->edge));
	if (c->title && *c->title) {
		double s = c->head * k;
		snprintf(b, sizeof b, "%s", c->title);
		cut(q.b, s, b, x1 - x0);
		text(&q, q.b, s, x + w / 2, y0 + face_ascent(q.b, s), 1, ink, b);
		y0 += face_height(q.b, s) + pad * 0.6;
	}
	int round = c->kind == CH_PIE || c->kind == CH_RING, n = round ? c->n : c->m;
	Reach d = reach(c);
	n = n > 40 ? 40 : n;
	if (!c->m || !c->n || (!round && !(d.hi >= d.lo))) {
		if (c->empty)
			text(&q, q.f, q.size, x + w / 2, y + h / 2, 1, q.axis, c->empty);
		free(d.whole);
		return;
	}
	if (c->legend) {
		double box = 7 * q.k, most = 0, wide[40], tot = 0;
		for (int i = 0; i < n; i++)
			wide[i] = face_width(q.f, q.size, key_name(c, round, i, b, sizeof b), -1), most = fmax(most, wide[i]), tot += wide[i] + box + 16 * q.k;
		if (c->legend == CH_RIGHT) {
			most = fmin(most, (x1 - x0) * 0.35);
			int fit = (int)((y1 - y0) / (lh * 1.25)), m = n < fit ? n : fit;
			double ly = y0 + (y1 - y0 - m * lh * 1.25) / 2, lx = x1 - most - box - 5 * q.k;
			for (int i = 0; i < m; i++, ly += lh * 1.25) {
				key_name(c, round, i, b, sizeof b), cut(q.f, q.size, b, most + 0.5);
				paper_fill(p, lx, ly + (lh - box) / 2, box, box, round ? slice_color(c, i) : series_color(c, i));
				text(&q, q.f, q.size, lx + box + 5 * q.k, ly + face_ascent(q.f, q.size), 0, ink, b);
			}
			x1 = lx - pad * 1.2;
		} else {   /* (as many lines of them as it takes, three at most) */
			int rows = (int)ceil(tot / fmax(x1 - x0, 1)), i = 0;
			rows = rows > 3 ? 3 : rows < 1 ? 1 : rows;
			double ly = c->legend == CH_ABOVE ? y0 : y1 - rows * lh * 1.25;
			for (int row = 0; row < rows && i < n; row++, ly += lh * 1.25) {
				double lw = 0;
				int z = i;
				while (z < n && (z == i || lw + wide[z] + box + 16 * q.k <= x1 - x0))
					lw += wide[z++] + box + 16 * q.k;
				double lx = (x0 + x1 - lw + 11 * q.k) / 2;
				for (; i < z; i++) {
					paper_fill(p, lx, ly + (lh - box) / 2, box, box, round ? slice_color(c, i) : series_color(c, i));
					text(&q, q.f, q.size, lx + box + 5 * q.k, ly + face_ascent(q.f, q.size), 0, ink, key_name(c, round, i, b, sizeof b));
					lx += wide[i] + box + 16 * q.k;
				}
			}
			*(c->legend == CH_ABOVE ? &y0 : &y1) += (c->legend == CH_ABOVE ? 1 : -1) * (rows * lh * 1.25 + pad * 0.5);
		}
	}
	round ? pie(&q, c, &d, x0, y0, x1 - x0, y1 - y0) : plotted(&q, c, &d, x0, y0, x1 - x0, y1 - y0);
	free(d.whole);
}
