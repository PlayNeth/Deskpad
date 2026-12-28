/* How a cell looks in the end: its own look, over what the table it's in gives it (the styles Excel has by name, made of the
 * workbook's colours). */
#include "book.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double lit(double v, double t) { return t < 0 ? v * (1 + t) : v + (1 - v) * t; }

uint32_t color_tint(uint32_t c, double t)
{
	if (t == 0)
		return c;
	double r = (c >> 16 & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c & 255) / 255.0, hi = fmax(r, fmax(g, b)), lo = fmin(r, fmin(g, b)), l = (hi + lo) / 2, h = 0, s = 0, d = hi - lo;
	if (d > 0) {
		s = l > 0.5 ? d / (2 - hi - lo) : d / (hi + lo);
		h = hi == r ? (g - b) / d + (g < b ? 6 : 0) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
	}
	l = lit(l, t);
	double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
	uint32_t o = 0;
	for (int i = 0; i < 3; i++) {
		double k = h / 6 + (1 - i) / 3.0;
		k -= floor(k);
		double v = k < 1 / 6.0 ? p + (q - p) * 6 * k : k < 0.5 ? q : k < 2 / 3.0 ? p + (q - p) * (2 / 3.0 - k) * 6 : p;
		o = o << 8 | (uint32_t)(v * 255 + 0.5);
	}
	return o;
}

/* ---------- tables ---------- */

enum { LIGHT, MEDIUM, DARK };
static uint32_t shade(const Book *b, int k, double t)   /* (one of the six colours, or 0: from grey to black, as much paler) */
{
	return k ? color_tint(b->theme[3 + k], t) : t > 0.7 ? 0xd9d9d9 : t > 0.5 ? 0xa6a6a6 : t < 0 ? 0x262626 : b->theme[0];
}

static void filled(Style *s, uint32_t c) { s->flags |= S_FILL, s->fill = c; }
static void inked(Style *s, uint32_t c) { s->flags |= S_COLOR, s->color = c; }
static void lined(Style *s, int side, int line, uint32_t c) { s->border[side] = (uint8_t)line, s->bcolor[side] = c; }

/* what a style gives a cell so many rows and columns in (as Excel 2007's own were drawn: its three kinds, each in groups of seven) */
static void table_look(const Book *b, const Table *t, int r, int c, Style *s)
{
	int kind = !strncmp(t->style, "TableStyleLight", 15) ? LIGHT : !strncmp(t->style, "TableStyleMedium", 16) ? MEDIUM : !strncmp(t->style, "TableStyleDark", 14) ? DARK : -1;
	int n = kind < 0 ? 0 : atoi(t->style + (kind == LIGHT ? 15 : kind == MEDIUM ? 16 : 14)) - 1;
	if (kind < 0 || n < 0 || n > (kind == LIGHT ? 20 : kind == MEDIUM ? 27 : 10))
		return;
	int h = t->q.r1 - t->q.r0 + 1, w = t->q.c1 - t->q.c0 + 1, group = n / 7, k = n % 7, head = t->head && !r, total = t->total && r == h - 1;
	int row = r - t->head, band = !head && !total && ((t->rows && !(row & 1)) || (t->cols && !(c & 1)));
	int side = !head && !total && ((t->first && !c) || (t->last && c == w - 1));
	uint32_t a = shade(b, k, 0), white = b->theme[1], black = b->theme[0], none = 0xffffffffu, back = none, ink = none;
	int all = 0;                       /* (lines round every cell: how thick) */
	uint32_t line = a;
	s->flags |= head || total || side ? S_BOLD : 0;
	if (kind == LIGHT && group == 0) {   /* (a line above and below, and under its headings) */
		ink = k ? color_tint(a, -0.25) : black, back = band ? shade(b, k, 0.8) : none;
		if (!r)
			lined(s, B_TOP, L_THIN, a);
		if (r == h - 1 || head)
			lined(s, B_BOTTOM, L_THIN, a);
		if (total)
			lined(s, B_TOP, L_THIN, a);
	} else if (kind == LIGHT && group == 1) {   /* (a frame, its headings filled, its rows ruled) */
		if (head)
			back = a, ink = white;
		if (!r || band || total)
			lined(s, B_TOP, total ? L_DOUBLE : L_THIN, a);
		if (r == h - 1 || (band && t->rows))
			lined(s, B_BOTTOM, L_THIN, a);
	} else if (kind == LIGHT) {
		all = L_THIN, back = band ? shade(b, k, 0.8) : none;
	} else if (kind == MEDIUM && group == 0) {   /* (its headings filled, its rows ruled and every other one tinted) */
		line = k ? color_tint(a, 0.4) : black, back = head ? a : band ? shade(b, k, 0.8) : none, ink = head ? white : none;
		lined(s, B_TOP, total ? L_DOUBLE : L_THIN, line), lined(s, B_BOTTOM, L_THIN, line);
	} else if (kind == MEDIUM && group == 1) {   /* (all of it tinted, ruled in white) */
		all = L_THIN, line = white, back = head || total || side ? a : shade(b, k, band ? 0.6 : 0.8), ink = head || total || side ? white : none;
	} else if (kind == MEDIUM && group == 2) {
		back = head || side ? a : band ? 0xd9d9d9 : none, ink = head || side ? white : none;
		if (!r)
			lined(s, B_TOP, L_MEDIUM, black);
		if (head || r == h - 1)
			lined(s, B_BOTTOM, L_MEDIUM, black);
		if (total)
			lined(s, B_TOP, L_DOUBLE, black);
	} else if (kind == MEDIUM) {
		all = L_THIN, line = shade(b, k, 0.4), back = shade(b, k, band ? 0.6 : 0.8);
	} else if (group == 0) {   /* (white on dark) */
		back = head ? black : k ? color_tint(a, total ? -0.5 : band || side ? -0.25 : 0) : total ? 0x262626 : band || side ? 0x404040 : 0x737373, ink = white;
		if (head)
			lined(s, B_BOTTOM, L_MEDIUM, white);
		if (total)
			lined(s, B_TOP, L_MEDIUM, white);
	} else {   /* (two colours: its headings', and all the rest's) */
		int x = k ? 2 * k - 1 : 0;
		back = head ? k ? b->theme[3 + x + 1] : black : shade(b, x, band ? 0.6 : 0.8), ink = head ? white : none;
		if (total)
			lined(s, B_TOP, L_DOUBLE, black);
	}
	if (all)
		for (int i = 0; i < 4; i++)
			lined(s, i, all, line);
	if (all && kind == LIGHT && head)
		lined(s, B_BOTTOM, L_MEDIUM, a);
	if ((all && head && kind == MEDIUM && group == 1) || (total && kind == MEDIUM && group == 1))
		lined(s, head ? B_BOTTOM : B_TOP, L_THICK, white);
	if (all && total && group != 1)
		lined(s, B_TOP, kind == LIGHT ? L_DOUBLE : L_MEDIUM, kind == LIGHT ? a : black);
	if ((kind == LIGHT && group == 1) || (kind == MEDIUM && group == 0)) {   /* (its frame's sides) */
		if (!c)
			lined(s, B_LEFT, L_THIN, line);
		if (c == w - 1)
			lined(s, B_RIGHT, L_THIN, line);
	}
	if (back != none)
		filled(s, back);
	if (ink != none)
		inked(s, ink);
}

/* ---------- fills that go from one colour to another ---------- */

enum { SHADES = 1024 };
static int by_place(const void *a, const void *b)   /* (two at one place: as they come) */
{
	const Stop *x = *(const Stop *const *)a, *y = *(const Stop *const *)b;
	return x->at != y->at ? x->at < y->at ? -1 : 1 : x < y ? -1 : x > y;
}

/* its colours, from its beginning to its end: those of the last one asked for are kept */
static const uint32_t *shades(const Grad *g)
{
	static uint32_t c[SHADES + 1], id;
	const Stop **s;
	if (g->id == id && id)
		return c;
	if (!(s = malloc((size_t)g->n * sizeof *s)))
		abort();
	for (int i = 0; i < g->n; i++)
		s[i] = &g->stop[i];
	qsort(s, (size_t)g->n, sizeof *s, by_place);
	for (int i = 0, k = 0; i <= SHADES; i++) {
		double t = i / (double)SHADES;
		while (k + 1 < g->n && s[k + 1]->at <= t)
			k++;
		uint32_t a = s[k]->rgb, z = k + 1 < g->n ? s[k + 1]->rgb : a, o = 0;
		double p = t <= s[k]->at || k + 1 == g->n ? 0 : (t - s[k]->at) / (s[k + 1]->at - s[k]->at);
		for (int j = 16; j >= 0; j -= 8)
			o = o << 8 | (uint32_t)((int)(a >> j & 255) + ((int)(z >> j & 255) - (int)(a >> j & 255)) * p + 0.5);
		c[i] = 0xff000000u | o;
	}
	free(s), id = g->id;
	return c;
}

uint32_t grad_middle(const Grad *g)
{
	const uint32_t *c = shades(g);
	uint32_t s[3] = {0};
	for (int i = 0; i < SHADES; i++)
		for (int j = 0; j < 3; j++)
			s[j] += c[i] >> 8 * j & 255;
	return s[2] / SHADES << 16 | s[1] / SHADES << 8 | s[0] / SHADES;
}

static double outside(double v, double a, double z)   /* (how far from a..z towards the edge there) */
{
	return v < a ? (a - v) / a : v > z ? (v - z) / (1 - z) : 0;
}

/* an angle is one in a square, stretched to the cell as Excel has it: at 45 degrees the colour in the middle goes from corner to
 * corner, however wide it is. So how far along a pixel is comes from its column and its row, each worked out once */
void grad_paint(const Grad *g, double w, double h, int x0, int y0, int pw, int ph, uint32_t *px)
{
	enum { ONE = 65536 };
	const uint32_t *c = shades(g);
	double a = cos(g->turn * M_PI / 180), b = sin(g->turn * M_PI / 180), n = fabs(a) + fabs(b), l = g->box[B_LEFT], t = g->box[B_TOP], r = fmax(l, g->box[B_RIGHT]), f = fmax(t, g->box[B_BOTTOM]);
	int *at = malloc((size_t)pw * sizeof *at);
	if (!at)
		abort();
	for (int x = 0; x < pw; x++) {
		double u = fmin(fmax((x0 + x + 0.5) / w, 0), 1);
		at[x] = (int)lrint((g->path ? outside(u, l, r) : 0.5 + a * (u - 0.5) / n) * SHADES * ONE);
	}
	for (int y = 0; y < ph; y++) {
		double v = fmin(fmax((y0 + y + 0.5) / h, 0), 1);
		int d = (int)lrint((g->path ? outside(v, t, f) : b * (v - 0.5) / n) * SHADES * ONE) + (g->path ? 0 : ONE / 2);
		for (int x = 0; x < pw; x++) {
			int i = g->path ? (at[x] > d ? at[x] : d) + ONE / 2 : at[x] + d;
			i = i < 0 ? 0 : i / ONE;
			*px++ = c[i > SHADES ? SHADES : i];
		}
	}
	free(at);
}

const Style *look_at(const Book *b, int gc, int r, uint16_t st, Style *out)
{
	const Tab *t = b->tab[SLOT(gc)];
	const Style *own = &b->style[st];
	const Table *k = t->ntable ? table_in(t, r, COL(gc)) : NULL;
	const CondLook *l = t->ncond ? cond_look(b, gc, r) : NULL;
	if ((!k || !*k->style) && (!l || !l->has))
		return own;
	Style s = *own;   /* (its own over its table's) */
	memset(out, 0, sizeof *out);
	if (k && *k->style)
		table_look(b, k, r - k->q.r0, COL(gc) - k->q.c0, out);
	s.flags |= out->flags & S_BOLD;
	if (!(s.flags & S_FILL))
		s.flags |= out->flags & S_FILL, s.fill = out->fill;
	if (!(s.flags & S_COLOR))
		s.flags |= out->flags & S_COLOR, s.color = out->color;
	for (int i = 0; i < 4; i++)
		if (!s.border[i])
			s.border[i] = out->border[i], s.bcolor[i] = out->bcolor[i];
	if (l) {   /* (and what its conditional formats say over both) */
		s.flags = (uint16_t)((s.flags & ~(l->has & 127)) | (l->s.flags & l->has));
		if (l->has & S_COLOR) s.color = l->s.color;
		if (l->has & S_FILL) s.fill = l->s.fill, s.from.color[C_FILL] = 0;
		if (l->has & HAS_FMT) s.fmt = l->s.fmt;
		for (int i = 0; i < 4; i++)
			if (l->has & (unsigned)HAS_EDGE << i)
				s.border[i] = l->s.border[i], s.bcolor[i] = l->s.bcolor[i];
	}
	*out = s;
	return out;
}
