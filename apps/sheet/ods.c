/* .ods: its cells, looks and number formats, which it keeps as a tree of pieces instead of a code: made one from the
 * other, both ways. */
#include "files.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PUSH(v, n, c) do { if ((n) == (c) && !((v) = realloc((v), (size_t)((c) = (c) ? (c) * 2 : 32) * sizeof *(v)))) abort(); } while (0)

/* ---------- reading ---------- */

enum { FAM_CELL, FAM_COL, FAM_ROW, FAM_TABLE, FAM_NUM, FAM_DRAW };
/* words among a number's figures (000.000-00): how many figures from the end, and what */
typedef struct { int at; char t[16]; } Among;

typedef struct { char *name; int fam; Style s; uint16_t st; int made, size, usual, hidden; uint32_t color; char *code; double clip[4]; int flip; unsigned has; } Named;   /* (usual: a row's height when nothing in it asks for more; clip, flip: a picture's, cut off at its left, top, right and foot, pixels) */
typedef struct {
	Book *b;
	Named *v;
	int n, cap;
	uint32_t *slot, nslot;
	Later later;
	CondIn cond;
	struct Master { char *name; Page p; } *master;   /* (how its pages are, by the name a sheet's style has) */
	int nmaster, bad;
	int64_t put;               /* (how many cells so far) */
} In;

static uint32_t key(const char *name, int fam)
{
	uint32_t h = 2166136261u + (uint32_t)fam;
	while (*name)
		h = (h ^ (unsigned char)*name++) * 16777619u;
	return h;
}

static Named *named(In *in, const char *name, int fam)
{
	if (!name || !in->nslot)
		return NULL;
	for (uint32_t i = key(name, fam) & (in->nslot - 1); in->slot[i]; i = (i + 1) & (in->nslot - 1)) {
		Named *k = &in->v[in->slot[i] - 1];
		if (k->fam == fam && !strcmp(k->name, name))
			return k;
	}
	return NULL;
}

static Named *add_named(In *in, const char *name, int fam)
{
	if ((uint32_t)in->n * 2 >= in->nslot) {
		in->nslot = in->nslot ? in->nslot * 2 : 256;
		free(in->slot);
		if (!(in->slot = calloc(in->nslot, 4)))
			abort();
		for (int k = 0; k < in->n; k++) {
			uint32_t i = key(in->v[k].name, in->v[k].fam) & (in->nslot - 1);
			while (in->slot[i])
				i = (i + 1) & (in->nslot - 1);
			in->slot[i] = (uint32_t)k + 1;
		}
	}
	PUSH(in->v, in->n, in->cap);
	in->v[in->n] = (Named){.name = strdup(name), .fam = fam};
	uint32_t i = key(name, fam) & (in->nslot - 1);
	while (in->slot[i])
		i = (i + 1) & (in->nslot - 1);
	in->slot[i] = (uint32_t)++in->n;
	return &in->v[in->n - 1];
}

static double length(const char *s)   /* ("2.5cm", in pixels) */
{
	char *e;
	double d = s ? strtod(s, &e) : 0;
	return !s ? 0 : d * (!strncmp(e, "cm", 2) ? 96 / 2.54 : !strncmp(e, "mm", 2) ? 96 / 25.4 : !strncmp(e, "in", 2) ? 96 : !strncmp(e, "pt", 2) ? 4 / 3.0 : !strncmp(e, "pc", 2) ? 16 : 1);
}

static int hex(const char *s, uint32_t *c)
{
	if (!s || *s != '#' || strlen(s) != 7)
		return 0;
	*c = (uint32_t)strtoul(s + 1, NULL, 16);
	return 1;
}

static void edge(Style *s, int i, const char *a)   /* ("0.74pt solid #000000") */
{
	const char *h = strchr(a, '#');
	double w = length(a);
	uint32_t c = 0;
	(void)hex(h, &c);
	s->border[i] = !strncmp(a, "none", 4) || w <= 0 ? L_NONE : strstr(a, "double") ? L_DOUBLE : strstr(a, "dash") ? L_DASHED : strstr(a, "dotted") ? L_DOTTED : w > 2.9 ? L_THICK : w > 1.6 ? L_MEDIUM : L_THIN;
	s->bcolor[i] = c;
}

static void quoted(Text *t, const char *s, size_t n)   /* (a format's own words, set apart from its letters) */
{
	size_t plain = strspn(s, " -/:()+$");
	if (plain >= n) {
		text_add(t, s, n);
		return;
	}
	text_add(t, "\"", 1);
	for (size_t i = 0; i < n; i++)
		if (s[i] != '"')
			text_add(t, s + i, 1);
	text_add(t, "\"", 1);
}

static void among(Text *t, size_t from, int whole, const Among *a, int n)
{
	int left = whole;
	Text o = {0};
	size_t i = from;
	for (; i < t->n && left > 0; i++) {
		text_add(&o, t->p + i, 1);
		if (!strchr("0#?", t->p[i]))
			continue;
		left--;
		for (int k = 0; k < n; k++)
			if (a[k].at == left && left)
				quoted(&o, a[k].t, strlen(a[k].t));
	}
	text_add(&o, t->p + i, t->n - i);
	t->n = from;
	text_add(t, text_of(&o), o.n);
	free(o.p);
}

static int digits(Text *t, const Xml *x)
{
	int whole = (int)attr_num(x, "number:min-integer-digits", 1), dec = (int)attr_num(x, "number:decimal-places", -1), min = (int)attr_num(x, "number:min-decimal-places", dec), group = 0;
	double f = attr_num(x, "number:display-factor", 1);
	const char *a = xml_attr(x, "number:grouping");
	group = a && *a == 't';
	whole = whole < 0 ? 0 : whole > 30 ? 30 : whole, dec = dec > 30 ? 30 : dec, min = min > dec ? dec : min;
	if ((a = xml_attr(x, "number:decimal-replacement")))
		min = 0;
	if (dec < 0 && whole == 1 && !group) {
		text_printf(t, "General");
		return 0;
	}
	int places = group && whole < 4 ? 4 : whole ? whole : 1;
	for (int i = places; i > 0; i--) {
		text_add(t, i <= whole ? "0" : "#", 1);
		if (group && i > 1 && (i - 1) % 3 == 0)
			text_add(t, ",", 1);
	}
	for (int i = 0; i < dec; i++)
		text_printf(t, "%s%s", i ? "" : ".", i < min ? "0" : "#");
	for (; f >= 1000; f /= 1000)
		text_add(t, ",", 1);
	return places;
}

/* a number style's pieces, until its end: as a code */
static void number_style(In *in, Xml *x)
{
	char kind[32], end[64];
	const char *nm = xml_attr(x, "style:name");
	Text t = {0}, w = {0};
	struct { char cond[40], to[64]; } map[4];
	Among in_it[8];
	int nmap = 0, k, in_text = 0, elapsed, places = 0, nin = 0;
	size_t figures = 0;
	snprintf(end, sizeof end, "%s", x->name), snprintf(kind, sizeof kind, "%s", xml_local(x->name));
	char name[128];
	snprintf(name, sizeof name, "%s", nm ? nm : "");
	const char *a = xml_attr(x, "number:truncate-on-overflow");
	elapsed = a && *a == 'f';
	while ((k = xml_next(x)) > 0) {
		if (k == XML_TEXT) {
			if (in_text)
				text_add(&w, x->text, x->ntext);
			continue;
		}
		if (k == XML_END) {
			if (!strcmp(x->name, end))
				break;
			if (in_text == 3 && nin < 8)
				snprintf(in_it[nin++].t, sizeof in_it->t, "%s", text_of(&w)), in_text = 0;
			else if (!strcmp(xml_local(x->name), "number") && nin)
				among(&t, figures, places, in_it, nin), nin = 0;
			if (in_text && (!strcmp(xml_local(x->name), "text") || !strcmp(xml_local(x->name), "currency-symbol"))) {
				if (in_text == 2)
					text_printf(&t, "[$%s]", text_of(&w));
				else if (w.n)
					strcmp(text_of(&w), "%") ? quoted(&t, w.p, w.n) : text_add(&t, "%", 1);
				in_text = 0;
			}
			continue;
		}
		const char *n = xml_local(x->name);
		int lng = (a = xml_attr(x, "number:style")) && !strcmp(a, "long");
		if (!strcmp(n, "text") || !strcmp(n, "currency-symbol"))
			in_text = *n == 't' ? 1 : 2, w.n = 0;
		else if (!strcmp(n, "embedded-text") && nin < 8)
			in_text = 3, w.n = 0, in_it[nin].at = (int)attr_num(x, "number:position", 0);
		else if (!strcmp(n, "number"))
			figures = t.n, places = digits(&t, x), nin = 0;
		else if (!strcmp(n, "scientific-number")) {
			int dec = (int)attr_num(x, "number:decimal-places", 2), ex = (int)attr_num(x, "number:min-exponent-digits", 2);
			text_printf(&t, "0");
			for (int i = 0; i < dec && i < 30; i++)
				text_printf(&t, i ? "0" : ".0");
			text_printf(&t, "E+");
			for (int i = 0; i < ex && i < 9; i++)
				text_add(&t, "0", 1);
		} else if (!strcmp(n, "fraction")) {
			int d = (int)attr_num(x, "number:min-denominator-digits", 1), fixed = (int)attr_num(x, "number:denominator-value", 0);
			text_printf(&t, "# ?/");
			if (fixed)
				text_printf(&t, "%d", fixed);
			for (int i = 0; i < d && !fixed && i < 3; i++)
				text_add(&t, "?", 1);
		} else if (!strcmp(n, "day")) text_printf(&t, lng ? "dd" : "d");
		else if (!strcmp(n, "month")) {
			int word = (a = xml_attr(x, "number:textual")) && *a == 't';
			text_printf(&t, word ? lng ? "mmmm" : "mmm" : lng ? "mm" : "m");
		} else if (!strcmp(n, "year")) text_printf(&t, lng ? "yyyy" : "yy");
		else if (!strcmp(n, "day-of-week")) text_printf(&t, lng ? "dddd" : "ddd");
		else if (!strcmp(n, "hours")) text_printf(&t, elapsed ? "[h]" : lng ? "hh" : "h"), elapsed = 0;
		else if (!strcmp(n, "minutes")) text_printf(&t, elapsed ? "[mm]" : lng ? "mm" : "m"), elapsed = 0;
		else if (!strcmp(n, "seconds")) {
			int dec = (int)attr_num(x, "number:decimal-places", 0);
			text_printf(&t, elapsed ? "[ss]" : lng ? "ss" : "s"), elapsed = 0;
			for (int i = 0; i < dec && i < 3; i++)
				text_printf(&t, i ? "0" : ".0");
		} else if (!strcmp(n, "am-pm")) text_printf(&t, "AM/PM");
		else if (!strcmp(n, "text-content")) text_printf(&t, "@");
		else if (!strcmp(n, "boolean")) text_printf(&t, "General");
		else if (!strcmp(n, "text-properties")) {
			uint32_t c;
			static const struct { uint32_t c; const char *n; } known[] = {{0xff0000, "[Red]"}, {0x0000ff, "[Blue]"}, {0x00ff00, "[Green]"}, {0x000000, "[Black]"}, {0xffff00, "[Yellow]"}, {0xff00ff, "[Magenta]"}, {0x00ffff, "[Cyan]"}, {0xffffff, "[White]"}};
			for (size_t i = 0; hex(xml_attr(x, "fo:color"), &c) && i < sizeof known / sizeof *known; i++)
				if (known[i].c == c)
					text_printf(&t, "%s", known[i].n);
		} else if (!strcmp(n, "map") && nmap < 4 && (a = xml_attr(x, "style:condition")) && xml_attr(x, "style:apply-style-name")) {
			snprintf(map[nmap].cond, sizeof map->cond, "%s", strncmp(a, "value()", 7) ? a : a + 7);
			snprintf(map[nmap++].to, sizeof map->to, "%s", xml_attr(x, "style:apply-style-name"));
		}
	}
	Text o = {0};
	int usual = (nmap == 1 && !strcmp(map[0].cond, ">=0")) || (nmap >= 2 && !strcmp(map[0].cond, ">0") && !strcmp(map[1].cond, "<0"));
	for (int i = 0; i < nmap; i++) {
		const Named *m = named(in, map[i].to, FAM_NUM);
		if (!usual)
			text_printf(&o, "[%s]", map[i].cond);
		text_printf(&o, "%s;", m && m->code ? *m->code ? m->code : "General" : "General");
	}
	text_add(&o, text_of(&t), t.n);
	if (*name) {
		Named *me = add_named(in, name, FAM_NUM);
		me->code = strdup(!strcmp(text_of(&o), "General") ? "" : text_of(&o));
	}
	free(t.p), free(w.p), free(o.p);
}

static void styles(In *in, const char *path, Zip *z)
{
	ZipIn f;
	Xml x;
	int k, cur = -1;
	if (zip_entry(z, path, &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *n = x.name, *a;
		if (k == XML_END) {
			if (!strcmp(n, "style:style") || !strcmp(n, "style:default-style"))
				cur = -1;
			continue;
		}
		if (!strcmp(n, "office:body"))
			break;
		if (!strncmp(n, "number:", 7) && strstr(n, "-style")) {
			number_style(in, &x);
			continue;
		}
		if (!strcmp(n, "style:style") || !strcmp(n, "style:default-style")) {
			const char *fam = xml_attr(&x, "style:family");
			int ff = !fam ? -1 : !strcmp(fam, "table-cell") ? FAM_CELL : !strcmp(fam, "table-column") ? FAM_COL : !strcmp(fam, "table-row") ? FAM_ROW : !strcmp(fam, "table") ? FAM_TABLE : !strcmp(fam, "graphic") ? FAM_DRAW : -1;
			a = xml_attr(&x, "style:name");
			if (ff < 0)
				continue;
			const char *up = xml_attr(&x, "style:parent-style-name");
			Named *p = ff != FAM_CELL ? NULL : named(in, up ? up : "\1default", FAM_CELL);
			Style from = p ? p->s : (Style){0};
			unsigned has = p && up && strcmp(up, "Default") ? p->has : 0;   /* (p may be elsewhere once there's another) */
			Named *me = add_named(in, a ? a : "\1default", ff);
			cur = in->n - 1;
			me->s = from, me->has = has;
			if (ff == FAM_TABLE && (a = xml_attr(&x, "style:master-page-name")))
				me->code = strdup(a);
			const Named *d = named(in, xml_attr(&x, "style:data-style-name"), FAM_NUM);
			if (d)
				me->s.fmt = book_fmt(in->b, d->code), me->has |= HAS_FMT;
			continue;
		}
		if (cur < 0)
			continue;
		Named *me = &in->v[cur];
		Style *s = &me->s;
		uint32_t c;
		if (!strcmp(n, "style:text-properties")) {
			if ((a = xml_attr(&x, "style:font-name")) || (a = xml_attr(&x, "fo:font-family"))) {
				size_t l = strlen(a);
				if (*a == '\'' && l > 2)
					a++, l -= 2;
				snprintf(s->font, sizeof s->font, "%.*s", (int)(l > 47 ? 47 : l), a);
			}
			if ((a = xml_attr(&x, "fo:font-size")) && strstr(a, "pt"))
				s->size = (uint16_t)(fmin(fmax(strtod(a, NULL), 1), 400) * 2 + 0.5);
			if ((a = xml_attr(&x, "fo:font-weight")))
				s->flags = (uint16_t)((s->flags & ~S_BOLD) | (!strcmp(a, "bold") || atoi(a) >= 600 ? S_BOLD : 0)), me->has |= S_BOLD;
			if ((a = xml_attr(&x, "fo:font-style")))
				s->flags = (uint16_t)((s->flags & ~S_ITALIC) | (strcmp(a, "normal") ? S_ITALIC : 0)), me->has |= S_ITALIC;
			if ((a = xml_attr(&x, "style:text-underline-style")))
				s->flags = (uint16_t)((s->flags & ~S_UNDER) | (strcmp(a, "none") ? S_UNDER : 0)), me->has |= S_UNDER;
			if ((a = xml_attr(&x, "style:text-line-through-style")))
				s->flags = (uint16_t)((s->flags & ~S_STRIKE) | (strcmp(a, "none") ? S_STRIKE : 0)), me->has |= S_STRIKE;
			if (hex(xml_attr(&x, "fo:color"), &c))
				s->flags = (uint16_t)((s->flags & ~S_COLOR) | (c ? S_COLOR : 0)), s->color = c, me->has |= S_COLOR;
		} else if (!strcmp(n, "style:table-cell-properties")) {
			if ((a = xml_attr(&x, "fo:background-color"))) {
				s->flags &= (uint16_t)~S_FILL, me->has |= S_FILL;
				if (hex(a, &c))
					s->flags |= S_FILL, s->fill = c;
			}
			if ((a = xml_attr(&x, "fo:border")))
				for (int i = 0; i < 4; i++)
					edge(s, i, a);
			if ((a = xml_attr(&x, "fo:border-left"))) edge(s, B_LEFT, a);
			if ((a = xml_attr(&x, "fo:border-right"))) edge(s, B_RIGHT, a);
			if ((a = xml_attr(&x, "fo:border-top"))) edge(s, B_TOP, a);
			if ((a = xml_attr(&x, "fo:border-bottom"))) edge(s, B_BOTTOM, a);
			for (int i = 0; i < 4; i++)
				me->has |= s->border[i] ? (unsigned)HAS_EDGE << i : 0;
			if ((a = xml_attr(&x, "style:vertical-align")))
				s->v = !strcmp(a, "top") ? V_TOP : !strcmp(a, "middle") ? V_MIDDLE : V_BOTTOM;
			if ((a = xml_attr(&x, "fo:wrap-option")))
				s->flags = (uint16_t)((s->flags & ~S_WRAP) | (!strcmp(a, "wrap") ? S_WRAP : 0));
			if ((a = xml_attr(&x, "style:text-align-source")) && !strcmp(a, "value-type"))
				s->h = H_AUTO;
		} else if (!strcmp(n, "style:paragraph-properties") && (a = xml_attr(&x, "fo:text-align")))
			s->h = !strcmp(a, "center") ? H_CENTER : !strcmp(a, "end") || !strcmp(a, "right") ? H_RIGHT : !strcmp(a, "justify") ? H_JUSTIFY : H_LEFT;
		else if (!strcmp(n, "style:table-column-properties"))
			me->size = (int)(length(xml_attr(&x, "style:column-width")) + 0.5);
		else if (!strcmp(n, "style:table-row-properties")) {
			if (!(a = xml_attr(&x, "style:use-optimal-row-height")) || *a != 't')
				me->size = (int)(length(xml_attr(&x, "style:row-height")) + 0.5);
			else
				me->usual = (int)(length(xml_attr(&x, "style:row-height")) + 0.5);
		} else if (!strcmp(n, "style:graphic-properties")) {
			if ((a = xml_attr(&x, "fo:clip")) && !strncmp(a, "rect(", 5))   /* (its top, right, foot and left) */
				for (int i = 0; i < 4 && a; i++) {
					me->clip[(i + 1) % 4] = length(a += i ? 1 : 5);
					a = strchr(a, ',');
				}
			if ((a = xml_attr(&x, "style:mirror")))
				me->flip = (strstr(a, "horizontal") != NULL) | (strstr(a, "vertical") != NULL) << 1;
		} else if (!strcmp(n, "style:table-properties")) {
			me->hidden = (a = xml_attr(&x, "table:display")) && *a == 'f';
			if (hex(xml_attr(&x, "tableooo:tab-color"), &c) || hex(xml_attr(&x, "table:tab-color"), &c))
				me->color = 0xff000000u | c;
		}
	}
	if (k < 0 || f.bad)
		in->bad = 1;
	xml_close(&x), zip_end(&f);
}

/* the pages: their sizes and margins, and what's at their head and foot */
static void masters(In *in, Zip *z)
{
	struct { char *name; Page p; double headh, footh; } *lay = NULL;
	ZipIn f;
	Xml x;
	Text t = {0};
	int k, nlay = 0, its = 0, part = -1, side = 0, foot = 0, field = 0;
	Page *p = NULL;
	if (zip_entry(z, "styles.xml", &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		const char *n = x.name, *a;
		if (k == XML_TEXT) {
			for (size_t i = 0; p && part >= 0 && !field && i < x.ntext; i++)
				text_add(&t, x.text[i] == '&' ? "&&" : x.text + i, x.text[i] == '&' ? 2 : 1);
			continue;
		}
		if (k == XML_START) {
			if (!strcmp(n, "style:page-layout") && (a = xml_attr(&x, "style:name"))) {
				if (!(lay = realloc(lay, (size_t)(nlay + 1) * sizeof *lay)))
					abort();
				Tab *u = in->b->tab[0];   /* (the usual, for what it doesn't say) */
				lay[nlay].name = strdup(a), lay[nlay].headh = lay[nlay].footh = 0;
				lay[nlay].p = u ? u->page : (Page){.w = 595.3, .h = 841.9, .left = 56.7, .right = 56.7, .top = 56.7, .bottom = 56.7, .scale = 100, .r0 = -1, .r1 = -1, .c0 = -1, .c1 = -1, .area = {0, 0, -1, -1}};
				if (!u)
					page_usual(&lay[nlay].p.w, &lay[nlay].p.h);
				nlay++;
			} else if (!strcmp(n, "style:page-layout-properties") && nlay) {
				Page *q = &lay[nlay - 1].p;
				double w = length(xml_attr(&x, "fo:page-width")) * 0.75, h = length(xml_attr(&x, "fo:page-height")) * 0.75;
				if (w > 30 && h > 30)
					q->across = w > h, q->w = w > h ? h : w, q->h = w > h ? w : h;
				static const char *const m[] = {"fo:margin-left", "fo:margin-right", "fo:margin-top", "fo:margin-bottom"};
				double *const to[] = {&q->left, &q->right, &q->top, &q->bottom};
				for (int i = 0; i < 4; i++)
					if ((a = xml_attr(&x, m[i])) || (a = xml_attr(&x, "fo:margin")))
						*to[i] = length(a) * 0.75;
				q->head = q->top, q->foot = q->bottom;
				if ((a = xml_attr(&x, "style:scale-to")))
					q->scale = atoi(a) < 10 ? 10 : atoi(a) > 400 ? 400 : atoi(a);
				q->wide = (int)attr_num(&x, "style:scale-to-X", 0), q->tall = (int)attr_num(&x, "style:scale-to-Y", 0);
				if (attr_num(&x, "style:scale-to-pages", 0) > 0)
					q->tall = (int)attr_num(&x, "style:scale-to-pages", 0);
				if ((a = xml_attr(&x, "style:print")))
					q->grid = strstr(a, "grid") != NULL, q->heads = strstr(a, "headers") != NULL;
				if ((a = xml_attr(&x, "style:table-centering")))
					q->midh = !strcmp(a, "both") || !strcmp(a, "horizontal"), q->midv = !strcmp(a, "both") || !strcmp(a, "vertical");
				q->over = (a = xml_attr(&x, "style:print-page-order")) && !strcmp(a, "ltr");
			} else if (!strcmp(n, "style:header-style") || !strcmp(n, "style:footer-style"))
				foot = n[6] == 'f';
			else if (!strcmp(n, "style:header-footer-properties") && nlay) {
				double h = length(xml_attr(&x, "fo:min-height")) * 0.75;
				h = h > 0 ? h : length(xml_attr(&x, "svg:height")) * 0.75;
				*(foot ? &lay[nlay - 1].footh : &lay[nlay - 1].headh) = h;
			} else if (!strcmp(n, "style:master-page") && (a = xml_attr(&x, "style:name"))) {
				const char *l = xml_attr(&x, "style:page-layout-name");
				if (!(in->master = realloc(in->master, (size_t)(in->nmaster + 1) * sizeof *in->master)))
					abort();
				struct Master *m = &in->master[in->nmaster];
				p = NULL;
				for (int i = 0; l && i < nlay; i++)
					if (!strcmp(lay[i].name, l)) {
						m->name = strdup(a), m->p = lay[i].p, p = &m->p, in->nmaster++;
						memset(p->text, 0, sizeof p->text);
						its = i;
						break;
					}
			} else if (p && (!strcmp(n, "style:header") || !strcmp(n, "style:footer"))) {
				part = (a = xml_attr(&x, "style:display")) && *a == 'f' ? -1 : n[6] == 'f', side = 1, t.n = 0;
				if (part >= 0) {   /* (its own height is beside the margin) */
					double h = part ? lay[its].footh : lay[its].headh;
					*(part ? &p->bottom : &p->top) += h;
				}
			} else if (part >= 0 && (!strcmp(n, "style:region-left") || !strcmp(n, "style:region-center") || !strcmp(n, "style:region-right")))
				side = n[13] == 'l' ? 0 : n[13] == 'c' ? 1 : 2, t.n = 0;
			else if (part >= 0) {
				static const struct { const char *n, *is; } fields[] = {{"text:page-number", "&P"}, {"text:page-count", "&N"}, {"text:date", "&D"}, {"text:time", "&T"}, {"text:sheet-name", "&A"}, {"text:file-name", "&F"}, {"text:title", "&F"}};
				for (size_t i = 0; i < sizeof fields / sizeof *fields; i++)
					if (!strcmp(n, fields[i].n))
						text_add(&t, fields[i].is, 2), field = 1;
				if (!strcmp(n, "text:p") && t.n)
					text_add(&t, "\n", 1);
				else if (!strcmp(n, "text:s"))
					text_add(&t, " ", 1);
			}
			continue;
		}
		if (field && !strncmp(n, "text:", 5) && strcmp(n, "text:p") && strcmp(n, "text:span"))
			field = 0;
		else if (part >= 0 && p && (!strncmp(n, "style:region-", 13) || !strcmp(n, "style:header") || !strcmp(n, "style:footer"))) {
			if (t.n)
				page_text(p, part * 3 + side, t.p, t.n);
			t.n = 0;
			if (n[6] != 'r')
				part = -1;
		} else if (!strcmp(n, "style:master-page"))
			p = NULL;
	}
	xml_close(&x), zip_end(&f), free(t.p);
	for (int i = 0; i < nlay; i++)
		free(lay[i].name);
	free(lay);
}

static uint16_t look_of(In *in, const char *name)
{
	Named *k = named(in, name, FAM_CELL);
	if (!k)
		return 0;
	if (!k->made) {
		Style s = k->s;
		if (!strcmp(s.font, in->b->font))
			*s.font = 0;
		if (s.size == in->b->size)
			s.size = 0;
		k->st = book_style(in->b, &s), k->made = 1;
	}
	return k->st;
}

static const Dxf *look_named(void *arg, const char *name)   /* (for a conditional format) */
{
	static Dxf d;
	const Named *k = named(arg, name, FAM_CELL);
	char own[400] = "";
	size_t n = 0;
	for (const char *p = name; !k && *p && n < sizeof own - 8; p++)   /* (said as it's shown: its real name has what isn't a letter as _5f_) */
		n += (size_t)snprintf(own + n, sizeof own - n, isalnum((unsigned char)*p) || (unsigned char)*p >= 0x80 ? "%c" : "_%x_", (unsigned char)*p);
	k = k ? k : named(arg, own, FAM_CELL);
	d = (Dxf){0};
	if (k)
		d.has = k->has, d.s = k->s;
	return &d;
}

typedef struct { Val v; char *f; uint16_t st; int col, n; } Held;

static double date_of(const char *a)
{
	int y, m, d, hh = 0, mm = 0, k = 0;
	double ss = 0;
	if (sscanf(a, "%d-%d-%d%n", &y, &m, &d, &k) < 3 || m < 1 || m > 12)
		return 0;
	if (a[k] == 'T' && sscanf(a + k + 1, "%d:%d:%lf", &hh, &mm, &ss) < 2)
		hh = mm = 0;
	return date_make(y, m, d) + (hh * 3600 + mm * 60 + ss) / 86400;
}

static double time_of(const char *a)   /* (PT12H30M00S) */
{
	double t = 0;
	int neg = *a == '-', secs = 0;
	for (a = strchr(a, 'P'); a && *a;) {
		if (*a == 'T' || *a == 'P') {
			secs |= *a++ == 'T';
			continue;
		}
		char *e;
		double v = strtod(a, &e);
		if (e == a)
			break;
		t += *e == 'D' ? v * 86400 : *e == 'H' ? v * 3600 : *e == 'M' && secs ? v * 60 : *e == 'S' ? v : 0;
		a = *e ? e + 1 : e;
	}
	return (neg ? -t : t) / 86400;
}

static void let_go(Held *h, int *n)
{
	while (*n)
		free(h[--*n].f);
}

static void sizes(uint16_t **p, int *n, int from, int many, int v, int max)
{
	int to = from + many > max ? max : from + many;
	if (!v || from >= to || from < 0)
		return;
	if (to > *n) {
		if (!(*p = realloc(*p, (size_t)to * 2)))
			abort();
		memset(*p + *n, 0, (size_t)(to - *n) * 2), *n = to;
	}
	for (int i = from; i < to; i++)
		(*p)[i] = (uint16_t)v;
}

static void place(In *in, int slot, int r, const Held *h, int k)
{
	Book *b = in->b;
	for (int i = 0; i < k; i++)
		in->put += h[i].n;
	if (in->put > 60000000) {   /* (a few bytes saying a sheet's full to its last cell: a trap, not a document) */
		in->bad = 1;
		return;
	}
	for (int i = 0; i < k; i++)
		for (int c = h[i].col; c < h[i].col + h[i].n; c++) {
			int gc = GC(slot, c);
			if (h[i].v.t)
				book_put_val(b, gc, r, h[i].v);
			if (h[i].st)
				book_put_style(b, gc, r, h[i].st);
			if (h[i].f)
				formula_in(b, &in->later, h[i].f, gc, r, D_ODF, 0);
		}
}

/* a place as the file writes it: 'A sheet'.B2:'A sheet'.D9 */
int place_ods(Book *b, const char *a, int *slot, Rect *q)
{
	char t[600];
	snprintf(t, sizeof t, "[%.590s]", a);
	return place_parse(b, t, GC(0, 0), D_ODF, slot, q) && *slot < b->nslot && b->tab[*slot];
}

static void name_in(Book *b, const char *name, const char *place, const char *def, int slot)
{
	int64_t f = -1;
	int from = GC(b->nslot, 0);   /* (no sheet's: so the one a place is on is said) */
	char t[600];
	if (!name)
		return;
	if (place) {
		snprintf(t, sizeof t, "[%.590s]", place);
		f = formula_compile(b, t, 0, from, D_ODF);
	} else if (def)
		f = formula_compile(b, strncmp(def, "of:=", 4) ? *def == '=' ? def + 1 : def : def + 4, 0, from, D_ODF);
	if (f < 0)
		return;
	b->name = realloc(b->name, (size_t)(b->nname + 1) * sizeof *b->name);
	b->name[b->nname].name = strdup(name), b->name[b->nname].tab = slot;
	b->name[b->nname++].def = formula_text(b, (uint32_t)f, 0, from, D_XLSX);
}

/* a drawing's frame: its place and size in pixels, how it's turned, which way up it's before the others, and its look */
typedef struct { double box[4], turn; int z; char style[64]; } Frame;
static void frame_in(const Xml *x, Frame *f)
{
	static const char *const at[] = {"svg:x", "svg:y", "svg:width", "svg:height"};
	const char *t = xml_attr(x, "draw:transform"), *st = xml_attr(x, "draw:style-name");
	double *v = f->box, a = 0;
	for (int i = 0; i < 4; i++)
		v[i] = length(xml_attr(x, at[i]));
	f->z = (int)between(attr_num(x, "draw:z-index", 0), -1e9, 1e9), f->turn = 0;
	snprintf(f->style, sizeof f->style, "%s", st ? st : "");
	double cx = v[0] + v[2] / 2, cy = v[1] + v[3] / 2;
	for (const char *o; t && (o = strchr(t, '(')) && strchr(o, ')'); t = strchr(o, ')') + 1) {   /* (one after another, each about the corner it's from) */
		const char *q = o + 1 + strcspn(o + 1, " ,)");
		double u = strtod(o + 1, NULL);
		t += strspn(t, " ,");
		if (!strncmp(t, "rotate", 6)) {
			double r = cx * cos(u) + cy * sin(u);
			cy = cy * cos(u) - cx * sin(u), cx = r, a += u;
		} else if (!strncmp(t, "translate", 9))
			cx += length(o + 1 + strspn(o + 1, " ")), cy += length(q + strspn(q, " ,"));
	}
	if (xml_attr(x, "draw:transform") && isfinite(cx) && isfinite(cy) && isfinite(a))
		v[0] = cx - v[2] / 2, v[1] = cy - v[3] / 2, f->turn = fmod(fmod(-a * 180 / M_PI, 360) + 360, 360);
}

/* what's over the cells, till all the sheets are there: a chart's folder, or a picture's part */
typedef struct { char part[200]; Frame f; int slot, r, c, pic, n; char *alt; } Over;
static int by_z(const void *a, const void *b)
{
	const Over *p = a, *q = b;
	return p->f.z != q->f.z ? p->f.z < q->f.z ? -1 : 1 : p->n - q->n;
}
static int drawn(const char *part)   /* (a picture we can draw, going by its name) */
{
	const char *e = strrchr(part, '.');
	return e && (!strcasecmp(e, ".png") || !strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".gif"));
}

static int shape(const char *n)   /* (a drawing that isn't kept) */
{
	static const char *const them[] = {"custom-shape", "line", "rect", "ellipse", "circle", "connector", "path", "polyline", "polygon", "regular-polygon", "caption", "measure", "control"};
	for (size_t i = 0; !strncmp(n, "draw:", 5) && i < sizeof them / sizeof *them; i++)
		if (!strcmp(n + 5, them[i]))
			return 1;
	return 0;
}

static void content(In *in, Zip *z)
{
	Book *b = in->b;
	ZipIn f;
	Xml x;
	Held *held = NULL;
	Text t = {0}, say = {0};
	int k, slot = -1, r = 0, c = 0, most = 0, nheld = 0, cheld = 0, rows = 1, cols = 1, paras = 0, in_p = 0, skip = 0, height = 0, array = 0, col = 0, spans[2] = {1, 1}, in_cell = 0;
	char *formula = NULL;
	uint16_t row_st = 0;
	Val v = {0};
	int texty = 0, hid = 0, ands = 0, nrows_hid = 0, head_row = -1, head_col = -1;
	Tab *tab = NULL, *ft = NULL;
	Over *over = NULL;
	Frame frame = {0};
	int nover = 0, cover = 0, object = 0, saying = 0;   /* (object: what's in the frame: 1 a chart, 2 a picture. saying: 1 its title, 2 what it says it is) */
	FilterCol *fc = NULL;
	if (zip_entry(z, "content.xml", &f) != 0) {
		in->bad = 1;
		return;
	}
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (cond_part_ods(&in->cond, b, &x, k, look_named, in))
			continue;
		const char *n = x.name, *a;
		if (k == XML_TEXT) {
			if ((in_p && !skip && texty) || saying)
				text_add(saying ? &say : &t, x.text, x.ntext);
			continue;
		}
		if (skip) {   /* (a note, a drawing: not the cell's text) */
			if (!strcmp(n, "office:annotation") || !strcmp(n, "draw:frame") || !strcmp(n, "table:shapes") || shape(n))
				skip += k == XML_START ? 1 : -1;
			if (k == XML_END) {
				if (saying && say.n && object == 2 && (saying == 2 || !over[nover - 1].alt))
					free(over[nover - 1].alt), over[nover - 1].alt = strdup(say.p);
				saying = 0;
			} else if (!strcmp(n, "draw:frame"))
				frame_in(&x, &frame), object = 0;
			else if (((!strcmp(n, "draw:object") && !object) || (!strcmp(n, "draw:image") && object != 1)) && (a = xml_attr(&x, "xlink:href")) && slot >= 0) {
				a += !strncmp(a, "./", 2) ? 2 : 0;
				if (object == 2 && (drawn(over[nover - 1].part) || !drawn(a)))   /* (the same picture again, of another kind: the first we can draw) */
					continue;
				if (object != 2) {
					PUSH(over, nover, cover);
					over[nover] = (Over){.f = frame, .slot = slot, .r = in_cell ? r : 0, .c = in_cell ? c : 0, .n = nover}, nover++;
				}
				object = n[5] == 'o' ? 1 : 2, over[nover - 1].pic = object == 2;
				snprintf(over[nover - 1].part, sizeof over->part, "%s", a);
			} else if (!strcmp(n, "svg:title") || !strcmp(n, "svg:desc"))
				saying = n[4] == 't' ? 1 : 2, say.n = 0;
			else if (!strcmp(n, "draw:text-box") || shape(n))
				b->lost |= LOST_SHAPE;
			continue;
		}
		if (k == XML_START) {
			if (!strcmp(n, "table:table-cell") || !strcmp(n, "table:covered-table-cell")) {
				cols = (int)attr_num(&x, "table:number-columns-repeated", 1), cols = cols < 1 ? 1 : cols > COLS ? COLS : cols;
				spans[0] = (int)attr_num(&x, "table:number-rows-spanned", 1), spans[1] = (int)attr_num(&x, "table:number-columns-spanned", 1);
				v = (Val){0}, t.n = 0, paras = 0, texty = 0, in_cell = 1;
				free(formula), formula = NULL;
				array = xml_attr(&x, "table:number-matrix-rows-spanned") != NULL;
				if (array && (attr_num(&x, "table:number-matrix-rows-spanned", 1) > 1 || attr_num(&x, "table:number-matrix-columns-spanned", 1) > 1))
					array = 2, b->lost |= LOST_FORMULA;   /* (over several cells: only what it came to is kept) */
				if ((a = xml_attr(&x, "table:formula")) && array < 2)
					formula = strdup(a);
				const char *ty = xml_attr(&x, "office:value-type");
				if (!ty) ;
				else if (!strcmp(ty, "string")) {
					if ((a = xml_attr(&x, "office:string-value")))
						v = val_str(b, a, strlen(a));
					else
						texty = 1;
				} else if (!strcmp(ty, "date"))
					v = (a = xml_attr(&x, "office:date-value")) ? val_num(date_of(a) - b->date1904) : v;
				else if (!strcmp(ty, "time"))
					v = (a = xml_attr(&x, "office:time-value")) ? val_num(time_of(a)) : v;
				else if (!strcmp(ty, "boolean"))
					v = val_bool((a = xml_attr(&x, "office:boolean-value")) && *a == 't');
				else
					v = val_num(attr_num(&x, "office:value", 0));
				if ((a = xml_attr(&x, "calcext:value-type")) && !strcmp(a, "error"))
					texty = 2;
				a = xml_attr(&x, "table:style-name");
				row_st = a ? look_of(in, a) : row_st;
				if (nheld == cheld && !(held = realloc(held, (size_t)(cheld = cheld ? cheld * 2 : 64) * sizeof *held)))
					abort();
				held[nheld] = (Held){.st = a ? row_st ? row_st : 1 : 0, .col = c, .n = cols};
			} else if (!strcmp(n, "text:p") || !strcmp(n, "text:h")) {
				if (paras++)
					text_add(&t, "\n", 1);
				in_p = in_cell;
			} else if (!strcmp(n, "text:s") && in_p) {
				for (int i = (int)fmin(attr_num(&x, "text:c", 1), 32767); i > 0 && texty; i--)
					text_add(&t, " ", 1);
			} else if ((!strcmp(n, "text:tab") || !strcmp(n, "text:line-break")) && in_p)
				text_add(&t, n[5] == 't' ? "\t" : "\n", 1);
			else if (in_p && (!strcmp(n, "text:a") || !strcmp(n, "text:span")))
				b->lost |= n[5] == 'a' ? LOST_LINK : LOST_LETTERS;
			else if (!strcmp(n, "office:annotation"))
				skip = 1, b->lost |= LOST_NOTE;
			else if (shape(n))
				skip = 1, b->lost |= LOST_SHAPE;
			else if (!strcmp(n, "draw:frame") || !strcmp(n, "table:shapes")) {
				skip = 1, object = 0;
				if (*n == 'd')
					frame_in(&x, &frame);
			}
			else if (!strcmp(n, "table:table-row")) {
				rows = (int)attr_num(&x, "table:number-rows-repeated", 1), rows = rows < 1 ? 1 : rows > ROWS ? ROWS : rows;
				let_go(held, &nheld), c = 0;
				const Named *s = named(in, xml_attr(&x, "table:style-name"), FAM_ROW);
				height = s ? s->size : 0;
				if (tab && s && s->usual > 0 && rows > most)   /* (as most of them are: what's below the last with anything in it) */
					tab->defh = s->usual > 400 ? 400 : s->usual, most = rows;
				hid = (a = xml_attr(&x, "table:visibility")) ? !strcmp(a, "filter") ? HID_FILTER : !strcmp(a, "collapse") ? HID_HAND : 0 : 0;
			} else if (!strcmp(n, "table:table-row-group") || !strcmp(n, "table:table-column-group"))
				b->lost |= LOST_GROUP;
			else if (!strcmp(n, "table:table-column") && tab) {
				int many = (int)attr_num(&x, "table:number-columns-repeated", 1);
				many = many < 1 ? 1 : many > COLS ? COLS : many;
				const Named *s = named(in, xml_attr(&x, "table:style-name"), FAM_COL);
				uint16_t st = look_of(in, xml_attr(&x, "table:default-cell-style-name"));
				int gone = (a = xml_attr(&x, "table:visibility")) && *a == 'c' ? COL_HID : 0;
				if (many > 200 && !st && !gone)   /* (the rest of them) */
					tab->defw = s && s->size ? s->size : tab->defw;
				else {
					sizes(&tab->cw, &tab->ncw, col, many, (s && s->size > 0 ? s->size > 2000 ? 2000 : s->size : 0) | gone, COLS);
					sizes(&tab->cst, &tab->ncst, col, many, st, COLS);
				}
				col = col + many > COLS ? COLS : col + many;
			} else if (!strcmp(n, "table:table") && (a = xml_attr(&x, "table:name"))) {
				if ((slot = book_add_tab(b, a, -1)) < 0)
					break;
				tab = b->tab[slot], r = 0, col = 0, most = 0;
				b->lost |= (a = xml_attr(&x, "table:protected")) && *a == 't' ? LOST_PROTECT : 0;
				const Named *s = named(in, xml_attr(&x, "table:style-name"), FAM_TABLE);
				if (s)
					tab->hidden = s->hidden, tab->color = s->color;
				head_row = head_col = -1;
				for (int i = 0; s && s->code && i < in->nmaster; i++)
					if (!strcmp(in->master[i].name, s->code)) {
						tab->page = in->master[i].p;
						for (int j = 0; j < 6; j++)
							tab->page.text[j] = tab->page.text[j] ? strdup(tab->page.text[j]) : NULL;
					}
				Rect q;
				int at;
				if ((a = xml_attr(&x, "table:print-ranges")) && *a) {   /* (the first of them: a space, outside quotes, ends it) */
					char one[600];
					size_t l = 0;
					for (int quoted = 0; a[l] && (quoted || a[l] != ' ') && l < sizeof one - 1; l++)
						quoted ^= (one[l] = a[l]) == '\'';
					one[l] = 0;
					if (place_ods(b, one, &at, &q))
						tab->page.area = q;
				}
			} else if (!strcmp(n, "table:table-header-rows") && tab)
				head_row = r;
			else if (!strcmp(n, "table:table-header-columns") && tab)
				head_col = col;
			else if (!strcmp(n, "table:named-range"))
				name_in(b, xml_attr(&x, "table:name"), xml_attr(&x, "table:cell-range-address"), NULL, tab ? slot : -1);
			else if (!strcmp(n, "table:named-expression"))
				name_in(b, xml_attr(&x, "table:name"), NULL, xml_attr(&x, "table:expression"), tab ? slot : -1);
			else if (!strcmp(n, "table:database-range")) {
				int s = -1;
				Rect q;
				if ((a = xml_attr(&x, "table:display-filter-buttons")) && *a == 't' && (a = xml_attr(&x, "table:target-range-address")) && place_ods(b, a, &s, &q) && !b->tab[s]->filtered)
					ft = b->tab[s], ft->filter = q, ft->filtered = 1;
			} else if (ft && !strcmp(n, "table:filter-and"))
				ands = 1;
			else if (ft && !strcmp(n, "table:filter-condition")) {
				static const struct { const char *n, *op, *pre, *post; } ops[] = {{"=", "=", "", ""}, {"!=", "<>", "", ""}, {"<", "<", "", ""}, {"<=", "<=", "", ""}, {">", ">", "", ""}, {">=", ">=", "", ""}, {"empty", "=", "", ""},
					{"!empty", "<>", "", ""}, {"contains", "=", "*", "*"}, {"!contains", "<>", "*", "*"}, {"begins", "=", "", "*"}, {"!begins", "<>", "", "*"}, {"ends", "=", "*", ""}, {"!ends", "<>", "*", ""}};
				const char *o = xml_attr(&x, "table:operator"), *v = xml_attr(&x, "table:value");
				int at = (int)attr_num(&x, "table:field-number", -1), i = 0, many = (int)(sizeof ops / sizeof *ops);
				char w[600], t2[600];
				fc = at >= 0 && at <= ft->filter.c1 - ft->filter.c0 ? filter_col(ft, at, 1) : NULL;
				while (o && i < many && strcmp(o, ops[i].n))
					i++;
				if (fc && (!o || i == many))
					fc->odd = 1;
				else if (fc && !ands && (i == 6 || !i) && (fc->n || fc->blanks))   /* (a list, or this too) */
					i || !v || !*v ? (void)(fc->blanks = 1) : filter_col_value(fc, v, strlen(v));
				else if (fc && !fc->want[1]) {
					snprintf(t2, sizeof t2, "%s%s%s", ops[i].pre, v && i != 6 && i != 7 ? v : "", ops[i].post);
					file_want(b, w, sizeof w, ops[i].op, t2);
					fc->either = fc->want[0] != NULL && !ands;
					fc->want[fc->want[0] != NULL] = strdup(w);
				}
			} else if (fc && !strcmp(n, "table:filter-set-item") && (a = xml_attr(&x, "table:value"))) {
				if (fc->want[0])   /* (a list: only these; "or empty", said before it, too) */
					fc->blanks |= !strcmp(fc->want[0], "=") && fc->want[1];
				free(fc->want[0]), free(fc->want[1]), fc->want[0] = fc->want[1] = NULL;
				if (*a)
					filter_col_value(fc, a, strlen(a));
				else
					fc->blanks = 1;
			} else if (!strcmp(n, "table:content-validation"))
				b->lost |= LOST_VALID;
			else if (!strcmp(n, "table:data-pilot-table"))
				b->lost |= LOST_PIVOT;
			else if (!strcmp(n, "table:null-date") && (a = xml_attr(&x, "table:date-value")) && !strncmp(a, "1904", 4))
				b->date1904 = 1462;
			continue;
		}
		if (!strcmp(n, "text:p") || !strcmp(n, "text:h"))
			in_p = 0;
		else if ((!strcmp(n, "table:table-cell") || !strcmp(n, "table:covered-table-cell")) && in_cell) {
			in_cell = 0;
			Held *h = &held[nheld];
			if (texty == 2) {   /* (an error: its words are in the text) */
				uint32_t e = 1;
				v = val_err(E_VALUE);
				for (; e < E_COUNT; e++)
					if (!strcmp(text_of(&t), error_text(e, 0)) || !strcmp(text_of(&t), error_text(e, 1)))
						v = val_err(e);
			} else if (texty)
				v = val_str(b, text_of(&t), t.n);
			h->v = v, h->f = NULL;
			if (formula && slot >= 0 && c < COLS && r < ROWS) {
				const char *p = strchr(formula, '=');
				h->f = strdup(p ? p + 1 : formula);
				if (array) {
					formula_in(b, &in->later, h->f, GC(slot, c), r, D_ODF, 1);
					if (v.t)
						book_put_val(b, GC(slot, c), r, v);
					formula_in(b, &in->later, h->f, GC(slot, c), r, D_ODF, 1);
					if (h->st)
						book_put_style(b, GC(slot, c), r, h->st);
					free(h->f), h->f = NULL, h->v = (Val){0};
				}
			}
			if (tab && (spans[0] > 1 || spans[1] > 1) && r + spans[0] <= ROWS && c + spans[1] <= COLS && spans[0] > 0 && spans[1] > 0) {
				if (!(tab->nmerge & (tab->nmerge - 1)))
					tab->merge = realloc(tab->merge, (size_t)(tab->nmerge ? tab->nmerge * 2 : 1) * sizeof *tab->merge);
				tab->merge[tab->nmerge++] = (Rect){r, c, r + spans[0] - 1, c + spans[1] - 1};
			}
			if (c + h->n > COLS)
				h->n = COLS - c, b->lost |= h->v.t ? LOST_ROWS : 0;
			if (h->n > 0 && (h->v.t || h->f || (h->st > 1 && h->n < 2000) || (h->st == 1 && c < (tab ? tab->ncst : 0))))
				nheld++;
			else
				free(h->f);
			c = c + cols > COLS ? COLS : c + cols;
		} else if (!strcmp(n, "table:table-row") && tab) {
			int full = 0;
			for (int i = 0; i < nheld; i++)
				full |= held[i].v.t || held[i].f;
			int many = nheld && (full || rows <= 4096) ? rows : 0;   /* (a look alone, down to the sheet's end: nothing to keep) */
			if (r + many > ROWS)
				many = ROWS - r;
			for (int i = 0; i < many && !in->bad; i++)
				place(in, slot, r + i, held, nheld);
			let_go(held, &nheld);
			if (height && rows < 4096)
				sizes(&tab->rh, &tab->nrh, r, rows, height, ROWS);
			for (int i = 0; hid && i < rows && r + i < ROWS && (rows < 4096 || nrows_hid < 200000); i++, nrows_hid++)
				hide_row(tab, r + i, hid, 1);
			r += rows;
			r = r > ROWS ? ROWS : r;
		} else if (!strcmp(n, "table:table"))
			tab = NULL;
		else if (!strcmp(n, "table:table-header-rows") && tab && head_row >= 0 && r > head_row)
			tab->page.r0 = head_row, tab->page.r1 = r - 1;
		else if (!strcmp(n, "table:table-header-columns") && tab && head_col >= 0 && col > head_col)
			tab->page.c0 = head_col, tab->page.c1 = col - 1;
		else if (!strcmp(n, "table:filter-condition"))
			fc = NULL;
		else if (!strcmp(n, "table:filter-and"))
			ands = 0;
		else if (!strcmp(n, "table:database-range"))
			ft = NULL;
	}
	if (k < 0 || f.bad)
		in->bad = 1;
	let_go(held, &nheld);   /* (a file cut short, in the middle of a row) */
	if (nover)
		qsort(over, (size_t)nover, sizeof *over, by_z);
	for (int i = 0; i < nover; i++) {
		const Over *o = &over[i];
		const Frame *u = &o->f;
		Tab *to = b->tab[o->slot];
		Pic *p = o->pic ? pic_in(b, z, o->part) : NULL;
		if (o->pic && !p) {
			b->lost |= LOST_PICTURE;
			continue;
		}
		Chart *q = chart_add(to);
		int odd = p ? 0 : chart_in_ods(b, z, o->part, o->slot, q);
		if (odd < 0 || (!q->n && !p)) {
			chart_drop(to, to->nchart - 1);
			b->lost |= LOST_CHART;
			continue;
		}
		b->lost |= odd ? LOST_CHART : 0;
		if (p) {
			const Named *st = named(in, u->style, FAM_DRAW);
			q->pic = p, q->alt = o->alt ? strdup(o->alt) : NULL, q->turn = u->turn, q->flip = st ? st->flip : 0;
			for (int e = 0; st && p->w && e < 4; e++) {   /* (a length, at its own size) */
				double part = st->clip[e] / (e & 1 ? p->h : p->w);
				q->crop[e] = fabs(part) < 0.001 ? 0 : between(part, -1, 0.99);
			}
		}
		q->r = o->r, q->c = o->c;
		settle(to, q, u->box[0] < 0 && !q->c ? 0 : u->box[0], u->box[1] < 0 && !q->r ? 0 : u->box[1]);   /* (from the sheet's corner, or its cell's) */
		q->w = (int)(between(u->box[2], p ? 4 : 40, 6000) + 0.5), q->h = (int)(between(u->box[3], p ? 4 : 40, 6000) + 0.5);
	}
	for (int i = 0; i < nover; i++)
		free(over[i].alt);
	free(over), free(say.p);
	xml_close(&x), zip_end(&f), free(held), free(t.p), free(formula);
}

/* where one was in it, and what's kept in sight */
static void settings(In *in, Zip *z)
{
	Book *b = in->b;
	ZipIn f;
	Xml x;
	int k, slot = -1, hm = 0, vm = 0;
	char item[64] = "";
	if (zip_entry(z, "settings.xml", &f) != 0)
		return;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_START) {
			const char *a = xml_attr(&x, "config:name");
			if (a && !strcmp(x.name, "config:config-item-map-entry"))
				slot = book_find_tab(b, a, strlen(a)), hm = vm = 0;
			snprintf(item, sizeof item, "%s", a && !strcmp(x.name, "config:config-item") ? a : "");
		} else if (k == XML_END)
			*item = 0;
		else if (*item) {
			char v[256];
			snprintf(v, sizeof v, "%.*s", (int)(x.ntext > 255 ? 255 : x.ntext), x.text);
			int i = atoi(v);
			Tab *t = slot >= 0 ? b->tab[slot] : NULL;
			if (!strcmp(item, "ActiveTable") && (i = book_find_tab(b, v, strlen(v))) >= 0)
				b->active = i;
			else if (!t) ;
			else if (!strcmp(item, "HorizontalSplitMode")) hm = i;
			else if (!strcmp(item, "VerticalSplitMode")) vm = i;
			else if (!strcmp(item, "HorizontalSplitPosition")) t->fcol = hm == 2 && i > 0 && i < 200 ? i : 0;
			else if (!strcmp(item, "VerticalSplitPosition")) t->frow = vm == 2 && i > 0 && i < 1000 ? i : 0;
			else if (!strcmp(item, "CursorPositionX") && i >= 0 && i < COLS) t->c = t->ac = i;
			else if (!strcmp(item, "CursorPositionY") && i >= 0 && i < ROWS) t->r = t->ar = i;
			else if (!strcmp(item, "ShowGrid")) t->nogrid = *v == 'f';
		}
	}
	xml_close(&x), zip_end(&f);
}

int ods_load(Book *b, const char *path)
{
	In in = {.b = b};
	Zip z;
	if (zip_open(&z, path) != 0)
		return -1;
	b->loading++;
	styles(&in, "styles.xml", &z);
	const Named *d = named(&in, "Default", FAM_CELL);
	if (!d)
		d = named(&in, "\1default", FAM_CELL);
	if (d && *d->s.font)
		snprintf(b->font, sizeof b->font, "%s", d->s.font);
	if (d && d->s.size)
		b->size = d->s.size;
	styles(&in, "content.xml", &z);
	masters(&in, &z);
	content(&in, &z);
	formula_later(b, &in.later, D_ODF);
	cond_finish(&in.cond, b, NULL, 0, D_ODF);
	settings(&in, &z);
	for (int i = 0; i < b->nslot; i++) {
		Tab *t = b->tab[i];
		filter_loaded(b, i);
		if (t->filtered && t->nfc)   /* (LibreOffice: which rows it leaves is for whoever opens it to work out) */
			filter_run(b, i);
	}
	b->loading--;
	zip_close(&z);
	for (int i = 0; i < in.n; i++)
		free(in.v[i].name), free(in.v[i].code);
	for (int i = 0; i < in.nmaster; i++) {
		free(in.master[i].name);
		for (int j = 0; j < 6; j++)
			free(in.master[i].p.text[j]);
	}
	free(in.v), free(in.slot), free(in.master);
	return in.bad ? -1 : 0;
}

/* ---------- writing ---------- */

#define NS "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" " \
	"xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" " \
	"xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\" " \
	"xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\" xmlns:of=\"urn:oasis:names:tc:opendocument:xmlns:of:1.2\" " \
	"xmlns:config=\"urn:oasis:names:tc:opendocument:xmlns:config:1.0\" xmlns:tableooo=\"http://openoffice.org/2009/table\" " \
	"xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\" office:version=\"1.3\""
static const char decl[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";

static const char *section(const char *p)   /* (where a code's part ends) */
{
	int q = 0;
	for (; *p && (q || *p != ';'); p++)
		if (*p == '"')
			q = !q;
		else if (*p == '\\' && p[1])
			p++;
	return p;
}

static void words(ZipOut *z, Text *w)
{
	if (w->n)
		zip_put(z, "<number:text>"), zip_text(z, w->p, w->n), zip_put(z, "</number:text>");
	w->n = 0;
}

/* one part of a code, as a style of its own (maps: the parts before it) */
static void number_part(ZipOut *z, const char *p, const char *end, const char *name, int hidden, const char *maps)
{
	char one[256];
	snprintf(one, sizeof one, "%.*s", (int)(end - p > 255 ? 255 : end - p), p);
	int date = fmt_is_date(one), pct = 0, money = strstr(one, "[$") != NULL, at = 0, num = 0, elapsed = 0;
	for (const char *q = one; *q; q++) {
		if (*q == '"')
			for (q++; *q && *q != '"'; q++)
				;
		else if (*q == '\\' && q[1]) q++;
		else if (*q == '[') {
			elapsed |= strchr("hmsHMS", q[1]) && q[1];
			while (*q && *q != ']') q++;
		} else pct |= *q == '%', at |= *q == '@', num |= *q == '0' || *q == '#' || *q == '?';
		if (!*q) break;
	}
	const char *kind = date & 1 ? "date" : date ? "time" : at && !num ? "text" : pct ? "percentage" : money ? "currency" : "number";
	zip_printf(z, "<number:%s-style style:name=\"%s\"%s%s>", kind, name, hidden ? " style:volatile=\"true\"" : "", date && elapsed ? " number:truncate-on-overflow=\"false\"" : "");
	Text w = {0};
	int was_h = 0, done = 0;
	for (const char *q = one; *q;) {
		if (*q == '[') {
			static const struct { const char *n; uint32_t c; } known[] = {{"[Red]", 0xff0000}, {"[Blue]", 0x0000ff}, {"[Green]", 0x00ff00}, {"[Black]", 0}, {"[Yellow]", 0xffff00}, {"[Magenta]", 0xff00ff}, {"[Cyan]", 0x00ffff}, {"[White]", 0xffffff}};
			const char *e = strchr(q, ']');
			if (!e)
				break;
			for (size_t i = 0; i < sizeof known / sizeof *known; i++)
				if (!strncasecmp(q, known[i].n, strlen(known[i].n)))
					zip_printf(z, "<style:text-properties fo:color=\"#%06x\"/>", known[i].c);
			if (q[1] == '$') {
				const char *d = memchr(q + 2, '-', (size_t)(e - q - 2));
				words(z, &w);
				zip_put(z, "<number:currency-symbol>"), zip_text(z, q + 2, (size_t)((d ? d : e) - q - 2)), zip_put(z, "</number:currency-symbol>");
			} else if (date && strchr("hmsHMS", q[1])) {
				int c = tolower((unsigned char)q[1]);
				words(z, &w);
				zip_printf(z, "<number:%s number:style=\"long\"/>", c == 'h' ? "hours" : c == 'm' ? "minutes" : "seconds"), was_h = c == 'h';
			}
			q = e + 1;
			continue;
		}
		if (*q == '"') {
			const char *e = strchr(q + 1, '"');
			text_add(&w, q + 1, e ? (size_t)(e - q - 1) : strlen(q + 1));
			if (!e)
				break;
			q = e + 1;
			continue;
		}
		if (*q == '\\' && q[1]) {
			int l = 1;
			while (((unsigned char)q[1 + l] & 0xc0) == 0x80)
				l++;
			text_add(&w, q + 1, (size_t)l), q += 1 + l;
			continue;
		}
		if ((*q == '_' || *q == '*') && q[1]) {
			if (*q == '_')
				text_add(&w, " ", 1);
			q += 2;
			continue;
		}
		if (date && isalpha((unsigned char)*q)) {
			int c = tolower((unsigned char)*q), n = 1;
			if (!strncasecmp(q, "AM/PM", 5) || !strncasecmp(q, "A/P", 3)) {
				words(z, &w), zip_put(z, "<number:am-pm/>");
				q += tolower((unsigned char)q[1]) == 'm' ? 5 : 3;
				continue;
			}
			while (tolower((unsigned char)q[n]) == c)
				n++;
			const char *l = n > 1 ? " number:style=\"long\"" : "", *r = q + n;
			while (*r && !isalpha((unsigned char)*r))
				r++;
			words(z, &w);
			if (c == 'y' || c == 'e') zip_printf(z, "<number:year%s/>", n > 2 || c == 'e' ? " number:style=\"long\"" : "");
			else if (c == 'd' && n < 3) zip_printf(z, "<number:day%s/>", l);
			else if (c == 'd') zip_printf(z, "<number:day-of-week%s/>", n > 3 ? " number:style=\"long\"" : "");
			else if (c == 'h') zip_printf(z, "<number:hours%s/>", l);
			else if (c == 'm' && n < 3 && (was_h || tolower((unsigned char)*r) == 's')) zip_printf(z, "<number:minutes%s/>", l);
			else if (c == 'm') zip_printf(z, "<number:month%s%s/>", n == 2 || n > 3 ? " number:style=\"long\"" : "", n > 2 ? " number:textual=\"true\"" : "");
			else if (c == 's') {
				int dec = 0;
				if (q[n] == '.' && q[n + 1] == '0')
					while (q[n + 1 + dec] == '0')
						dec++;
				zip_printf(z, "<number:seconds%s", l);
				if (dec)
					zip_printf(z, " number:decimal-places=\"%d\"", dec), n += dec + 1;
				zip_put(z, "/>");
			}
			was_h = c == 'h';
			q += n;
			continue;
		}
		if (!strncasecmp(q, "General", 7)) {
			words(z, &w), zip_put(z, "<number:number number:min-integer-digits=\"1\"/>"), q += 7, done = 1;
			continue;
		}
		if (!date && !done && (*q == '0' || *q == '#' || *q == '?' || (*q == '.' && strchr("0#?", q[1]) && q[1]))) {
			int whole = 0, min = 0, dec = 0, mindec = 0, point = 0, group = 0, scale = 0, ex = 0, slash = 0, den = 0;
			const char *e = q;
			struct { int at; char t[16]; } in_it[8];
			int nin = 0;
			for (; *e; e++) {
				if (!point && !ex && !slash && whole && nin < 8 && !strchr(e, '/')) {   /* (000-00, (00) 0000: figures go on after the words) */
					const char *g = e;
					size_t k = 0;
					while (*g == '"' || *g == '\\' || (*g && strchr("-()$:+ ", *g))) {
						if (*g == '"') {
							for (g++; *g && *g != '"'; g++)
								if (k < 15) in_it[nin].t[k++] = *g;
							g += *g == '"';
						} else {
							g += *g == '\\' && g[1];
							if (k < 15) in_it[nin].t[k++] = *g;
							g++;
						}
					}
					in_it[nin].t[k] = 0;
					if (g > e && *g && strchr("0#?", *g)) {
						in_it[nin++].at = whole, e = g - 1;
						continue;
					}
				}
				if (*e == '0' || *e == '#' || *e == '?') {
					if (slash) den++;
					else if (ex) ex++;
					else if (point) dec++, mindec = *e == '0' ? dec : mindec;
					else whole++, min += *e == '0' || min;
				} else if (*e == '.') point = 1;
				else if (*e == ',') {
					if (e[1] && strchr("0#?,", e[1]) && !point && e[1] != ',') group = 1;
					else scale++;
				} else if ((*e == 'E' || *e == 'e') && (e[1] == '+' || e[1] == '-')) ex = 1, e++;
				else if (*e == ' ' && strchr(e, '/') && !slash) ;
				else if (*e == '/') slash = 1;
				else if (slash && isdigit((unsigned char)*e)) den = -atoi(e), e += strspn(e, "0123456789") - 1;
				else break;
			}
			words(z, &w);
			done = 1, q = e;
			if (slash && den < 0)
				zip_printf(z, "<number:fraction number:min-integer-digits=\"0\" number:min-numerator-digits=\"1\" number:denominator-value=\"%d\"/>", -den);
			else if (slash)
				zip_printf(z, "<number:fraction number:min-integer-digits=\"0\" number:min-numerator-digits=\"%d\" number:min-denominator-digits=\"%d\"/>", den, den);
			else if (ex)
				zip_printf(z, "<number:scientific-number number:decimal-places=\"%d\" number:min-integer-digits=\"%d\" number:min-exponent-digits=\"%d\"/>", dec, min ? min : 1, ex - 1);
			else {
				zip_printf(z, "<number:number number:decimal-places=\"%d\" number:min-decimal-places=\"%d\" number:min-integer-digits=\"%d\"%s", dec, mindec, min, group ? " number:grouping=\"true\"" : "");
				if (scale)
					zip_printf(z, " number:display-factor=\"%.0f\"", pow(1000, scale));
				zip_put(z, nin ? ">" : "/>");
				for (int k = nin - 1; k >= 0; k--)
					zip_printf(z, "<number:embedded-text number:position=\"%d\">", whole - in_it[k].at), zip_text(z, in_it[k].t, strlen(in_it[k].t)), zip_put(z, "</number:embedded-text>");
				if (nin)
					zip_put(z, "</number:number>");
			}
			continue;
		}
		if (*q == '@') {
			words(z, &w), zip_put(z, "<number:text-content/>"), q++;
			continue;
		}
		text_add(&w, q++, 1);
	}
	words(z, &w);
	free(w.p);
	zip_put(z, maps);
	zip_printf(z, "</number:%s-style>", kind);
}

static void number_format(ZipOut *z, const char *code, int i)
{
	const char *p[4], *e[4];
	int n = 0;
	for (const char *q = code; n < 4; q++) {
		p[n] = q, q = e[n] = section(q), n++;
		if (!*q)
			break;
	}
	Text maps = {0};
	char name[32];
	for (int k = 0; k + 1 < n; k++) {
		static const char *const two[1] = {">=0"}, *const more[3] = {">0", "<0", "=0"};
		char cond[40];
		snprintf(cond, sizeof cond, "%s", n == 2 ? two[0] : more[k]);
		for (const char *q = p[k]; q < e[k] && *q == '['; q = strchr(q, ']') ? strchr(q, ']') + 1 : e[k])
			if (strchr("<>=", q[1]) && q[1])
				snprintf(cond, sizeof cond, "%.*s", (int)strcspn(q + 1, "]") > 38 ? 38 : (int)strcspn(q + 1, "]"), q + 1);
		snprintf(name, sizeof name, "N%dP%d", i, k);
		number_part(z, p[k], e[k], name, 1, "");
		text_printf(&maps, "<style:map style:condition=\"value()");
		for (const char *q = cond; *q; q++)
			*q == '<' ? text_printf(&maps, "&lt;") : *q == '>' ? text_printf(&maps, "&gt;") : text_add(&maps, q, 1);
		text_printf(&maps, "\" style:apply-style-name=\"%s\"/>", name);
	}
	snprintf(name, sizeof name, "N%d", i);
	number_part(z, p[n - 1], e[n - 1], name, 0, text_of(&maps));
	free(maps.p);
}

static void cell_text(ZipOut *z, const char *s, size_t n)   /* (a paragraph a line; spaces in a row counted) */
{
	zip_put(z, "<text:p>");
	for (size_t i = 0, from = 0; i <= n; i++) {
		size_t sp = 0;
		while (i + sp < n && s[i + sp] == ' ')
			sp++;
		if (i < n && s[i] != '\n' && s[i] != '\t' && !(sp && (sp > 1 || i == from || i + 1 == n)))
			continue;
		zip_text(z, s + from, i - from);
		if (i == n)
			break;
		if (s[i] == '\n')
			zip_put(z, "</text:p><text:p>");
		else if (s[i] == '\t')
			zip_put(z, "<text:tab/>");
		else
			zip_printf(z, "<text:s text:c=\"%d\"/>", (int)sp), i += sp - 1;
		from = i + 1;
	}
	zip_put(z, "</text:p>");
}

static void cell_out(const Book *b, ZipOut *z, int slot, int r, int c, Cell q, int many, const Rect *m)
{
	char n[64], big[1024];
	const char *fm = b->fmt[b->style[q.st].fmt];
	zip_put(z, "<table:table-cell");
	if (q.st)
		zip_printf(z, " table:style-name=\"ce%d\"", q.st);
	if (m && (m->r1 > m->r0 || m->c1 > m->c0))
		zip_printf(z, " table:number-columns-spanned=\"%d\" table:number-rows-spanned=\"%d\"", m->c1 - m->c0 + 1, m->r1 - m->r0 + 1);
	if (many > 1)
		zip_printf(z, " table:number-columns-repeated=\"%d\"", many);
	if (q.f && formula_kept(&b->f[q.f - 1], FILE_ODS)) {
		char *f = formula_text(b, q.f - 1, r, GC(slot, c), D_ODF);
		if (b->f[q.f - 1].array)
			zip_put(z, " table:number-matrix-columns-spanned=\"1\" table:number-matrix-rows-spanned=\"1\"");
		zip_put(z, " table:formula=\"of:="), zip_text(z, f, strlen(f)), zip_put(z, "\"");
		free(f);
	}
	if (!q.v.t) {
		zip_put(z, "/>");
		return;
	}
	const char *s = big;
	size_t l = (size_t)fmt_value(b, q.v, fm, big, sizeof big, NULL);
	if (q.v.t == T_STR) {
		s = b->str[q.v.s], l = b->slen[q.v.s];
		zip_put(z, " office:value-type=\"string\" calcext:value-type=\"string\"");
	} else if (q.v.t == T_BOOL)
		zip_printf(z, " office:value-type=\"boolean\" office:boolean-value=\"%s\" calcext:value-type=\"boolean\"", q.v.s ? "true" : "false");
	else if (q.v.t == T_ERR) {
		s = error_text(q.v.s, 0), l = strlen(s);
		zip_put(z, " office:value-type=\"string\" office:string-value=\"\" calcext:value-type=\"error\"");
	} else {
		int k = fmt_is_date(fm), y, mo, d, hh, mm, ss;
		double v = q.v.d + b->date1904;
		if (k & 1 && v > 0 && v < 2958466) {
			date_parts(v, &y, &mo, &d, &hh, &mm, &ss);
			zip_printf(z, " office:value-type=\"date\" office:date-value=\"%04d-%02d-%02d", y, mo, d);
			double sec = (v - floor(v)) * 86400, fr = sec - floor(sec + 1e-5);
			if (fr > 1e-5)   /* (parts of a second: all of what it has) */
				zip_printf(z, "T%02d:%02d:%012.9f", (int)sec / 3600, (int)sec / 60 % 60, fmod(sec, 60));
			else if (hh || mm || ss)
				zip_printf(z, "T%02d:%02d:%02d", hh, mm, ss);
			zip_put(z, "\" calcext:value-type=\"date\"");
		} else if (k == 2 && q.v.d >= 0 && q.v.d < 1e5) {
			double t = q.v.d * 86400, whole = floor(t + 1e-6), fr = t - whole;
			fr = fr < 1e-6 ? 0 : fr;
			zip_printf(z, " office:value-type=\"time\" office:time-value=\"PT%02.0fH%02.0fM%.*fS\" calcext:value-type=\"time\"", floor(whole / 3600), fmod(floor(whole / 60), 60), fr != 0 ? 7 : 0, fmod(whole, 60) + fr);
		} else
			zip_printf(z, " office:value-type=\"%s\" office:value=\"%s\" calcext:value-type=\"float\"", strchr(fm, '%') ? "percentage" : "float", num_text(q.v.d, n, sizeof n));
	}
	zip_put(z, ">"), cell_text(z, s, l), zip_put(z, "</table:table-cell>");
}

static int same_empty(Cell a, Cell b) { return !a.v.t && !b.v.t && !a.f && !b.f && a.st == b.st; }

void corner_ods(ZipOut *z, const Tab *t, int r, int c)   /* ('A sheet'.B7) */
{
	char n[24];
	zip_put(z, "'");
	for (const char *q = t->name; *q; q++)
		zip_text(z, *q == '\'' ? "''" : q, *q == '\'' ? 2 : 1);
	cell_name(n, sizeof n, r, c);
	zip_printf(z, "'.%s", n);
}

static int dressed(const Chart *c) { return c->pic && (c->flip || (c->pic->w && (fabs(c->crop[0]) + fabs(c->crop[1]) + fabs(c->crop[2]) + fabs(c->crop[3]) > 1e-5))); }   /* (it has a style of its own) */

static void write_tab(const Book *b, ZipOut *z, const Pics *pics, int slot, int ta, const int *cols, int ncols, const int *rows, int nrows, int first, int looks)   /* (first, looks: its first chart's number, its first conditional format's look's) */
{
	const Tab *t = b->tab[slot];
	const Page *p = &t->page;
	zip_put(z, "<table:table table:name=\""), zip_text(z, t->name, strlen(t->name)), zip_printf(z, "\" table:style-name=\"ta%d\"", ta);
	if (p->area.r1 >= p->area.r0) {
		zip_put(z, " table:print-ranges=\""), corner_ods(z, t, p->area.r0, p->area.c0), zip_put(z, ":"), corner_ods(z, t, p->area.r1, p->area.c1);
		zip_put(z, "\"");
	}
	zip_put(z, ">");
	for (int i = 0; i < t->nchart; i++) {
		const Chart *c = &t->chart[i];
		double x = c->x, y = c->y;
		for (int k = 0; k < c->c; k++)
			x += px_across(t, k);
		for (int k = 0; k < c->r; k++)
			y += px_down(t, k);
		zip_printf(z, "%s<draw:frame draw:z-index=\"%d\" draw:name=\"%s %d\" svg:width=\"%.4fin\" svg:height=\"%.4fin\"", i ? "" : "<table:shapes>", i, c->pic ? "Picture" : "Chart", i + 1, c->w / 96.0, c->h / 96.0);
		double turn = fmod(c->turn + (c->flip & 2 ? 180 : 0), 360);   /* (upside down: turned right round, and left for right) */
		if (turn > 0) {
			double a = -turn * M_PI / 180, cx = c->w / 2.0, cy = c->h / 2.0;
			zip_printf(z, " draw:transform=\"rotate (%.9f) translate (%.4fin %.4fin)\"", a, (x + cx - cx * cos(a) - cy * sin(a)) / 96, (y + cy + cx * sin(a) - cy * cos(a)) / 96);
		} else
			zip_printf(z, " svg:x=\"%.4fin\" svg:y=\"%.4fin\"", x / 96, y / 96);
		if (c->pic) {
			if (dressed(c))
				zip_printf(z, " draw:style-name=\"gr%d_%d\"", ta, i);
			zip_printf(z, "><draw:image xlink:href=\"Pictures/image%d.%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", pic_at(pics, c->pic) + 1, c->pic->kind);
			if (c->alt)
				zip_put(z, "<svg:desc>"), zip_text(z, c->alt, strlen(c->alt)), zip_put(z, "</svg:desc>");
			zip_put(z, "</draw:frame>");
			continue;
		}
		zip_printf(z, "><draw:object xlink:href=\"./Object %d\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\" draw:notify-on-update-of-ranges=\"",
		           first++);
		chart_ranges_ods(b, z, c);
		zip_put(z, "\"/></draw:frame>");
	}
	if (t->nchart)
		zip_put(z, "</table:shapes>");
	int maxc = t->maxcol, maxr = t->maxrow;
	for (int i = 0; i < t->nmerge; i++)
		maxc = t->merge[i].c1 > maxc ? t->merge[i].c1 : maxc, maxr = t->merge[i].r1 > maxr ? t->merge[i].r1 : maxr;
	int nc = t->ncw > t->ncst ? t->ncw : t->ncst;
	nc = nc > maxc + 1 ? nc : maxc + 1, nc = nc < 1 ? 1 : nc;
	nc = p->c1 + 1 > nc ? p->c1 + 1 : nc;
	for (int c = 0; c < nc;) {
		if (c == p->c0)
			zip_put(z, "<table:table-header-columns>");
		int w = col_own(t, c) ? col_own(t, c) : t->defw, s = c < t->ncst ? t->cst[c] : 0, e = c + 1, i = 0;
		while (e < nc && (col_own(t, e) ? col_own(t, e) : t->defw) == w && col_hidden(t, e) == col_hidden(t, c) && (e < t->ncst ? t->cst[e] : 0) == s && e != p->c0 && !(p->c0 >= 0 && e == p->c1 + 1))
			e++;
		while (i < ncols && cols[i] != w)
			i++;
		zip_printf(z, "<table:table-column table:style-name=\"co%d\"", i);
		if (e - c > 1)
			zip_printf(z, " table:number-columns-repeated=\"%d\"", e - c);
		if (col_hidden(t, c))
			zip_put(z, " table:visibility=\"collapse\"");
		zip_printf(z, " table:default-cell-style-name=\"%s", s ? "ce" : "Default");
		zip_printf(z, s ? "%d\"/>" : "\"/>", s);
		c = e;
		if (p->c0 >= 0 && c == p->c1 + 1)
			zip_put(z, "</table:table-header-columns>");
	}
	int last = maxr > t->nrh - 1 ? maxr : t->nrh - 1;
	last = t->nhid - 1 > last ? t->nhid - 1 : last, last = p->r1 > last ? p->r1 : last;
	for (int r = 0; r <= last || !r; r++) {
		if (r == p->r0)
			zip_put(z, "<table:table-header-rows>");
		int h = r < t->nrh && t->rh[r] ? t->rh[r] : -t->defh, i = 0, end = -1, over = 0, hid = row_hidden(t, r);
		const char *vis = !hid ? "" : hid & HID_FILTER ? " table:visibility=\"filter\"" : " table:visibility=\"collapse\"";
		for (int k = 0; k < t->nmerge; k++)
			over |= r >= t->merge[k].r0 && r <= t->merge[k].r1;
		for (int c = 0; c < t->ncol; c++) {
			const Block *k = block_at(b, r, GC(slot, c));
			if (k && (k->t[r & 255] || (k->f && k->f[r & 255]) || (k->st && k->st[r & 255])))
				end = c;
		}
		while (i < nrows && rows[i] != h)
			i++;
		if (end < 0 && !over) {   /* (rows with nothing, together) */
			int e = r + 1;
			for (; e <= last && (e < t->nrh && t->rh[e] ? t->rh[e] : -t->defh) == h && row_hidden(t, e) == hid && e != p->r0 && !(p->r0 >= 0 && e == p->r1 + 1); e++) {
				int any = 0;
				if (!(e & 255) && e + 255 <= last && e >= t->nrh && e >= t->nhid && e > p->r1 && !rows_used(t, e >> 8)) {
					for (int k = 0; k < t->nmerge; k++)
						any |= t->merge[k].r1 >= e && t->merge[k].r0 <= e + 255;
					if (!any) {
						e += 255;
						continue;
					}
				}
				for (int k = 0; k < t->nmerge && !any; k++)
					any = e >= t->merge[k].r0 && e <= t->merge[k].r1;
				for (int c = 0; c < t->ncol && !any; c++) {
					const Block *k = block_at(b, e, GC(slot, c));
					any = k && (k->t[e & 255] || (k->f && k->f[e & 255]) || (k->st && k->st[e & 255]));
				}
				if (any)
					break;
			}
			e = e > last + 1 ? last + 1 : e, e = e < r + 1 ? r + 1 : e;
			zip_printf(z, "<table:table-row table:style-name=\"ro%d\"%s", i, vis);
			if (e - r > 1)
				zip_printf(z, " table:number-rows-repeated=\"%d\"", e - r);
			zip_printf(z, "><table:table-cell table:number-columns-repeated=\"%d\"/></table:table-row>", nc);
			r = e - 1;
			if (p->r0 >= 0 && r == p->r1)
				zip_put(z, "</table:table-header-rows>");
			continue;
		}
		zip_printf(z, "<table:table-row table:style-name=\"ro%d\"%s>", i, vis);
		int stop = over ? nc - 1 : end;
		for (int c = 0; c <= stop;) {
			Cell q = book_get(b, GC(slot, c), r);
			if (c < t->ncst && t->cst[c] && !q.st)
				q.st = 1;
			const Rect *m = NULL;
			for (int k = 0; over && k < t->nmerge; k++)
				if (r >= t->merge[k].r0 && r <= t->merge[k].r1 && c >= t->merge[k].c0 && c <= t->merge[k].c1)
					m = &t->merge[k];
			if (m && (r != m->r0 || c != m->c0)) {
				zip_put(z, "<table:covered-table-cell/>"), c++;
				continue;
			}
			int e = c + 1;
			while (!m && !over && e <= stop && same_empty(q, book_get(b, GC(slot, e), r)) && !(e < t->ncst && t->cst[e]))
				e++;
			cell_out(b, z, slot, r, c, q, e - c, m);
			c = e;
		}
		if (stop < nc - 1)
			zip_printf(z, "<table:table-cell table:number-columns-repeated=\"%d\"/>", nc - 1 - stop);
		zip_put(z, "</table:table-row>");
		if (p->r0 >= 0 && r == p->r1)
			zip_put(z, "</table:table-header-rows>");
	}
	last = last < 0 ? 0 : last;
	if (t->defh && last + 1 < ROWS) {   /* (the rest of its rows, as high as they are) */
		int i = 0;
		while (i < nrows && rows[i] != -t->defh)
			i++;
		zip_printf(z, "<table:table-row table:style-name=\"ro%d\" table:number-rows-repeated=\"%d\"><table:table-cell table:number-columns-repeated=\"%d\"/></table:table-row>", i, ROWS - 1 - last, nc);
	}
	conds_out_ods(b, z, slot, looks);
	zip_put(z, "</table:table>");
}

static void write_filter(const Book *b, ZipOut *z, int slot, int i)
{
	const Tab *t = b->tab[slot];
	const Table *k = table_filtered(t);
	zip_put(z, "<table:database-range table:name=\"");
	if (k)
		zip_text(z, k->name, strlen(k->name));
	else
		zip_printf(z, "__Anonymous_Sheet_DB__%d", i);
	zip_put(z, "\" table:target-range-address=\"");
	corner_ods(z, t, t->filter.r0, t->filter.c0), zip_put(z, ":"), corner_ods(z, t, t->filter.r1, t->filter.c1);
	zip_put(z, "\" table:display-filter-buttons=\"true\">");
	int either = 0;   /* (its columns are all to be met; the two of one can't be either, among others) */
	for (int k = 0; k < t->nfc; k++)
		either |= t->nfc == 1 && t->fc[k].want[1] && t->fc[k].either;
	if (t->nfc)
		zip_put(z, either ? "<table:filter><table:filter-or>" : "<table:filter><table:filter-and>");
	for (int k = 0; k < t->nfc; k++) {
		const FilterCol *f = &t->fc[k];
		for (int j = 0; j < 2 && f->want[j]; j++) {
			static const struct { const char *op, *n, *not; } ops[] = {{"<>", "!=", "!"}, {"<=", "<=", NULL}, {">=", ">=", NULL}, {"<", "<", NULL}, {">", ">", NULL}, {"=", "=", ""}, {"", "=", ""}};
			int o = 0;
			char v[600], op[24];
			while (strncmp(f->want[j], ops[o].op, strlen(ops[o].op)))
				o++;
			file_wanted(b, v, sizeof v, f->want[j] + strlen(ops[o].op));
			char *w = v, *e;
			size_t l = strlen(v);
			snprintf(op, sizeof op, "%s", ops[o].n);
			if (ops[o].not && !l)
				snprintf(op, sizeof op, "%sempty", ops[o].not);
			else if (ops[o].not && l > 1 && *v == '*' && v[l - 1] == '*' && !memchr(v + 1, '*', l - 2))
				snprintf(op, sizeof op, "%scontains", ops[o].not), v[l - 1] = 0, w++;
			else if (ops[o].not && l > 1 && v[l - 1] == '*' && !memchr(v, '*', l - 1))
				snprintf(op, sizeof op, "%sbegins", ops[o].not), v[l - 1] = 0;
			else if (ops[o].not && l > 1 && *v == '*' && !memchr(v + 1, '*', l - 1))
				snprintf(op, sizeof op, "%sends", ops[o].not), w++;
			int num = (strtod(w, &e), *w && !*e);
			zip_printf(z, "<table:filter-condition table:field-number=\"%d\"%s table:value=\"", f->c, num ? " table:data-type=\"number\"" : "");
			zip_text(z, w, strlen(w)), zip_put(z, "\" table:operator=\""), zip_text(z, op, strlen(op)), zip_put(z, "\"/>");
		}
		if (f->want[0])
			continue;
		zip_printf(z, "<table:filter-condition table:field-number=\"%d\" table:value=\"\" table:operator=\"=\">", f->c);
		if (f->blanks)
			zip_put(z, "<table:filter-set-item table:value=\"\"/>");
		for (int j = 0; j < f->n; j++)
			zip_put(z, "<table:filter-set-item table:value=\""), zip_text(z, f->v[j], strlen(f->v[j])), zip_put(z, "\"/>");
		zip_put(z, "</table:filter-condition>");
	}
	if (t->nfc)
		zip_put(z, either ? "</table:filter-or></table:filter>" : "</table:filter-and></table:filter>");
	zip_put(z, "</table:database-range>");
}

static int by_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static int distinct(int *v, int n)
{
	int k = 0;
	qsort(v, (size_t)n, sizeof *v, by_int);
	for (int i = 0; i < n; i++)
		if (!i || v[i] != v[i - 1])
			v[k++] = v[i];
	return k;
}

/* .ods measures its margins to the head, which has a height of its own; .xlsx (and we) to the cells */
static void write_layout(ZipOut *z, const Page *p, int i)
{
	int head = p->text[0] || p->text[1] || p->text[2], foot = p->text[3] || p->text[4] || p->text[5];
	double hh = head && p->top > p->head ? p->top - p->head : 0, fh = foot && p->bottom > p->foot ? p->bottom - p->foot : 0;
	zip_printf(z, "<style:page-layout style:name=\"pm%d\"><style:page-layout-properties fo:page-width=\"%.2fpt\" fo:page-height=\"%.2fpt\" style:print-orientation=\"%s\"", i + 1, p->across ? p->h : p->w,
	           p->across ? p->w : p->h, p->across ? "landscape" : "portrait");
	zip_printf(z, " fo:margin-left=\"%.2fpt\" fo:margin-right=\"%.2fpt\" fo:margin-top=\"%.2fpt\" fo:margin-bottom=\"%.2fpt\"", p->left, p->right, p->top - hh, p->bottom - fh);
	if (p->wide || p->tall) {
		if (p->wide)
			zip_printf(z, " style:scale-to-X=\"%d\"", p->wide);
		if (p->tall)
			zip_printf(z, " style:scale-to-Y=\"%d\"", p->tall);
	} else
		zip_printf(z, " style:scale-to=\"%d%%\"", p->scale);
	if (p->midh || p->midv)
		zip_printf(z, " style:table-centering=\"%s\"", p->midh && p->midv ? "both" : p->midh ? "horizontal" : "vertical");
	zip_printf(z, " style:print-page-order=\"%s\" style:print=\"%s%sobjects charts drawings zero-values\"/>", p->over ? "ltr" : "ttb", p->grid ? "grid " : "", p->heads ? "headers " : "");
	zip_put(z, "<style:header-style>");
	if (hh > 0)
		zip_printf(z, "<style:header-footer-properties svg:height=\"%.2fpt\" fo:margin-bottom=\"0pt\"/>", hh);
	zip_put(z, "</style:header-style><style:footer-style>");
	if (fh > 0)
		zip_printf(z, "<style:header-footer-properties svg:height=\"%.2fpt\" fo:margin-top=\"0pt\"/>", fh);
	zip_put(z, "</style:footer-style></style:page-layout>");
}

static void head_text(ZipOut *z, const char *t)
{
	static const struct { char c; const char *x; } fields[] = {{'P', "<text:page-number>1</text:page-number>"}, {'N', "<text:page-count>1</text:page-count>"}, {'D', "<text:date>1</text:date>"},
		{'T', "<text:time>1</text:time>"}, {'A', "<text:sheet-name>?</text:sheet-name>"}, {'F', "<text:title>?</text:title>"}};
	zip_put(z, "<text:p>");
	for (; *t; t++) {
		if (*t == '\n')
			zip_put(z, "</text:p><text:p>");
		else if (*t != '&' || !t[1])
			zip_text(z, t, 1);
		else {
			t++;
			if (*t == '"') {   /* (a font, for some of it: only in .xlsx) */
				while (t[1] && *++t != '"')
					;
				continue;
			}
			if (*t == '&')
				zip_text(z, "&", 1);
			for (size_t i = 0; i < sizeof fields / sizeof *fields; i++)
				if (toupper((unsigned char)*t) == fields[i].c)
					zip_put(z, fields[i].x);
			while (isdigit((unsigned char)*t) && isdigit((unsigned char)t[1]))   /* (a size) */
				t++;
		}
	}
	zip_put(z, "</text:p>");
}

static void write_master(ZipOut *z, const Book *b, int i)
{
	const Page *p = &b->tab[b->order[i]]->page;
	zip_printf(z, "<style:master-page style:name=\"Page%d\" style:page-layout-name=\"pm%d\">", i + 1, i + 1);
	for (int f = 0; f < 2; f++) {
		static const char *const side[] = {"left", "center", "right"}, *const part[] = {"header", "footer"};
		int any = p->text[f * 3] || p->text[f * 3 + 1] || p->text[f * 3 + 2];
		zip_printf(z, "<style:%s%s>", part[f], any ? "" : " style:display=\"false\"");
		for (int k = 0; any && k < 3; k++)
			zip_printf(z, "<style:region-%s>", side[k]), head_text(z, p->text[f * 3 + k] ? p->text[f * 3 + k] : ""), zip_printf(z, "</style:region-%s>", side[k]);
		zip_printf(z, "</style:%s>", part[f]);
	}
	zip_put(z, "</style:master-page>");
}

int ods_save(Book *b, const char *path)
{
	ZipOut *z = zip_make(path);
	int conds = 0;
	if (!z)
		return -1;
	for (int i = 0; i < b->ntab; i++)
		conds |= b->tab[b->order[i]]->ncond;
	zip_begin(z, "mimetype", 0);
	zip_put(z, "application/vnd.oasis.opendocument.spreadsheet");
	zip_begin(z, "META-INF/manifest.xml", 1);
	zip_printf(z, "%s<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">"
	              "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>", decl);
	static const char *const parts[] = {"content.xml", "styles.xml", "settings.xml"};
	for (int i = 0; i < 3; i++)
		zip_printf(z, "<manifest:file-entry manifest:full-path=\"%s\" manifest:media-type=\"text/xml\"/>", parts[i]);
	for (int i = 0, n = 0; i < b->ntab; i++)
		for (int k = charts_in(b->tab[b->order[i]]); k > 0; k--) {
			n++;
			zip_printf(z, "<manifest:file-entry manifest:full-path=\"Object %d/\" manifest:version=\"1.3\" manifest:media-type=\"application/vnd.oasis.opendocument.chart\"/><manifest:file-entry manifest:full-path=\"Object %d/content.xml\" manifest:media-type=\"text/xml\"/>", n, n);
		}
	Pics pics = pics_of(b);
	for (int i = 0; i < pics.n; i++)
		zip_printf(z, "<manifest:file-entry manifest:full-path=\"Pictures/image%d.%s\" manifest:media-type=\"%s\"/>", i + 1, pics.v[i]->kind, pic_type(pics.v[i]));
	zip_put(z, "</manifest:manifest>");

	zip_begin(z, "styles.xml", 1);
	zip_printf(z, "%s<office:document-styles " NS "><office:styles><style:default-style style:family=\"table-cell\"><style:text-properties fo:font-family=\"", decl);
	zip_text(z, b->font, strlen(b->font));
	zip_printf(z, "\" fo:font-size=\"%gpt\"/></style:default-style><style:style style:name=\"Default\" style:family=\"table-cell\"/>", b->size / 2.0);
	for (int i = 1; i < b->nfmt && conds; i++)
		number_format(z, b->fmt[i], i);
	cond_looks_ods(b, z);
	zip_put(z, "</office:styles><office:automatic-styles>");
	for (int i = 0; i < b->ntab; i++)
		write_layout(z, &b->tab[b->order[i]]->page, i);
	zip_put(z, "</office:automatic-styles><office:master-styles>");
	for (int i = 0; i < b->ntab; i++)
		write_master(z, b, i);
	zip_put(z, "</office:master-styles></office:document-styles>");

	zip_begin(z, "content.xml", 1);
	zip_printf(z, "%s<office:document-content " NS " xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><office:automatic-styles>", decl);
	int cap = 16, nc = 0, nr = 0, *cols, *rows;
	for (int i = 0; i < b->ntab; i++)
		cap += b->tab[b->order[i]]->ncw + 2 + b->tab[b->order[i]]->nrh;
	cols = calloc((size_t)cap, sizeof *cols), rows = calloc((size_t)cap, sizeof *rows);
	for (int i = 0; cols && rows && i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		cols[nc++] = t->defw, rows[nr++] = -t->defh;   /* (below 0: as high as what's in it, and this at least) */
		for (int c = 0; c < t->ncw; c++)
			if (col_own(t, c) && col_own(t, c) != cols[nc - 1])
				cols[nc++] = col_own(t, c);
		for (int r = 0; r < t->nrh; r++)
			if (t->rh[r] && t->rh[r] != rows[nr - 1])
				rows[nr++] = t->rh[r];
	}
	nc = distinct(cols, nc), nr = distinct(rows, nr);
	for (int i = 0; i < nc; i++)
		zip_printf(z, "<style:style style:name=\"co%d\" style:family=\"table-column\"><style:table-column-properties style:column-width=\"%.4fin\"/></style:style>", i, (cols[i] ? cols[i] : USUAL_W) / 96.0);
	for (int i = 0; i < nr; i++)
		if (rows[i] < 0)
			zip_printf(z, "<style:style style:name=\"ro%d\" style:family=\"table-row\"><style:table-row-properties style:row-height=\"%.4fin\" style:use-optimal-row-height=\"true\"/></style:style>", i, -rows[i] / 96.0);
		else if (rows[i])
			zip_printf(z, "<style:style style:name=\"ro%d\" style:family=\"table-row\"><style:table-row-properties style:row-height=\"%.4fin\" style:use-optimal-row-height=\"false\"/></style:style>", i, rows[i] / 96.0);
		else
			zip_printf(z, "<style:style style:name=\"ro%d\" style:family=\"table-row\"><style:table-row-properties style:use-optimal-row-height=\"true\"/></style:style>", i);
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		zip_printf(z, "<style:style style:name=\"ta%d\" style:family=\"table\" style:master-page-name=\"Page%d\"><style:table-properties table:display=\"%s\"", i, i + 1, t->hidden ? "false" : "true");
		if (t->color)
			zip_printf(z, " tableooo:tab-color=\"#%06x\"", t->color & 0xffffff);
		zip_put(z, "/></style:style>");
	}
	for (int i = 1; i < b->nfmt; i++)
		number_format(z, b->fmt[i], i);
	for (int i = 1; i < b->nstyle; i++) {
		static const char *const v[] = {"bottom", "middle", "top"}, *const h[] = {"", "start", "center", "end", "justify"}, *const side[] = {"left", "top", "right", "bottom"};
		static const struct { const char *w, *k; } line[] = {{"", ""}, {"0.74pt", "solid"}, {"1.76pt", "solid"}, {"3pt", "solid"}, {"0.74pt", "dashed"}, {"0.74pt", "dotted"}, {"2.25pt", "double"}};
		const Style *s = &b->style[i];
		zip_printf(z, "<style:style style:name=\"ce%d\" style:family=\"table-cell\" style:parent-style-name=\"Default\"", i);
		if (s->fmt)
			zip_printf(z, " style:data-style-name=\"N%d\"", s->fmt);
		zip_printf(z, "><style:table-cell-properties style:vertical-align=\"%s\"%s%s", v[s->v], s->flags & S_WRAP ? " fo:wrap-option=\"wrap\"" : "", s->h ? " style:text-align-source=\"fix\"" : "");
		if (s->flags & S_FILL)
			zip_printf(z, " fo:background-color=\"#%06x\"", s->fill);
		for (int k = 0; k < 4; k++)
			if (s->border[k])
				zip_printf(z, " fo:border-%s=\"%s %s #%06x\"", side[k], line[s->border[k]].w, line[s->border[k]].k, s->bcolor[k]);
		zip_put(z, "/>");
		if (s->h)
			zip_printf(z, "<style:paragraph-properties fo:text-align=\"%s\"/>", h[s->h]);
		zip_put(z, "<style:text-properties");
		if (*s->font)
			zip_put(z, " fo:font-family=\""), zip_text(z, s->font, strlen(s->font)), zip_put(z, "\"");
		if (s->size)
			zip_printf(z, " fo:font-size=\"%gpt\"", s->size / 2.0);
		if (s->flags & S_COLOR)
			zip_printf(z, " fo:color=\"#%06x\"", s->color);
		zip_printf(z, "%s%s%s%s/></style:style>", s->flags & S_BOLD ? " fo:font-weight=\"bold\"" : "", s->flags & S_ITALIC ? " fo:font-style=\"italic\"" : "",
		           s->flags & S_UNDER ? " style:text-underline-style=\"solid\"" : "", s->flags & S_STRIKE ? " style:text-line-through-style=\"solid\"" : "");
	}
	for (int i = 0; i < b->ntab; i++)
		for (int k = 0; k < b->tab[b->order[i]]->nchart; k++) {
			const Chart *c = &b->tab[b->order[i]]->chart[k];
			if (!dressed(c))
				continue;
			zip_printf(z, "<style:style style:name=\"gr%d_%d\" style:family=\"graphic\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"", i, k);
			if (c->flip == 1 || c->flip == 2)
				zip_put(z, " style:mirror=\"horizontal\"");
			const double w = c->pic->w / 96.0, h = c->pic->h / 96.0;
			if (c->pic->w)
				zip_printf(z, " fo:clip=\"rect(%.4fin, %.4fin, %.4fin, %.4fin)\"", c->crop[1] * h, c->crop[2] * w, c->crop[3] * h, c->crop[0] * w);
			zip_put(z, "/></style:style>");
		}
	zip_put(z, "</office:automatic-styles><office:body><office:spreadsheet>");
	zip_printf(z, "<table:calculation-settings table:case-sensitive=\"false\" table:use-regular-expressions=\"false\" table:use-wildcards=\"true\">%s</table:calculation-settings>",
	           b->date1904 != 0 ? "<table:null-date table:date-value=\"1904-01-01\"/>" : "");   /* (* and ? in what's looked for, as Excel has them) */
	for (int i = 0, first = 1, looks = 0; cols && rows && i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		write_tab(b, z, &pics, b->order[i], i, cols, nc, rows, nr, first, looks);
		first += charts_in(t);
		for (int k = 0; k < t->ncond; k++)
			looks += t->cond[k].has != 0;
	}
	int some = 0;
	for (int i = 0; i < b->nname; i++) {
		int at = SLOT(name_at(b, i));
		int64_t f = formula_compile(b, b->name[i].def, 0, name_at(b, i), D_XLSX);
		if (f < 0 || !strncmp(b->name[i].name, "_xlnm", 5))
			continue;
		char *t = formula_text(b, (uint32_t)f, 0, GC(at, 0), D_ODF);
		if (!some++)
			zip_put(z, "<table:named-expressions>");
		const Formula *g = &b->f[f];
		int range = (g->n == 1 && g->code[0].op == O_REF) || (g->n == 2 && g->code[0].op == O_RANGE);
		if (range && strlen(t) > 2)
			t[strlen(t) - 1] = 0;
		zip_printf(z, "<table:named-%s table:name=\"", range ? "range" : "expression"), zip_text(z, b->name[i].name, strlen(b->name[i].name));
		zip_put(z, "\" table:base-cell-address=\"$"), zip_put(z, "'");
		for (const char *q = b->tab[at]->name; *q; q++)
			zip_text(z, *q == '\'' ? "''" : q, *q == '\'' ? 2 : 1);
		zip_printf(z, "'.$A$1\" table:%s=\"", range ? "cell-range-address" : "expression"), zip_text(z, range ? t + 1 : t, strlen(range ? t + 1 : t)), zip_put(z, "\"/>");
		free(t);
	}
	if (some)
		zip_put(z, "</table:named-expressions>");
	some = 0;
	for (int i = 0; i < b->ntab; i++) {   /* (filters; and tables, by their names) */
		const Tab *t = b->tab[b->order[i]];
		if ((t->filtered || t->ntable) && !some++)
			zip_put(z, "<table:database-ranges>");
		if (t->filtered)
			write_filter(b, z, b->order[i], i);
		for (int k = 0; k < t->ntable; k++) {
			const Table *q = &t->table[k];
			if (q == table_filtered(t))
				continue;
			zip_put(z, "<table:database-range table:name=\""), zip_text(z, q->name, strlen(q->name)), zip_put(z, "\" table:target-range-address=\"");
			corner_ods(z, t, q->q.r0, q->q.c0), zip_put(z, ":"), corner_ods(z, t, q->q.r1, q->q.c1);
			zip_printf(z, "\"%s/>", q->head ? "" : " table:contains-header=\"false\"");
		}
	}
	zip_put(z, some ? "</table:database-ranges></office:spreadsheet></office:body></office:document-content>" : "</office:spreadsheet></office:body></office:document-content>");
	int bad = !cols || !rows;
	free(cols), free(rows);

	for (int i = 0, n = 0; i < b->ntab; i++)
		for (int k = 0; k < b->tab[b->order[i]]->nchart; k++) {
			char name[40];
			if (b->tab[b->order[i]]->chart[k].pic)
				continue;
			snprintf(name, sizeof name, "Object %d/content.xml", ++n);
			zip_begin(z, name, 1);
			chart_out_ods(b, z, &b->tab[b->order[i]]->chart[k], NS);
		}
	for (int i = 0; i < pics.n; i++) {
		char name[64];
		snprintf(name, sizeof name, "Pictures/image%d.%s", i + 1, pics.v[i]->kind);
		zip_begin(z, name, strcmp(pics.v[i]->kind, "png") && strcmp(pics.v[i]->kind, "jpeg"));
		zip_write(z, pics.v[i]->data, pics.v[i]->n);
	}
	free(pics.v);
	zip_begin(z, "settings.xml", 1);
	zip_printf(z, "%s<office:document-settings " NS "><office:settings><config:config-item-set config:name=\"ooo:view-settings\"><config:config-item-map-indexed config:name=\"Views\">"
	              "<config:config-item-map-entry><config:config-item config:name=\"ViewId\" config:type=\"string\">view1</config:config-item><config:config-item-map-named config:name=\"Tables\">", decl);
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		zip_put(z, "<config:config-item-map-entry config:name=\""), zip_text(z, t->name, strlen(t->name)), zip_put(z, "\">");
#define ITEM(name, v) zip_printf(z, "<config:config-item config:name=\"" name "\" config:type=\"int\">%d</config:config-item>", v)
		ITEM("CursorPositionX", t->c), ITEM("CursorPositionY", t->r);
		if (t->fcol)
			zip_put(z, "<config:config-item config:name=\"HorizontalSplitMode\" config:type=\"short\">2</config:config-item>"), ITEM("HorizontalSplitPosition", t->fcol), ITEM("PositionRight", t->fcol);
		if (t->frow)
			zip_put(z, "<config:config-item config:name=\"VerticalSplitMode\" config:type=\"short\">2</config:config-item>"), ITEM("VerticalSplitPosition", t->frow), ITEM("PositionBottom", t->frow);
		if (t->frow || t->fcol)
			zip_printf(z, "<config:config-item config:name=\"ActiveSplitRange\" config:type=\"short\">%d</config:config-item>", t->frow && t->fcol ? 3 : t->fcol ? 3 : 2);
		zip_printf(z, "<config:config-item config:name=\"ShowGrid\" config:type=\"boolean\">%s</config:config-item></config:config-item-map-entry>", t->nogrid ? "false" : "true");
	}
	const char *an = b->active < b->nslot && b->tab[b->active] ? b->tab[b->active]->name : b->tab[b->order[0]]->name;
	zip_put(z, "</config:config-item-map-named><config:config-item config:name=\"ActiveTable\" config:type=\"string\">"), zip_text(z, an, strlen(an));
	zip_put(z, "</config:config-item></config:config-item-map-entry></config:config-item-map-indexed></config:config-item-set></office:settings></office:document-settings>");
	return zip_make_end(z) != 0 || bad ? -1 : 0;
}
