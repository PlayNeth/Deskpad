/* What a chart over the cells shows, from them; works/plot.c draws it. */
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { POINTS = 4000, SERIES = 64 };

/* ---------- what it shows ---------- */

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

static char *said(const Cell *k)
{
	char b[256];
	fmt_value(book, k->v, book->fmt[book->style[k->st].fmt], b, sizeof b, NULL);
	return strdup(b);
}

void chart_draw(Paper *p, const Chart *c, double x, double y, double w, double h, double k)
{
	if (c->pic) {
		pic_draw(p, c, x, y, w, h);
		return;
	}
	Plot d = {.kind = c->kind, .stack = c->stack, .legend = c->legend, .points = c->points, .joined = c->joined, .grid = c->grid, .hide = c->hide, .filled = c->filled, .fixed = c->fixed, .days = book->date1904,
	          .ink = 0xff323232u, .back = 0xffffffffu, .edge = 0xffaaaaaau, .size = 9, .head = 13, .pen = 1, .empty = _("There's nothing to show in these cells.")};
	const Place *cats = NULL;
	int all = 0, m = c->n > SERIES ? SERIES : c->n;
	d.labels = !c->labels ? 0 : c->kind == CH_PIE || c->kind == CH_RING ? SAY_PART : SAY_VALUE;
	memcpy(d.lim, c->lim, sizeof d.lim);
	for (int i = 0; i < m; i++) {
		int n = place_n(&c->s[i].vals);
		all = n > all ? n : all, cats = !cats && place_n(&c->s[i].cats) ? &c->s[i].cats : cats;
	}
	int *at = malloc(((size_t)all + 1) * sizeof *at), points = at ? picked(c, m, all, at) : 0, *in = malloc(((size_t)points + 1) * sizeof *in);   /* (in: those of them that aren't in hidden rows) */
	if (!at || !in)
		abort();
	for (int j = 0; j < points; j++) {
		int hid = 0;
		for (int i = 0; i < m && !hid; i++)
			if (at[j] < place_n(&c->s[i].vals))
				(void)place_cell(&c->s[i].vals, at[j], &hid);
		if (!hid)
			in[d.n++] = at[j];
	}
	for (int i = 0; i < m; i++) {
		const Series *s = &c->s[i];
		PlotSeries *q = plot_series(&d);
		int hid, nv = place_n(&s->vals), nx = c->kind == CH_SCATTER ? place_n(&s->cats) : 0;
		char name[256];
		series_name(s, i, name, sizeof name);
		q->as = s->as, q->pile = s->pile, q->second = s->second;
		q->name = strdup(name), q->color = s->color, q->v = malloc(((size_t)d.n + 1) * sizeof *q->v), q->x = c->kind == CH_SCATTER ? malloc(((size_t)d.n + 1) * sizeof *q->x) : NULL;
		if (!q->v || (c->kind == CH_SCATTER && !q->x))
			abort();
		for (int j = 0; j < d.n; j++) {
			Cell k1 = in[j] < nv ? place_cell(&s->vals, in[j], &hid) : (Cell){0};
			q->v[j] = k1.v.t == T_NUM ? k1.v.d : NAN;
			char **fmt = s->second ? &d.zfmt : &d.fmt;
			if (k1.v.t == T_NUM && !*fmt)
				*fmt = strdup(book->fmt[book->style[k1.st].fmt]);
			if (!q->x)
				continue;
			k1 = in[j] < nx ? place_cell(&s->cats, in[j], &hid) : (Cell){0};
			q->x[j] = k1.v.t == T_NUM ? k1.v.d : (points < all ? in[j] : j) + 1;
			if (!d.xfmt && nx)
				d.xfmt = strdup(book->fmt[book->style[k1.st].fmt]);
		}
	}
	if (cats && c->kind != CH_SCATTER) {
		if (!(d.cat = calloc((size_t)d.n + 1, sizeof *d.cat)))
			abort();
		for (int j = 0, hid; j < d.n; j++) {
			Cell k1 = in[j] < place_n(cats) ? place_cell(cats, in[j], &hid) : (Cell){0};
			if (!(d.cat[j] = said(&k1)))
				abort();
		}
	} else if (d.n < all && c->kind != CH_SCATTER) {   /* (numbered as they are in the cells) */
		if (!(d.cat = calloc((size_t)d.n + 1, sizeof *d.cat)))
			abort();
		for (int j = 0; j < d.n; j++) {
			char b[16];
			snprintf(b, sizeof b, "%d", in[j] + 1);
			if (!(d.cat[j] = strdup(b)))
				abort();
		}
	}
	free(at), free(in);
	d.title = c->title, d.xname = c->xname, d.yname = c->yname, d.zname = c->zname;
	plot_draw(p, &d, x, y, w, h, k);
	d.title = d.xname = d.yname = d.zname = NULL;   /* (the chart's own) */
	plot_free(&d);
}
