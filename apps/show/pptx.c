/* PowerPoint's files, read (.pptx): each slide with what its layout, its master and the theme give it, made into shapes that
 * have it all themselves. */
#include "../works/plotfile.h"
#include "deckfile.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define EMU 12700.0

typedef struct { char part[160]; Node *root, *rels; } Part;
enum { MOST_PARTS = 4000 };
typedef struct {
	Deck *d;
	const Zip *z;
	Part part[MOST_PARTS]; int npart;
	uint32_t color[C_COLORS];
	char major[48], minor[48], theme[64];
	double lines[3];
	const Node *fills;                    /* (the theme's own, for shapes that ask by number) */
	char map[12][12];                     /* (what bg1, tx1... are, as the master says) */
	Part *slide, *layout, *master;        /* (where we are) */
	Part *here;                           /* (whose relations its ids are) */
	int drawing;                          /* (in a diagram's: it has none within it) */
	const Node *other;                    /* (presentation.xml's defaultTextStyle) */
	Node *types;                          /* ([Content_Types].xml, once it's been asked for) */
	struct { char key[160]; int design; } made[200]; int nmade;
	struct { char part[160]; int pic; } pics[1000]; int npics;
	struct { char part[200]; int id; } *page; int npage;   /* (the slides there are, known before they're read: for links to them) */
} In;

static const char *const color_names[C_COLORS] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
static const char *const map_names[12] = {"tx1", "bg1", "tx2", "bg2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};

/* ---------- parts, and what they point to ---------- */

static Part *part_of(In *in, const char *name)
{
	for (int i = 0; i < in->npart; i++)
		if (!strcmp(in->part[i].part, name))
			return &in->part[i];
	if (in->npart == MOST_PARTS)
		return NULL;
	Node *root = tree_read(in->z, name);
	if (!root)
		return NULL;
	Part *p = &in->part[in->npart++];
	char r[240];
	const char *b = strrchr(name, '/');
	snprintf(p->part, sizeof p->part, "%s", name);
	snprintf(r, sizeof r, "%.*s_rels/%s.rels", b ? (int)(b + 1 - name) : 0, name, b ? b + 1 : name);
	p->root = root, p->rels = tree_read(in->z, r);
	return p;
}

static void part_drop(In *in, Part *p)   /* (a slide's, when it's been read, and what was read since) */
{
	for (Part *q = &in->part[in->npart - 1]; q >= p; q--)
		tree_free(q->root), tree_free(q->rels), in->npart--;
}

/* where a relation goes: by its id, or (id NULL) the first of a kind */
static int target(const Part *p, const char *id, const char *kind, char *out, size_t n, int *outside)
{
	for (const Node *r = p && p->rels ? p->rels->kid : NULL; r; r = r->next) {
		const char *t = at(r, "Target"), *k = at(r, "Type"), *i = at(r, "Id"), *m = at(r, "TargetMode");
		size_t kl = kind ? strlen(kind) : 0, l = k ? strlen(k) : 0;
		if (!t || (id ? !i || strcmp(i, id) : !(l >= kl && !strcmp(k + l - kl, kind))))
			continue;
		if (outside)
			*outside = m && !strcmp(m, "External");
		if ((m && !strcmp(m, "External")) || *t == '#') {
			snprintf(out, n, "%s", t);
			return 1;
		}
		if (*t == '/') {
			snprintf(out, n, "%s", t + 1);
			return 1;
		}
		const char *b = strrchr(p->part, '/');
		int up = b ? (int)(b - p->part) : 0;
		while (!strncmp(t, "../", 3)) {
			t += 3;
			while (up > 0 && p->part[--up] != '/')
				;
		}
		snprintf(out, n, "%.*s%s%s", up, p->part, up ? "/" : "", t);
		return 1;
	}
	return 0;
}

/* ---------- colours ---------- */
static uint32_t mix(uint32_t c, uint32_t with, double k)   /* (k of c) */
{
	uint32_t o = 0;
	for (int i = 0; i < 24; i += 8)
		o |= (uint32_t)lround((c >> i & 255) * k + (with >> i & 255) * (1 - k)) << i;
	return o;
}

/* lighter or darker, as light adds up rather than as it's numbered: what PowerPoint's tint and shade are */
static uint32_t light(uint32_t c, double k, int up)
{
	uint32_t o = 0;
	for (int i = 0; i < 24; i += 8) {
		double v = (c >> i & 255) / 255.0;
		v = v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
		v = v * k + (up ? 1 - k : 0);
		v = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055;
		o |= (uint32_t)lround(fmin(fmax(v, 0), 1) * 255) << i;
	}
	return o;
}

static uint32_t named(const In *in, const char *n, uint32_t ph)
{
	if (!strcmp(n, "phClr"))
		return ph;
	for (int i = 0; i < 12; i++)
		if (!strcmp(map_names[i], n))
			n = *in->map[i] ? in->map[i] : color_names[i];
	for (int i = 0; i < C_COLORS; i++)
		if (!strcmp(color_names[i], n))
			return in->color[i];
	return 0;
}

/* a colour element (srgbClr, schemeClr...) with what's done to it; clear: how see-through, per cent */
static int color_in(const In *in, const Node *n, uint32_t ph, uint32_t *c, int *clear)
{
	static const struct { const char *n; uint32_t c; } preset[] = {{"black", 0}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"gray", 0x808080}, {"orange", 0xffa500}, {"purple", 0x800080}, {"cyan", 0x00ffff}, {"magenta", 0xff00ff}, {"navy", 0x000080}};
	const char *v = at(n, "val");
	if (!n || !n->name)
		return 0;
	if (is(n, "srgbClr") && v)
		*c = (uint32_t)strtoul(v, NULL, 16) & 0xffffff;
	else if (is(n, "schemeClr") && v)
		*c = named(in, v, ph);
	else if (is(n, "sysClr"))
		*c = at(n, "lastClr") ? (uint32_t)strtoul(at(n, "lastClr"), NULL, 16) & 0xffffff : v && strstr(v, "indow") && !strstr(v, "Text") ? 0xffffff : 0;
	else if (is(n, "prstClr") && v) {
		*c = 0x808080;
		for (size_t i = 0; i < sizeof preset / sizeof *preset; i++)
			if (!strcmp(preset[i].n, v))
				*c = preset[i].c;
	} else if (is(n, "scrgbClr"))
		*c = (uint32_t)(at_num(n, "r", 0) / 100000 * 255) << 16 | (uint32_t)(at_num(n, "g", 0) / 100000 * 255) << 8 | (uint32_t)(at_num(n, "b", 0) / 100000 * 255);
	else
		return 0;
	for (const Node *m = n->kid; m; m = m->next) {
		double k = at_num(m, "val", 0) / 100000;
		if (is(m, "lumMod"))
			*c = color_lum(*c, 1, k, is(m->next, "lumOff") ? at_num(m->next, "val", 0) / 100000 : 0);
		else if (is(m, "satMod"))
			*c = color_lum(*c, k, 1, 0);
		else if (is(m, "tint"))
			*c = light(*c, k, 1);
		else if (is(m, "shade"))
			*c = light(*c, k, 0);
		else if (is(m, "alpha") && clear)
			*clear = (int)lround((1 - k) * 100);
	}
	return 1;
}

static int color_of(const In *in, const Node *holder, uint32_t ph, uint32_t *c, int *clear)   /* (the colour in it) */
{
	for (const Node *k = holder ? holder->kid : NULL; k; k = k->next)
		if (color_in(in, k, ph, c, clear))
			return 1;
	return 0;
}

/* ---------- pictures ---------- */

static int picture_in(In *in, const char *id)
{
	char part[200];
	size_t n;
	const char *kind;
	int w, h, out = 0, pic = 0;
	if (!id || !target(in->here, id, NULL, part, sizeof part, &out) || out)
		return 0;
	for (int i = 0; i < in->npics; i++)
		if (!strcmp(in->pics[i].part, part))
			return in->pics[i].pic;
	void *data = zip_whole(in->z, part, &n);
	if (data && pic_kind(data, n, &kind, &w, &h))
		pic = doc_pic(in->d->pool, data, n, kind, w, h);
	else
		in->d->lost |= LOST_OTHER;
	free(data);
	if (in->npics < 1000)
		snprintf(in->pics[in->npics].part, sizeof in->pics->part, "%.159s", part), in->pics[in->npics++].pic = pic;
	return pic;
}

/* ---------- charts ---------- */

static const char *type_of(In *in, const char *part)   /* (what [Content_Types].xml says it is) */
{
	const char *ext = strrchr(part, '.'), *usual = "application/octet-stream";
	if (!in->types)
		in->types = tree_read(in->z, "[Content_Types].xml");
	for (const Node *n = in->types ? in->types->kid : NULL; n; n = n->next) {
		const char *p = at(n, "PartName"), *e = at(n, "Extension"), *t = at(n, "ContentType");
		if (t && p && !strcasecmp(p + (*p == '/'), part))
			return t;
		if (t && e && ext && !strcasecmp(e, ext + 1))
			usual = t;
	}
	return usual;
}

/* a part of a chart's as it is, and those it goes to: its number, or -1 */
static int part_kept(In *in, ChartDoc *c, const char *part, char (*seen)[200])
{
	enum { MOST = 32 };
	for (int i = 0; i < c->npart; i++)
		if (!strcmp(seen[i], part))
			return i;
	size_t n;
	void *data = c->npart < MOST ? zip_whole(in->z, part, &n) : NULL;
	if (!data)
		return -1;
	const char *name = strrchr(part, '/') ? strrchr(part, '/') + 1 : part;
	char dir[64] = "charts", r[240];
	if (!strncmp(part, "ppt/", 4) && name - part > 5 && name - part < 60 && !memchr(part + 4, '/', (size_t)(name - part - 5)))
		snprintf(dir, sizeof dir, "%.*s", (int)(name - part - 5), part + 4);
	int me = c->npart;
	ChartPart *p = chart_part(c, dir, name, type_of(in, part));
	p->data = data, p->n = n;
	snprintf(seen[me], sizeof *seen, "%s", part);
	snprintf(r, sizeof r, "%.*s_rels/%s.rels", (int)(name - part), part, name);
	Part here = {.rels = tree_read(in->z, r)};
	snprintf(here.part, sizeof here.part, "%s", part);
	for (const Node *k = here.rels ? here.rels->kid : NULL; k; k = k->next) {
		char to[200];
		int out = 0;
		if (!at(k, "Id") || !at(k, "Type") || !target(&here, at(k, "Id"), NULL, to, sizeof to, &out))
			continue;
		ChartLink l = {.part = out ? -1 : part_kept(in, c, to, seen)};
		if (!out && l.part < 0)
			continue;
		p = &c->part[me];   /* (there may be more of them now) */
		if (!(p->link = realloc(p->link, (size_t)(p->nlink + 1) * sizeof *p->link)) || !(l.id = strdup(at(k, "Id"))) || !(l.kind = strdup(at(k, "Type"))) || !(l.to = strdup(out ? to : "")))
			abort();
		p->link[p->nlink++] = l;
	}
	tree_free(here.rels);
	return me;
}

static ChartDoc *chart_in(In *in, const char *id)
{
	char part[200], seen[32][200];
	uint32_t theme[12];
	int out = 0;
	if (!id || !target(in->here, id, NULL, part, sizeof part, &out) || out)
		return NULL;
	ChartDoc *c = calloc(1, sizeof *c);
	if (!c)
		abort();
	c->ref = 1, c->from = DECK_PPTX;
	for (int i = 0; i < 12; i++)
		theme[i] = named(in, map_names[i], 0);
	Plot *p = &c->plot;
	p->ink = 0xff000000u | theme[0], p->size = 10, p->head = 12, p->pen = 1, p->nwheel = 12;
	snprintf(p->font, sizeof p->font, "%s", in->minor);
	for (int i = 0; i < 6; i++)   /* (the theme's six, then those darker) */
		p->wheel[i] = theme[4 + i], p->wheel[6 + i] = color_lum(theme[4 + i], 1, 0.6, 0);
	if (plot_in_xml(in->z, part, theme, 1, p) < 0 || part_kept(in, c, part, seen) < 0) {
		chart_drop(c);
		return NULL;
	}
	return c;
}

/* ---------- fills and lines ---------- */

static int fill_in(In *in, const Node *holder, uint32_t ph, Paint *f, const Paint *group)   /* (1: it says) */
{
	for (const Node *n = holder ? holder->kid : NULL; n; n = n->next) {
		int clear = 0;
		uint32_t c = 0;
		if (is(n, "noFill")) {
			*f = (Paint){0};
			return 1;
		}
		if (is(n, "solidFill")) {
			*f = (Paint){0};
			if (color_of(in, n, ph, &c, &clear))
				*f = paint_solid(c), f->clear = (uint8_t)(clear < 0 ? 0 : clear > 100 ? 100 : clear);
			return 1;
		}
		if (is(n, "gradFill")) {
			Paint p = {.kind = PAINT_SHADE};
			double sum = 0;
			for (const Node *g = kid(n, "gsLst") ? kid(n, "gsLst")->kid : NULL; g; g = g->next)
				if (is(g, "gs") && p.nstop < STOPS && color_of(in, g, ph, &c, &clear))
					p.stop[p.nstop].c = c, p.stop[p.nstop++].at = (int)(at_num(g, "pos", 0) / 1000), sum += clear, clear = 0;
			for (int i = 1; i < p.nstop; i++)   /* (in order) */
				for (int k = i; k > 0 && p.stop[k].at < p.stop[k - 1].at; k--) {
					int a = p.stop[k].at;
					uint32_t t = p.stop[k].c;
					p.stop[k] = p.stop[k - 1], p.stop[k - 1].at = a, p.stop[k - 1].c = t;
				}
			p.kind = kid(n, "path") ? PAINT_ROUND : PAINT_SHADE;
			p.angle = (int16_t)(at_num(kid(n, "lin"), "ang", 5400000) / 60000);
			p.c = p.nstop ? p.stop[0].c : 0, p.clear = (uint8_t)(p.nstop ? sum / p.nstop : 0);
			if (p.kind == PAINT_ROUND)   /* (PowerPoint's go from the middle out, and so do ours) */
				p.angle = 0;
			*f = p.nstop > 1 ? p : paint_solid(p.c);
			return 1;
		}
		if (is(n, "blipFill")) {
			int pic = picture_in(in, at(kid(n, "blip"), "r:embed"));
			*f = pic ? (Paint){.kind = PAINT_PIC, .pic = pic} : paint_solid(0xd9d9d9);
			return 1;
		}
		if (is(n, "pattFill")) {
			uint32_t b = 0xffffff;
			c = 0;
			color_of(in, kid(n, "fgClr"), ph, &c, NULL), color_of(in, kid(n, "bgClr"), ph, &b, NULL);
			*f = paint_solid(mix(c, b, 0.4));
			return 1;
		}
		if (is(n, "grpFill")) {
			*f = group ? *group : (Paint){0};
			return 1;
		}
	}
	return 0;
}

static void line_in(In *in, const Node *ln, uint32_t ph, Shape *s)
{
	static const struct { const char *n; int k; } tips[] = {{"triangle", TIP_ARROW}, {"stealth", TIP_ARROW}, {"arrow", TIP_OPEN}, {"oval", TIP_ROUND}, {"diamond", TIP_DIAMOND}};
	uint32_t c;
	if (!ln)
		return;
	if (at(ln, "w"))
		s->line_w = (float)(at_num(ln, "w", 9525) / EMU);
	if (kid(ln, "noFill"))
		s->line = AUTO_COLOR;
	else if (kid(ln, "solidFill")) {
		if (color_of(in, kid(ln, "solidFill"), ph, &c, NULL))
			s->line = c;
	} else if (kid_at(ln, "gradFill/gsLst/gs") && color_of(in, kid_at(ln, "gradFill/gsLst/gs"), ph, &c, NULL))
		s->line = c;
	const char *d = at(kid(ln, "prstDash"), "val");
	if (d)
		s->dash = !strcmp(d, "solid") ? 0 : strstr(d, "Dot") && !strstr(d, "ash") ? 2 : !strcmp(d, "dot") ? 2 : 1;
	for (int e = 0; e < 2; e++) {
		const char *t = at(kid(ln, e ? "tailEnd" : "headEnd"), "type");
		for (size_t i = 0; t && i < sizeof tips / sizeof *tips; i++)
			if (!strcmp(tips[i].n, t))
				*(e ? &s->tip1 : &s->tip0) = (uint8_t)tips[i].k;
	}
}

/* ---------- outlines ---------- */

typedef struct { char n[24]; double v; } Guide;
typedef struct { Guide g[200]; int n; double w, h; } Guides;

static double guide(const Guides *g, const char *t)
{
	if (!t || !*t)
		return 0;
	if (isdigit((unsigned char)*t) || *t == '-')
		return strtod(t, NULL);
	for (int i = g->n - 1; i >= 0; i--)
		if (!strcmp(g->g[i].n, t))
			return g->g[i].v;
	double w = g->w, h = g->h, ss = fmin(w, h), ls = fmax(w, h);
	const struct { const char *n; double v; } k[] = {{"w", w}, {"h", h}, {"r", w}, {"b", h}, {"hc", w / 2}, {"vc", h / 2}, {"ss", ss}, {"ls", ls}, {"cd2", 10800000}, {"cd4", 5400000}, {"cd8", 2700000}, {"3cd4", 16200000}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (!strcmp(k[i].n, t))
			return k[i].v;
	if (!strncmp(t, "wd", 2) || !strncmp(t, "hd", 2) || !strncmp(t, "ssd", 3)) {
		double by = strtod(t + (*t == 's' ? 3 : 2), NULL);
		return by ? (*t == 'w' ? w : *t == 'h' ? h : ss) / by : 0;
	}
	return 0;
}

static void guides_in(Guides *g, const Node *l)
{
	for (const Node *n = l ? l->kid : NULL; n && g->n < 200; n = n->next) {
		const char *f = at(n, "fmla"), *name = at(n, "name");
		char op[8] = "", a[3][32] = {"", "", ""};
		if (!f || !name || sscanf(f, "%7s %31s %31s %31s", op, a[0], a[1], a[2]) < 2)
			continue;
		double x = guide(g, a[0]), y = guide(g, a[1]), z = guide(g, a[2]), v = x, t = M_PI / 180 / 60000;
		if (!strcmp(op, "*/")) v = z ? x * y / z : 0;
		else if (!strcmp(op, "+-")) v = x + y - z;
		else if (!strcmp(op, "+/")) v = z ? (x + y) / z : 0;
		else if (!strcmp(op, "?:")) v = x > 0 ? y : z;
		else if (!strcmp(op, "abs")) v = fabs(x);
		else if (!strcmp(op, "sqrt")) v = sqrt(fmax(x, 0));
		else if (!strcmp(op, "max")) v = fmax(x, y);
		else if (!strcmp(op, "min")) v = fmin(x, y);
		else if (!strcmp(op, "pin")) v = y < x ? x : y > z ? z : y;
		else if (!strcmp(op, "sin")) v = x * sin(y * t);
		else if (!strcmp(op, "cos")) v = x * cos(y * t);
		else if (!strcmp(op, "tan")) v = x * tan(y * t);
		else if (!strcmp(op, "at2")) v = atan2(y, x) / t;
		else if (!strcmp(op, "mod")) v = sqrt(x * x + y * y + z * z);
		else if (!strcmp(op, "cat2")) v = x * cos(atan2(z, y));
		else if (!strcmp(op, "sat2")) v = x * sin(atan2(z, y));
		snprintf(g->g[g->n].n, sizeof g->g->n, "%.23s", name), g->g[g->n++].v = v;
	}
}

static void outline_in(const Node *pr, Shape *s)
{
	const Node *pg = kid(pr, "prstGeom"), *cg = kid(pr, "custGeom");
	if (pg && at(pg, "prst")) {
		const char *p = at(pg, "prst");
		int had[8] = {0}, n = geom_adj(p, had);
		snprintf(s->geom, sizeof s->geom, "%.39s", p);
		for (const Node *g = kid(pg, "avLst") ? kid(pg, "avLst")->kid : NULL; g; g = g->next) {
			const char *f = at(g, "fmla"), *nm = at(g, "name");
			int i = nm && !strncmp(nm, "adj", 3) ? atoi(nm + 3) : 0;
			i = i ? i - 1 : 0;
			if (f && !strncmp(f, "val ", 4) && i < 8) {
				for (int k = s->nadj; k <= i; k++)
					s->adj[k] = k < n ? had[k] : 0;
				s->adj[i] = atoi(f + 4), s->nadj = (uint8_t)(i + 1 > s->nadj ? i + 1 : s->nadj);
			}
		}
		return;
	}
	if (!cg)
		return;
	*s->geom = 0;
	for (const Node *p = kid(cg, "pathLst") ? kid(cg, "pathLst")->kid : NULL; p; p = p->next) {
		if (!is(p, "path"))
			continue;
		static Guides g;
		g.n = 0, g.w = s->w * EMU, g.h = s->h * EMU;
		guides_in(&g, kid(cg, "avLst")), guides_in(&g, kid(cg, "gdLst"));
		double w = at_num(p, "w", 0), h = at_num(p, "h", 0), x = 0, y = 0;
		w = w > 0 ? w : g.w > 0 ? g.w : 1, h = h > 0 ? h : g.h > 0 ? g.h : 1;
		for (const Node *c = p->kid; c; c = c->next) {
			double q[8];
			int n = 0;
			for (const Node *t = c->kid; t && n < 6; t = t->next)
				if (is(t, "pt"))
					q[n++] = guide(&g, at(t, "x")), q[n++] = guide(&g, at(t, "y"));
			if (is(c, "close"))
				path_point(s, 0, 0, P_CLOSE);
			else if (is(c, "moveTo") && n == 2)
				path_point(s, (x = q[0]) / w, (y = q[1]) / h, P_MOVE);
			else if (is(c, "lnTo") && n == 2)
				path_point(s, (x = q[0]) / w, (y = q[1]) / h, P_LINE);
			else if ((is(c, "cubicBezTo") && n == 6) || (is(c, "quadBezTo") && n == 4)) {
				if (n == 4)   /* (the same curve, with two handles) */
					q[6] = q[2], q[7] = q[3], q[4] = q[6], q[5] = q[7], q[2] = q[6] + 2.0 / 3 * (q[0] - q[6]), q[3] = q[7] + 2.0 / 3 * (q[1] - q[7]), q[0] = x + 2.0 / 3 * (q[0] - x), q[1] = y + 2.0 / 3 * (q[1] - y);
				path_curve(s, x / w, y / h, (const double[]){q[0] / w, q[1] / h, q[2] / w, q[3] / h, q[4] / w, q[5] / h});
				x = q[4], y = q[5];
			} else if (is(c, "arcTo")) {
				double rx = guide(&g, at(c, "wR")), ry = guide(&g, at(c, "hR")), st = guide(&g, at(c, "stAng")) / 60000 * M_PI / 180, sw = guide(&g, at(c, "swAng")) / 60000 * M_PI / 180;
				double cx = x - rx * cos(st), cy = y - ry * sin(st);
				int k = 4 + (int)(fabs(sw) * 8);
				k = k > 200 ? 200 : k;
				for (int i = 1; i <= k; i++)
					path_point(s, (x = cx + rx * cos(st + sw * i / k)) / w, (y = cy + ry * sin(st + sw * i / k)) / h, P_LINE);
			}
		}
	}
	if (!s->npath)
		snprintf(s->geom, sizeof s->geom, "rect");
}

/* ---------- text ---------- */

typedef struct { Look l; Set s; int kind; char dot[24]; int from; double before, after; } Level;   /* (before, after: parts of its size, when they're so; kind: -1 no bullet) */

/* what a click does (hlinkClick): the address or the place in the presentation, as a word of the pool's; 0 when it's nothing
 * we do (which is said to be lost) */
static uint32_t link_in(In *in, const Node *h)
{
	const char *act = at(h, "action"), *jump = act ? strstr(act, "jump=") : NULL;
	char to[1024] = "", t[40];
	int out = 0, leads = h && at(h, "r:id") && *at(h, "r:id") && target(in->here, at(h, "r:id"), NULL, to, sizeof to, &out);
	for (int i = 0; jump && i < JUMPS; i++)
		if (!strcmp(jump + 5, jumps[i].pptx))
			return doc_word(in->d->pool, jumps[i].to);
	if (leads && (out || *to == '#') && (!act || !*act || strstr(act, "hlinkfile") || strstr(act, "hlinkpres")))
		return doc_word(in->d->pool, to);
	for (int i = 0; leads && !out && i < in->npage; i++)
		if (!strcmp(in->page[i].part, to)) {
			snprintf(t, sizeof t, "#slide-%d", in->page[i].id);
			return doc_word(in->d->pool, t);
		}
	if (h && (leads || (act && *act && !strstr(act, "noaction") && !strstr(act, "media"))))   /* (a video's is to play it) */
		in->d->lost |= LOST_LINKS;
	return 0;
}

static void look_in(In *in, const Node *r, Look *l)
{
	const char *v;
	uint32_t c;
	if (!r)
		return;
	if ((v = at(r, "sz")))
		l->size = (uint16_t)fmin(fmax(strtod(v, NULL) / 50, 2), 1600);
	static const struct { const char *n; unsigned f; } flag[] = {{"b", L_BOLD}, {"i", L_ITALIC}};
	for (int i = 0; i < 2; i++)
		if ((v = at(r, flag[i].n)))
			l->flags = (uint16_t)(*v == '1' || *v == 't' ? l->flags | flag[i].f : l->flags & ~flag[i].f);
	if ((v = at(r, "u")))
		l->flags = (uint16_t)(strcmp(v, "none") ? l->flags | L_UNDER : l->flags & ~L_UNDER);
	if ((v = at(r, "strike")))
		l->flags = (uint16_t)(strcmp(v, "noStrike") ? l->flags | L_STRIKE : l->flags & ~L_STRIKE);
	if ((v = at(r, "cap")))
		l->flags = (uint16_t)((l->flags & ~(L_CAPS | L_SMALL)) | (!strcmp(v, "all") ? L_CAPS : !strcmp(v, "small") ? L_SMALL : 0));
	if ((v = at(r, "baseline")))
		l->flags = (uint16_t)((l->flags & ~(L_SUP | L_SUB)) | (atoi(v) > 0 ? L_SUP : atoi(v) < 0 ? L_SUB : 0));
	if (kid(r, "solidFill") && color_of(in, kid(r, "solidFill"), 0, &c, NULL))
		l->color = c;
	else if (kid_at(r, "gradFill/gsLst/gs") && color_of(in, kid_at(r, "gradFill/gsLst/gs"), 0, &c, NULL))
		l->color = c;
	if (kid(r, "highlight") && color_of(in, kid(r, "highlight"), 0, &c, NULL))
		l->back = c;
	if ((v = at(kid(r, "latin"), "typeface")) && *v)
		look_font(l, !strncmp(v, "+mj", 3) ? in->major : !strncmp(v, "+mn", 3) ? in->minor : v);
	uint32_t to = link_in(in, kid(r, "hlinkClick"));
	if (to)
		l->link = to, l->color = in->color[C_LINK];
}

static int symbol(const char *t)   /* (Wingdings' and Symbol's bullets, by the letters they're under) */
{
	int n;
	uint32_t c = utf8_get(t, (int)strlen(t), &n);
	switch (c & 0xff) {
	case 0xa7: return 0x25aa;
	case 0xa8: return 0x25a1;
	case 0xd8: return 0x27a2;
	case 0xfc: return 0x2713;
	case 0x76: return 0x2756;
	case 0x71: return 0x2751;
	case 0x6e: return 0x25a0;
	case 0x6c: return 0x25cf;
	case 0xe0: return 0x2192;
	default: return 0x2022;
	}
}

static void level_in(In *in, const Node *p, Level *v)
{
	static const struct { const char *n; int k; const char *t; } nums[] = {{"arabicPeriod", N_DECIMAL, "."}, {"arabicParenR", N_DECIMAL, ")"}, {"arabicPlain", N_DECIMAL, ""}, {"alphaLcPeriod", N_LOWER, "."}, {"alphaLcParenR", N_LOWER, ")"}, {"alphaUcPeriod", N_UPPER, "."}, {"alphaUcParenR", N_UPPER, ")"},
		{"romanLcPeriod", N_ROMAN, "."}, {"romanLcParenR", N_ROMAN, ")"}, {"romanUcPeriod", N_BIG_ROMAN, "."}};
	const char *a;
	if (!p)
		return;
	if ((a = at(p, "marL")))
		v->s.left = (int32_t)(strtod(a, NULL) / 635);
	if ((a = at(p, "marR")))
		v->s.right = (int32_t)(strtod(a, NULL) / 635);
	if ((a = at(p, "indent")))
		v->s.first = (int32_t)(strtod(a, NULL) / 635);
	if ((a = at(p, "rtl")))
		v->s.rtl = *a == '1' || *a == 't';
	if ((a = at(p, "algn")))
		v->s.align = !strcmp(a, "ctr") ? A_CENTER : !strcmp(a, "r") ? A_END : !strcmp(a, "just") || !strcmp(a, "dist") ? A_JUSTIFY : A_START;
	const char *font = at(kid(p, "buFont"), "typeface");
	for (const Node *n = p->kid; n; n = n->next) {
		const Node *pct = kid(n, "spcPct"), *pts = kid(n, "spcPts");
		double k = pct ? at_num(pct, "val", 100000) / 100000 : 0, t = pts ? at_num(pts, "val", 0) / 5 : 0;
		if (is(n, "lnSpc") && (pct || pts))
			v->s.spacing = pct ? SP_TIMES : SP_EXACT, v->s.line = (int32_t)(pct ? k * 240 : t);
		else if (is(n, "spcBef"))
			v->before = pct ? k : 0, v->s.before = (int32_t)t;
		else if (is(n, "spcAft"))
			v->after = pct ? k : 0, v->s.after = (int32_t)t;
		else if (is(n, "buNone"))
			v->kind = -1;
		else if (is(n, "buChar") && at(n, "char")) {
			const char *c = at(n, "char");
			v->kind = N_BULLET;
			if (font && (strstr(font, "ingdings") || !strcmp(font, "Symbol")))
				v->dot[utf8_put((uint32_t)symbol(c), v->dot)] = 0;
			else
				snprintf(v->dot, sizeof v->dot, "%.12s", c);
		} else if (is(n, "buBlip"))
			v->kind = N_BULLET, snprintf(v->dot, sizeof v->dot, "\xe2\x80\xa2");
		else if (is(n, "buAutoNum")) {
			v->kind = N_DECIMAL, snprintf(v->dot, sizeof v->dot, "."), v->from = (int)at_num(n, "startAt", 1);
			for (size_t i = 0; i < sizeof nums / sizeof *nums; i++)
				if (!strcmp(nums[i].n, at(n, "type") ? at(n, "type") : ""))
					v->kind = nums[i].k, snprintf(v->dot, sizeof v->dot, "%s", nums[i].t);
		} else if (is(n, "tabLst"))
			for (const Node *q = n->kid; q && v->s.ntab < MAX_TABS; q = q->next)
				if (is(q, "tab")) {
					const char *g = at(q, "algn");
					v->s.tab[v->s.ntab++] = (TabStop){(int32_t)(at_num(q, "pos", 0) / 635), g ? !strcmp(g, "ctr") ? TAB_CENTER : !strcmp(g, "r") ? TAB_RIGHT : !strcmp(g, "dec") ? TAB_DECIMAL : TAB_LEFT : TAB_LEFT, 0};
				}
	}
	look_in(in, kid(p, "defRPr"), &v->l);
}

static void set_done(In *in, Level *v, int level, Set *s)
{
	*s = v->s;
	if (s->rtl && (s->align == A_START || s->align == A_END))   /* (its left's the left; ours is where the text starts) */
		s->align = s->align == A_START ? A_END : A_START;
	s->level = (uint8_t)level;
	double size = v->l.size * 10;   /* (twips) */
	if (v->before > 0)
		s->before = (int32_t)(v->before * size * 1.2);
	if (v->after > 0)
		s->after = (int32_t)(v->after * size * 1.2);
	s->list = 0;
	if (v->kind < 0) {
		return;
	}
	List l;
	list_usual(&l, v->kind);
	for (int i = 0; i < 9; i++) {
		if (v->kind == N_BULLET)
			snprintf(l.lv[i].text, sizeof l.lv[i].text, "%s", v->dot);
		else
			l.lv[i].kind = (uint8_t)v->kind, l.lv[i].from = v->from > 0 ? v->from : 1, snprintf(l.lv[i].text, sizeof l.lv[i].text, "%%%d%.4s", i + 1, v->dot);
	}
	s->list = deck_list(in->d, &l);
}

/* a text's paragraphs; from: the list styles it goes by, those farthest off first (none: the notes, as they begin here) */
static void text_in(In *in, const Node *body, const Node *const *from, int nfrom, uint32_t color, int bold, Text *out, int row, int col)
{
	Doc *d = in->d->pool;
	for (const Node *p = body ? body->kid : NULL; p; p = p->next) {
		if (!is(p, "p"))
			continue;
		const Node *pr = kid(p, "pPr");
		int lv = (int)at_num(pr, "lvl", 0);
		char key[16];
		lv = lv < 0 ? 0 : lv > 8 ? 8 : lv;
		snprintf(key, sizeof key, "lvl%dpPr", lv + 1);
		Level v = {.l = {.size = nfrom ? 36 : 24, .color = color, .back = AUTO_COLOR}, .s = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR}, .kind = -1, .from = 1};
		look_font(&v.l, nfrom ? in->minor : "Liberation Sans");
		snprintf(v.dot, sizeof v.dot, "\xe2\x80\xa2");
		for (int i = 0; i < nfrom; i++)
			level_in(in, kid(from[i], "defPPr"), &v), level_in(in, kid(from[i], key), &v);
		if (bold)
			v.l.flags |= L_BOLD;
		level_in(in, pr, &v);
		Para *q = text_push(out);
		Look end = v.l;
		look_in(in, kid(p, "endParaRPr"), &end);
		end.link = 0;
		for (const Node *r = p->kid; r; r = r->next) {
			Look l = v.l;
			if (is(r, "r") || is(r, "fld") || is(r, "br"))
				look_in(in, kid(r, "rPr"), &l);
			if (is(r, "r") && kid(r, "t") && kid(r, "t")->kid && kid(r, "t")->kid->text) {
				const char *t = kid(r, "t")->kid->text;
				uint16_t k = doc_look(d, &l);
				for (const char *a = t; *a;) {   /* (a vertical tab: a line begun) */
					size_t n = strcspn(a, "\v\n\r");
					para_add(q, a, (int)n, k), a += n;
					if (*a)
						para_add(q, "\n", 1, k), a++;
				}
			} else if (is(r, "br"))
				para_add(q, "\n", 1, doc_look(d, &l));
			else if (is(r, "fld")) {
				const char *t = at(r, "type");
				l.field = t && !strcmp(t, "slidenum") ? FIELD_PAGE : t && !strncmp(t, "datetime", 8) ? FIELD_DATE : 0;
				if (l.field)
					para_add(q, OBJECT, 3, doc_look(d, &l));
				else if (kid(r, "t") && kid(r, "t")->kid && kid(r, "t")->kid->text)
					para_add(q, kid(r, "t")->kid->text, (int)strlen(kid(r, "t")->kid->text), doc_look(d, &l));
			} else if (is(r, "m"))
				in->d->lost |= LOST_OTHER;
		}
		Set s;
		set_done(in, &v, lv, &s);
		q->set = doc_set(d, &s);
		q->look = q->n ? para_look_at(q, q->n - 1) : doc_look(d, &end);
		q->row = (int16_t)row, q->col = (int16_t)col;
		if (row >= 0)
			q->table = 1;
		else
			q->row = q->col = 0;
	}
}

static void box_in(const Node *b, Shape *s)   /* (bodyPr) */
{
	static const char *const ins[] = {"lIns", "tIns", "rIns", "bIns"};
	const char *v;
	if (!b)
		return;
	for (int i = 0; i < 4; i++)
		if ((v = at(b, ins[i])))
			s->in[i] = (float)(strtod(v, NULL) / EMU);
	if ((v = at(b, "anchor")))
		s->valign = !strcmp(v, "ctr") ? 1 : !strcmp(v, "b") ? 2 : 0;
	if ((v = at(b, "wrap")))
		s->wrap = strcmp(v, "none") != 0;
	if (kid(b, "normAutofit"))
		s->fit = FIT_SHRINK;
	else if (kid(b, "spAutoFit"))
		s->fit = FIT_GROW;
	else if (kid(b, "noAutofit"))
		s->fit = FIT_NONE;
}

/* ---------- shapes ---------- */

typedef struct Group { double ox, oy, cx, cy, sx, sy, w, h, turn; int flipx, flipy; const struct Group *up; Paint fill; uint32_t link; } Group;

static const Node *holder_in(const Part *p, const char *type, const char *idx, int by_idx)
{
	for (const Node *s = p ? kid_at(p->root, "cSld/spTree") ? kid_at(p->root, "cSld/spTree")->kid : NULL : NULL; s; s = s->next) {
		const Node *nv = kid(s, "nvSpPr") ? kid(s, "nvSpPr") : kid(s, "nvPicPr"), *ph = kid_at(nv, "nvPr/ph");
		if (!ph)
			continue;
		const char *t = at(ph, "type") ? at(ph, "type") : "obj", *i = at(ph, "idx") ? at(ph, "idx") : "0";
		if (by_idx ? !strcmp(i, idx) && ((!strcmp(t, "title") || !strcmp(t, "ctrTitle")) == (!strcmp(type, "title") || !strcmp(type, "ctrTitle"))) : !strcmp(t, type))
			return s;
	}
	return NULL;
}

static void place_in(const Node *x, Shape *s)   /* (an xfrm) */
{
	const Node *o = kid(x, "off"), *e = kid(x, "ext");
	const char *v;
	if (!o || !e)
		return;
	s->x = at_num(o, "x", 0) / EMU, s->y = at_num(o, "y", 0) / EMU, s->w = at_num(e, "cx", 0) / EMU, s->h = at_num(e, "cy", 0) / EMU;
	s->turn = at_num(x, "rot", 0) / 60000;
	s->flipx = (v = at(x, "flipH")) && *v == '1', s->flipy = (v = at(x, "flipV")) && *v == '1';
}

static void group_on(const Group *g, Shape *s)   /* (where it is, out of the groups it's in) */
{
	for (; g; g = g->up) {
		double cx = (s->x + s->w / 2 - g->cx) * g->sx + g->ox, cy = (s->y + s->h / 2 - g->cy) * g->sy + g->oy, mx = g->ox + g->w / 2, my = g->oy + g->h / 2;
		int side = fabs(fmod(fabs(s->turn), 180) - 90) < 45;   /* (lying on its side: its width goes down) */
		s->w *= side ? g->sy : g->sx, s->h *= side ? g->sx : g->sy;
		if (g->flipx)
			cx = 2 * mx - cx, s->flipx ^= 1, s->turn = -s->turn;
		if (g->flipy)
			cy = 2 * my - cy, s->flipy ^= 1, s->turn = -s->turn;
		if (g->turn) {
			double a = g->turn * M_PI / 180, dx = cx - mx, dy = cy - my;
			cx = mx + dx * cos(a) - dy * sin(a), cy = my + dx * sin(a) + dy * cos(a), s->turn += g->turn;
		}
		s->x = cx - s->w / 2, s->y = cy - s->h / 2;
	}
	s->turn = fmod(fmod(s->turn, 360) + 360, 360);
}

static void table_in(In *in, const Node *t, Shape *s)
{
	static const struct { const char *id; int accent; } styles[] = {{"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}", 1}, {"{21E4AEA4-8DFA-4A89-87EB-49C32662AFE0}", 2}, {"{F5AB1C69-6EDB-4FF4-983F-18BD219EF322}", 3}, {"{00A15C55-8517-42AA-B614-E9B94910E393}", 4}, {"{7DF18680-E054-41AD-8BC1-D1AEF772440D}", 5}, {"{93296810-A885-4BE3-A3E7-6D5BEEA58F35}", 6}, {"{073A0DAA-6AF3-43AB-8588-CEC1D06C72B9}", 7}};
	int rows = 0, cols = 0, accent = 0, r = 0;
	const Node *pr = kid(t, "tblPr"), *g = kid(t, "tblGrid"), *sid = kid(pr, "tableStyleId");
	const char *id = sid && sid->kid && sid->kid->text ? sid->kid->text : "", *v;
	int head = (v = at(pr, "firstRow")) && *v == '1', bands = (v = at(pr, "bandRow")) && *v == '1', lined = !strstr(id, "2D5ABB26");
	for (const Node *n = g ? g->kid : NULL; n; n = n->next)
		cols += is(n, "gridCol");
	for (const Node *n = t->kid; n; n = n->next)
		rows += is(n, "tr");
	if (rows < 1 || cols < 1 || cols > 100 || (long)rows * cols > 20000) {
		in->d->lost |= LOST_CELLS;
		return;
	}
	for (size_t i = 0; i < sizeof styles / sizeof *styles; i++)
		accent = !strcmp(styles[i].id, id) ? styles[i].accent : accent;
	uint32_t main = accent == 7 ? in->color[C_DARK1] : accent ? in->color[C_ACCENT1 + accent - 1] : 0;
	s->kind = SH_TABLE, s->table = table_new(rows, cols, 0), s->line = AUTO_COLOR, s->fill = (Paint){0};
	Table *o = s->table;
	o->pad = 144, o->line = (int16_t)(accent ? 8 : lined ? 6 : 0), o->color = accent ? in->color[C_LIGHT1] : named(in, "tx1", 0), o->head = (uint8_t)head;
	int c = 0;
	for (const Node *n = g->kid; n; n = n->next)
		if (is(n, "gridCol"))
			o->width[c++] = (int32_t)(at_num(n, "w", 914400) / 635);
	int found = 0, said = 0, was = 0;
	uint32_t was_c = 0;
	for (const Node *n = t->kid; n; n = n->next) {
		if (!is(n, "tr"))
			continue;
		o->height[r] = (int32_t)(at_num(n, "h", 0) / 635), c = 0;
		for (const Node *k = n->kid; k && c < cols; k = k->next) {
			if (!is(k, "tc"))
				continue;
			CellLook *l = cell_of(o, r, c);
			const Node *tp = kid(k, "tcPr");
			int over = (int)at_num(k, "gridSpan", 1), down = (int)at_num(k, "rowSpan", 1), gone = ((v = at(k, "hMerge")) && *v == '1') ? 1 : ((v = at(k, "vMerge")) && *v == '1') ? 2 : 0;
			l->across = (uint8_t)(over < 1 ? 1 : over > cols - c ? cols - c : over), l->down = (uint8_t)(down < 1 ? 1 : down > rows - r ? rows - r : down > 250 ? 250 : down), l->gone = (uint8_t)gone;
			Paint f = {0};
			int says = fill_in(in, tp, 0, &f, NULL), top = head && !r;
			l->fill = says ? f.kind ? f.c : AUTO_COLOR : !accent ? AUTO_COLOR : top ? main : light(main, bands && !((r - head) & 1) ? 0.4 : 0.2, 1);
			l->valign = (v = at(tp, "anchor")) ? !strcmp(v, "ctr") ? 1 : !strcmp(v, "b") ? 2 : 0 : 0;
			static const char *const side[] = {"lnL", "lnR", "lnT", "lnB"};
			for (int i = 0; i < 4; i++) {
				const Node *ln = kid(tp, side[i]);
				uint32_t q = 0;
				int wide = 0, some = ln && kid(ln, "solidFill") && color_of(in, kid(ln, "solidFill"), 0, &q, NULL);
				if (some)
					wide = (int)fmin(fmax(at_num(ln, "w", 12700) / EMU * 8, 0), 800);
				if (some && !found)
					o->color = q, o->line = (int16_t)wide, found = 1;
				if (!ln || (!some && !kid(ln, "noFill")))
					continue;
				if (said++ && (wide != was || (wide && q != was_c)))   /* (ours has one kind for all of them) */
					in->d->lost |= LOST_CELLS;
				was = wide, was_c = q;
			}
			if (!gone) {
				const Node *from[2] = {in->other, kid_at(k, "txBody/lstStyle")};
				int had = s->text.n;
				text_in(in, kid(k, "txBody"), from, 2, accent && top ? in->color[C_LIGHT1] : named(in, "tx1", 0), accent && top, &s->text, r, c);
				if (accent && top)   /* (the style's, over the usual colour) */
					for (int i = had; i < s->text.n; i++)
						for (int j = -1; j < s->text.p[i].nrun; j++) {
							uint16_t *w = j < 0 ? &s->text.p[i].look : &s->text.p[i].run[j].look;
							Look q = in->d->pool->look[*w];
							if (q.color == named(in, "tx1", 0))
								q.color = in->color[C_LIGHT1], *w = doc_look(in->d->pool, &q);
						}
				if (s->text.n == had) {
					Para *p = text_push(&s->text);
					Look q = {.size = 36, .color = named(in, "tx1", 0), .back = AUTO_COLOR};
					Set st = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
					look_font(&q, in->minor);
					p->look = doc_look(in->d->pool, &q), p->set = doc_set(in->d->pool, &st), p->row = (int16_t)r, p->col = (int16_t)c, p->table = 1;
				}
			}
			c++;
		}
		r++;
	}
	for (int y = 0; y < rows; y++)   /* (what's joined, checked: a cell covered by none is one again) */
		for (int x = 0; x < cols; x++) {
			CellLook *l = cell_of(o, y, x);
			int by = 0;
			for (int a = y; a >= 0 && !by; a--)
				for (int b = x; b >= 0 && !by; b--)
					if (a != y || b != x)
						by = !cell_of(o, a, b)->gone && a + cell_of(o, a, b)->down > y && b + cell_of(o, a, b)->across > x;
			if (!by)
				l->gone = 0;
			else if (!l->gone)
				l->gone = 1, l->across = l->down = 1;
		}
	/* its text in order, each cell that shows with a paragraph, those that don't with none */
	Text in_order = {0};
	for (int y = 0; y < rows; y++)
		for (int x = 0; x < cols; x++) {
			int some = 0;
			for (int i = 0; i < s->text.n; i++)
				if (s->text.p[i].row == y && s->text.p[i].col == x && !cell_of(o, y, x)->gone) {
					Para *p = text_push(&in_order);
					para_free(p), *p = para_copy(&s->text.p[i]), some = 1;
				}
			if (!some && !cell_of(o, y, x)->gone) {
				Para *p = text_push(&in_order);
				p->look = s->text.n ? s->text.p[0].look : 0, p->set = s->text.n ? s->text.p[0].set : 0, p->row = (int16_t)y, p->col = (int16_t)x, p->table = 1;
			}
		}
	text_clear(&s->text);
	s->text = in_order;
}

typedef void (*Taken)(In *in, void *arg, Shape s);
enum { ONLY_PLAIN = 1 };   /* (a layout's or master's: not what's only a place for a slide's) */

static void shapes_in(In *in, const Node *tree, const Group *g, int how, Taken take, void *arg, int deep)
{
	for (const Node *n = tree ? tree->kid : NULL; n; n = n->next) {
		if (!n->name)
			continue;
		if (deep >= 40)
			continue;
		if (is(n, "AlternateContent")) {
			const Node *c = kid(n, "Choice"), *f = kid(n, "Fallback");
			int ours = c && (kid(c, "sp") || kid(c, "cxnSp") || kid(c, "grpSp") || kid(c, "pic"));
			shapes_in(in, ours || !f ? c : f, g, how, take, arg, deep + 1);
			continue;
		}
		if (is(n, "grpSp")) {
			const Node *x = kid_at(n, "grpSpPr/xfrm");
			Shape at0 = shape_new(SH_SHAPE, 0, 0, 0, 0);
			uint32_t to = link_in(in, kid_at(n, "nvGrpSpPr/cNvPr/hlinkClick"));
			Group k = {.up = g, .sx = 1, .sy = 1, .link = to ? to : g ? g->link : 0};
			place_in(x, &at0);
			double cw = at_num(kid(x, "chExt"), "cx", 0) / EMU, ch = at_num(kid(x, "chExt"), "cy", 0) / EMU;
			k.ox = at0.x, k.oy = at0.y, k.w = at0.w, k.h = at0.h, k.turn = at0.turn, k.flipx = at0.flipx, k.flipy = at0.flipy;
			k.cx = at_num(kid(x, "chOff"), "x", 0) / EMU, k.cy = at_num(kid(x, "chOff"), "y", 0) / EMU;
			k.sx = cw > 0 ? at0.w / cw : 1, k.sy = ch > 0 ? at0.h / ch : 1;
			if (!fill_in(in, kid(n, "grpSpPr"), 0, &k.fill, g ? &g->fill : NULL) && g)
				k.fill = g->fill;
			shapes_in(in, n, &k, how, take, arg, deep + 1);
			continue;
		}
		int line = is(n, "cxnSp"), pic = is(n, "pic"), frame = is(n, "graphicFrame");
		if (!is(n, "sp") && !line && !pic && !frame)
			continue;
		const Node *nv = kid(n, "nvSpPr") ? kid(n, "nvSpPr") : kid(n, "nvPicPr") ? kid(n, "nvPicPr") : kid(n, "nvCxnSpPr") ? kid(n, "nvCxnSpPr") : kid(n, "nvGraphicFramePr");
		const Node *ph = kid_at(nv, "nvPr/ph"), *pr = kid(n, "spPr"), *st = kid(n, "style"), *lay_ph = NULL, *mas_ph = NULL;
		const char *v, *type = ph ? at(ph, "type") ? at(ph, "type") : "obj" : NULL;
		if (ph && how & ONLY_PLAIN)
			continue;
		if ((v = at(kid(nv, "cNvPr"), "hidden")) && (*v == '1' || *v == 't')) {
			in->d->lost |= LOST_HIDDEN;
			continue;
		}
		if (kid_at(nv, "cNvPr/hlinkHover"))
			in->d->lost |= LOST_LINKS;
		Shape s = shape_new(line ? SH_LINE : pic ? SH_PIC : SH_SHAPE, 0, 0, 0, 0);
		s.link = link_in(in, kid_at(nv, "cNvPr/hlinkClick"));
		if (!s.link && g)
			s.link = g->link;
		if ((v = at(kid(nv, "cNvPr"), "name")))
			snprintf(s.name, sizeof s.name, "%.63s", v);
		if ((v = at(kid(nv, "cNvPr"), "descr")) && *v && !(s.alt = strdup(v)))
			abort();
		if (ph) {
			const char *idx = at(ph, "idx") ? at(ph, "idx") : "0", *mt = !strcmp(type, "ctrTitle") ? "title" : !strcmp(type, "subTitle") || !strcmp(type, "obj") || !strcmp(type, "tbl") || !strcmp(type, "chart") || !strcmp(type, "pic") || !strcmp(type, "dgm") || !strcmp(type, "media") ? "body" : type;
			lay_ph = holder_in(in->layout, type, idx, 1);
			if (!lay_ph)
				lay_ph = holder_in(in->layout, type, idx, 0);
			if (lay_ph && !strcmp(type, "obj")) {   /* (what the layout says it is) */
				const char *t = at(kid_at(kid(lay_ph, "nvSpPr"), "nvPr/ph"), "type");
				mt = t && (!strcmp(t, "title") || !strcmp(t, "ctrTitle")) ? "title" : mt;
			}
			mas_ph = holder_in(in->master, mt, idx, 0);
			s.hold = !strcmp(type, "title") || !strcmp(type, "ctrTitle") ? HOLD_TITLE : !strcmp(type, "subTitle") ? HOLD_SUBTITLE : !strcmp(type, "body") || !strcmp(type, "obj") ? HOLD_BODY : !strcmp(type, "dt") ? HOLD_DATE : !strcmp(type, "ftr") ? HOLD_FOOTER : !strcmp(type, "sldNum") ? HOLD_NUMBER : HOLD_NONE;
		}
		const Node *chain[3] = {mas_ph, lay_ph, n};
		uint32_t text_c = named(in, "tx1", 0);
		uint32_t rc = 0;
		if (st) {   /* (the theme's own looks for a shape) */
			const Node *lr = kid(st, "lnRef"), *fr = kid(st, "fillRef"), *tr = kid(st, "fontRef");
			int li = (int)at_num(lr, "idx", 0), fi = (int)at_num(fr, "idx", 0);
			if (li > 0 && color_of(in, lr, 0, &rc, NULL))
				s.line = rc, s.line_w = (float)in->lines[li > 3 ? 2 : li - 1];
			if (fi > 0 && color_of(in, fr, 0, &rc, NULL)) {
				const Node *f = in->fills ? in->fills->kid : NULL;
				s.fill = paint_solid(rc);
				for (int i = 1; f && (i < fi || !f->name); f = f->next)
					i += f->name != NULL;
				if (f && fi < 4) {
					Node one = {.kid = (Node *)f};
					fill_in(in, &one, rc, &s.fill, NULL);
				}
			}
			if (color_of(in, tr, 0, &rc, NULL))
				text_c = rc;
		}
		Part *was = in->here;
		for (int i = 0; i < 3; i++) {
			const Node *q = kid(chain[i], "spPr");
			in->here = i == 0 ? in->master : i == 1 ? in->layout : was;
			if (!q && chain[i] == n)
				q = pr;
			if (!q)
				continue;
			place_in(kid(q, "xfrm"), &s);
			fill_in(in, q, 0, &s.fill, g ? &g->fill : NULL);
			line_in(in, kid(q, "ln"), 0, &s);
			if (kid(q, "prstGeom") || kid(q, "custGeom"))
				free(s.path), s.path = NULL, s.npath = 0, s.nadj = 0, outline_in(q, &s);
			if (kid_at(q, "effectLst/outerShdw"))
				s.shadow = 1;
			else if (kid(q, "effectLst"))
				s.shadow = 0;
		}
		in->here = was;
		if (frame)
			place_in(kid(n, "xfrm"), &s);
		if (pic) {
			const Node *b = kid(n, "blipFill"), *r = kid(b, "srcRect");
			s.pic = picture_in(in, at(kid(b, "blip"), "r:embed"));
			static const char *const side[] = {"l", "t", "r", "b"};
			for (int i = 0; i < 4 && r; i++)
				s.crop[i] = (float)fmin(fmax(at_num(r, side[i], 0) / 100000, -1), 0.99);
			if (kid_at(nv, "nvPr/videoFile") || kid_at(nv, "nvPr/audioFile"))
				in->d->lost |= LOST_MEDIA;
			s.fill = (Paint){0}, s.hold = 0;
		}
		if (frame) {
			const Node *gd = kid_at(n, "graphic/graphicData"), *t = kid(gd, "tbl");
			char part[200];
			s.hold = 0;
			if (t)
				table_in(in, t, &s);
			else if (kid(gd, "chart") && (s.chart = chart_in(in, at(kid(gd, "chart"), "r:id"))))
				s.kind = SH_CHART, s.fill = (Paint){0}, s.line = AUTO_COLOR;
			if (!s.table && !s.chart) {
				if (kid(gd, "relIds") && !in->drawing && target(in->here, NULL, "/diagramDrawing", part, sizeof part, NULL)) {   /* (SmartArt: the shapes it was last drawn as) */
					Part *dg = part_of(in, part);
					Group k = {.up = g, .ox = s.x, .oy = s.y, .w = s.w, .h = s.h, .sx = 1, .sy = 1};
					Part *had = in->here;
					in->here = dg ? dg : had, in->drawing = 1;
					if (dg)
						shapes_in(in, kid(dg->root, "spTree"), &k, how, take, arg, deep + 1);
					in->here = had, in->drawing = 0;
				} else {
					const char *u = at(gd, "uri");
					in->d->lost |= u && strstr(u, "chart") ? LOST_CHARTS : u && strstr(u, "diagram") ? LOST_SMART : LOST_OTHER;
				}
				shape_free(&s);
				continue;
			}
		}
		const Node *body = kid(n, "txBody");
		if (body && !frame) {
			const Node *from[6], *tx = in->master ? kid(in->master->root, "txStyles") : NULL;
			int k = 0;
			from[k++] = in->other;
			if (ph)
				from[k++] = kid(tx, s.hold == HOLD_TITLE ? "titleStyle" : s.hold == HOLD_BODY || s.hold == HOLD_SUBTITLE ? "bodyStyle" : "otherStyle");
			for (int i = 0; i < 3; i++) {
				box_in(kid_at(chain[i], "txBody/bodyPr"), &s);
				from[k++] = kid_at(chain[i], "txBody/lstStyle");
			}
			text_in(in, body, from, k, text_c, 0, &s.text, -1, 0);
			if (st && !ph && text_c != named(in, "tx1", 0)) {   /* (a shape's own colour for its text, over the usual one) */
				uint32_t usual = named(in, "tx1", 0);
				for (int i = 0; i < s.text.n; i++)
					for (int j = -1; j < s.text.p[i].nrun; j++) {
						uint16_t *w = j < 0 ? &s.text.p[i].look : &s.text.p[i].run[j].look;
						Look q = in->d->pool->look[*w];
						if (q.color == usual)
							q.color = text_c, *w = doc_look(in->d->pool, &q);
					}
			}
		}
		if (s.hold && s.fit == FIT_NONE && !kid_at(n, "txBody/bodyPr/noAutofit"))
			s.fit = FIT_SHRINK;
		if (s.hold && !s.text.n)
			s.hold = 0;
		if (s.kind == SH_SHAPE && !s.text.n && !s.fill.kind && s.line == AUTO_COLOR && !s.link) {   /* (nothing to be seen) */
			shape_free(&s);
			continue;
		}
		if (s.kind == SH_SHAPE && (!strcmp(s.geom, "line") || strstr(s.geom, "Connector")) && !s.npath && s.text.n <= 1 && shape_blank(&s))
			s.kind = SH_LINE, text_clear(&s.text);
		if (s.kind == SH_LINE && s.line == AUTO_COLOR && !kid_at(pr, "ln/noFill") && !st)
			s.line = text_c;
		group_on(g, &s);
		if (s.chart)   /* (it stands upright, whatever its group does) */
			s.turn = 0, s.flipx = s.flipy = 0;
		take(in, arg, s);
	}
}

/* ---------- themes and masters ---------- */

static void theme_in(In *in, const Part *master)
{
	char part[200];
	static const uint32_t usual[C_COLORS] = {0, 0xffffff, 0x44546a, 0xe7e6e6, 0x4472c4, 0xed7d31, 0xa5a5a5, 0xffc000, 0x5b9bd5, 0x70ad47, 0x0563c1, 0x954f72};
	memcpy(in->color, usual, sizeof in->color);
	snprintf(in->major, sizeof in->major, "Calibri"), snprintf(in->minor, sizeof in->minor, "Calibri"), snprintf(in->theme, sizeof in->theme, "Office");
	in->lines[0] = 0.5, in->lines[1] = 1, in->lines[2] = 1.5;
	memset(in->map, 0, sizeof in->map), in->fills = NULL;
	const Node *m = master ? kid(master->root, "clrMap") : NULL;
	for (int i = 0; i < 12 && m; i++)
		if (at(m, map_names[i]))
			snprintf(in->map[i], sizeof in->map[i], "%.11s", at(m, map_names[i]));
	if (!master || !target(master, NULL, "/theme", part, sizeof part, NULL))
		return;
	const Part *t = part_of(in, part);
	const Node *e = t ? kid(t->root, "themeElements") : NULL, *c = kid(e, "clrScheme"), *f = kid(e, "fontScheme"), *l = kid_at(e, "fmtScheme/lnStyleLst");
	in->fills = kid_at(e, "fmtScheme/fillStyleLst");
	if (t && at(t->root, "name") && *at(t->root, "name"))
		snprintf(in->theme, sizeof in->theme, "%.63s", at(t->root, "name"));
	for (int i = 0; i < C_COLORS; i++)
		color_of(in, kid(c, color_names[i]), 0, &in->color[i], NULL);
	const char *v;
	if ((v = at(kid_at(f, "majorFont/latin"), "typeface")) && *v)
		snprintf(in->major, sizeof in->major, "%.47s", v);
	if ((v = at(kid_at(f, "minorFont/latin"), "typeface")) && *v)
		snprintf(in->minor, sizeof in->minor, "%.47s", v);
	int i = 0;
	for (const Node *n = l ? l->kid : NULL; n && i < 3; n = n->next)
		if (is(n, "ln"))
			in->lines[i++] = at_num(n, "w", 9525) / EMU;
}

static int back_in(In *in, Part *p, Paint *f)   /* (1: it has one) */
{
	const Node *b = p ? kid_at(p->root, "cSld/bg") : NULL, *r = kid(b, "bgRef");
	Part *was = in->here;
	uint32_t c = 0xffffff;
	int some = 0;
	in->here = p;
	if (kid(b, "bgPr"))
		some = fill_in(in, kid(b, "bgPr"), 0, f, NULL) && f->kind;
	else if (r && color_of(in, r, 0, &c, NULL))
		*f = paint_solid(c), some = 1;
	in->here = was;
	return some;
}

static void to_design(In *in, void *arg, Shape s)
{
	Design *g = arg;
	(void)in;
	if (!(g->s = realloc(g->s, (size_t)(g->n + 1) * sizeof *g->s)))
		abort();
	g->s[g->n++] = s;
}

static void where(const Node *s, double q[4])
{
	Shape t = shape_new(SH_SHAPE, 0, 0, 0, 0);
	place_in(kid_at(s, "spPr/xfrm"), &t);
	if (t.w > 0)
		q[0] = t.x, q[1] = t.y, q[2] = t.w, q[3] = t.h;
}

static int own_shapes(const Part *p)
{
	const Node *t = p ? kid_at(p->root, "cSld/spTree") : NULL;
	for (const Node *n = t ? t->kid : NULL; n; n = n->next)
		if ((is(n, "sp") && !kid_at(n, "nvSpPr/nvPr/ph")) || is(n, "pic") || is(n, "cxnSp") || is(n, "grpSp") || is(n, "graphicFrame") || is(n, "AlternateContent"))
			return 1;
	return 0;
}

static int design_in(In *in)
{
	Paint f = {0};
	const char *v = in->layout ? at(in->layout->root, "showMasterSp") : NULL;
	int bare = v && (*v == '0' || *v == 'f'), own = own_shapes(in->layout) || back_in(in, in->layout, &f) || bare;
	const Part *key = own ? in->layout : in->master;
	for (int i = 0; key && i < in->nmade; i++)
		if (!strcmp(in->made[i].key, key->part))
			return in->made[i].design;
	Design g;
	Deck *d = in->d;
	memset(&g, 0, sizeof g);
	snprintf(g.name, sizeof g.name, "%s", in->theme), snprintf(g.head, sizeof g.head, "%s", in->major), snprintf(g.body, sizeof g.body, "%s", in->minor);
	memcpy(g.color, in->color, sizeof g.color);
	for (int i = 0; i < 4; i++)   /* (dark on light, whichever way round the master has them) */
		g.color[i] = named(in, map_names[i], 0);
	if (!back_in(in, in->layout, &g.back) && !back_in(in, in->master, &g.back))
		g.back = paint_solid(named(in, "bg1", 0));
	Part *was = in->here;
	if (!bare)
		in->here = in->master, shapes_in(in, in->master ? kid_at(in->master->root, "cSld/spTree") : NULL, NULL, ONLY_PLAIN, to_design, &g, 0);
	in->here = in->layout, shapes_in(in, in->layout ? kid_at(in->layout->root, "cSld/spTree") : NULL, NULL, ONLY_PLAIN, to_design, &g, 0);
	in->here = was;
	/* what a new slide's title and text are like */
	double W = d->w, H = d->h, m = W * 0.07;
	const double at0[4][4] = {{m, H * 0.2, W - 2 * m, H * 0.3}, {m, H * 0.53, W - 2 * m, H * 0.2}, {m, H * 0.055, W - 2 * m, H * 0.17}, {m, H * 0.26, W - 2 * m, H * 0.62}};
	memcpy(g.at, at0, sizeof at0);
	where(holder_in(in->master, "title", "0", 0), g.at[2]), where(holder_in(in->master, "body", "1", 0), g.at[3]);
	for (const Node *r = in->master && in->master->rels ? in->master->rels->kid : NULL; r; r = r->next) {
		char part[200];
		const char *k = at(r, "Type");
		if (!k || !strstr(k, "/slideLayout") || !target(in->master, at(r, "Id"), NULL, part, sizeof part, NULL))
			continue;
		const Part *l = part_of(in, part);
		if (l && at(l->root, "type") && !strcmp(at(l->root, "type"), "title")) {
			where(holder_in(l, "ctrTitle", "0", 0), g.at[0]), where(holder_in(l, "subTitle", "1", 0), g.at[1]);
			break;
		}
	}
	const Node *tx = in->master ? kid(in->master->root, "txStyles") : NULL;
	Level t = {.l = {.size = 88, .color = named(in, "tx1", 0), .back = AUTO_COLOR}, .kind = -1}, b = t;
	b.l.size = 56;
	level_in(in, kid_at(tx, "titleStyle/lvl1pPr"), &t), level_in(in, kid_at(tx, "bodyStyle/lvl1pPr"), &b);
	g.title = t.l.color, g.words = b.l.color, g.title_align = t.s.align, g.align = A_CENTER, g.bold = (t.l.flags & L_BOLD) != 0;
	g.size[1] = t.l.size, g.size[0] = t.l.size > 100 ? t.l.size : t.l.size * 5 / 4, g.size[2] = b.l.size;
	int n = deck_design(d, &g);
	if (key && in->nmade < 200)
		snprintf(in->made[in->nmade].key, sizeof in->made->key, "%s", key->part), in->made[in->nmade++].design = n;
	return n;
}

/* ---------- slides ---------- */

static void to_slide(In *in, void *arg, Shape s) { (void)in, slide_add(arg, s); }

static void turns_in(const Node *root, Slide *s, Deck *d)
{
	const Node *t = kid(root, "transition");
	for (const Node *a = root->kid; a && !t; a = a->next)
		if (is(a, "AlternateContent"))
			t = kid_at(a, "Choice/transition") ? kid_at(a, "Choice/transition") : kid_at(a, "Fallback/transition");
	if (kid(root, "timing") && kid_at(root, "timing/tnLst/par/cTn/childTnLst/seq"))
		d->lost |= LOST_MOTION;
	if (!t)
		return;
	const char *v = at(t, "spd"), *a = at(t, "advTm");
	s->trans = kid(t, "fade") || kid(t, "dissolve") ? TRANS_FADE : kid(t, "push") ? TRANS_PUSH : kid(t, "wipe") ? TRANS_WIPE : kid(t, "cover") || kid(t, "pull") ? TRANS_COVER : kid(t, "split") ? TRANS_SPLIT : t->kid ? TRANS_FADE : TRANS_NONE;
	s->secs = v && !strcmp(v, "slow") ? 1.5f : v && !strcmp(v, "med") ? 0.8f : 0.5f;
	if (at(t, "dur"))
		s->secs = (float)fmin(fmax(at_num(t, "dur", 700) / 1000, 0.1), 10);
	s->stay = a ? (float)fmin(fmax(at_num(t, "advTm", 0) / 1000, 0), 86400) : 0;
}

static void slide_in(In *in, const char *part)
{
	static const struct { const char *n; int k; } kinds[] = {{"title", LAY_TITLE}, {"obj", LAY_CONTENT}, {"tx", LAY_CONTENT}, {"twoObj", LAY_TWO}, {"twoColTx", LAY_TWO}, {"titleOnly", LAY_HEAD}, {"blank", LAY_EMPTY}};
	char to[200];
	Deck *d = in->d;
	Part *p = part_of(in, part);
	const char *v;
	if (!p) {
		deckfile_broken();
		return;
	}
	/* (looked up before the slide's own tree goes, which must be the last one read) */
	in->layout = target(p, NULL, "/slideLayout", to, sizeof to, NULL) ? part_of(in, to) : NULL;
	Part *m = in->layout && target(in->layout, NULL, "/slideMaster", to, sizeof to, NULL) ? part_of(in, to) : NULL;
	in->master = m;
	theme_in(in, m);
	in->here = in->slide = p;
	Slide *s = slide_new(d);
	for (int i = 0; i < in->npage; i++)
		s->id = strcmp(in->page[i].part, part) ? s->id : in->page[i].id;
	s->design = design_in(in);
	Paint f = {0};
	if (back_in(in, p, &f))
		s->back = f;
	in->here = p;
	s->hidden = (v = at(p->root, "show")) && (*v == '0' || *v == 'f'), s->plain = (v = at(p->root, "showMasterSp")) && (*v == '0' || *v == 'f');
	shapes_in(in, kid_at(p->root, "cSld/spTree"), NULL, 0, to_slide, s, 0);
	turns_in(p->root, s, d);
	int t = 0, b = 0, sub = 0;
	for (int i = 0; i < s->n; i++)
		t += s->s[i].hold == HOLD_TITLE, b += s->s[i].hold == HOLD_BODY, sub += s->s[i].hold == HOLD_SUBTITLE;
	s->layout = sub ? LAY_TITLE : b > 1 ? LAY_TWO : b ? LAY_CONTENT : t ? LAY_HEAD : LAY_EMPTY;
	v = in->layout ? at(in->layout->root, "type") : NULL;
	for (size_t i = 0; v && i < sizeof kinds / sizeof *kinds; i++)
		if (!strcmp(kinds[i].n, v))
			s->layout = kinds[i].k;
	if (target(p, NULL, "/notesSlide", to, sizeof to, NULL)) {
		Node *n = tree_read(in->z, to);
		const Node *tr = kid_at(n, "cSld/spTree");
		for (const Node *q = tr ? tr->kid : NULL; q; q = q->next) {
			v = at(kid_at(q, "nvSpPr/nvPr/ph"), "type");
			if (!v || strcmp(v, "body") || !kid(q, "txBody"))
				continue;
			Text got = {0};
			text_in(in, kid(q, "txBody"), NULL, 0, AUTO_COLOR, 0, &got, -1, 0);
			for (int i = 0; i < got.n; i++) {   /* (no lists there) */
				Set q = d->pool->set[got.p[i].set];
				q.list = 0, got.p[i].set = doc_set(d->pool, &q);
			}
			if (got.n)
				text_clear(&s->notes), s->notes = got;
			break;
		}
		tree_free(n);
	}
	if (kid_at(p->root, "cSld/custDataLst"))
		d->lost |= LOST_OTHER;
	if (target(p, NULL, "/comments", to, sizeof to, NULL))
		d->lost |= LOST_NOTE;
	deck_put(d, d->n, s);
	part_drop(in, p);
}

int pptx_load(Deck *d, const Zip *z)
{
	In *in = calloc(1, sizeof *in);
	if (!in)
		abort();
	in->d = d, in->z = z;
	Part *p = part_of(in, "ppt/presentation.xml");
	int bad = -1;
	if (p && is(p->root, "presentation")) {
		const Node *sz = kid(p->root, "sldSz"), *l = kid(p->root, "sldIdLst");
		ZipIn f;
		size_t n;
		d->w = fmin(fmax(at_num(sz, "cx", 12192000) / EMU, 72), 4000), d->h = fmin(fmax(at_num(sz, "cy", 6858000) / EMU, 72), 4000);
		in->other = kid(p->root, "defaultTextStyle");
		for (const Node *s = l ? l->kid : NULL; s && in->npage < 5000; s = s->next) {
			if (!(in->page = realloc(in->page, (size_t)(in->npage + 1) * sizeof *in->page)))
				abort();
			if (is(s, "sldId") && target(p, at(s, "r:id"), NULL, in->page[in->npage].part, sizeof in->page->part, NULL))
				in->page[in->npage++].id = slide_id();
		}
		for (const Node *s = l ? l->kid : NULL; s && d->n < 5000; s = s->next) {
			char to[200];
			if (is(s, "sldId") && target(p, at(s, "r:id"), NULL, to, sizeof to, NULL)) {
				/* (its layout, master and theme read first, so that what's dropped after is the slide's alone) */
				Node *had = NULL;
				char rel[240], lay_p[200];
				const char *b = strrchr(to, '/');
				snprintf(rel, sizeof rel, "%.*s_rels/%s.rels", b ? (int)(b + 1 - to) : 0, to, b ? b + 1 : to);
				had = tree_read(z, rel);
				Part t = {.rels = had};
				snprintf(t.part, sizeof t.part, "%.159s", to);
				if (target(&t, NULL, "/slideLayout", lay_p, sizeof lay_p, NULL)) {
					Part *y = part_of(in, lay_p);
					if (y && target(y, NULL, "/slideMaster", lay_p, sizeof lay_p, NULL)) {
						Part *m = part_of(in, lay_p);
						if (m && target(m, NULL, "/theme", lay_p, sizeof lay_p, NULL))
							part_of(in, lay_p);
						for (const Node *r = m && m->rels ? m->rels->kid : NULL; r; r = r->next)
							if (at(r, "Type") && strstr(at(r, "Type"), "/slideLayout") && target(m, at(r, "Id"), NULL, lay_p, sizeof lay_p, NULL))
								part_of(in, lay_p);
					}
				}
				tree_free(had);
				slide_in(in, to);
			} else if (is(s, "sldId"))
				deckfile_broken();
		}
		if (zip_entry(z, "ppt/vbaProject.bin", &f) == 0)
			zip_end(&f), d->lost |= LOST_CODE;
		(void)n;
		Node *core = tree_read(z, "docProps/core.xml");
		if (kid(core, "title") && kid(core, "title")->kid && kid(core, "title")->kid->text)
			snprintf(d->title, sizeof d->title, "%.255s", kid(core, "title")->kid->text);
		tree_free(core);
		bad = 0;
	}
	tree_free(in->types);
	for (int i = 0; i < in->npart; i++)
		tree_free(in->part[i].root), tree_free(in->part[i].rels);
	free(in->page), free(in);
	return bad;
}
