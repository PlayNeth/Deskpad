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
	free(p->s), free(p->cat), free(p->slice), free(p->title), free(p->xname), free(p->yname), free(p->fmt), free(p->xfmt);
	*p = (Plot){0};
}

static double hue(double p, double q, double t)
{
	t = t < 0 ? t + 1 : t > 1 ? t - 1 : t;
	return t < 1.0 / 6 ? p + (q - p) * 6 * t : t < 0.5 ? q : t < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - t) * 6 : p;
}

uint32_t color_lum(uint32_t c, double sm, double lm, double lo)
{
	double r = (c >> 16 & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c & 255) / 255.0, mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), h = 0, s = 0, l = (mx + mn) / 2;
	if (mx > mn) {
		double d = mx - mn;
		s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
		h = (mx == r ? (g - b) / d + (g < b ? 6 : 0) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4) / 6;
	}
	s = fmin(fmax(s * sm, 0), 1), l = fmin(fmax(l * lm + lo, 0), 1);
	double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
	if (s <= 0)
		r = g = b = l;
	else
		r = hue(p, q, h + 1.0 / 3), g = hue(p, q, h), b = hue(p, q, h - 1.0 / 3);
	return (uint32_t)lround(r * 255) << 16 | (uint32_t)lround(g * 255) << 8 | (uint32_t)lround(b * 255);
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

/* ---------- OOXML ---------- */

static const struct { const char *n; int kind, odd; } plots[] = {{"barChart", CH_COLUMN, 0}, {"bar3DChart", CH_COLUMN, 0}, {"lineChart", CH_LINE, 0}, {"line3DChart", CH_LINE, 0}, {"areaChart", CH_AREA, 0}, {"area3DChart", CH_AREA, 0},
	{"pieChart", CH_PIE, 0}, {"pie3DChart", CH_PIE, 0}, {"ofPieChart", CH_PIE, 1}, {"doughnutChart", CH_RING, 0}, {"scatterChart", CH_SCATTER, 0}, {"bubbleChart", CH_SCATTER, 1}, {"radarChart", CH_LINE, 1}, {"stockChart", CH_LINE, 1},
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

int plot_in_xml(const Zip *z, const char *path, const uint32_t *theme, int values, Plot *p)
{
	enum { NO, NAME, CATS, VALS } what = NO;
	In in = {.theme = theme};
	Xml *x = &in.x;
	ZipIn f;
	Str t = {0};
	Nums *v = NULL, *xs = NULL, dates = {0};
	Words cat = {0};
	char *catfmt = NULL;
	uint32_t *slice = NULL, dot = 0, lines = 0;
	int k, kinds = 0, axis = 0, title = 0, text = 0, labels = 0, odd = 0, marker = 0, own = 0, pt = -1, level = 0, point = -1, untitled = 0, deleted = -1, sized = 0, inked = 0, headed = 0, hidden = 0, fixed = 0, seen = 0, usual_marks = 0, unmarked = 0, bare = 0;
	double lim[3] = {0};
	/* (axis: 1 across, 2 up; own: a title has words of its own; untitled: it hasn't; dot, lines: a series' marks' colour, its line's) */
	PlotSeries *s = NULL;
	if (zip_entry(z, path, &f) != 0)
		return -1;
	p->legend = CH_NO_LEGEND, p->grid = 0;
	xml_open(x, zip_read, &f);
	while ((k = xml_next(x)) > 0) {
		if (k == XML_TEXT) {
			if (text)
				add(&t, x->text, x->ntext);
			continue;
		}
		const char *n = local(x->name), *a = k == XML_START ? xml_attr(x, "val") : NULL;
		int on = k == XML_START, yes = on && (!a || *a == '1' || *a == 't');   /* (one that says nothing is so) */
		if (on && in.deep < DEEP - 1)
			snprintf(in.up[in.deep], sizeof *in.up, "%s", n);
		const char *up = in.deep > 0 ? above(&in, on ? 1 : 2) : "", *up2 = in.deep > 1 ? above(&in, on ? 2 : 3) : "";
		in.deep += on ? 1 : in.deep > 0 ? -1 : 0;
		for (size_t i = 0; on && i < sizeof plots / sizeof *plots; i++)
			if (!strcmp(n, plots[i].n)) {
				if (!kinds++)
					p->kind = plots[i].kind;
				else if (p->kind != plots[i].kind)   /* (two kinds in one: all of it as the first) */
					odd = 1;
				odd |= plots[i].odd;
			}
		/* colours: whose this one is */
		if (!strcmp(n, "solidFill")) {
			int line = !strcmp(up, "ln");
			const char *of = line ? up2 : up, *owner = above(&in, line ? 4 : 3);
			in.paint = !on ? NULL : strcmp(of, "spPr") ? !strcmp(up, "defRPr") && !s && !title && !labels && !inked++ ? &p->ink : NULL
				: !strcmp(owner, "ser") && s ? line ? &lines : &s->color
				: !strcmp(owner, "marker") && s && !line ? &dot
				: !strcmp(owner, "dPt") && s && !line && p->m == 1 && point >= 0 && point < POINTS && slice ? &slice[point]
				: !strcmp(owner, "chartSpace") ? line ? &p->edge : &p->back : NULL;
			continue;
		}
		if (on && in.paint) {
			color_in(&in, n);
			continue;
		}
		if (on && !strcmp(n, "noFill") && !strcmp(up, "spPr") && !strcmp(up2, "chartSpace"))
			p->back = 0;
		if (on && s && !strcmp(n, "noFill") && !strcmp(up, "ln") && !strcmp(above(&in, 4), "ser"))
			bare = 1;
		/* letters */
		if (on && (!strcmp(n, "defRPr") || !strcmp(n, "rPr")) && (a = xml_attr(x, "sz")) && !s && !labels) {
			double size = strtod(a, NULL) / 100;
			if (size >= 1 && size <= 400) {
				if (title == 1)
					p->head = size, headed = 1;
				else if (!title && (axis || !sized))   /* (an axis' own before what's said for all of it) */
					p->size = size, sized = 1;
			}
		}
		if (on && !strcmp(n, "date1904") && yes)
			p->days = 1462;
		if (!strcmp(n, "title"))
			title = on ? axis ? axis + 1 : 1 : 0, t.n = on ? 0 : t.n, own = on ? 0 : own, untitled |= !on && !axis && !own;
		if (!strcmp(n, "autoTitleDeleted") && on)
			deleted = yes;
		if (!strcmp(n, "ser")) {
			if (!on && s) {
				p->joined |= p->kind == CH_SCATTER && !bare;
				int line = p->kind == CH_LINE || p->kind == CH_SCATTER;
				s->color = line && lines ? lines : line && dot ? dot : s->color ? s->color : lines;
			}
			s = on && p->m < SERIES ? plot_series(p) : NULL, dot = lines = 0, what = NO, bare = 0;
			if (s) {
				v = realloc(v, (size_t)p->m * sizeof *v), xs = realloc(xs, (size_t)p->m * sizeof *xs);
				if (!v || !xs)
					abort();
				v[p->m - 1] = xs[p->m - 1] = (Nums){0};
				if (values && p->m == 1 && !slice && !(slice = calloc(POINTS, sizeof *slice)))
					abort();
			}
			continue;
		}
		if (!strcmp(n, "catAx") || !strcmp(n, "dateAx") || !strcmp(n, "valAx")) {
			if (!on) {   /* (its ends are said before which it is) */
				int high = axis == 2, low = high ? Y_LOW : X_LOW;
				if (!(seen >> high & 1))
					p->hide |= hidden << high;
				if (!(seen >> high & 1) && (high || *n == 'v'))
					memcpy(p->lim + low, lim, sizeof lim), p->fixed = (p->fixed & ~(7 << low)) | fixed << low;
				seen |= 1 << high;   /* (a second one, at the other side: not shown) */
			}
			hidden = fixed = 0;
			axis = !on ? 0 : *n != 'v' ? 1 : p->kind == CH_SCATTER && !axis ? 3 : 2;   /* (3: which it is, its place says) */
		} else if (axis == 3 && !strcmp(n, "axPos") && a)
			axis = *a == 'b' || *a == 't' ? 1 : 2;
		else if (on && axis == 2 && !strcmp(n, "majorGridlines"))
			p->grid = 1;
		else if (axis && !strcmp(n, "delete") && yes)
			hidden = 1;
		else if (axis && a && (!strcmp(n, "min") || !strcmp(n, "max")) && !strcmp(up, "scaling"))
			fixed |= number(a, &lim[n[1] == 'a']) << (n[1] == 'a');
		else if (axis && a && !strcmp(n, "majorUnit"))
			fixed |= number(a, &lim[2]) << 2;
		else if (axis && on && !(seen >> (axis == 2) & 1) && !strcmp(n, "numFmt") && same(xml_attr(x, "sourceLinked"), "0") && (a = xml_attr(x, "formatCode")))
			keep(axis == 2 ? &p->fmt : &p->xfmt, a);
		else if (!strcmp(n, "tx") && s && !strcmp(up, "ser"))
			what = on ? NAME : NO;
		else if (s && !strcmp(up, "ser") && (!strcmp(n, "cat") || !strcmp(n, "xVal")))
			what = on ? CATS : NO, level = 0;
		else if (s && !strcmp(up, "ser") && (!strcmp(n, "val") || !strcmp(n, "yVal")))
			what = on ? VALS : NO;
		else if (!strcmp(n, "dLbls"))
			labels = on;
		else if (labels && yes && (!strcmp(n, "showVal") || !strcmp(n, "showPercent") || !strcmp(n, "showCatName")))
			p->labels |= n[4] == 'V' ? SAY_VALUE : n[4] == 'P' ? SAY_PART : SAY_NAME;
		else if (!strcmp(n, "barDir") && same(a, "bar"))
			p->kind = p->kind == CH_COLUMN ? CH_BAR : p->kind;
		else if (!strcmp(n, "grouping") && a)
			p->stack = !strcmp(a, "stacked") ? CH_STACKED : !strcmp(a, "percentStacked") ? CH_FULL : CH_SIDE;
		else if (!strcmp(n, "marker") && !strcmp(up, "lineChart"))
			usual_marks |= yes;
		else if (!strcmp(n, "marker"))
			marker = on;
		else if (marker && !strcmp(n, "symbol") && a)
			strcmp(a, "none") ? (p->points = 1) : (unmarked = 1);
		else if (!strcmp(n, "legend") && on)
			p->legend = CH_RIGHT;
		else if (!strcmp(n, "legendPos") && a)
			p->legend = *a == 'b' ? CH_BELOW : *a == 't' && !a[1] ? CH_ABOVE : CH_RIGHT;
		else if (!strcmp(n, "dPt"))
			point = -1;
		else if (on && !strcmp(n, "idx") && !strcmp(up, "dPt") && a)
			point = atoi(a);
		else if (!strcmp(n, "lvl") && !on)
			level++;
		else if (on && !strcmp(n, "pt") && what)
			pt = (a = xml_attr(x, "idx")) ? atoi(a) : -1;
		else if (what && s && (!strcmp(n, "f") || !strcmp(n, "v") || !strcmp(n, "formatCode"))) {
			text = on;
			if (!on && t.n) {
				if (*n == 'f' && !n[1])
					keep(&s->ref[what - NAME + REF_NAME], t.p);
				else if (what == NAME && *n == 'v')
					keep(&s->name, t.p);
				else if (*n == 'f' && what == VALS && !p->fmt)
					keep(&p->fmt, t.p);
				else if (*n == 'f' && what == CATS)
					keep(p->kind == CH_SCATTER && !p->xfmt ? &p->xfmt : &catfmt, t.p);
				else if (values && *n == 'v' && !level && pt >= 0) {
					double d = 0;
					int is = number(t.p, &d), num = !strncmp(up2, "num", 3);
					if (what == VALS && is)
						put_num(&v[p->m - 1], pt, d);
					else if (what == CATS && p->kind == CH_SCATTER && is)
						put_num(&xs[p->m - 1], pt, d);
					else if (what == CATS && p->kind != CH_SCATTER && p->m == 1) {
						put_word(&cat, pt, t.p);
						if (is && num)   /* (written as its axis says, further on) */
							put_num(&dates, pt, d);
					}
				}
			}
			t.n = 0;
		} else if (title && !strcmp(n, "t"))
			text = on, own = 1;
		else if (title && !on && !strcmp(n, "p") && t.n)
			add(&t, " ", 1);
		if (!on && !strcmp(n, "title") && t.n) {
			while (t.n && t.p[t.n - 1] == ' ')
				t.p[--t.n] = 0;
			char **to = axis == 0 ? &p->title : axis == 1 ? &p->xname : &p->yname;
			if (!*to)
				keep(to, t.p);
			t.n = 0;
		}
	}
	int bad = k < 0 || f.bad || !kinds;
	xml_close(x), zip_end(&f), free(t.p);
	if (p->kind == CH_SCATTER)
		p->stack = 0;
	p->points |= !unmarked && (p->kind == CH_SCATTER || (p->kind == CH_LINE && usual_marks));
	for (int j = 0; j < dates.n; j++)
		if (!isnan(dates.v[j])) {
			const char *how = p->xfmt ? p->xfmt : catfmt;
			char b[128];
			fmt_number(dates.v[j], same(how, "General") ? NULL : how, p->days, b, sizeof b), put_word(&cat, j, b);
		}
	free(dates.v), free(catfmt);
	if (same(p->fmt, "General"))
		free(p->fmt), p->fmt = NULL;
	if (same(p->xfmt, "General"))
		free(p->xfmt), p->xfmt = NULL;
	if ((untitled || !deleted) && p->m == 1 && p->s[0].name && !p->title)   /* (a title of no words of its own: its series' name) */
		keep(&p->title, p->s[0].name);
	if (!headed && sized)
		p->head = p->size * 1.2;
	if (values)
		squared(p, v, xs, &cat);
	int some = 0;
	for (int j = 0; slice && j < p->n; j++)
		some |= slice[j] != 0;
	if (some && p->n)
		p->slice = slice, slice = NULL;
	for (int i = 0; i < p->m; i++)
		free(v[i].v), free(xs[i].v);
	for (int j = 0; j < cat.n; j++)
		free(cat.t[j]);
	free(v), free(xs), free(cat.t), free(slice);
	return bad ? -1 : odd;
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

/* so many values, or what they're of: the cells they're in, or themselves */
static void values_out(ZipOut *z, const char *as, const char *ref, const double *v, char *const *t, int n, int numbers)
{
	if (!ref && !v && !t)
		return;
	zip_printf(z, "<c:%s><c:%s%s>", as, numbers ? "num" : "str", ref ? "Ref" : "Lit");
	if (ref)
		zip_put(z, "<c:f>"), words(z, ref), zip_put(z, "</c:f>");
	else {
		zip_printf(z, "%s<c:ptCount val=\"%d\"/>", numbers ? "<c:formatCode>General</c:formatCode>" : "", n);
		for (int j = 0; j < n; j++)
			if (t ? *t[j] != 0 : !isnan(v[j]))
				zip_printf(z, "<c:pt idx=\"%d\"><c:v>", j), t ? words(z, t[j]) : put_double(z, v[j]), zip_put(z, "</c:v></c:pt>");
	}
	zip_printf(z, "</c:%s%s></c:%s>", numbers ? "num" : "str", ref ? "Ref" : "Lit", as);
}

void plot_out_xml(ZipOut *z, const Plot *c)
{
	static const char *const group[] = {"clustered", "stacked", "percentStacked"}, *const plot[] = {"barChart", "barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart"};
	int bars = c->kind == CH_COLUMN || c->kind == CH_BAR, round = c->kind == CH_PIE || c->kind == CH_RING, xy = c->kind == CH_SCATTER, slide = c->back == 0;   /* (slide: it's on whatever is behind it) */
	zip_put(z, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
	           "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><c:roundedCorners val=\"0\"/><c:chart>");
	if (c->title && *c->title)
		rich(z, c->title, c->head, 0);
	zip_printf(z, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/><c:%s>", !c->title || !*c->title, plot[c->kind]);
	if (bars)
		zip_printf(z, "<c:barDir val=\"%s\"/>", c->kind == CH_BAR ? "bar" : "col");
	if (xy)
		zip_put(z, "<c:scatterStyle val=\"lineMarker\"/>");
	else if (!round)
		zip_printf(z, "<c:grouping val=\"%s\"/>", c->stack ? group[c->stack] : bars ? "clustered" : "standard");
	zip_printf(z, "<c:varyColors val=\"%d\"/>", round);
	for (int i = 0; i < c->m; i++) {
		const PlotSeries *s = &c->s[i];
		zip_printf(z, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", i, i);
		if (s->ref[REF_NAME])
			zip_put(z, "<c:tx><c:strRef><c:f>"), words(z, s->ref[REF_NAME]), zip_put(z, "</c:f></c:strRef></c:tx>");
		else if (s->name)
			zip_put(z, "<c:tx><c:v>"), words(z, s->name), zip_put(z, "</c:v></c:tx>");
		if (xy && !c->joined)
			zip_put(z, "<c:spPr><a:ln w=\"19050\"><a:noFill/></a:ln></c:spPr>");
		else if (!round)
			color_out(z, series_color(c, i), c->kind == CH_LINE || xy);
		if (bars)
			zip_put(z, "<c:invertIfNegative val=\"0\"/>");
		if ((xy && !c->joined) || ((xy || c->kind == CH_LINE) && c->points)) {
			zip_put(z, "<c:marker><c:symbol val=\"circle\"/><c:size val=\"6\"/>"), color_out(z, series_color(c, i), 0), zip_put(z, "</c:marker>");
		} else if (c->kind == CH_LINE || xy)
			zip_put(z, "<c:marker><c:symbol val=\"none\"/></c:marker>");
		for (int j = 0; round && !i && j < c->n && j < 60; j++) {
			zip_printf(z, "<c:dPt><c:idx val=\"%d\"/><c:bubble3D val=\"0\"/>", j);
			color_out(z, slice_color(c, j), 0), zip_put(z, "</c:dPt>");
		}
		if (c->labels)
			zip_printf(z, "<c:dLbls><c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"%d\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", (c->labels & SAY_VALUE) != 0, (c->labels & SAY_NAME) != 0, (c->labels & SAY_PART) != 0);
		if (xy)
			values_out(z, "xVal", s->ref[REF_CATS], s->x, NULL, c->n, !s->ref[REF_CATS] || s->dates);
		else
			values_out(z, "cat", s->ref[REF_CATS], NULL, c->cat, c->n, s->ref[REF_CATS] && s->dates);
		values_out(z, xy ? "yVal" : "val", s->ref[REF_VALS], s->v, NULL, c->n, 1);
		if (c->kind == CH_LINE || xy)
			zip_put(z, "<c:smooth val=\"0\"/>");
		zip_put(z, "</c:ser>");
	}
	if (bars)
		zip_printf(z, "<c:gapWidth val=\"%d\"/>%s", 43 * (c->stack || !c->m ? 1 : c->m), c->stack ? "<c:overlap val=\"100\"/>" : "");
	if (c->kind == CH_LINE)
		zip_put(z, "<c:marker val=\"1\"/>");
	if (round)
		zip_put(z, c->kind == CH_RING ? "<c:firstSliceAng val=\"0\"/><c:holeSize val=\"55\"/>" : "<c:firstSliceAng val=\"0\"/>");
	else
		zip_put(z, "<c:axId val=\"1001\"/><c:axId val=\"1002\"/>");
	zip_printf(z, "</c:%s>", plot[c->kind]);
	for (int i = 0; i < 2 && !round; i++) {   /* (what they're of; how much) */
		const char *t = i ? c->yname : c->xname;
		int foot = (c->kind == CH_BAR) == i, low = i ? Y_LOW : X_LOW, set = c->fixed >> low & (i || xy ? 7 : 0);
		zip_printf(z, "<c:%s><c:axId val=\"%d\"/><c:scaling><c:orientation val=\"%s\"/>", i || xy ? "valAx" : "catAx", 1001 + i, c->kind == CH_BAR && !i ? "maxMin" : "minMax");
		for (int k = 1; k >= 0; k--)
			if (set >> k & 1)
				zip_put(z, k ? "<c:max val=\"" : "<c:min val=\""), put_double(z, c->lim[low + k]), zip_put(z, "\"/>");
		zip_printf(z, "</c:scaling><c:delete val=\"%d\"/><c:axPos val=\"%s\"/>", c->hide >> i & 1, foot ? "b" : "l");
		if (c->grid && (i || xy))
			zip_put(z, "<c:majorGridlines><c:spPr><a:ln w=\"6350\"><a:solidFill><a:srgbClr val=\"D6D6D6\"/></a:solidFill></a:ln></c:spPr></c:majorGridlines>");
		if (t && *t)
			rich(z, t, c->size, !foot);
		const char *fmt = c->stack == CH_FULL && i ? "0%" : slide && (i || xy) ? i ? c->fmt : c->xfmt : NULL;   /* (a sheet's come with its cells) */
		zip_put(z, "<c:numFmt formatCode=\""), words(z, fmt ? fmt : "General");
		zip_printf(z, "\" sourceLinked=\"%d\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"%s\"/><c:crossAx val=\"%d\"/><c:crosses val=\"%s\"/>", !fmt, i || xy ? "nextTo" : "low", 1002 - i, c->kind == CH_BAR && i ? "max" : "autoZero");
		if (!i && !xy)
			zip_put(z, "<c:auto val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl val=\"0\"/>");
		else if (i)
			zip_printf(z, "<c:crossBetween val=\"%s\"/>", c->kind == CH_AREA || xy ? "midCat" : "between");
		if (set & 4 && c->lim[low + 2] > 0)
			zip_put(z, "<c:majorUnit val=\""), put_double(z, c->lim[low + 2]), zip_put(z, "\"/>");
		zip_printf(z, "</c:%s>", i || xy ? "valAx" : "catAx");
	}
	zip_put(z, "</c:plotArea>");
	if (c->legend)
		zip_printf(z, "<c:legend><c:legendPos val=\"%s\"/><c:overlay val=\"0\"/></c:legend>", c->legend == CH_BELOW ? "b" : c->legend == CH_ABOVE ? "t" : "r");
	zip_put(z, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart>");
	if (slide)
		zip_printf(z, "<c:spPr><a:noFill/><a:ln><a:noFill/></a:ln></c:spPr><c:txPr><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr sz=\"%d\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></a:defRPr></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr>", (int)lround(c->size * 100), c->ink & 0xffffff);
	zip_put(z, "</c:chartSpace>");
}

/* ---------- OpenDocument ---------- */

static const char *const classes[CH_KINDS] = {"chart:bar", "chart:bar", "chart:line", "chart:area", "chart:circle", "chart:ring", "chart:scatter"};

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

int plot_in_odf(const Zip *z, const char *path, int values, Plot *p)
{
	typedef struct { char name[64]; int upright, stacked, full, points, labels, hidden, fixed, bare; uint32_t fill, line, words; double lim[3], size; char how[64]; } Look;
	typedef struct { char name[64], fmt[96]; } Day;   /* (a way of writing dates) */
	ZipIn f;
	Xml x;
	Look *look = NULL;
	Day *day = NULL;
	int ndays = 0, saying = 0;   /* (saying: within one of those) */
	Str t = {0};
	Table tab = {0};
	char *cats = NULL;
	int k, n = 0, dim = -1, title = 0, text = 0, odd = 0, any = 0, slices = 0, table = 0, row = -1, col = 0, down = 1, wide = 1;
	uint32_t *slice = NULL;
	double cell = NAN;
	PlotSeries *s = NULL;
	if (zip_entry(z, path, &f) != 0)
		return -1;
	p->legend = CH_NO_LEGEND, p->grid = 0;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (text)
				add(&t, x.text, x.ntext);
			continue;
		}
		const char *g = x.name, *a;
		int on = k == XML_START;
		const Look *l = NULL;
		if (on && (a = xml_attr(&x, "chart:style-name")))
			for (int i = 0; i < n; i++)
				l = !strcmp(look[i].name, a) ? &look[i] : l;
		if (on && !strcmp(g, "style:style") && (a = xml_attr(&x, "style:name"))) {
			if (!(look = realloc(look, (size_t)(n + 1) * sizeof *look)))
				abort();
			look[n] = (Look){.points = -1};
			snprintf(look[n].name, sizeof look->name, "%s", a);
			snprintf(look[n++].how, sizeof look->how, "%s", (a = xml_attr(&x, "style:data-style-name")) ? a : "");
		} else if (!strcmp(g, "number:date-style")) {
			saying = on && (a = xml_attr(&x, "style:name"));
			if (saying && !(day = realloc(day, (size_t)(ndays + 1) * sizeof *day)))
				abort();
			if (saying)
				day[ndays] = (Day){0}, snprintf(day[ndays++].name, sizeof day->name, "%s", a);
		} else if (saying && !strcmp(g, "number:text")) {
			text = on;
			if (!on && t.n == 1 && strchr("/-. ,:", *t.p))
				date_part(day[ndays - 1].fmt, t.p);
			t.n = 0;
		} else if (saying && on) {
			int full = same(xml_attr(&x, "number:style"), "long"), named = same(xml_attr(&x, "number:textual"), "true");
			date_part(day[ndays - 1].fmt, !strcmp(g, "number:day") ? full ? "dd" : "d" : !strcmp(g, "number:month") ? named ? full ? "mmmm" : "mmm" : full ? "mm" : "m" : !strcmp(g, "number:year") ? full ? "yyyy" : "yy" : "");
		} else if (on && n && !strcmp(g, "style:chart-properties")) {
			static const char *const ends[] = {"chart:minimum", "chart:maximum", "chart:interval-major"};
			Look *q = &look[n - 1];
			q->upright = (a = xml_attr(&x, "chart:vertical")) && *a == 't';
			q->stacked = (a = xml_attr(&x, "chart:stacked")) && *a == 't';
			q->full = (a = xml_attr(&x, "chart:percentage")) && *a == 't';
			if ((a = xml_attr(&x, "chart:symbol-type")))
				q->points = strcmp(a, "none") != 0;
			if ((a = xml_attr(&x, "chart:data-label-number")))
				q->labels = (strstr(a, "value") ? SAY_VALUE : 0) | (strstr(a, "percentage") ? SAY_PART : 0);
			q->labels |= same(xml_attr(&x, "chart:data-label-text"), "true") ? SAY_NAME : 0;
			q->hidden = same(xml_attr(&x, "chart:display-label"), "false");
			for (int i = 0; i < 3; i++)
				q->fixed |= number(xml_attr(&x, ends[i]), &q->lim[i]) << i;
		} else if (on && n && !strcmp(g, "style:graphic-properties")) {
			if ((a = xml_attr(&x, "draw:fill-color")) && *a == '#' && !same(xml_attr(&x, "draw:fill"), "none"))
				look[n - 1].fill = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
			look[n - 1].bare |= same(xml_attr(&x, "draw:stroke"), "none");
			if ((a = xml_attr(&x, "svg:stroke-color")) && *a == '#')
				look[n - 1].line = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
		} else if (on && n && !strcmp(g, "style:text-properties")) {
			if ((a = xml_attr(&x, "fo:font-size")) && strstr(a, "pt"))
				look[n - 1].size = strtod(a, NULL);
			if ((a = xml_attr(&x, "fo:color")) && *a == '#')
				look[n - 1].words = 0xff000000u | (uint32_t)strtoul(a + 1, NULL, 16);
		} else if (on && !strcmp(g, "chart:chart") && (a = xml_attr(&x, "chart:class"))) {
			int i = 0;
			while (i < CH_KINDS && strcmp(classes[i], a))
				i++;
			odd |= i == CH_KINDS, p->kind = i == CH_KINDS ? CH_LINE : i, any = 1;
			if (l)
				p->back = l->fill;
		} else if (on && !strcmp(g, "chart:legend")) {
			p->legend = !(a = xml_attr(&x, "chart:legend-position")) ? CH_RIGHT : !strcmp(a, "bottom") ? CH_BELOW : !strcmp(a, "top") ? CH_ABOVE : CH_RIGHT;
			if (l && l->size >= 1 && l->size <= 400)
				p->size = l->size;
			if (l && l->words)
				p->ink = l->words;
		} else if (on && !strcmp(g, "chart:plot-area") && l) {
			p->kind = p->kind == CH_COLUMN && l->upright ? CH_BAR : p->kind;
			p->stack = l->full ? CH_FULL : l->stacked ? CH_STACKED : CH_SIDE;
			p->points = l->points > 0;
		} else if (!strcmp(g, "chart:axis")) {
			dim = !on ? -1 : (a = xml_attr(&x, "chart:dimension")) && *a == 'y';
			if (on && l && p->kind != CH_PIE && p->kind != CH_RING) {
				int low = dim ? Y_LOW : X_LOW;
				p->hide |= l->hidden << dim;
				for (int i = 0; i < ndays; i++)
					if (*day[i].fmt && !strcmp(day[i].name, l->how))
						keep(dim ? &p->fmt : &p->xfmt, day[i].fmt);
				if (dim || p->kind == CH_SCATTER)
					memcpy(p->lim + low, l->lim, sizeof l->lim), p->fixed |= l->fixed << low;
				if (l->size >= 1 && l->size <= 400)
					p->size = l->size;
				if (l->words)
					p->ink = l->words;
			}
		} else if (on && !strcmp(g, "chart:grid") && dim == 1)
			p->grid = 1;
		else if (on && !strcmp(g, "chart:categories") && (a = xml_attr(&x, "table:cell-range-address")))
			keep(&cats, a);
		else if (!strcmp(g, "chart:series")) {
			s = on && p->m < SERIES ? plot_series(p) : NULL, slices = 0;
			if (!s)
				continue;
			if ((a = xml_attr(&x, "chart:values-cell-range-address")))
				keep(&s->ref[REF_VALS], a);
			if ((a = xml_attr(&x, "chart:label-cell-address")))
				keep(&s->ref[REF_NAME], a);
			if ((a = xml_attr(&x, "chart:class")) && strcmp(a, classes[p->kind]) && !(p->kind == CH_RING && !strcmp(a, classes[CH_PIE])))
				odd = 1;
			if (l) {
				s->color = p->kind == CH_LINE || p->kind == CH_SCATTER ? l->line : l->fill;
				p->labels |= l->labels;
				p->points |= l->points > 0;
				p->joined |= p->kind == CH_SCATTER && !l->bare;
			}
		} else if (on && s && !strcmp(g, "chart:domain") && (a = xml_attr(&x, "table:cell-range-address")))
			keep(&s->ref[REF_CATS], a);
		else if (on && values && p->m == 1 && s && !strcmp(g, "chart:data-point")) {
			int times = (a = xml_attr(&x, "chart:repeated")) ? atoi(a) : 1;
			if (!slice && !(slice = calloc(POINTS, sizeof *slice)))
				abort();
			for (; times > 0 && slices < POINTS; times--)
				slice[slices++] = l ? l->fill : 0;
		} else if (!strcmp(g, "chart:title")) {
			title = on, t.n = on ? 0 : t.n;
			if (on && dim < 0 && l && l->size >= 1 && l->size <= 400)
				p->head = l->size;
		} else if (!strcmp(g, "text:p") && (title || (table && row >= 0)))
			text = on;
		if (!on && !strcmp(g, "chart:title") && t.n)
			keep(dim < 0 ? &p->title : dim ? &p->yname : &p->xname, t.p), t.n = 0;
		if (on && !strcmp(g, "table:table")) {   /* (its own copy of the cells) */
			if (!values)
				break;
			table = 1;
		} else if (table && !strcmp(g, "table:table-row")) {
			if (on)
				row++, col = 0, down = (a = xml_attr(&x, "table:number-rows-repeated")) ? atoi(a) : 1;
			else if (down > 1)
				row += down < ROWS_MOST ? down - 1 : ROWS_MOST;
			if (row > ROWS_MOST)
				break;
		} else if (table && !strcmp(g, "table:table-cell")) {
			if (on) {
				t.n = 0, cell = NAN, wide = (a = xml_attr(&x, "table:number-columns-repeated")) ? atoi(a) : 1;
				(void)number(xml_attr(&x, "office:value"), &cell);
				continue;
			}
			text = 0;
			for (int i = 0; i < wide && i < COLS_MOST && col < COLS_MOST && tab.n < CELLS_MOST && (t.n || !isnan(cell)); i++) {
				if (tab.n == tab.cap && !(tab.c = realloc(tab.c, (size_t)(tab.cap = tab.cap * 2 + 64) * sizeof *tab.c)))
					abort();
				tab.c[tab.n] = (TableCell){row, col + i, cell, NULL};
				if (t.n)
					keep(&tab.c[tab.n].t, t.p);
				tab.n++;
			}
			col += wide > 0 && wide < COLS_MOST ? wide : COLS_MOST, t.n = 0;
			if (col > COLS_MOST)
				col = COLS_MOST;
		}
	}
	int bad = k < 0 || f.bad || !any;
	xml_close(&x), zip_end(&f), free(t.p), free(look), free(day);
	for (int i = 0; i < p->m; i++)
		if (!p->s[i].ref[REF_CATS]) {
			const char *of = p->kind != CH_SCATTER ? cats : i ? p->s[i - 1].ref[REF_CATS] : NULL;
			if (of)
				keep(&p->s[i].ref[REF_CATS], of);
		}
	if (values)
		from_table(p, &tab);
	if (slice && p->n)
		p->slice = slice, slice = NULL;
	for (int i = 0; i < tab.n; i++)
		free(tab.c[i].t);
	free(tab.c), free(cats), free(slice);
	return bad ? -1 : odd;
}

/* where a series' part is: the cells it says, or its place in the table that's written after the chart */
static void range_out(ZipOut *z, const Plot *p, int i, int which)
{
	if (p->s[i].ref[which]) {
		words(z, p->s[i].ref[which]);
		return;
	}
	int c = which == REF_CATS && p->kind != CH_SCATTER ? 0 : p->kind == CH_SCATTER ? 2 * i + 1 + (which != REF_CATS) : i + 1;
	char n[8];
	c < 26 ? (void)snprintf(n, sizeof n, "%c", 'A' + c) : (void)snprintf(n, sizeof n, "%c%c", 'A' + (c / 26 - 1) % 26, 'A' + c % 26);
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

void plot_out_odf(ZipOut *z, const Plot *c, const char *ns, double w, double h)
{
	int round = c->kind == CH_PIE || c->kind == CH_RING, xy = c->kind == CH_SCATTER, slide = c->back == 0;
	char size[96];
	snprintf(size, sizeof size, slide ? "fo:font-size=\"%gpt\" fo:color=\"#%06x\"" : "fo:font-size=\"%gpt\"", c->size, c->ink & 0xffffff);
	zip_printf(z, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content %s xmlns:chart=\"urn:oasis:names:tc:opendocument:xmlns:chart:1.0\" xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><office:automatic-styles>", ns);
	zip_put(z, slide ? "<style:style style:name=\"box\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/></style:style>"
		: "<style:style style:name=\"box\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#aaaaaa\" draw:fill=\"solid\" draw:fill-color=\"#ffffff\"/></style:style>");
	zip_printf(z, "<style:style style:name=\"plot\" style:family=\"chart\"><style:chart-properties chart:include-hidden-cells=\"false\" chart:auto-position=\"true\" chart:auto-size=\"true\" chart:angle-offset=\"90\" chart:vertical=\"%s\" chart:stacked=\"%s\" chart:percentage=\"%s\"%s/></style:style>",
	           c->kind == CH_BAR ? "true" : "false", c->stack == CH_STACKED ? "true" : "false", c->stack == CH_FULL ? "true" : "false", c->kind == CH_LINE ? c->points ? " chart:symbol-type=\"automatic\"" : " chart:symbol-type=\"none\"" : "");
	zip_printf(z, "<style:style style:name=\"head\" style:family=\"chart\"><style:text-properties fo:font-size=\"%gpt\"%s fo:font-weight=\"bold\"/></style:style><style:style style:name=\"side\" style:family=\"chart\">"
	           "<style:chart-properties style:rotation-angle=\"90\"/><style:text-properties %s fo:font-weight=\"bold\"/></style:style><style:style style:name=\"foot\" style:family=\"chart\"><style:text-properties %s fo:font-weight=\"bold\"/></style:style>", c->head, slide ? strchr(size, ' ') : "", size, size);
	zip_printf(z, "<style:style style:name=\"ax\" style:family=\"chart\"><style:chart-properties chart:display-label=\"%s\" chart:axis-label-position=\"outside-start\"%s", c->hide & 1 ? "false" : "true", c->kind == CH_BAR ? " chart:reverse-direction=\"true\"" : "");
	if (xy)
		limits_out(z, c, X_LOW);
	zip_printf(z, "/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties %s/></style:style>", size);
	zip_printf(z, "<style:style style:name=\"ay\" style:family=\"chart\"><style:chart-properties chart:display-label=\"%s\"%s", c->hide & 2 ? "false" : "true",
	           c->kind == CH_BAR ? " chart:axis-position=\"end\"" : round ? " chart:reverse-direction=\"true\"" : "");   /* (a pie, clockwise) */
	if (!round)
		limits_out(z, c, Y_LOW);
	zip_printf(z, "/><style:graphic-properties svg:stroke-color=\"#808080\"/><style:text-properties %s/></style:style>", size);
	zip_printf(z, "<style:style style:name=\"grid\" style:family=\"chart\"><style:graphic-properties svg:stroke-color=\"#d6d6d6\"/></style:style>"
	           "<style:style style:name=\"bare\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties %s/></style:style>", size);
	for (int i = 0; i < c->m; i++) {
		uint32_t co = series_color(c, i) & 0xffffff;
		zip_printf(z, "<style:style style:name=\"s%d\" style:family=\"chart\"><style:chart-properties", i);
		if (c->labels)
			zip_printf(z, " chart:data-label-number=\"%s\"%s", (c->labels & (SAY_VALUE | SAY_PART)) == (SAY_VALUE | SAY_PART) ? "value-and-percentage" : c->labels & SAY_PART ? "percentage" : c->labels & SAY_VALUE ? "value" : "none", c->labels & SAY_NAME ? " chart:data-label-text=\"true\"" : "");
		if ((xy && !c->joined) || ((xy || c->kind == CH_LINE) && c->points))
			zip_put(z, " chart:symbol-type=\"named-symbol\" chart:symbol-name=\"circle\" chart:symbol-width=\"0.08in\" chart:symbol-height=\"0.08in\"");
		else if (c->kind == CH_LINE || xy)
			zip_put(z, " chart:symbol-type=\"none\"");
		zip_printf(z, "/><style:graphic-properties draw:stroke=\"%s\" svg:stroke-width=\"0.03in\" svg:stroke-color=\"#%06x\" draw:fill=\"solid\" draw:fill-color=\"#%06x\"/></style:style>", c->kind == CH_LINE || (xy && c->joined) ? "solid" : "none", co, co);
	}
	int points = !round || !c->m ? 0 : c->n > 60 ? 60 : c->n;
	for (int j = 0; j < points; j++)
		zip_printf(z, "<style:style style:name=\"p%d\" style:family=\"chart\"><style:graphic-properties draw:fill=\"solid\" draw:fill-color=\"#%06x\"/></style:style>", j, slice_color(c, j) & 0xffffff);
	zip_printf(z, "</office:automatic-styles><office:body><office:chart><chart:chart svg:width=\"%.4fin\" svg:height=\"%.4fin\" xlink:href=\"..\" xlink:type=\"simple\" chart:class=\"%s\" chart:style-name=\"box\">", w, h, classes[c->kind]);
	if (c->title && *c->title)
		zip_put(z, "<chart:title chart:style-name=\"head\"><text:p>"), words(z, c->title), zip_put(z, "</text:p></chart:title>");
	if (c->legend)
		zip_printf(z, "<chart:legend chart:legend-position=\"%s\" chart:style-name=\"bare\"/>", c->legend == CH_BELOW ? "bottom" : c->legend == CH_ABOVE ? "top" : "end");
	zip_put(z, "<chart:plot-area chart:style-name=\"plot\"");
	if (c->m && has(c, 0, REF_NAME) + has(c, 0, REF_CATS))
		zip_printf(z, " chart:data-source-has-labels=\"%s\"", has(c, 0, REF_NAME) ? has(c, 0, REF_CATS) ? "both" : "row" : "column");
	zip_put(z, ">");
	for (int i = 0; i < 2; i++) {
		const char *t = i ? c->yname : c->xname;
		zip_printf(z, "<chart:axis chart:dimension=\"%s\" chart:name=\"primary-%s\" chart:style-name=\"%s\">", i ? "y" : "x", i ? "y" : "x", i ? "ay" : "ax");
		if (t && *t && !round)
			zip_printf(z, "<chart:title chart:style-name=\"%s\"><text:p>", (c->kind == CH_BAR) == i ? "foot" : "side"), words(z, t), zip_put(z, "</text:p></chart:title>");
		if (!i && c->m && !xy && has(c, 0, REF_CATS))
			zip_put(z, "<chart:categories table:cell-range-address=\""), range_out(z, c, 0, REF_CATS), zip_put(z, "\"/>");
		if (c->grid && !round && (i || xy))
			zip_put(z, "<chart:grid chart:style-name=\"grid\" chart:class=\"major\"/>");
		zip_put(z, "</chart:axis>");
	}
	for (int i = 0; i < c->m; i++) {
		if (!has(c, i, REF_VALS))
			continue;
		zip_printf(z, "<chart:series chart:style-name=\"s%d\" chart:class=\"%s\" chart:values-cell-range-address=\"", i, classes[c->kind == CH_RING ? CH_PIE : c->kind]), range_out(z, c, i, REF_VALS)   /* (a ring's series are a pie's) */, zip_put(z, "\"");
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
