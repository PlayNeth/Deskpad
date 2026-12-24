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
		if (l->has & S_FILL) s.fill = l->s.fill;
		if (l->has & HAS_FMT) s.fmt = l->s.fmt;
		for (int i = 0; i < 4; i++)
			if (l->has & (unsigned)HAS_EDGE << i)
				s.border[i] = l->s.border[i], s.bcolor[i] = l->s.bcolor[i];
	}
	*out = s;
	return out;
}
