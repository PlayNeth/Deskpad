/* Charts as files keep them: OOXML's chart parts (.xlsx, .pptx) and OpenDocument's chart documents (.ods, .odp). */
#include "../../common/xml.h"
#include "plotfile.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- a chart ---------- */

static const uint32_t usual[] = {0x3a6ea5, 0xd9762b, 0x5b9a4b, 0xc9a227, 0x8a5aa8, 0xb8413b, 0x3c9ea0, 0x7a7a7a, 0x8fb4dc, 0xf0b27a, 0xa3cf97, 0xe6cf73};

uint32_t plot_color(const Plot *p, int i) { return p && p->nwheel ? p->wheel[i % p->nwheel] & 0xffffff : usual[i % 12]; }

/* kinds that can be in one chart together */
static int mixes(int kind) { return kind == CH_COLUMN || kind == CH_LINE || kind == CH_AREA; }
int plot_kind(const Plot *p, int i) { return mixes(p->kind) && p->s[i].as && mixes(p->s[i].as - 1) ? p->s[i].as - 1 : p->kind; }
int plot_pile(const Plot *p, int i) { return p->kind > CH_AREA ? 0 : mixes(p->kind) && p->s[i].as ? p->s[i].pile : p->stack; }

int plot_second(const Plot *p, int i)   /* (not when they all are: there'd be no first one) */
{
	if (!p->s[i].second || (p->kind > CH_AREA && p->kind != CH_SCATTER))
		return 0;
	for (int k = 0; k < p->m; k++)
		if (!p->s[k].second)
			return 1;
	return 0;
}

PlotSeries *plot_series(Plot *p)
{
	if (!(p->s = realloc(p->s, (size_t)(p->m + 1) * sizeof *p->s)))
		abort();
	return memset(&p->s[p->m++], 0, sizeof *p->s);
}

void plot_free(Plot *p)
{
	for (int i = 0; i < p->m; i++) {
		for (int k = 0; k < REFS; k++)
			free(p->s[i].ref[k]);
		free(p->s[i].name), free(p->s[i].v), free(p->s[i].x);
	}
	for (int j = 0; p->cat && j < p->n; j++)
		free(p->cat[j]);
	free(p->s), free(p->cat), free(p->slice), free(p->title), free(p->xname), free(p->yname), free(p->zname), free(p->fmt), free(p->xfmt), free(p->zfmt);
	*p = (Plot){0};
}

static void *again(const void *p, size_t n)   /* (a copy: NULL's is NULL) */
{
	void *q = p ? malloc(n ? n : 1) : NULL;
	if (p && !q)
		abort();
	return p ? memcpy(q, p, n) : NULL;
}
static char *again_text(const char *t) { return again(t, t ? strlen(t) + 1 : 0); }

Plot plot_copy(const Plot *p)
{
	Plot c = *p;
	size_t n = (size_t)p->n;
	c.s = again(p->s, (size_t)p->m * sizeof *p->s);
	for (int i = 0; i < p->m; i++) {
		PlotSeries *s = &c.s[i];
		for (int k = 0; k < REFS; k++)
			s->ref[k] = again_text(s->ref[k]);
		s->name = again_text(s->name), s->v = again(s->v, n * sizeof *s->v), s->x = again(s->x, n * sizeof *s->x);
	}
	c.cat = again(p->cat, n * sizeof *p->cat);
	for (int j = 0; c.cat && j < c.n; j++)
		c.cat[j] = again_text(c.cat[j]);
	c.slice = again(p->slice, n * sizeof *p->slice);
	c.title = again_text(p->title), c.xname = again_text(p->xname), c.yname = again_text(p->yname), c.zname = again_text(p->zname);
	c.fmt = again_text(p->fmt), c.xfmt = again_text(p->xfmt), c.zfmt = again_text(p->zfmt);
	return c;
}

/* ---------- reading ---------- */

enum { POINTS = 20000, SERIES = 256 };   /* (more than that of either in a file isn't read) */

typedef struct { char *p; size_t n, cap; } Str;

static void add(Str *s, const char *t, size_t n)
{
	if (s->n + n + 1 > s->cap && !(s->p = realloc(s->p, s->cap = (s->n + n + 32) * 2)))
		abort();
	memcpy(s->p + s->n, t, n), s->p[s->n += n] = 0;
}

static const char *local(const char *n) { return strchr(n, ':') ? strchr(n, ':') + 1 : n; }
static int same(const char *a, const char *b) { return a && !strcmp(a, b); }

static void keep(char **to, const char *t)
{
	free(*to);
	if (!(*to = strdup(t)))
		abort();
}

static int number(const char *t, double *v)   /* (one an axis can end at) */
{
	char *e;
	double d = t ? strtod(t, &e) : 0;
	if (!t || e == t || !(fabs(d) < 1e300))
		return 0;
	*v = d;
	return 1;
}

/* the values as they're read: each series', and what they're of, by where they are in it */
typedef struct { double *v; int n, cap; } Nums;
typedef struct { char **t; int n, cap; } Words;

static void put_num(Nums *a, int i, double v)
{
	if (i < 0 || i >= POINTS)
		return;
	if (i >= a->cap && !(a->v = realloc(a->v, (size_t)(a->cap = i * 2 + 16) * sizeof *a->v)))
		abort();
	while (a->n <= i)
		a->v[a->n++] = NAN;
	a->v[i] = v;
}

static void put_word(Words *a, int i, const char *t)
{
	if (i < 0 || i >= POINTS)
		return;
	if (i >= a->cap && !(a->t = realloc(a->t, (size_t)(a->cap = i * 2 + 16) * sizeof *a->t)))
		abort();
	while (a->n <= i)
		a->t[a->n++] = NULL;
	keep(&a->t[i], t);
}

/* each series as long as the longest, and a name for each point; the cells they came from don't matter any more */
static void squared(Plot *p, Nums *v, Nums *x, Words *cat)
{
	int n = 0;
	for (int i = 0; i < p->m; i++)
		n = v[i].n > n ? v[i].n : n;
	for (int i = 0; i < p->m; i++) {
		if (n)
			put_num(&v[i], n - 1, v[i].n == n ? v[i].v[n - 1] : NAN);
		for (int k = 0; k < REFS; k++)
			free(p->s[i].ref[k]), p->s[i].ref[k] = NULL;
		p->s[i].v = v[i].v, v[i].v = NULL;
		if (n && x[i].n) {
			put_num(&x[i], n - 1, x[i].n >= n ? x[i].v[n - 1] : NAN);
			p->s[i].x = x[i].v, x[i].v = NULL;
		}
	}
	p->n = n;
	if (cat->n && n && p->kind != CH_SCATTER) {
		if (cat->n < n)
			put_word(cat, n - 1, "");
		for (int j = n; j < cat->n; j++)
			free(cat->t[j]);
		for (int j = 0; j < n; j++)
			if (!cat->t[j])
				keep(&cat->t[j], "");
		p->cat = cat->t, *cat = (Words){0};
	}
}

/* of kinds together, the columns (or the areas) are the chart's, and the others what some of its series are, whichever came first */
static void settled(Plot *p)
{
	static const int before[] = {CH_COLUMN, CH_AREA, CH_LINE};
	int kind = -1, pile = 0, any = 0;
	for (int i = 0; i < p->m; i++)
		any |= p->s[i].as != 0;
	for (int k = 0; k < 3 && any && kind < 0; k++)
		for (int i = 0; i < p->m && kind < 0; i++)
			if (plot_kind(p, i) == before[k])
				kind = before[k], pile = plot_pile(p, i);
	if (kind < 0)
		return;
	for (int i = 0; i < p->m; i++) {
		int k = plot_kind(p, i), q = plot_pile(p, i);
		p->s[i].as = k == kind && q == pile ? 0 : k + 1, p->s[i].pile = q;
	}
	p->kind = kind, p->stack = pile;
}

static void swap(char **a, char **b)
{
	char *t = *a;
	*a = *b, *b = t;
}

/* the axis that's said first is the one at the other side: the other way round, then */
static void sides_swapped(Plot *p)
{
	for (int i = 0; i < p->m; i++)
		p->s[i].second = !p->s[i].second;
	for (int k = 0; k < 3; k++) {
		double t = p->lim[Y_LOW + k];
		p->lim[Y_LOW + k] = p->lim[Z_LOW + k], p->lim[Z_LOW + k] = t;
	}
	int y = p->fixed >> Y_LOW & 7, z = p->fixed >> Z_LOW & 7;
	p->fixed = (p->fixed & 7) | z << Y_LOW | y << Z_LOW;
	p->hide = (p->hide & 1) | (p->hide & 2) << 1 | (p->hide & 4) >> 1;
	swap(&p->yname, &p->zname), swap(&p->fmt, &p->zfmt);
}

/* ---------- OOXML ---------- */

static const struct { const char *n; int kind, odd; } plots[] = {{"barChart", CH_COLUMN, 0}, {"bar3DChart", CH_COLUMN, 0}, {"lineChart", CH_LINE, 0}, {"line3DChart", CH_LINE, 0}, {"areaChart", CH_AREA, 0}, {"area3DChart", CH_AREA, 0},
	{"pieChart", CH_PIE, 0}, {"pie3DChart", CH_PIE, 0}, {"ofPieChart", CH_PIE, 1}, {"doughnutChart", CH_RING, 0}, {"scatterChart", CH_SCATTER, 0}, {"bubbleChart", CH_SCATTER, 1}, {"radarChart", CH_RADAR, 0}, {"stockChart", CH_LINE, 1},
	{"surfaceChart", CH_AREA, 1}, {"surface3DChart", CH_AREA, 1}};

static const char *const theme_names[] = {"tx1", "bg1", "tx2", "bg2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"}, *const theme_other[] = {"dk1", "lt1", "dk2", "lt2"};

enum { DEEP = 48 };
typedef struct {
	Xml x;
	char up[DEEP][24]; int deep;          /* (what we're in, from the outside in) */
	const uint32_t *theme;
	uint32_t *paint;                      /* (the colour being read; NULL: none that matters) */
} In;

static const char *above(const In *in, int k) { return in->deep - k >= 0 && in->deep - k < DEEP ? in->up[in->deep - k] : ""; }   /* (0: where we are) */

/* a colour (srgbClr, schemeClr) begun, or what's done to it */
static void color_in(In *in, const char *n)
{
	const char *v = xml_attr(&in->x, "val");
	if (!in->paint || !v)
		return;
	if (!strcmp(n, "srgbClr"))
		*in->paint = 0xff000000u | ((uint32_t)strtoul(v, NULL, 16) & 0xffffff);
	else if (!strcmp(n, "sysClr"))
		*in->paint = 0xff000000u | ((v = xml_attr(&in->x, "lastClr")) ? (uint32_t)strtoul(v, NULL, 16) & 0xffffff : 0);
	else if (!strcmp(n, "schemeClr")) {
		for (int i = 0; i < 12; i++)
			if (!strcmp(theme_names[i], v) || (i < 4 && !strcmp(theme_other[i], v)))
				*in->paint = 0xff000000u | in->theme[i];
	} else if (*in->paint && (!strcmp(n, "lumMod") || !strcmp(n, "lumOff"))) {
		double k = strtod(v, NULL) / 100000;
		*in->paint = 0xff000000u | (n[3] == 'M' ? color_lum(*in->paint & 0xffffff, 1, k, 0) : color_lum(*in->paint & 0xffffff, 1, 1, k));
	}
}

enum { NO, NAME, CATS, VALS };                /* (which part of a series) */
enum { TOGETHER = 16 };
/* a chart as it's read: the kinds in it, the axis we're at, the title, the series */
typedef struct {
	In in;
	Plot *p;
	int values;                           /* (those in the file too) */
	struct { int kind, pile, first, second; char id[2][16], *fmt; } g[TOGETHER], *now;   /* (the kinds in it: each its series from the first on, and its axes) */
	int ng, kinds, odd;                   /* (kinds: all there are; odd: one that's shown as another) */
	Str t; int text;                      /* (words being read, that are wanted) */
	/* an axis: 1 across, 2 up; other: it's of a kind that has ones of its own; at: the side each is at; seen: which there have been */
	int axis, other, at[2], hidden, fixed, seen;
	double lim[3];
	int title, own, untitled, deleted;    /* (title: 1 the chart's, more an axis'; own: it has words of its own; untitled: it hasn't) */
	int labels, sized, inked, headed;     /* (labels: what's written at the points; the rest: that's been said) */
	/* a series */
	PlotSeries *s;
	int what, pt, level, point, marker, bare, usual_marks, unmarked;
	uint32_t dot, lines, *slice;          /* (dot, lines: its marks' colour, its line's) */
	Nums *v, *xs, dates;
	Words cat;
	char *catfmt;
} Reading;

static void kind_begun(Reading *r, const char *n)
{
	for (size_t i = 0; i < sizeof plots / sizeof *plots; i++)
		if (!strcmp(n, plots[i].n)) {
			if (!r->kinds++)
				r->p->kind = plots[i].kind;
			r->odd |= plots[i].odd;
			if (r->ng < TOGETHER)
				r->now = &r->g[r->ng++], r->now->kind = plots[i].kind, r->now->first = r->p->m;
		}
}

/* colours: whose this one is. 1: it was about one */
static int color_part(Reading *r, const char *n, const char *up, const char *up2, int on)
{
	if (!strcmp(n, "solidFill")) {
		int line = !strcmp(up, "ln");
		const char *of = line ? up2 : up, *owner = above(&r->in, line ? 4 : 3);
		r->in.paint = !on ? NULL : strcmp(of, "spPr") ? !strcmp(up, "defRPr") && !r->s && !r->title && !r->labels && !r->inked++ ? &r->p->ink : NULL
			: !strcmp(owner, "ser") && r->s ? line ? &r->lines : &r->s->color
			: !strcmp(owner, "marker") && r->s && !line ? &r->dot
			: !strcmp(owner, "dPt") && r->s && !line && r->p->m == 1 && r->point >= 0 && r->point < POINTS && r->slice ? &r->slice[r->point]
			: !strcmp(owner, "chartSpace") ? line ? &r->p->edge : &r->p->back : NULL;
		return 1;
	}
	if (on && r->in.paint) {
		color_in(&r->in, n);
		return 1;
	}
	if (on && !strcmp(n, "noFill") && !strcmp(up, "spPr") && !strcmp(up2, "chartSpace"))
		r->p->back = 0;
	if (on && r->s && !strcmp(n, "noFill") && !strcmp(up, "ln") && !strcmp(above(&r->in, 4), "ser"))
		r->bare = 1;
	return 0;
}

static void letters_size(Reading *r, const char *said)
{
	double size = strtod(said, NULL) / 100;
	if (size >= 1 && size <= 400) {
		if (r->title == 1)
			r->p->head = size, r->headed = 1;
		else if (!r->title && (r->axis || !r->sized))   /* (an axis' own before what's said for all of it) */
			r->p->size = size, r->sized = 1;
	}
}

static void series_in(Reading *r, int on)   /* (one begins, or ends) */
{
	if (!on && r->s) {
		r->p->joined |= r->p->kind == CH_SCATTER && !r->bare;
		int kd = r->now ? r->now->kind : r->p->kind, line = kd == CH_LINE || kd == CH_SCATTER || (kd == CH_RADAR && !r->p->filled);
		r->s->color = line && r->lines ? r->lines : line && r->dot ? r->dot : r->s->color ? r->s->color : r->lines;
	}
	r->s = on && r->p->m < SERIES ? plot_series(r->p) : NULL, r->dot = r->lines = 0, r->what = NO, r->bare = 0;
	if (r->s) {
		r->v = realloc(r->v, (size_t)r->p->m * sizeof *r->v), r->xs = realloc(r->xs, (size_t)r->p->m * sizeof *r->xs);
		if (!r->v || !r->xs)
			abort();
		r->v[r->p->m - 1] = r->xs[r->p->m - 1] = (Nums){0};
		if (r->values && r->p->m == 1 && !r->slice && !(r->slice = calloc(POINTS, sizeof *r->slice)))
			abort();
	}
}

/* its ends are said before which it is */
static void axis_ended(Reading *r, const char *n)
{
	int high = r->axis != 2 ? r->other ? 3 : 0 : r->other ? 2 : 1, low = high == 2 ? Z_LOW : high ? Y_LOW : X_LOW;   /* (3: what the others are of, which is the same) */
	if (!(r->seen >> high & 1) && high < 3) {
		r->p->hide |= r->hidden << high;
		if (high || *n == 'v')
			memcpy(r->p->lim + low, r->lim, sizeof r->lim), r->p->fixed = (r->p->fixed & ~(7 << low)) | r->fixed << low;
	}
	r->seen |= 1 << high;
}

/* what an axis says, or which are whose. 0: it's something else */
static int axis_part(Reading *r, const char *n, const char *a, const char *up, int on, int yes)
{
	const Xml *x = &r->in.x;
	if (!strcmp(n, "catAx") || !strcmp(n, "dateAx") || !strcmp(n, "valAx")) {
		if (!on)
			axis_ended(r, n);
		r->hidden = r->fixed = r->other = 0;
		r->axis = !on ? 0 : *n != 'v' ? 1 : r->p->kind == CH_SCATTER && !r->axis ? 3 : 2;   /* (3: which it is, its place says) */
	} else if (r->now && a && !r->axis && !strcmp(n, "axId")) {
		snprintf(r->now->id[*r->now->id[0] != 0], sizeof *r->now->id, "%s", a);
		r->now->second |= r->now != r->g && strcmp(a, r->g[0].id[0]) && strcmp(a, r->g[0].id[1]);
	} else if (r->axis && a && !strcmp(n, "axId")) {
		for (int i = 0; i < r->ng; i++)
			r->other |= r->g[i].second && strcmp(a, r->g[0].id[0]) && strcmp(a, r->g[0].id[1]) && (!strcmp(r->g[i].id[0], a) || !strcmp(r->g[i].id[1], a));
	} else if (r->axis && a && !strcmp(n, "axPos")) {
		r->axis = r->axis != 3 ? r->axis : *a == 'b' || *a == 't' ? 1 : 2;
		if (r->axis == 2 && !r->at[r->other])
			r->at[r->other] = *a;
	} else if (on && r->axis == 2 && !r->other && !strcmp(n, "majorGridlines"))
		r->p->grid = 1;
	else if (r->axis && !strcmp(n, "delete") && yes)
		r->hidden = 1;
	else if (r->axis && a && (!strcmp(n, "min") || !strcmp(n, "max")) && !strcmp(up, "scaling"))
		r->fixed |= number(a, &r->lim[n[1] == 'a']) << (n[1] == 'a');
	else if (r->axis && a && !strcmp(n, "majorUnit"))
		r->fixed |= number(a, &r->lim[2]) << 2;
	else if (r->axis && on && !(r->seen >> (r->axis != 2 ? 0 : 1 + r->other) & 1) && (r->axis == 2 || !r->other) && !strcmp(n, "numFmt") && same(xml_attr(x, "sourceLinked"), "0") && (a = xml_attr(x, "formatCode")))
		keep(r->axis != 2 ? &r->p->xfmt : r->other ? &r->p->zfmt : &r->p->fmt, a);
	else
		return 0;
	return 1;
}

static void series_value(Reading *r, const char *n, const char *up2, int on)   /* (a cell, a name, a number or how it's written) */
{
	r->text = on;
	if (!on && r->t.n) {
		if (*n == 'f' && !n[1])
			keep(&r->s->ref[r->what - NAME + REF_NAME], r->t.p);
		else if (r->what == NAME && *n == 'v')
			keep(&r->s->name, r->t.p);
		else if (*n == 'f' && r->what == VALS && r->now && !r->now->fmt)   /* (its axis isn't said yet) */
			keep(&r->now->fmt, r->t.p);
		else if (*n == 'f' && r->what == CATS)
			keep(r->p->kind == CH_SCATTER && !r->p->xfmt ? &r->p->xfmt : &r->catfmt, r->t.p);
		else if (r->values && *n == 'v' && !r->level && r->pt >= 0) {
			double d = 0;
			int is = number(r->t.p, &d), num = !strncmp(up2, "num", 3);
			if (r->what == VALS && is)
				put_num(&r->v[r->p->m - 1], r->pt, d);
			else if (r->what == CATS && r->p->kind == CH_SCATTER && is)
				put_num(&r->xs[r->p->m - 1], r->pt, d);
			else if (r->what == CATS && r->p->kind != CH_SCATTER && r->p->m == 1) {
				put_word(&r->cat, r->pt, r->t.p);
				if (is && num)   /* (written as its axis says, further on) */
					put_num(&r->dates, r->pt, d);
			}
		}
	}
	r->t.n = 0;
}

static void chart_part(Reading *r, const char *n, const char *a, const char *up, const char *up2, int on, int yes)
{
	if (!strcmp(n, "tx") && r->s && !strcmp(up, "ser"))
		r->what = on ? NAME : NO;
	else if (r->s && !strcmp(up, "ser") && (!strcmp(n, "cat") || !strcmp(n, "xVal")))
		r->what = on ? CATS : NO, r->level = 0;
	else if (r->s && !strcmp(up, "ser") && (!strcmp(n, "val") || !strcmp(n, "yVal")))
		r->what = on ? VALS : NO;
	else if (!strcmp(n, "dLbls"))
		r->labels = on;
	else if (r->labels && yes && (!strcmp(n, "showVal") || !strcmp(n, "showPercent") || !strcmp(n, "showCatName")))
		r->p->labels |= n[4] == 'V' ? SAY_VALUE : n[4] == 'P' ? SAY_PART : SAY_NAME;
	else if (!strcmp(n, "barDir") && same(a, "bar") && r->now && r->now->kind == CH_COLUMN)
		r->now->kind = CH_BAR, r->p->kind = r->g[0].kind;
	else if (!strcmp(n, "radarStyle") && a)
		r->p->filled = !strcmp(a, "filled"), r->usual_marks |= !strcmp(a, "marker");
	else if (!strcmp(n, "grouping") && a && r->now)
		r->now->pile = !strcmp(a, "stacked") ? CH_STACKED : !strcmp(a, "percentStacked") ? CH_FULL : CH_SIDE;
	else if (!strcmp(n, "marker") && !strcmp(up, "lineChart"))
		r->usual_marks |= yes;
	else if (!strcmp(n, "marker"))
		r->marker = on;
	else if (r->marker && !strcmp(n, "symbol") && a)
		strcmp(a, "none") ? (r->p->points = 1) : (r->unmarked = 1);
	else if (!strcmp(n, "legend") && on)
		r->p->legend = CH_RIGHT;
	else if (!strcmp(n, "legendPos") && a)
		r->p->legend = *a == 'b' ? CH_BELOW : *a == 't' && !a[1] ? CH_ABOVE : CH_RIGHT;
	else if (!strcmp(n, "dPt"))
		r->point = -1;
	else if (on && !strcmp(n, "idx") && !strcmp(up, "dPt") && a)
		r->point = atoi(a);
	else if (!strcmp(n, "lvl") && !on)
		r->level++;
	else if (on && !strcmp(n, "pt") && r->what)
		r->pt = (a = xml_attr(&r->in.x, "idx")) ? atoi(a) : -1;
	else if (r->what && r->s && (!strcmp(n, "f") || !strcmp(n, "v") || !strcmp(n, "formatCode")))
		series_value(r, n, up2, on);
	else if (r->title && !strcmp(n, "t"))
		r->text = on, r->own = 1;
	else if (r->title && !on && !strcmp(n, "p") && r->t.n)
		add(&r->t, " ", 1);
}

static void title_ended(Reading *r)
{
	while (r->t.n && r->t.p[r->t.n - 1] == ' ')
		r->t.p[--r->t.n] = 0;
	char **to = r->axis == 0 ? &r->p->title : r->axis == 1 ? &r->p->xname : r->other ? &r->p->zname : &r->p->yname;
	if (!*to && (r->axis != 1 || !r->other))
		keep(to, r->t.p);
	r->t.n = 0;
}

/* those that don't go with the first are shown as it is */
static void kinds_settled(Reading *r)
{
	for (int k = 0, two = 0; k < r->ng; k++) {
		int own = r->g[k].kind == r->g[0].kind ? r->g[k].pile != r->g[0].pile : mixes(r->g[k].kind) && mixes(r->g[0].kind);
		r->odd |= r->g[k].kind != r->g[0].kind && !own;
		char **fmt = r->g[k].second ? &r->p->zfmt : &r->p->fmt;
		if (!*fmt && r->g[k].fmt)
			keep(fmt, r->g[k].fmt);
		free(r->g[k].fmt), two |= r->g[k].second;
		for (int i = r->g[k].first; i < (k + 1 < r->ng ? r->g[k + 1].first : r->p->m); i++)
			r->p->s[i].as = own && mixes(r->g[k].kind) ? r->g[k].kind + 1 : 0, r->p->s[i].pile = r->g[k].pile, r->p->s[i].second = r->g[k].second;
		if (k == r->ng - 1 && two && (r->at[0] == 'r' || r->at[0] == 't') && (r->at[1] == 'l' || r->at[1] == 'b'))
			sides_swapped(r->p);
	}
	r->p->stack = r->p->kind <= CH_AREA && r->ng ? r->g[0].pile : 0;
	r->p->points |= !r->unmarked && (r->p->kind == CH_SCATTER || r->usual_marks);
	settled(r->p);
}

/* what's been read, as the chart has it */
static void put_together(Reading *r)
{
	kinds_settled(r);
	for (int j = 0; j < r->dates.n; j++)
		if (!isnan(r->dates.v[j])) {
			const char *how = r->p->xfmt ? r->p->xfmt : r->catfmt;
			char b[128];
			fmt_number(r->dates.v[j], same(how, "General") ? NULL : how, r->p->days, b, sizeof b), put_word(&r->cat, j, b);
		}
	free(r->dates.v), free(r->catfmt);
	if (same(r->p->fmt, "General"))
		free(r->p->fmt), r->p->fmt = NULL;
	if (same(r->p->xfmt, "General"))
		free(r->p->xfmt), r->p->xfmt = NULL;
	if (same(r->p->zfmt, "General"))
		free(r->p->zfmt), r->p->zfmt = NULL;
	if ((r->untitled || !r->deleted) && r->p->m == 1 && r->p->s[0].name && !r->p->title)   /* (a title of no words of its own: its series' name) */
		keep(&r->p->title, r->p->s[0].name);
	if (!r->headed && r->sized)
		r->p->head = r->p->size * 1.2;
	if (r->values)
		squared(r->p, r->v, r->xs, &r->cat);
	int some = 0;
	for (int j = 0; r->slice && j < r->p->n; j++)
		some |= r->slice[j] != 0;
	if (some && r->p->n)
		r->p->slice = r->slice, r->slice = NULL;
}

int plot_in_xml(const Zip *z, const char *path, const uint32_t *theme, int values, Plot *p)
{
	Reading r = {.in = {.theme = theme}, .p = p, .values = values, .pt = -1, .point = -1, .deleted = -1};
	In *in = &r.in;
	Xml *x = &in->x;
	ZipIn f;
	int k;
	if (zip_entry(z, path, &f) != 0)
		return -1;
	p->legend = CH_NO_LEGEND, p->grid = 0;
	xml_open(x, zip_read, &f);
	while ((k = xml_next(x)) > 0) {
		if (k == XML_TEXT) {
			if (r.text)
				add(&r.t, x->text, x->ntext);
			continue;
		}
		const char *n = local(x->name), *a = k == XML_START ? xml_attr(x, "val") : NULL, *size;
		int on = k == XML_START, yes = on && (!a || *a == '1' || *a == 't');   /* (one that says nothing is so) */
		if (on && in->deep < DEEP - 1)
			snprintf(in->up[in->deep], sizeof *in->up, "%s", n);
		const char *up = in->deep > 0 ? above(in, on ? 1 : 2) : "", *up2 = in->deep > 1 ? above(in, on ? 2 : 3) : "";
		in->deep += on ? 1 : in->deep > 0 ? -1 : 0;
		if (on)
			kind_begun(&r, n);
		if (color_part(&r, n, up, up2, on))
			continue;
		if (on && (!strcmp(n, "defRPr") || !strcmp(n, "rPr")) && (size = xml_attr(x, "sz")) && !r.s && !r.labels)
			letters_size(&r, size);
		if (on && !strcmp(n, "date1904") && yes)
			p->days = 1462;
		if (!strcmp(n, "title"))
			r.title = on ? r.axis ? r.axis + 1 : 1 : 0, r.t.n = on ? 0 : r.t.n, r.own = on ? 0 : r.own, r.untitled |= !on && !r.axis && !r.own;
		if (!strcmp(n, "autoTitleDeleted") && on)
			r.deleted = yes;
		if (!strcmp(n, "ser")) {
			series_in(&r, on);
			continue;
		}
		if (!axis_part(&r, n, a, up, on, yes))
			chart_part(&r, n, a, up, up2, on, yes);
		if (!on && !strcmp(n, "title") && r.t.n)
			title_ended(&r);
	}
	int bad = k < 0 || f.bad || !r.kinds;
	xml_close(x), zip_end(&f), free(r.t.p);
	put_together(&r);
	for (int i = 0; i < p->m; i++)
		free(r.v[i].v), free(r.xs[i].v);
	for (int j = 0; j < r.cat.n; j++)
		free(r.cat.t[j]);
	free(r.v), free(r.xs), free(r.cat.t), free(r.slice);
	return bad ? -1 : r.odd;
}

static void words(ZipOut *z, const char *t) { zip_text(z, t, strlen(t)); }
static void put_double(ZipOut *z, double v)   /* (as short as says it exactly) */
{
	char b[40];
	for (int d = 15; d <= 17; d++)
		if (snprintf(b, sizeof b, "%.*g", d, v), strtod(b, NULL) == v)
			break;
	zip_put(z, b);
}

static void rich(ZipOut *z, const char *t, double size, int turned)
{
	int sz = (int)lround(size * 100);
	zip_printf(z, "<c:title><c:tx><c:rich><a:bodyPr%s/><a:p><a:pPr><a:defRPr sz=\"%d\" b=\"1\"/></a:pPr><a:r><a:rPr sz=\"%d\" b=\"1\"/><a:t>", turned ? " rot=\"-5400000\" vert=\"horz\"" : "", sz, sz);
	words(z, t);
	zip_put(z, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
}

static void color_out(ZipOut *z, uint32_t c, int line)
{
	zip_printf(z, line ? "<c:spPr><a:ln w=\"28575\" cap=\"rnd\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill><a:round/></a:ln></c:spPr>" : "<c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></c:spPr>", c & 0xffffff);
}

static uint32_t series_color(const Plot *p, int i) { return p->s[i].color ? p->s[i].color : plot_color(p, i); }
static uint32_t slice_color(const Plot *p, int j) { return p->slice && p->slice[j] ? p->slice[j] : plot_color(p, j); }

/* where a series' part is in the table that's written with the chart (OpenDocument's), or in its workbook: what they're of,
 * then each series' (its x before it, in a scatter chart) */
static void column_of(const Plot *p, int i, int which, char n[8])
{
	int c = which == REF_CATS && p->kind != CH_SCATTER ? 0 : p->kind == CH_SCATTER ? 2 * i + 1 + (which != REF_CATS) : i + 1;
	c < 26 ? (void)snprintf(n, 8, "%c", 'A' + c) : (void)snprintf(n, 8, "%c%c", 'A' + (c / 26 - 1) % 26, 'A' + c % 26);
}

/* the cells a series says it's from, or (book) those of the chart's workbook; NULL: none, it's itself that's written */
static const char *cells_of(const Plot *p, int i, int which, int book, char b[80])
{
	char c[8];
	if (p->s[i].ref[which] || !book)
		return p->s[i].ref[which];
	column_of(p, i, which, c);
	snprintf(b, 80, which == REF_NAME ? "Sheet1!$%s$1" : "Sheet1!$%s$2:$%s$%d", c, c, p->n + 1);
	return b;
}

/* so many values, or what they're of: the cells they're in, themselves, or both; fmt: how they're written (NULL: as they come) */
static void values_out(ZipOut *z, const char *as, const char *ref, const double *v, char *const *t, int n, int numbers, const char *fmt)
{
	if (!ref && !v && !t)
		return;
	zip_printf(z, "<c:%s><c:%s%s>", as, numbers ? "num" : "str", ref ? "Ref" : "Lit");
	if (ref)
		zip_put(z, "<c:f>"), words(z, ref), zip_put(z, "</c:f>");
	if (v || t) {
		if (ref)
			zip_printf(z, "<c:%sCache>", numbers ? "num" : "str");
		if (numbers)
			zip_put(z, "<c:formatCode>"), words(z, fmt ? fmt : "General"), zip_put(z, "</c:formatCode>");
		zip_printf(z, "<c:ptCount val=\"%d\"/>", n);
		for (int j = 0; j < n; j++)
			if (t ? *t[j] != 0 : !isnan(v[j]))
				zip_printf(z, "<c:pt idx=\"%d\"><c:v>", j), t ? words(z, t[j]) : put_double(z, v[j]), zip_put(z, "</c:v></c:pt>");
		if (ref)
			zip_printf(z, "</c:%sCache>", numbers ? "num" : "str");
	}
	zip_printf(z, "</c:%s%s></c:%s>", numbers ? "num" : "str", ref ? "Ref" : "Lit", as);
}

static int is_second(const Plot *c)   /* (some of it is by the axis at the other side) */
{
	int two = 0;
	for (int i = 0; i < c->m; i++)
		two |= plot_second(c, i);
	return two;
}

/* one kind's series, those by one of the axes; nothing when there are none */
static void kind_out(ZipOut *z, const Plot *c, int kind, int second, int book)
{
	static const char *const group[] = {"clustered", "stacked", "percentStacked"}, *const plot[CH_KINDS] = {"barChart", "barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart", "radarChart"};
	int bars = kind == CH_COLUMN || kind == CH_BAR, round = kind == CH_PIE || kind == CH_RING, xy = kind == CH_SCATTER, net = kind == CH_RADAR, line = kind == CH_LINE || xy || (net && !c->filled), n = 0, pile = 0;
	for (int i = c->m - 1; i >= 0; i--)
		if (plot_kind(c, i) == kind && plot_second(c, i) == second)
			n++, pile = plot_pile(c, i);
	if (!n && (second || kind != c->kind))
		return;
	zip_printf(z, "<c:%s>", plot[kind]);
	if (bars)
		zip_printf(z, "<c:barDir val=\"%s\"/>", kind == CH_BAR ? "bar" : "col");
	if (xy || net)
		zip_put(z, xy ? "<c:scatterStyle val=\"lineMarker\"/>" : c->filled ? "<c:radarStyle val=\"filled\"/>" : "<c:radarStyle val=\"marker\"/>");
	else if (!round)
		zip_printf(z, "<c:grouping val=\"%s\"/>", pile ? group[pile] : bars ? "clustered" : "standard");
	zip_printf(z, "<c:varyColors val=\"%d\"/>", round);
	for (int i = 0; i < c->m; i++) {
		const PlotSeries *s = &c->s[i];
		if (plot_kind(c, i) != kind || plot_second(c, i) != second)
			continue;
		char b[80];
		const char *ref = s->name || s->ref[REF_NAME] ? cells_of(c, i, REF_NAME, book, b) : NULL;
		zip_printf(z, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", i, i);
		if (ref)
			values_out(z, "tx", ref, NULL, s->name && book ? &s->name : NULL, 1, 0, NULL);
		else if (s->name)
			zip_put(z, "<c:tx><c:v>"), words(z, s->name), zip_put(z, "</c:v></c:tx>");
		if (xy && !c->joined)
			zip_put(z, "<c:spPr><a:ln w=\"19050\"><a:noFill/></a:ln></c:spPr>");
		else if (!round)
			color_out(z, series_color(c, i), line);
		if (bars)
			zip_put(z, "<c:invertIfNegative val=\"0\"/>");
		if (line && ((xy && !c->joined) || c->points)) {
			zip_put(z, "<c:marker><c:symbol val=\"circle\"/><c:size val=\"6\"/>"), color_out(z, series_color(c, i), 0), zip_put(z, "</c:marker>");
		} else if (line)
			zip_put(z, "<c:marker><c:symbol val=\"none\"/></c:marker>");
		for (int j = 0; round && !i && j < c->n && j < 60; j++) {
			zip_printf(z, "<c:dPt><c:idx val=\"%d\"/><c:bubble3D val=\"0\"/>", j);
			color_out(z, slice_color(c, j), 0), zip_put(z, "</c:dPt>");
		}
		if (c->labels)
			zip_printf(z, "<c:dLbls><c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"%d\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", (c->labels & SAY_VALUE) != 0, (c->labels & SAY_NAME) != 0, (c->labels & SAY_PART) != 0);
		if (xy)
			values_out(z, "xVal", s->x || !book ? cells_of(c, i, REF_CATS, book, b) : NULL, s->x, NULL, c->n, !s->ref[REF_CATS] || s->dates, c->xfmt);
		else
			values_out(z, "cat", c->cat || !book ? cells_of(c, i, REF_CATS, book, b) : NULL, NULL, c->cat, c->n, s->ref[REF_CATS] && s->dates, NULL);
		values_out(z, xy ? "yVal" : "val", cells_of(c, i, REF_VALS, book, b), s->v, NULL, c->n, 1, plot_second(c, i) ? c->zfmt : c->fmt);
		if (kind == CH_LINE || xy)
			zip_put(z, "<c:smooth val=\"0\"/>");
		zip_put(z, "</c:ser>");
	}
	if (bars)
		zip_printf(z, "<c:gapWidth val=\"%d\"/>%s", 43 * (pile || !n ? 1 : n > 11 ? 11 : n), pile ? "<c:overlap val=\"100\"/>" : "");
	if (kind == CH_LINE)
		zip_put(z, "<c:marker val=\"1\"/>");
	if (round)
		zip_put(z, kind == CH_RING ? "<c:firstSliceAng val=\"0\"/><c:holeSize val=\"55\"/>" : "<c:firstSliceAng val=\"0\"/>");
	else
		zip_printf(z, "<c:axId val=\"%d\"/><c:axId val=\"%d\"/>", 1001 + 2 * second, 1002 + 2 * second);
	zip_printf(z, "</c:%s>", plot[kind]);
}

/* what they're of (up 0), or how much (1) */
static void axis_out(ZipOut *z, const Plot *c, int up, int second)
{
	const char *t = !up ? second ? NULL : c->xname : second ? c->zname : c->yname;
	int bar = c->kind == CH_BAR, xy = c->kind == CH_SCATTER, slide = c->back == 0, foot = bar == up, vals = up || xy, low = !up ? X_LOW : second ? Z_LOW : Y_LOW, set = c->fixed >> low & (vals ? 7 : 0), only = 1;
	int hide = up ? c->hide >> (1 + second) & 1 : second || (c->hide & 1);   /* (the second kinds' of what: the same as the first's) */
	for (int i = 0; i < c->m; i++)
		only &= plot_kind(c, i) == CH_AREA;
	int full = c->m > 0;
	for (int i = 0; i < c->m; i++)
		full &= plot_second(c, i) != second || plot_pile(c, i) == CH_FULL;
	zip_printf(z, "<c:%s><c:axId val=\"%d\"/><c:scaling><c:orientation val=\"%s\"/>", vals ? "valAx" : "catAx", 1001 + up + 2 * second, bar && !up ? "maxMin" : "minMax");
	for (int k = 1; k >= 0; k--)
		if (set >> k & 1)
			zip_put(z, k ? "<c:max val=\"" : "<c:min val=\""), put_double(z, c->lim[low + k]), zip_put(z, "\"/>");
	zip_printf(z, "</c:scaling><c:delete val=\"%d\"/><c:axPos val=\"%s\"/>", hide, up && second ? foot ? "t" : "r" : foot ? "b" : "l");
	if (c->grid && !second && (vals || c->kind == CH_RADAR))
		zip_put(z, "<c:majorGridlines><c:spPr><a:ln w=\"6350\"><a:solidFill><a:srgbClr val=\"D6D6D6\"/></a:solidFill></a:ln></c:spPr></c:majorGridlines>");
	if (t && *t && c->kind != CH_RADAR)
		rich(z, t, c->size, !foot);
	const char *fmt = up && full ? "0%" : slide && vals ? !up ? c->xfmt : second ? c->zfmt : c->fmt : NULL;   /* (a sheet's come with its cells) */
	zip_put(z, "<c:numFmt formatCode=\""), words(z, fmt ? fmt : "General");
	zip_printf(z, "\" sourceLinked=\"%d\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"%s\"/><c:crossAx val=\"%d\"/><c:crosses val=\"%s\"/>", !fmt, vals ? "nextTo" : "low", 1002 - up + 2 * second, up && bar != second ? "max" : "autoZero");
	if (!vals)
		zip_put(z, "<c:auto val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl val=\"0\"/>");
	else if (up)
		zip_printf(z, "<c:crossBetween val=\"%s\"/>", (only && c->kind != CH_RADAR) || xy ? "midCat" : "between");
	if (set & 4 && c->lim[low + 2] > 0)
		zip_put(z, "<c:majorUnit val=\""), put_double(z, c->lim[low + 2]), zip_put(z, "\"/>");
	zip_printf(z, "</c:%s>", vals ? "valAx" : "catAx");
}

void plot_out_xml(ZipOut *z, const Plot *c, const char *book)
{
	static const int order[] = {CH_AREA, CH_COLUMN, CH_BAR, CH_LINE, CH_PIE, CH_RING, CH_SCATTER, CH_RADAR};
	int two = is_second(c), slide = c->back == 0;   /* (slide: it's on whatever is behind it) */
	zip_put(z, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
	           "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><c:roundedCorners val=\"0\"/><c:chart>");
	if (c->title && *c->title)
		rich(z, c->title, c->head, 0);
	zip_printf(z, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/>", !c->title || !*c->title);
	for (int second = 0; second <= two; second++)
		for (size_t k = 0; k < sizeof order / sizeof *order; k++)
			kind_out(z, c, order[k], second, book != NULL);
	for (int second = 0; second <= two && c->kind != CH_PIE && c->kind != CH_RING; second++)
		for (int i = 0; i < 2; i++)
			axis_out(z, c, second ? !i : i, second);   /* (what the second's are of last, as others write it) */
	zip_put(z, "</c:plotArea>");
	if (c->legend)
		zip_printf(z, "<c:legend><c:legendPos val=\"%s\"/><c:overlay val=\"0\"/></c:legend>", c->legend == CH_BELOW ? "b" : c->legend == CH_ABOVE ? "t" : "r");
	zip_put(z, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart>");
	if (slide)
		zip_printf(z, "<c:spPr><a:noFill/><a:ln><a:noFill/></a:ln></c:spPr><c:txPr><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr sz=\"%d\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></a:defRPr></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr>", (int)lround(c->size * 100), c->ink & 0xffffff);
	if (book)
		zip_printf(z, "<c:externalData r:id=\"%s\"><c:autoUpdate val=\"0\"/></c:externalData>", book);
	zip_put(z, "</c:chartSpace>");
}

#define SPREAD "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
#define OPENXML "http://schemas.openxmlformats.org/package/2006/"
#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define SHEET_TYPE "application/vnd.openxmlformats-officedocument.spreadsheetml."

static void cell_out(ZipOut *z, const char *col, int row, const char *t, double v, int look)
{
	if (t ? !*t : isnan(v))
		return;
	zip_printf(z, "<c r=\"%s%d\"", col, row);
	if (t)
		zip_put(z, " t=\"inlineStr\"><is><t xml:space=\"preserve\">"), words(z, t), zip_put(z, "</t></is></c>");
	else
		zip_printf(z, " s=\"%d\"><v>", look), put_double(z, v), zip_put(z, "</v></c>");
}

int plot_book(ZipOut *to, const Plot *p)
{
	ZipOut *z = zip_make(NULL);
	const char *const fmt[] = {p->fmt, p->zfmt, p->xfmt};
	int xy = p->kind == CH_SCATTER;
	char col[8];
	if (!z)
		return zip_make_into(NULL, to);
	zip_begin(z, "[Content_Types].xml", 1);
	zip_put(z, HEAD "<Types xmlns=\"" OPENXML "content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	           "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" SHEET_TYPE "sheet.main+xml\"/><Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"" SHEET_TYPE "worksheet+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"" SHEET_TYPE "styles+xml\"/></Types>");
#define DOC_REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
	zip_begin(z, "_rels/.rels", 1);
	zip_put(z, HEAD "<Relationships xmlns=\"" OPENXML "relationships\"><Relationship Id=\"rId1\" Type=\"" DOC_REL "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
	zip_begin(z, "xl/_rels/workbook.xml.rels", 1);
	zip_put(z, HEAD "<Relationships xmlns=\"" OPENXML "relationships\"><Relationship Id=\"rId1\" Type=\"" DOC_REL "/worksheet\" Target=\"worksheets/sheet1.xml\"/><Relationship Id=\"rId2\" Type=\"" DOC_REL "/styles\" Target=\"styles.xml\"/></Relationships>");
	zip_begin(z, "xl/workbook.xml", 1);
	zip_put(z, HEAD "<workbook xmlns=\"" SPREAD "\" xmlns:r=\"" DOC_REL "\"><sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");
	zip_begin(z, "xl/styles.xml", 1);
	zip_put(z, HEAD "<styleSheet xmlns=\"" SPREAD "\"><numFmts count=\"3\">");
	for (int i = 0; i < 3; i++)
		zip_printf(z, "<numFmt numFmtId=\"%d\" formatCode=\"", 164 + i), words(z, fmt[i] ? fmt[i] : "General"), zip_put(z, "\"/>");
	zip_put(z, "</numFmts><fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts><fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills><borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
	           "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"4\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>");
	for (int i = 0; i < 3; i++)
		zip_printf(z, "<xf numFmtId=\"%d\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>", 164 + i);
	zip_put(z, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>");
	zip_begin(z, "xl/worksheets/sheet1.xml", 1);
	zip_put(z, HEAD "<worksheet xmlns=\"" SPREAD "\"><sheetData>");
	for (int j = 0; j <= p->n; j++) {   /* (the series' names in the first row) */
		zip_printf(z, "<row r=\"%d\">", j + 1);
		if (j && p->cat && !xy)
			cell_out(z, "A", j + 1, p->cat[j - 1], 0, 0);
		for (int i = 0; i < p->m; i++) {
			const PlotSeries *s = &p->s[i];
			if (xy && j && s->x)
				column_of(p, i, REF_CATS, col), cell_out(z, col, j + 1, NULL, s->x[j - 1], 3);
			column_of(p, i, REF_VALS, col);
			if (j ? s->v != NULL : s->name != NULL)
				cell_out(z, col, j + 1, j ? NULL : s->name, j ? s->v[j - 1] : 0, 1 + plot_second(p, i));
		}
		zip_put(z, "</row>");
	}
	zip_put(z, "</sheetData></worksheet>");
	return zip_make_into(z, to);
}

/* ---------- OpenDocument ---------- */

static const char *const classes[CH_KINDS] = {"chart:bar", "chart:bar", "chart:line", "chart:area", "chart:circle", "chart:ring", "chart:scatter", "chart:radar"};

static int kind_named(const char *n, int *filled)   /* (CH_KINDS: none of ours) */
{
	int i = 0;
	*filled = !strcmp(n, "chart:filled-radar");
	while (!*filled && i < CH_KINDS && strcmp(classes[i], n))
		i++;
	return *filled ? CH_RADAR : i;
}

/* the chart's own table, as it's read: enough of it for what charts show */
enum { ROWS_MOST = POINTS + 1, COLS_MOST = 2 * SERIES + 1, CELLS_MOST = 1 << 20 };
typedef struct { int r, c; double v; char *t; } TableCell;
typedef struct { TableCell *c; int n, cap; } Table;

static int by_place(const void *a, const void *b)
{
	const TableCell *p = a, *q = b;
	return p->r != q->r ? p->r - q->r : p->c - q->c;
}

static const TableCell *cell_at(const Table *t, int r, int c)
{
	return t->n ? bsearch(&(TableCell){.r = r, .c = c}, t->c, (size_t)t->n, sizeof *t->c, by_place) : NULL;
}

/* "local-table.$B$2:.$B$5": its corners, 0 when it isn't one */
static int range_in(const char *s, int q[4])
{
	int k = 0;
	for (const char *p = s ? strrchr(s, '.') : NULL; s && k < 2; k++) {
		const char *a = k ? strchr(s, ':') : NULL;
		p = k ? a ? strrchr(a, '.') ? strrchr(a, '.') : a : NULL : s;
		if (!p)
			break;
		if (!k) {
			const char *end = strchr(s, ':') ? strchr(s, ':') : s + strlen(s);
			for (const char *d = s; d < end; d++)
				p = *d == '.' ? d : p;
		}
		p += *p == '.' || *p == ':';
		int c = 0, r = 0;
		p += *p == '$';
		for (; *p >= 'A' && *p <= 'Z' && c < 20000; p++)
			c = c * 26 + *p - 'A' + 1;
		p += *p == '$';
		for (; *p >= '0' && *p <= '9' && r < 10000000; p++)
			r = r * 10 + *p - '0';
		if (!c || !r)
			return 0;
		q[2 * k] = r - 1, q[2 * k + 1] = c - 1;
	}
	if (k == 1)
		q[2] = q[0], q[3] = q[1];
	return k > 0 && q[2] >= q[0] && q[3] >= q[1];
}

static int range_n(const int q[4])
{
	double n = ((double)q[2] - q[0] + 1) * ((double)q[3] - q[1] + 1);
	return n > POINTS ? POINTS : (int)n;
}
static const TableCell *range_cell(const Table *t, const int q[4], int i)
{
	int w = q[3] - q[1] + 1;
	return cell_at(t, q[0] + i / w, q[1] + i % w);
}

/* what the chart shows, from its own table */
static void from_table(Plot *p, const Table *t)
{
	Nums *v = calloc((size_t)p->m + 1, sizeof *v), *x = calloc((size_t)p->m + 1, sizeof *x);
	Words cat = {0};
	int q[4];
	if (!v || !x)
		abort();
	for (int i = 0; i < p->m; i++) {
		PlotSeries *s = &p->s[i];
		const TableCell *c;
		if (range_in(s->ref[REF_NAME], q) && (c = range_cell(t, q, 0)) && c->t)
			keep(&s->name, c->t);
		for (int j = 0, n = range_in(s->ref[REF_VALS], q) ? range_n(q) : 0; j < n; j++)
			put_num(&v[i], j, (c = range_cell(t, q, j)) ? c->v : NAN);
		for (int j = 0, n = (p->kind == CH_SCATTER || !i) && range_in(s->ref[REF_CATS], q) ? range_n(q) : 0; j < n; j++) {
			c = range_cell(t, q, j);
			if (p->kind == CH_SCATTER)
				put_num(&x[i], j, c ? c->v : NAN);
			else {
				char b[128];
				if (c && p->xfmt && !isnan(c->v))   /* (a date) */
					fmt_number(c->v, p->xfmt, 0, b, sizeof b);
				put_word(&cat, j, c && p->xfmt && !isnan(c->v) ? b : c && c->t ? c->t : "");
			}
		}
	}
	squared(p, v, x, &cat);
	for (int i = 0; i < p->m; i++)
		free(v[i].v), free(x[i].v);
	for (int j = 0; j < cat.n; j++)
		free(cat.t[j]);
	free(v), free(x), free(cat.t);
}

static void date_part(char *fmt, const char *t)   /* (fmt: a Day's) */
{
	if (strlen(fmt) + strlen(t) < 90)
		strcat(fmt, t);
}

typedef struct { char name[64]; int upright, stacked, full, points, labels, hidden, fixed, bare; uint32_t fill, line, words; double lim[3], size; char how[64]; } Look;
typedef struct { char name[64], fmt[96]; } Day;   /* (a way of writing dates, or parts of a hundred) */

/* a chart's document as it's read: its styles, the axis we're at, its series, and its own table */
typedef struct {
	Plot *p;
	int values;
	Look *look; int nlook;
	Day *day; int ndays, saying;          /* (saying: within one of those: 1 dates, 2 parts) */
	Str t; int text;                      /* (words being read, that are wanted) */
	int dim, title, any, odd;             /* (dim: which axis we're in, -1 none; any: there's a chart; odd: it's of a kind that's shown as another) */
	char *cats;
	PlotSeries *s;
	uint32_t *slice; int slices;
	Table tab;
	int table, row, col, down, wide;      /* (in its table, and where; down, wide: how many rows, or cells, alike) */
	double cell;
} OdfReading;

/* a style's own, or a way of writing numbers. 0: it's something else */
static int look_part(OdfReading *r, const Xml *x, const char *g, int on)
{
	const char *a;
	if (on && !strcmp(g, "style:style") && (a = xml_attr(x, "style:name"))) {
		if (!(r->look = realloc(r->look, (size_t)(r->nlook + 1) * sizeof *r->look)))
			abort();
		r->look[r->nlook] = (Look){.points = -1};
		snprintf(r->look[r->nlook].name, sizeof r->look->name, "%s", a);
		snprintf(r->look[r->nlook++].how, sizeof r->look->how, "%s", (a = xml_attr(x, "style:data-style-name")) ? a : "");
	} else if (!strcmp(g, "number:date-style") || !strcmp(g, "number:percentage-style")) {
		r->saying = on && (a = xml_attr(x, "style:name")) ? 1 + (g[7] == 'p') : 0;
		if (r->saying && !(r->day = realloc(r->day, (size_t)(r->ndays + 1) * sizeof *r->day)))
			abort();
		if (r->saying)
			r->day[r->ndays] = (Day){.fmt = {r->saying == 2 ? '0' : 0, '%'}}, snprintf(r->day[r->ndays++].name, sizeof r->day->name, "%s", a);
	} else if (r->saying == 2) {
		int places = on && !strcmp(g, "number:number") && (a = xml_attr(x, "number:decimal-places")) ? atoi(a) : 0;
		if (places > 0)
			snprintf(r->day[r->ndays - 1].fmt, sizeof r->day->fmt, "0.%.*s%%", places > 8 ? 8 : places, "00000000");
	} else if (r->saying && !strcmp(g, "number:text")) {
		r->text = on;
		if (!on && r->t.n == 1 && strchr("/-. ,:", *r->t.p))
			date_part(r->day[r->ndays - 1].fmt, r->t.p);
		r->t.n = 0;
	} else if (r->saying && on) {
		int full = same(xml_attr(x, "number:style"), "long"), named = same(xml_attr(x, "number:textual"), "true");
		date_part(r->day[r->ndays - 1].fmt, !strcmp(g, "number:day") ? full ? "dd" : "d" : !strcmp(g, "number:month") ? named ? full ? "mmmm" : "mmm" : full ? "mm" : "m" : !strcmp(g, "number:year") ? full ? "yyyy" : "yy" : "");
	} else if (on && r->nlook && !strcmp(g, "style:chart-properties")) {
		static const char *const ends[] = {"chart:minimum", "chart:maximum", "chart:interval-major"};
		Look *q = &r->look[r->nlook - 1];
		q->upright = (a = xml_attr(x, "chart:vertical")) && *a == 't';
		q->stacked = (a = xml_attr(x, "chart:stacked")) && *a == 't';
		q->full = (a = xml_attr(x, "chart:percentage")) && *a == 't';
		if ((a = xml_attr(x, "chart:symbol-type")))
			q->points = strcmp(a, "none") != 0;
		if ((a = xml_attr(x, "chart:data-label-number")))
			q->labels = (strstr(a, "value") ? SAY_VALUE : 0) | (strstr(a, "percentage") ? SAY_PART : 0);
		q->labels |= same(xml_attr(x, "chart:data-label-text"), "true") ? SAY_NAME : 0;
		q->hidden = same(xml_attr(x, "chart:display-label"), "false");
		for (int i = 0; i < 3; i++)
			q->fixed |= number(xml_attr(x, ends[i]), &q->lim[i]) << i;
	} else if (on && r->nlook && !strcmp(g, "style:graphic-properties")) {
		if ((a = xml_attr(x, "draw:fill-color")) && *a == '#' && !same(xml_attr(x, "draw:fill"), "none"))
			r->look[r->nlook - 1].fill = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
		r->look[r->nlook - 1].bare |= same(xml_attr(x, "draw:stroke"), "none");
		if ((a = xml_attr(x, "svg:stroke-color")) && *a == '#')
			r->look[r->nlook - 1].line = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
	} else if (on && r->nlook && !strcmp(g, "style:text-properties")) {
		if ((a = xml_attr(x, "fo:font-size")) && strstr(a, "pt"))
			r->look[r->nlook - 1].size = strtod(a, NULL);
		if ((a = xml_attr(x, "fo:color")) && *a == '#')
			r->look[r->nlook - 1].words = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
	} else
		return 0;
	return 1;
}

static void axis_in(OdfReading *r, const Xml *x, const Look *l, int on)
{
	const char *a;
	int far = same(xml_attr(x, "chart:name"), "secondary-y") || same(xml_attr(x, "chart:name"), "secondary-x");
	r->dim = !on ? -1 : (a = xml_attr(x, "chart:dimension")) && *a == 'y' ? 1 + far : far ? 3 : 0;   /* (2: how much, at the other side; 3: what they're of, there: the same) */
	if (on && l && r->dim < 3 && r->p->kind != CH_PIE && r->p->kind != CH_RING) {
		int low = r->dim == 2 ? Z_LOW : r->dim ? Y_LOW : X_LOW;
		r->p->hide |= l->hidden << r->dim;
		for (int i = 0; i < r->ndays; i++)
			if (*r->day[i].fmt && !strcmp(r->day[i].name, l->how))
				keep(r->dim == 2 ? &r->p->zfmt : r->dim ? &r->p->fmt : &r->p->xfmt, r->day[i].fmt);
		if (r->dim || r->p->kind == CH_SCATTER)
			memcpy(r->p->lim + low, l->lim, sizeof l->lim), r->p->fixed |= l->fixed << low;
		if (l->size >= 1 && l->size <= 400)
			r->p->size = l->size;
		if (l->words)
			r->p->ink = l->words;
	}
}

static void series_begun(OdfReading *r, const Xml *x, const Look *l)
{
	const char *a;
	if ((a = xml_attr(x, "chart:values-cell-range-address")))
		keep(&r->s->ref[REF_VALS], a);
	if ((a = xml_attr(x, "chart:label-cell-address")))
		keep(&r->s->ref[REF_NAME], a);
	int own = r->p->kind, filled;
	if ((a = xml_attr(x, "chart:class"))) {
		own = kind_named(a, &filled), r->p->filled |= filled;
		if (own != r->p->kind && mixes(own) && mixes(r->p->kind))
			r->s->as = own + 1;
		else if (own != r->p->kind && !(r->p->kind == CH_RING && own == CH_PIE))
			r->odd = 1, own = r->p->kind;
	}
	r->s->second = same(xml_attr(x, "chart:attached-axis"), "secondary-y");
	if (l) {
		r->s->color = own == CH_LINE || own == CH_SCATTER || (own == CH_RADAR && !r->p->filled) ? l->line : l->fill;
		r->p->labels |= l->labels;
		r->p->points |= l->points > 0;
		r->p->joined |= r->p->kind == CH_SCATTER && !l->bare;
	}
}

/* what the chart has: its kind, its axes, its series. l: how it says that looks, or NULL */
static void odf_part(OdfReading *r, const Xml *x, const char *g, const Look *l, int on)
{
	const char *a;
	if (on && !strcmp(g, "chart:chart") && (a = xml_attr(x, "chart:class"))) {
		int i = kind_named(a, &r->p->filled);
		r->odd |= i == CH_KINDS, r->p->kind = i == CH_KINDS ? CH_LINE : i, r->any = 1;
		if (l)
			r->p->back = l->fill;
	} else if (on && !strcmp(g, "chart:legend")) {
		r->p->legend = !(a = xml_attr(x, "chart:legend-position")) ? CH_RIGHT : !strcmp(a, "bottom") ? CH_BELOW : !strcmp(a, "top") ? CH_ABOVE : CH_RIGHT;
		if (l && l->size >= 1 && l->size <= 400)
			r->p->size = l->size;
		if (l && l->words)
			r->p->ink = l->words;
	} else if (on && !strcmp(g, "chart:plot-area") && l) {
		r->p->kind = r->p->kind == CH_COLUMN && l->upright ? CH_BAR : r->p->kind;
		r->p->stack = l->full ? CH_FULL : l->stacked ? CH_STACKED : CH_SIDE;
		r->p->points = l->points > 0;
	} else if (!strcmp(g, "chart:axis"))
		axis_in(r, x, l, on);
	else if (on && !strcmp(g, "chart:grid") && r->dim == 1)
		r->p->grid = 1;
	else if (on && !strcmp(g, "chart:categories") && (a = xml_attr(x, "table:cell-range-address")))
		keep(&r->cats, a);
	else if (!strcmp(g, "chart:series")) {
		r->s = on && r->p->m < SERIES ? plot_series(r->p) : NULL, r->slices = 0;
		if (r->s)
			series_begun(r, x, l);
	} else if (on && r->s && !strcmp(g, "chart:domain") && (a = xml_attr(x, "table:cell-range-address")))
		keep(&r->s->ref[REF_CATS], a);
	else if (on && r->values && r->p->m == 1 && r->s && !strcmp(g, "chart:data-point")) {
		int times = (a = xml_attr(x, "chart:repeated")) ? atoi(a) : 1;
		if (!r->slice && !(r->slice = calloc(POINTS, sizeof *r->slice)))
			abort();
		for (; times > 0 && r->slices < POINTS; times--)
			r->slice[r->slices++] = l ? l->fill : 0;
	} else if (!strcmp(g, "chart:title")) {
		r->title = on, r->t.n = on ? 0 : r->t.n;
		if (on && r->dim < 0 && l && l->size >= 1 && l->size <= 400)
			r->p->head = l->size;
	} else if (!strcmp(g, "text:p") && (r->title || (r->table && r->row >= 0)))
		r->text = on;
}

/* its own copy of the cells. 0: there's nothing more to be read */
static int table_part(OdfReading *r, const Xml *x, const char *g, int on)
{
	const char *a;
	if (on && !strcmp(g, "table:table")) {
		if (!r->values)
			return 0;
		r->table = 1;
	} else if (r->table && !strcmp(g, "table:table-row")) {
		if (on)
			r->row++, r->col = 0, r->down = (a = xml_attr(x, "table:number-rows-repeated")) ? atoi(a) : 1;
		else if (r->down > 1)
			r->row += r->down < ROWS_MOST ? r->down - 1 : ROWS_MOST;
		if (r->row > ROWS_MOST)
			return 0;
	} else if (r->table && !strcmp(g, "table:table-cell")) {
		if (on) {
			r->t.n = 0, r->cell = NAN, r->wide = (a = xml_attr(x, "table:number-columns-repeated")) ? atoi(a) : 1;
			(void)number(xml_attr(x, "office:value"), &r->cell);
			return 1;
		}
		r->text = 0;
		for (int i = 0; i < r->wide && i < COLS_MOST && r->col < COLS_MOST && r->tab.n < CELLS_MOST && (r->t.n || !isnan(r->cell)); i++) {
			if (r->tab.n == r->tab.cap && !(r->tab.c = realloc(r->tab.c, (size_t)(r->tab.cap = r->tab.cap * 2 + 64) * sizeof *r->tab.c)))
				abort();
			r->tab.c[r->tab.n] = (TableCell){r->row, r->col + i, r->cell, NULL};
			if (r->t.n)
				keep(&r->tab.c[r->tab.n].t, r->t.p);
			r->tab.n++;
		}
		r->col += r->wide > 0 && r->wide < COLS_MOST ? r->wide : COLS_MOST, r->t.n = 0;
		if (r->col > COLS_MOST)
			r->col = COLS_MOST;
	}
	return 1;
}

int plot_in_odf(const Zip *z, const char *path, int values, Plot *p)
{
	OdfReading r = {.p = p, .values = values, .dim = -1, .row = -1, .down = 1, .wide = 1, .cell = NAN};
	ZipIn f;
	Xml x;
	int k;
	if (zip_entry(z, path, &f) != 0)
		return -1;
	p->legend = CH_NO_LEGEND, p->grid = 0;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (r.text)
				add(&r.t, x.text, x.ntext);
			continue;
		}
		const char *g = x.name, *a;
		int on = k == XML_START;
		const Look *l = NULL;
		if (on && (a = xml_attr(&x, "chart:style-name")))
			for (int i = 0; i < r.nlook; i++)
				l = !strcmp(r.look[i].name, a) ? &r.look[i] : l;
		if (!look_part(&r, &x, g, on))
			odf_part(&r, &x, g, l, on);
		if (!on && !strcmp(g, "chart:title") && r.t.n && r.dim < 3)
			keep(r.dim < 0 ? &p->title : r.dim == 2 ? &p->zname : r.dim ? &p->yname : &p->xname, r.t.p), r.t.n = 0;
		if (!table_part(&r, &x, g, on))
			break;
	}
	int bad = k < 0 || f.bad || !r.any;
	settled(p);
	xml_close(&x), zip_end(&f), free(r.t.p), free(r.look), free(r.day);
	for (int i = 0; i < p->m; i++)
		if (!p->s[i].ref[REF_CATS]) {
			const char *of = p->kind != CH_SCATTER ? r.cats : i ? p->s[i - 1].ref[REF_CATS] : NULL;
			if (of)
				keep(&p->s[i].ref[REF_CATS], of);
		}
	if (values)
		from_table(p, &r.tab);
	if (r.slice && p->n)
		p->slice = r.slice, r.slice = NULL;
	for (int i = 0; i < r.tab.n; i++)
		free(r.tab.c[i].t);
	free(r.tab.c), free(r.cats), free(r.slice);
	return bad ? -1 : r.odd;
}

/* where a series' part is: the cells it says, or its place in the table that's written after the chart */
static void range_out(ZipOut *z, const Plot *p, int i, int which)
{
	if (p->s[i].ref[which]) {
		words(z, p->s[i].ref[which]);
		return;
	}
	char n[8];
	column_of(p, i, which, n);
	if (which == REF_NAME)
		zip_printf(z, "local-table.$%s$1", n);
	else
		zip_printf(z, "local-table.$%s$2:.$%s$%d", n, n, p->n + 1);
}

static int has(const Plot *p, int i, int which)
{
	const PlotSeries *s = &p->s[i];
	return s->ref[which] || (which == REF_NAME ? s->name && s->v : which == REF_VALS ? s->v != NULL : p->kind == CH_SCATTER ? s->x != NULL : p->cat != NULL);
}

static void text_cell(ZipOut *z, const char *t) { zip_put(z, "<table:table-cell office:value-type=\"string\"><text:p>"), words(z, t), zip_put(z, "</text:p></table:table-cell>"); }
static void number_cell(ZipOut *z, double v)
{
	if (isnan(v)) {
		zip_put(z, "<table:table-cell/>");
		return;
	}
	zip_put(z, "<table:table-cell office:value-type=\"float\" office:value=\""), put_double(z, v), zip_put(z, "\"><text:p>"), put_double(z, v), zip_put(z, "</text:p></table:table-cell>");
}

/* the first column is what they're of, then each series' (its x before it, in a scatter chart) */
static void table_out(ZipOut *z, const Plot *p)
{
	int xy = p->kind == CH_SCATTER;
	zip_printf(z, "<table:table table:name=\"local-table\"><table:table-header-columns><table:table-column/></table:table-header-columns><table:table-columns><table:table-column table:number-columns-repeated=\"%d\"/></table:table-columns><table:table-header-rows><table:table-row><table:table-cell/>", p->m * (1 + xy));
	for (int i = 0; i < p->m; i++) {
		if (xy)
			zip_put(z, "<table:table-cell/>");
		p->s[i].name ? text_cell(z, p->s[i].name) : zip_put(z, "<table:table-cell/>");
	}
	zip_put(z, "</table:table-row></table:table-header-rows><table:table-rows>");
	for (int j = 0; j < p->n; j++) {
		zip_put(z, "<table:table-row>");
		p->cat ? text_cell(z, p->cat[j]) : zip_put(z, "<table:table-cell/>");
		for (int i = 0; i < p->m; i++) {
			if (xy)
				number_cell(z, p->s[i].x ? p->s[i].x[j] : j + 1);
			number_cell(z, p->s[i].v[j]);
		}
		zip_put(z, "</table:table-row>");
	}
	zip_put(z, "</table:table-rows></table:table>");
}

static void limits_out(ZipOut *z, const Plot *p, int low)
{
	static const char *const k[] = {"minimum", "maximum", "interval-major"};
	for (int i = 0; i < 3; i++)
		if (p->fixed >> (low + i) & 1)
			zip_printf(z, " chart:%s=\"", k[i]), put_double(z, p->lim[low + i]), zip_put(z, "\"");
}

/* the axis' numbers are parts of a hundred: how those are written, as a style of that name; and the axis' style saying so, after it */
static int parts_style(ZipOut *z, const char *fmt, const char *name)
{
	const char *p = fmt && strchr(fmt, '%') ? strchr(fmt, '.') : NULL;
	if (!fmt || !strchr(fmt, '%'))
		return 0;
	zip_printf(z, "<number:percentage-style style:name=\"%s\"><number:number number:decimal-places=\"%d\" number:min-integer-digits=\"1\"/><number:text>%%</number:text></number:percentage-style>", name, p ? (int)strspn(p + 1, "0#") : 0);
	return 1;
}

void plot_out_odf(ZipOut *z, const Plot *c, const char *ns, double w, double h)
{
	int round = c->kind == CH_PIE || c->kind == CH_RING, xy = c->kind == CH_SCATTER, net = c->kind == CH_RADAR, two = is_second(c), slide = c->back == 0;
	char size[96];
	snprintf(size, sizeof size, slide ? "fo:font-size=\"%gpt\" fo:color=\"#%06x\"" : "fo:font-size=\"%gpt\"", c->size, c->ink & 0xffffff);
	zip_printf(z, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content %s xmlns:chart=\"urn:oasis:names:tc:opendocument:xmlns:chart:1.0\" xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><office:automatic-styles>", ns);
	int parts = parts_style(z, c->fmt, "parts"), parts2 = parts_style(z, c->zfmt, "parts2");
	zip_put(z, slide ? "<style:style style:name=\"box\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/></style:style>"
		: "<style:style style:name=\"box\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#aaaaaa\" draw:fill=\"solid\" draw:fill-color=\"#ffffff\"/></style:style>");
	zip_printf(z, "<style:style style:name=\"plot\" style:family=\"chart\"><style:chart-properties chart:include-hidden-cells=\"false\" chart:auto-position=\"true\" chart:auto-size=\"true\" chart:angle-offset=\"90\" chart:vertical=\"%s\" chart:stacked=\"%s\" chart:percentage=\"%s\"%s/></style:style>",
	           c->kind == CH_BAR ? "true" : "false", c->stack == CH_STACKED ? "true" : "false", c->stack == CH_FULL ? "true" : "false", c->kind == CH_LINE || net ? c->points ? " chart:symbol-type=\"automatic\"" : " chart:symbol-type=\"none\"" : "");
	zip_printf(z, "<style:style style:name=\"head\" style:family=\"chart\"><style:text-properties fo:font-size=\"%gpt\"%s fo:font-weight=\"bold\"/></style:style><style:style style:name=\"side\" style:family=\"chart\">"
	           "<style:chart-properties style:rotation-angle=\"90\"/><style:text-properties %s fo:font-weight=\"bold\"/></style:style><style:style style:name=\"foot\" style:family=\"chart\"><style:text-properties %s fo:font-weight=\"bold\"/></style:style>", c->head, slide ? strchr(size, ' ') : "", size, size);
	zip_printf(z, "<style:style style:name=\"ax\" style:family=\"chart\"><style:chart-properties chart:display-label=\"%s\" chart:axis-label-position=\"outside-start\"%s", c->hide & 1 ? "false" : "true", c->kind == CH_BAR || net ? " chart:reverse-direction=\"true\"" : "");
	if (xy)
		limits_out(z, c, X_LOW);
	zip_printf(z, "/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties %s/></style:style>", size);
	zip_printf(z, "<style:style style:name=\"ay\" style:family=\"chart\"%s><style:chart-properties chart:display-label=\"%s\"%s", parts ? " style:data-style-name=\"parts\"" : "", c->hide & 2 ? "false" : "true",
	           c->kind == CH_BAR ? " chart:axis-position=\"end\"" : round ? " chart:reverse-direction=\"true\"" : "");   /* (a pie, clockwise) */
	if (!round)
		limits_out(z, c, Y_LOW);
	zip_printf(z, "/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties %s/></style:style>", size);
	if (two) {
		zip_printf(z, "<style:style style:name=\"az\" style:family=\"chart\"%s><style:chart-properties chart:display-label=\"%s\"%s", parts2 ? " style:data-style-name=\"parts2\"" : "", c->hide & 4 ? "false" : "true", c->kind == CH_BAR ? "" : " chart:axis-position=\"end\"");
		limits_out(z, c, Z_LOW);
		zip_printf(z, "/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties %s/></style:style>", size);
	}
	zip_printf(z, "<style:style style:name=\"grid\" style:family=\"chart\"><style:graphic-properties svg:stroke-color=\"#d6d6d6\"/></style:style>"
	           "<style:style style:name=\"bare\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties %s/></style:style>", size);
	for (int i = 0; i < c->m; i++) {
		uint32_t co = series_color(c, i) & 0xffffff;
		int kind = plot_kind(c, i), line = kind == CH_LINE || xy || (net && !c->filled);
		zip_printf(z, "<style:style style:name=\"s%d\" style:family=\"chart\"><style:chart-properties", i);
		if (c->labels)
			zip_printf(z, " chart:data-label-number=\"%s\"%s", (c->labels & (SAY_VALUE | SAY_PART)) == (SAY_VALUE | SAY_PART) ? "value-and-percentage" : c->labels & SAY_PART ? "percentage" : c->labels & SAY_VALUE ? "value" : "none", c->labels & SAY_NAME ? " chart:data-label-text=\"true\"" : "");
		if (line && ((xy && !c->joined) || c->points))
			zip_put(z, " chart:symbol-type=\"named-symbol\" chart:symbol-name=\"circle\" chart:symbol-width=\"0.08in\" chart:symbol-height=\"0.08in\"");
		else if (line)
			zip_put(z, " chart:symbol-type=\"none\"");
		zip_printf(z, "/><style:graphic-properties draw:stroke=\"%s\" svg:stroke-width=\"0.03in\" svg:stroke-color=\"#%06x\" draw:fill=\"solid\" draw:fill-color=\"#%06x\"/></style:style>", line && (!xy || c->joined) ? "solid" : "none", co, co);
	}
	int points = !round || !c->m ? 0 : c->n > 60 ? 60 : c->n;
	for (int j = 0; j < points; j++)
		zip_printf(z, "<style:style style:name=\"p%d\" style:family=\"chart\"><style:graphic-properties draw:fill=\"solid\" draw:fill-color=\"#%06x\"/></style:style>", j, slice_color(c, j) & 0xffffff);
	zip_printf(z, "</office:automatic-styles><office:body><office:chart><chart:chart svg:width=\"%.4fin\" svg:height=\"%.4fin\" xlink:href=\"..\" xlink:type=\"simple\" chart:class=\"%s\" chart:style-name=\"box\">", w, h, net && c->filled ? "chart:filled-radar" : classes[c->kind]);
	if (c->title && *c->title)
		zip_put(z, "<chart:title chart:style-name=\"head\"><text:p>"), words(z, c->title), zip_put(z, "</text:p></chart:title>");
	if (c->legend)
		zip_printf(z, "<chart:legend chart:legend-position=\"%s\" chart:style-name=\"bare\"/>", c->legend == CH_BELOW ? "bottom" : c->legend == CH_ABOVE ? "top" : "end");
	zip_put(z, "<chart:plot-area chart:style-name=\"plot\"");
	if (c->m && has(c, 0, REF_NAME) + has(c, 0, REF_CATS))
		zip_printf(z, " chart:data-source-has-labels=\"%s\"", has(c, 0, REF_NAME) ? has(c, 0, REF_CATS) ? "both" : "row" : "column");
	zip_put(z, ">");
	for (int i = 0; i < 2 + two; i++) {   /* (what they're of, how much, how much at the other side) */
		static const char *const axis[] = {"\"x\" chart:name=\"primary-x\" chart:style-name=\"ax\"", "\"y\" chart:name=\"primary-y\" chart:style-name=\"ay\"", "\"y\" chart:name=\"secondary-y\" chart:style-name=\"az\""};
		const char *t = i > 1 ? c->zname : i ? c->yname : c->xname;
		zip_printf(z, "<chart:axis chart:dimension=%s>", axis[i]);
		if (t && *t && !round && !net)
			zip_printf(z, "<chart:title chart:style-name=\"%s\"><text:p>", (c->kind == CH_BAR) == (i > 0) ? "foot" : "side"), words(z, t), zip_put(z, "</text:p></chart:title>");
		if (!i && c->m && !xy && has(c, 0, REF_CATS))
			zip_put(z, "<chart:categories table:cell-range-address=\""), range_out(z, c, 0, REF_CATS), zip_put(z, "\"/>");
		if (c->grid && !round && i < 2 && (i || xy || net))
			zip_put(z, "<chart:grid chart:style-name=\"grid\" chart:class=\"major\"/>");
		zip_put(z, "</chart:axis>");
	}
	for (int i = 0; i < c->m; i++) {
		if (!has(c, i, REF_VALS))
			continue;
		zip_printf(z, "<chart:series chart:style-name=\"s%d\" chart:class=\"%s\" chart:values-cell-range-address=\"", i, c->kind == CH_RING ? classes[CH_PIE] : net && c->filled ? "chart:filled-radar" : classes[plot_kind(c, i)]), range_out(z, c, i, REF_VALS)   /* (a ring's series are a pie's) */, zip_put(z, "\"");
		if (two)
			zip_put(z, plot_second(c, i) ? " chart:attached-axis=\"secondary-y\"" : " chart:attached-axis=\"primary-y\"");
		if (has(c, i, REF_NAME))
			zip_put(z, " chart:label-cell-address=\""), range_out(z, c, i, REF_NAME), zip_put(z, "\"");
		zip_put(z, ">");
		if (xy && has(c, i, REF_CATS))
			zip_put(z, "<chart:domain table:cell-range-address=\""), range_out(z, c, i, REF_CATS), zip_put(z, "\"/>");
		for (int j = 0; !i && j < points; j++)
			zip_printf(z, "<chart:data-point chart:style-name=\"p%d\"/>", j);
		if (!(round && !i))
			zip_printf(z, "<chart:data-point chart:repeated=\"%d\"/>", c->s[i].v ? c->n : c->s[i].cells);
		zip_put(z, "</chart:series>");
	}
	zip_put(z, "<chart:wall chart:style-name=\"bare\"/></chart:plot-area>");
	if (c->m && !c->s[0].ref[REF_VALS] && c->s[0].v)
		table_out(z, c);
	zip_put(z, "</chart:chart></office:chart></office:body></office:document-content>");
}
