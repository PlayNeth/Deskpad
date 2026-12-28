/* .ods: its cells, looks and number formats, which it keeps as a tree of pieces instead of a code: made one from the
 * other, both ways. */
#include "files.h"
#include "util.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

/* (two can have one name, content.xml's own and one of styles.xml: a cell's is the last read. first: the other, which is what a style
 * comes from) */
static Named *named_as(const In *in, const char *name, int fam, int first)
{
	Named *is = NULL;
	if (!name || !in->nslot)
		return NULL;
	for (uint32_t i = key(name, fam) & (in->nslot - 1); in->slot[i] && !(is && first); i = (i + 1) & (in->nslot - 1)) {
		Named *k = &in->v[in->slot[i] - 1];
		if (k->fam == fam && !strcmp(k->name, name))
			is = k;
	}
	return is;
}
static Named *named(const In *in, const char *name, int fam) { return named_as(in, name, fam, 0); }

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
		me->code = strdup(!strcmp(text_of(&o), "General") ? "" : !o.n ? "\"\"" : text_of(&o));   /* (nothing in it: nothing's shown) */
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
			Named *p = ff != FAM_CELL ? NULL : named_as(in, up ? up : "\1default", FAM_CELL, 1);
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
	const Named *k = named_as(arg, name, FAM_CELL, 1);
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

typedef struct { Val v; char *f; uint16_t st; int col, n, off; } Held;   /* (off: its value's out of date) */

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
			if (h[i].f && h[i].off)
				book_put_off(b, gc, r);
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

/* the sheets as they're read: which one, and where we are in it; what its row and the cell there have said so far; what's over the
   cells, and the filter that's being told */
typedef struct {
	In *in;
	Book *b;
	Tab *tab;                  /* (NULL: between two of them) */
	int slot, r, c, col;
	/* a row's */
	Held *held; int nheld, cheld;
	int rows, height, hid, most, nhid;   /* (rows: how many alike; most: the most so far; nhid: rows hidden so far) */
	int head_row, head_col;    /* (where those on every page began; -1) */
	/* a cell's */
	int cols, spans[2], in_cell, in_p, paras, texty, array, off;   /* (texty: what it says is what it is: 1 a text, 2 an error) */
	uint16_t look;
	char *formula;
	Text t;
	Val v;
	/* what's over them */
	int skip;                  /* (how deep in a note or a drawing, whose text isn't the cell's) */
	Over *over; int nover, cover;
	Frame frame;
	int object, saying;        /* (object: what's in the frame: 1 a chart, 2 a picture. saying: 1 its title, 2 what it says it is) */
	Text say;
	/* a filter's */
	Tab *ft;
	FilterCol *fc;
	int ands;
} Sheets;

/* in a note or a drawing */
static void over_part(Sheets *g, const Xml *x, int k)
{
	const char *n = x->name, *a;
	if (!strcmp(n, "office:annotation") || !strcmp(n, "draw:frame") || !strcmp(n, "table:shapes") || shape(n))
		g->skip += k == XML_START ? 1 : -1;
	if (k == XML_END) {
		if (g->saying && g->say.n && g->object == 2 && (g->saying == 2 || !g->over[g->nover - 1].alt))
			free(g->over[g->nover - 1].alt), g->over[g->nover - 1].alt = strdup(g->say.p);
		g->saying = 0;
	} else if (!strcmp(n, "draw:frame"))
		frame_in(x, &g->frame), g->object = 0;
	else if (((!strcmp(n, "draw:object") && !g->object) || (!strcmp(n, "draw:image") && g->object != 1)) && (a = xml_attr(x, "xlink:href")) && g->slot >= 0) {
		a += !strncmp(a, "./", 2) ? 2 : 0;
		if (g->object == 2 && (drawn(g->over[g->nover - 1].part) || !drawn(a)))   /* (the same picture again, of another kind: the first we can draw) */
			return;
		if (g->object != 2) {
			PUSH(g->over, g->nover, g->cover);
			g->over[g->nover] = (Over){.f = g->frame, .slot = g->slot, .r = g->in_cell ? g->r : 0, .c = g->in_cell ? g->c : 0, .n = g->nover}, g->nover++;
		}
		g->object = n[5] == 'o' ? 1 : 2, g->over[g->nover - 1].pic = g->object == 2;
		snprintf(g->over[g->nover - 1].part, sizeof g->over->part, "%s", a);
	} else if (!strcmp(n, "svg:title") || !strcmp(n, "svg:desc"))
		g->saying = n[4] == 't' ? 1 : 2, g->say.n = 0;
	else if (!strcmp(n, "draw:text-box") || shape(n))
		g->b->lost |= LOST_SHAPE;
}

static void cell_begun(Sheets *g, const Xml *x)
{
	const char *a;
	g->cols = (int)attr_num(x, "table:number-columns-repeated", 1), g->cols = g->cols < 1 ? 1 : g->cols > COLS ? COLS : g->cols;
	g->spans[0] = (int)fmax(0, fmin(attr_num(x, "table:number-rows-spanned", 1), ROWS)), g->spans[1] = (int)fmax(0, fmin(attr_num(x, "table:number-columns-spanned", 1), COLS));
	g->v = (Val){0}, g->t.n = 0, g->paras = 0, g->texty = 0, g->in_cell = 1;
	free(g->formula), g->formula = NULL;
	g->array = xml_attr(x, "table:number-matrix-rows-spanned") != NULL;
	if (g->array && (attr_num(x, "table:number-matrix-rows-spanned", 1) > 1 || attr_num(x, "table:number-matrix-columns-spanned", 1) > 1))
		g->array = 2, g->b->lost |= LOST_FORMULA;   /* (over several cells: only what it came to is kept) */
	if ((a = xml_attr(x, "table:formula")) && g->array < 2)
		g->formula = strdup(a);
	g->off = (a = xml_attr(x, "deskpad:out-of-date")) && *a == 't';
	const char *ty = xml_attr(x, "office:value-type");
	if (!ty) ;
	else if (!strcmp(ty, "string")) {
		if ((a = xml_attr(x, "office:string-value")))
			g->v = val_str(g->b, a, strlen(a));
		else
			g->texty = 1;
	} else if (!strcmp(ty, "date"))
		g->v = (a = xml_attr(x, "office:date-value")) ? val_num(date_of(a) - g->b->date1904) : g->v;
	else if (!strcmp(ty, "time"))
		g->v = (a = xml_attr(x, "office:time-value")) ? val_num(time_of(a)) : g->v;
	else if (!strcmp(ty, "boolean"))
		g->v = val_bool((a = xml_attr(x, "office:boolean-value")) && *a == 't');
	else
		g->v = val_num(attr_num(x, "office:value", 0));
	if ((a = xml_attr(x, "calcext:value-type")) && !strcmp(a, "error"))
		g->texty = 2;
	a = xml_attr(x, "table:style-name");
	g->look = a ? look_of(g->in, a) : g->look;
	if (g->nheld == g->cheld && !(g->held = realloc(g->held, (size_t)(g->cheld = g->cheld ? g->cheld * 2 : 64) * sizeof *g->held)))
		abort();
	g->held[g->nheld] = (Held){.st = a ? g->look ? g->look : 1 : 0, .col = g->c, .n = g->cols};
}

static void row_begun(Sheets *g, const Xml *x)
{
	const char *a;
	g->rows = (int)attr_num(x, "table:number-rows-repeated", 1), g->rows = g->rows < 1 ? 1 : g->rows > ROWS ? ROWS : g->rows;
	let_go(g->held, &g->nheld), g->c = 0;
	const Named *s = named(g->in, xml_attr(x, "table:style-name"), FAM_ROW);
	g->height = s ? s->size : 0;
	if (g->tab && s && s->usual > 0 && g->rows > g->most)   /* (as most of them are: what's below the last with anything in it) */
		g->tab->defh = s->usual > 400 ? 400 : s->usual, g->most = g->rows;
	g->hid = (a = xml_attr(x, "table:visibility")) ? !strcmp(a, "filter") ? HID_FILTER : !strcmp(a, "collapse") ? HID_HAND : 0 : 0;
}

static void columns_in(Sheets *g, const Xml *x)
{
	const char *a;
	int many = (int)attr_num(x, "table:number-columns-repeated", 1);
	many = many < 1 ? 1 : many > COLS ? COLS : many;
	const Named *s = named(g->in, xml_attr(x, "table:style-name"), FAM_COL);
	uint16_t st = look_of(g->in, xml_attr(x, "table:default-cell-style-name"));
	int gone = (a = xml_attr(x, "table:visibility")) && *a == 'c' ? COL_HID : 0;
	if (many > 200 && !st && !gone)   /* (the rest of them) */
		g->tab->defw = s && s->size ? s->size : g->tab->defw;
	else {
		sizes(&g->tab->cw, &g->tab->ncw, g->col, many, (s && s->size > 0 ? s->size > 2000 ? 2000 : s->size : 0) | gone, COLS);
		sizes(&g->tab->cst, &g->tab->ncst, g->col, many, st, COLS);
	}
	g->col = g->col + many > COLS ? COLS : g->col + many;
}

static int sheet_begun(Sheets *g, const Xml *x, const char *a)   /* (a: its name. 0: there's no room for it) */
{
	if ((g->slot = book_add_tab(g->b, a, -1)) < 0)
		return 0;
	g->tab = g->b->tab[g->slot], g->r = 0, g->col = 0, g->most = 0;
	g->b->lost |= (a = xml_attr(x, "table:protected")) && *a == 't' ? LOST_PROTECT : 0;
	const Named *s = named(g->in, xml_attr(x, "table:style-name"), FAM_TABLE);
	if (s)
		g->tab->hidden = s->hidden, g->tab->color = s->color;
	g->head_row = g->head_col = -1;
	for (int i = 0; s && s->code && i < g->in->nmaster; i++)
		if (!strcmp(g->in->master[i].name, s->code)) {
			g->tab->page = g->in->master[i].p;
			for (int j = 0; j < 6; j++)
				g->tab->page.text[j] = g->tab->page.text[j] ? strdup(g->tab->page.text[j]) : NULL;
		}
	Rect q;
	int at;
	if ((a = xml_attr(x, "table:print-ranges")) && *a) {   /* (the first of them: a space, outside quotes, ends it) */
		char one[600];
		size_t l = 0;
		for (int quoted = 0; a[l] && (quoted || a[l] != ' ') && l < sizeof one - 1; l++)
			quoted ^= (one[l] = a[l]) == '\'';
		one[l] = 0;
		if (place_ods(g->b, one, &at, &q))
			g->tab->page.area = q;
	}
	return 1;
}

static void filter_condition(Sheets *g, const Xml *x)
{
	static const struct { const char *n, *op, *pre, *post; } ops[] = {{"=", "=", "", ""}, {"!=", "<>", "", ""}, {"<", "<", "", ""}, {"<=", "<=", "", ""}, {">", ">", "", ""}, {">=", ">=", "", ""}, {"empty", "=", "", ""},
		{"!empty", "<>", "", ""}, {"contains", "=", "*", "*"}, {"!contains", "<>", "*", "*"}, {"begins", "=", "", "*"}, {"!begins", "<>", "", "*"}, {"ends", "=", "*", ""}, {"!ends", "<>", "*", ""}};
	const char *o = xml_attr(x, "table:operator"), *what = xml_attr(x, "table:value");
	int at = (int)attr_num(x, "table:field-number", -1), i = 0, many = (int)(sizeof ops / sizeof *ops);
	char w[600], t2[600];
	g->fc = at >= 0 && at <= g->ft->filter.c1 - g->ft->filter.c0 ? filter_col(g->ft, at, 1) : NULL;
	while (o && i < many && strcmp(o, ops[i].n))
		i++;
	if (g->fc && (!o || i == many))
		g->fc->odd = 1;
	else if (g->fc && !g->ands && (i == 6 || !i) && (g->fc->n || g->fc->blanks))   /* (a list, or this too) */
		i || !what || !*what ? (void)(g->fc->blanks = 1) : filter_col_value(g->fc, what, strlen(what));
	else if (g->fc && !g->fc->want[1]) {
		snprintf(t2, sizeof t2, "%s%s%s", ops[i].pre, what && i != 6 && i != 7 ? what : "", ops[i].post);
		file_want(g->b, w, sizeof w, ops[i].op, t2);
		g->fc->either = g->fc->want[0] != NULL && !g->ands;
		g->fc->want[g->fc->want[0] != NULL] = strdup(w);
	}
}

/* an element begins. 0: that's all that can be read */
static int part_begun(Sheets *g, const Xml *x, const char *n)
{
	const char *a;
	if (!strcmp(n, "table:table-cell") || !strcmp(n, "table:covered-table-cell"))
		cell_begun(g, x);
	else if (!strcmp(n, "text:p") || !strcmp(n, "text:h")) {
		if (g->paras++)
			text_add(&g->t, "\n", 1);
		g->in_p = g->in_cell;
	} else if (!strcmp(n, "text:s") && g->in_p) {
		for (int i = (int)fmin(attr_num(x, "text:c", 1), 32767); i > 0 && g->texty; i--)
			text_add(&g->t, " ", 1);
	} else if ((!strcmp(n, "text:tab") || !strcmp(n, "text:line-break")) && g->in_p)
		text_add(&g->t, n[5] == 't' ? "\t" : "\n", 1);
	else if (g->in_p && (!strcmp(n, "text:a") || !strcmp(n, "text:span")))
		g->b->lost |= n[5] == 'a' ? LOST_LINK : LOST_LETTERS;
	else if (!strcmp(n, "office:annotation"))
		g->skip = 1, g->b->lost |= LOST_NOTE;
	else if (shape(n))
		g->skip = 1, g->b->lost |= LOST_SHAPE;
	else if (!strcmp(n, "draw:frame") || !strcmp(n, "table:shapes")) {
		g->skip = 1, g->object = 0;
		if (*n == 'd')
			frame_in(x, &g->frame);
	} else if (!strcmp(n, "table:table-row"))
		row_begun(g, x);
	else if (!strcmp(n, "table:table-row-group") || !strcmp(n, "table:table-column-group"))
		g->b->lost |= LOST_GROUP;
	else if (!strcmp(n, "table:table-column") && g->tab)
		columns_in(g, x);
	else if (!strcmp(n, "table:table") && (a = xml_attr(x, "table:name")))
		return sheet_begun(g, x, a);
	else if (!strcmp(n, "table:table-header-rows") && g->tab)
		g->head_row = g->r;
	else if (!strcmp(n, "table:table-header-columns") && g->tab)
		g->head_col = g->col;
	else if (!strcmp(n, "table:named-range"))
		name_in(g->b, xml_attr(x, "table:name"), xml_attr(x, "table:cell-range-address"), NULL, g->tab ? g->slot : -1);
	else if (!strcmp(n, "table:named-expression"))
		name_in(g->b, xml_attr(x, "table:name"), NULL, xml_attr(x, "table:expression"), g->tab ? g->slot : -1);
	else if (!strcmp(n, "table:database-range")) {
		int s = -1;
		Rect q;
		if ((a = xml_attr(x, "table:display-filter-buttons")) && *a == 't' && (a = xml_attr(x, "table:target-range-address")) && place_ods(g->b, a, &s, &q) && !g->b->tab[s]->filtered)
			g->ft = g->b->tab[s], g->ft->filter = q, g->ft->filtered = 1;
	} else if (g->ft && !strcmp(n, "table:filter-and"))
		g->ands = 1;
	else if (g->ft && !strcmp(n, "table:filter-condition"))
		filter_condition(g, x);
	else if (g->fc && !strcmp(n, "table:filter-set-item") && (a = xml_attr(x, "table:value"))) {
		if (g->fc->want[0])   /* (a list: only these; "or empty", said before it, too) */
			g->fc->blanks |= !strcmp(g->fc->want[0], "=") && g->fc->want[1];
		free(g->fc->want[0]), free(g->fc->want[1]), g->fc->want[0] = g->fc->want[1] = NULL;
		if (*a)
			filter_col_value(g->fc, a, strlen(a));
		else
			g->fc->blanks = 1;
	} else if (!strcmp(n, "table:content-validation"))
		g->b->lost |= LOST_VALID;
	else if (!strcmp(n, "table:data-pilot-table"))
		g->b->lost |= LOST_PIVOT;
	else if (!strcmp(n, "table:null-date") && (a = xml_attr(x, "table:date-value")) && !strncmp(a, "1904", 4))
		g->b->date1904 = 1462;
	return 1;
}

static int as_columns(const Sheets *g, const Held *h)   /* (its look is what its columns give it anyway) */
{
	int c = h->col, end = h->col + h->n;
	while (g->tab && c < end && c < g->tab->ncst && g->tab->cst[c] == h->st)
		c++;
	return c == end;
}

static void cell_ended(Sheets *g)
{
	g->in_cell = 0;
	Held *h = &g->held[g->nheld];
	if (g->texty == 2) {   /* (an error: its words are in the text) */
		uint32_t e = 1;
		g->v = val_err(E_VALUE);
		for (; e < E_COUNT; e++)
			if (!strcmp(text_of(&g->t), error_text(e, 0)) || !strcmp(text_of(&g->t), error_text(e, 1)))
				g->v = val_err(e);
	} else if (g->texty)
		g->v = val_str(g->b, text_of(&g->t), g->t.n);
	h->v = g->v, h->f = NULL, h->off = g->off;
	if (g->formula && g->slot >= 0 && g->c < COLS && g->r < ROWS) {
		const char *p = strchr(g->formula, '=');
		h->f = strdup(p ? p + 1 : g->formula);
		if (g->array) {
			formula_in(g->b, &g->in->later, h->f, GC(g->slot, g->c), g->r, D_ODF, 1);
			if (g->v.t)
				book_put_val(g->b, GC(g->slot, g->c), g->r, g->v);
			formula_in(g->b, &g->in->later, h->f, GC(g->slot, g->c), g->r, D_ODF, 1);
			if (h->st)
				book_put_style(g->b, GC(g->slot, g->c), g->r, h->st);
			if (g->off)
				book_put_off(g->b, GC(g->slot, g->c), g->r);
			free(h->f), h->f = NULL, h->v = (Val){0};
		}
	}
	if (g->tab && (g->spans[0] > 1 || g->spans[1] > 1) && g->r + g->spans[0] <= ROWS && g->c + g->spans[1] <= COLS && g->spans[0] > 0 && g->spans[1] > 0) {
		if (!(g->tab->nmerge & (g->tab->nmerge - 1)))
			g->tab->merge = realloc(g->tab->merge, (size_t)(g->tab->nmerge ? g->tab->nmerge * 2 : 1) * sizeof *g->tab->merge);
		g->tab->merge[g->tab->nmerge++] = (Rect){g->r, g->c, g->r + g->spans[0] - 1, g->c + g->spans[1] - 1};
	}
	if (g->c + h->n > COLS)
		h->n = COLS - g->c, g->b->lost |= h->v.t ? LOST_ROWS : 0;
	if (h->n > 0 && (h->v.t || h->f || (h->st > 1 && h->n < 2000 && !as_columns(g, h)) || (h->st == 1 && g->c < (g->tab ? g->tab->ncst : 0))))
		g->nheld++;
	else
		free(h->f);
	g->c = g->c + g->cols > COLS ? COLS : g->c + g->cols;
}

static void row_ended(Sheets *g)
{
	int full = 0;
	for (int i = 0; i < g->nheld; i++)
		full |= g->held[i].v.t || g->held[i].f;
	int many = g->nheld && (full || g->rows <= 4096) ? g->rows : 0;   /* (a look alone, down to the sheet's end: nothing to keep) */
	if (g->r + many > ROWS)
		many = ROWS - g->r;
	for (int i = 0; i < many && !g->in->bad; i++)
		place(g->in, g->slot, g->r + i, g->held, g->nheld);
	let_go(g->held, &g->nheld);
	if (g->height && g->rows < 4096)
		sizes(&g->tab->rh, &g->tab->nrh, g->r, g->rows, g->height, ROWS);
	for (int i = 0; g->hid && i < g->rows && g->r + i < ROWS && (g->rows < 4096 || g->nhid < 200000); i++, g->nhid++)
		hide_row(g->tab, g->r + i, g->hid, 1);
	g->r += g->rows;
	g->r = g->r > ROWS ? ROWS : g->r;
}

static void part_ended(Sheets *g, const char *n)
{
	if (!strcmp(n, "text:p") || !strcmp(n, "text:h"))
		g->in_p = 0;
	else if ((!strcmp(n, "table:table-cell") || !strcmp(n, "table:covered-table-cell")) && g->in_cell)
		cell_ended(g);
	else if (!strcmp(n, "table:table-row") && g->tab)
		row_ended(g);
	else if (!strcmp(n, "table:table"))
		g->tab = NULL;
	else if (!strcmp(n, "table:table-header-rows") && g->tab && g->head_row >= 0 && g->r > g->head_row)
		g->tab->page.r0 = g->head_row, g->tab->page.r1 = g->r - 1;
	else if (!strcmp(n, "table:table-header-columns") && g->tab && g->head_col >= 0 && g->col > g->head_col)
		g->tab->page.c0 = g->head_col, g->tab->page.c1 = g->col - 1;
	else if (!strcmp(n, "table:filter-condition"))
		g->fc = NULL;
	else if (!strcmp(n, "table:filter-and"))
		g->ands = 0;
	else if (!strcmp(n, "table:database-range"))
		g->ft = NULL;
}

/* what's over the cells put there, from the lowest to the topmost */
static void drawings_put(Sheets *g, Zip *z)
{
	if (g->nover)
		qsort(g->over, (size_t)g->nover, sizeof *g->over, by_z);
	for (int i = 0; i < g->nover; i++) {
		const Over *o = &g->over[i];
		const Frame *u = &o->f;
		Tab *to = g->b->tab[o->slot];
		Pic *p = o->pic ? pic_in(g->b, z, o->part) : NULL;
		if (o->pic && !p) {
			g->b->lost |= LOST_PICTURE;
			continue;
		}
		Chart *q = chart_add(to);
		int odd = p ? 0 : chart_in_ods(g->b, z, o->part, o->slot, q);
		if (odd < 0 || (!q->n && !p)) {
			chart_drop(to, to->nchart - 1);
			g->b->lost |= LOST_CHART;
			continue;
		}
		g->b->lost |= odd ? LOST_CHART : 0;
		if (p) {
			const Named *st = named(g->in, u->style, FAM_DRAW);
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
	for (int i = 0; i < g->nover; i++)
		free(g->over[i].alt);
}

static void content(In *in, Zip *z)
{
	Sheets g = {.in = in, .b = in->b, .slot = -1, .rows = 1, .cols = 1, .spans = {1, 1}, .head_row = -1, .head_col = -1};
	ZipIn f;
	Xml x;
	int k;
	if (zip_entry(z, "content.xml", &f) != 0) {
		in->bad = 1;
		return;
	}
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		if (cond_part_ods(&in->cond, g.b, &x, k, look_named, in))
			continue;
		if (k == XML_TEXT) {
			if ((g.in_p && !g.skip && g.texty) || g.saying)
				text_add(g.saying ? &g.say : &g.t, x.text, x.ntext);
		} else if (g.skip)
			over_part(&g, &x, k);
		else if (k == XML_END)
			part_ended(&g, x.name);
		else if (!part_begun(&g, &x, x.name))
			break;
	}
	if (k < 0 || f.bad)
		in->bad = 1;
	let_go(g.held, &g.nheld);   /* (a file cut short, in the middle of a row) */
	drawings_put(&g, z);
	free(g.over), free(g.say.p);
	xml_close(&x), zip_end(&f), free(g.held), free(g.t.p), free(g.formula);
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
	"xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\" xmlns:deskpad=\"urn:deskpad:sheet:1.0\" office:version=\"1.3\""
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

/* what a part of a code says it is ("date"...). elapsed: hours that go past 24 */
static const char *number_kind(const char *one, int date, int *elapsed)
{
	int pct = 0, money = strstr(one, "[$") != NULL, at = 0, num = 0;
	for (const char *q = one; *q; q++) {
		if (*q == '"')
			for (q++; *q && *q != '"'; q++)
				;
		else if (*q == '\\' && q[1]) q++;
		else if (*q == '[') {
			*elapsed |= strchr("hmsHMS", q[1]) && q[1];
			while (*q && *q != ']') q++;
		} else pct |= *q == '%', at |= *q == '@', num |= *q == '0' || *q == '#' || *q == '?';
		if (!*q) break;
	}
	return date & 1 ? "date" : date ? "time" : at && !num ? "text" : pct ? "percentage" : money ? "currency" : "number";
}

/* a part of a code as it's written: the words gathered since the last piece, and what it's said so far */
typedef struct { ZipOut *z; Text w; int date, was_h, done; } Code;

static const char *bracket_out(Code *o, const char *q)   /* (a colour, a currency, [h]. What's after it; NULL: it never ends) */
{
	static const struct { const char *n; uint32_t c; } known[] = {{"[Red]", 0xff0000}, {"[Blue]", 0x0000ff}, {"[Green]", 0x00ff00}, {"[Black]", 0}, {"[Yellow]", 0xffff00}, {"[Magenta]", 0xff00ff}, {"[Cyan]", 0x00ffff}, {"[White]", 0xffffff}};
	const char *e = strchr(q, ']');
	if (!e)
		return NULL;
	for (size_t i = 0; i < sizeof known / sizeof *known; i++)
		if (!strncasecmp(q, known[i].n, strlen(known[i].n)))
			zip_printf(o->z, "<style:text-properties fo:color=\"#%06x\"/>", known[i].c);
	if (q[1] == '$') {
		const char *d = memchr(q + 2, '-', (size_t)(e - q - 2));
		words(o->z, &o->w);
		zip_put(o->z, "<number:currency-symbol>"), zip_text(o->z, q + 2, (size_t)((d ? d : e) - q - 2)), zip_put(o->z, "</number:currency-symbol>");
	} else if (o->date && strchr("hmsHMS", q[1])) {
		int c = tolower((unsigned char)q[1]);
		words(o->z, &o->w);
		zip_printf(o->z, "<number:%s number:style=\"long\"/>", c == 'h' ? "hours" : c == 'm' ? "minutes" : "seconds"), o->was_h = c == 'h';
	}
	return e + 1;
}

static const char *date_out(Code *o, const char *q)   /* (a run of letters of a date's or a time's) */
{
	int c = tolower((unsigned char)*q), n = 1;
	if (!strncasecmp(q, "AM/PM", 5) || !strncasecmp(q, "A/P", 3)) {
		words(o->z, &o->w), zip_put(o->z, "<number:am-pm/>");
		return q + (tolower((unsigned char)q[1]) == 'm' ? 5 : 3);
	}
	while (tolower((unsigned char)q[n]) == c)
		n++;
	const char *l = n > 1 ? " number:style=\"long\"" : "", *r = q + n;
	while (*r && !isalpha((unsigned char)*r))
		r++;
	words(o->z, &o->w);
	if (c == 'y' || c == 'e') zip_printf(o->z, "<number:year%s/>", n > 2 || c == 'e' ? " number:style=\"long\"" : "");
	else if (c == 'd' && n < 3) zip_printf(o->z, "<number:day%s/>", l);
	else if (c == 'd') zip_printf(o->z, "<number:day-of-week%s/>", n > 3 ? " number:style=\"long\"" : "");
	else if (c == 'h') zip_printf(o->z, "<number:hours%s/>", l);
	else if (c == 'm' && n < 3 && (o->was_h || tolower((unsigned char)*r) == 's')) zip_printf(o->z, "<number:minutes%s/>", l);
	else if (c == 'm') zip_printf(o->z, "<number:month%s%s/>", n == 2 || n > 3 ? " number:style=\"long\"" : "", n > 2 ? " number:textual=\"true\"" : "");
	else if (c == 's') {
		int dec = 0;
		if (q[n] == '.' && q[n + 1] == '0')
			while (q[n + 1 + dec] == '0')
				dec++;
		zip_printf(o->z, "<number:seconds%s", l);
		if (dec)
			zip_printf(o->z, " number:decimal-places=\"%d\"", dec), n += dec + 1;
		zip_put(o->z, "/>");
	}
	o->was_h = c == 'h';
	return q + n;
}

/* the figures: how many before the point, after it, in an exponent or under a line, and what's written among them */
static const char *figures_out(Code *o, const char *q)
{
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
	words(o->z, &o->w);
	o->done = 1;
	if (slash && den < 0)
		zip_printf(o->z, "<number:fraction number:min-integer-digits=\"0\" number:min-numerator-digits=\"1\" number:denominator-value=\"%d\"/>", -den);
	else if (slash)
		zip_printf(o->z, "<number:fraction number:min-integer-digits=\"0\" number:min-numerator-digits=\"%d\" number:min-denominator-digits=\"%d\"/>", den, den);
	else if (ex)
		zip_printf(o->z, "<number:scientific-number number:decimal-places=\"%d\" number:min-integer-digits=\"%d\" number:min-exponent-digits=\"%d\"/>", dec, min ? min : 1, ex - 1);
	else {
		zip_printf(o->z, "<number:number number:decimal-places=\"%d\" number:min-decimal-places=\"%d\" number:min-integer-digits=\"%d\"%s", dec, mindec, min, group ? " number:grouping=\"true\"" : "");
		if (scale)
			zip_printf(o->z, " number:display-factor=\"%.0f\"", pow(1000, scale));
		zip_put(o->z, nin ? ">" : "/>");
		for (int k = nin - 1; k >= 0; k--)
			zip_printf(o->z, "<number:embedded-text number:position=\"%d\">", whole - in_it[k].at), zip_text(o->z, in_it[k].t, strlen(in_it[k].t)), zip_put(o->z, "</number:embedded-text>");
		if (nin)
			zip_put(o->z, "</number:number>");
	}
	return e;
}

/* one part of a code, as a style of its own (maps: the parts before it. for_text: the fourth, which is for texts whatever's in it) */
static void number_part(ZipOut *z, const char *p, const char *end, const char *name, int hidden, const char *maps, int for_text)
{
	char one[256];
	snprintf(one, sizeof one, "%.*s", (int)(end - p > 255 ? 255 : end - p), p);
	int date = fmt_is_date(one), elapsed = 0;
	const char *kind = for_text ? "text" : number_kind(one, date, &elapsed);
	zip_printf(z, "<number:%s-style style:name=\"%s\"%s%s>", kind, name, hidden ? " style:volatile=\"true\"" : "", date && elapsed ? " number:truncate-on-overflow=\"false\"" : "");
	Code o = {.z = z, .date = date};
	for (const char *q = one; q && *q;) {
		if (*q == '[')
			q = bracket_out(&o, q);
		else if (*q == '"') {
			const char *e = strchr(q + 1, '"');
			text_add(&o.w, q + 1, e ? (size_t)(e - q - 1) : strlen(q + 1));
			q = e ? e + 1 : NULL;
		} else if (*q == '\\' && q[1]) {
			int l = 1;
			while (((unsigned char)q[1 + l] & 0xc0) == 0x80)
				l++;
			text_add(&o.w, q + 1, (size_t)l), q += 1 + l;
		} else if ((*q == '_' || *q == '*') && q[1]) {
			if (*q == '_')
				text_add(&o.w, " ", 1);
			q += 2;
		} else if (date && isalpha((unsigned char)*q))
			q = date_out(&o, q);
		else if (!strncasecmp(q, "General", 7))
			words(z, &o.w), zip_put(z, "<number:number number:min-integer-digits=\"1\"/>"), q += 7, o.done = 1;
		else if (!date && !o.done && (*q == '0' || *q == '#' || *q == '?' || (*q == '.' && strchr("0#?", q[1]) && q[1])))
			q = figures_out(&o, q);
		else if (*q == '@')
			words(z, &o.w), zip_put(z, "<number:text-content/>"), q++;
		else
			text_add(&o.w, q++, 1);
	}
	words(z, &o.w);
	free(o.w.p);
	zip_put(z, *one ? "" : "<number:text/>");   /* (nothing's to be shown) */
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
		number_part(z, p[k], e[k], name, 1, "", 0);
		text_printf(&maps, "<style:map style:condition=\"value()");
		for (const char *q = cond; *q; q++)
			*q == '<' ? text_printf(&maps, "&lt;") : *q == '>' ? text_printf(&maps, "&gt;") : text_add(&maps, q, 1);
		text_printf(&maps, "\" style:apply-style-name=\"%s\"/>", name);
	}
	snprintf(name, sizeof name, "N%d", i);
	number_part(z, p[n - 1], e[n - 1], name, 0, text_of(&maps), n == 4);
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

static void cell_out(const Book *b, ZipOut *z, int slot, int r, int c, Cell q, int many, const Rect *m, int covered)
{
	char n[64], big[1024];
	const char *fm = b->fmt[b->style[q.st].fmt];
	const char *tag = covered ? "table:covered-table-cell" : "table:table-cell";
	zip_printf(z, "<%s", tag);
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
		zip_put(z, " table:formula=\"of:="), zip_text(z, f, strlen(f)), zip_put(z, book_old(b, GC(slot, c), r) == 1 ? "\" deskpad:out-of-date=\"true\"" : "\"");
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
			double sec = (v - floor(v)) * 86400, fr = sec - floor(sec + 1e-5);
			date_parts(fr > 1e-5 ? floor(v) : v, &y, &mo, &d, &hh, &mm, &ss);
			zip_printf(z, " office:value-type=\"date\" office:date-value=\"%04d-%02d-%02d", y, mo, d);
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
	zip_put(z, ">"), cell_text(z, s, l), zip_printf(z, "</%s>", tag);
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

/* the names that are only a sheet's own (slot), or those that are all the sheets' (-1) */
static void names_out(Book *b, ZipOut *z, int slot)
{
	int some = 0;
	for (int i = 0; i < b->nname; i++) {
		if ((b->name[i].tab < 0 ? -1 : b->name[i].tab) != slot)
			continue;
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
}

/* where a sheet's rows are written from: the columns with something in the rows about here, the joined cells in the order they begin,
 * those of them that this row's in, and which one each of its columns is in (+ 1; 0: none) */
typedef struct { int *has, nhas, block, *order, next, *in, nin, *who; } RowsOut;

static const Rect *begins;
static int by_row(const void *a, const void *b)
{
	const Rect *p = &begins[*(const int *)a], *q = &begins[*(const int *)b];
	return (p->r0 > q->r0) - (p->r0 < q->r0);
}

static RowsOut rows_begin(const Tab *t, int ncols)
{
	RowsOut o = {.block = -1};
	o.has = grown(NULL, (size_t)(t->ncol + 1) * sizeof *o.has), o.who = grown(NULL, (size_t)(ncols + 1) * sizeof *o.who);
	o.order = grown(NULL, (size_t)(t->nmerge + 1) * sizeof *o.order), o.in = grown(NULL, (size_t)(t->nmerge + 1) * sizeof *o.in);
	for (int i = 0; i < t->nmerge; i++)
		o.order[i] = i;
	begins = t->merge;
	if (t->nmerge)
		qsort(o.order, (size_t)t->nmerge, sizeof *o.order, by_row);
	return o;
}

static int row_filled(const Tab *t, RowsOut *o, int r)   /* (its last column with anything, or -1) */
{
	if (r >> 8 != o->block)
		o->block = r >> 8, o->nhas = cols_used(t, o->block, o->has);
	for (int i = o->nhas - 1; i >= 0; i--) {
		const Block *k = t->col[o->has[i]].b[o->block];
		if (k->t[r & 255] || (k->f && k->f[r & 255]) || (k->st && k->st[r & 255]))
			return o->has[i];
	}
	return -1;
}

static int row_joined(const Tab *t, RowsOut *o, int r)   /* (the rows as they come: is it in any joined cells) */
{
	int n = 0;
	while (o->next < t->nmerge && t->merge[o->order[o->next]].r0 <= r)
		o->in[o->nin++] = o->order[o->next++];
	for (int i = 0; i < o->nin; i++)
		if (t->merge[o->in[i]].r1 >= r)
			o->in[n++] = o->in[i];
	return o->nin = n;
}

static Cell there(const Book *b, int slot, int r, int c)   /* (one that's plain in a column that isn't: 1, for that to be said) */
{
	const Tab *t = b->tab[slot];
	Cell q = book_get(b, GC(slot, c), r);
	if (c < t->ncst && t->cst[c] && !q.st)
		q.st = 1;
	return q;
}

static void write_tab(Book *b, ZipOut *z, const Pics *pics, int slot, int ta, const int *cols, int ncols, const int *rows, int nrows, int first, int looks)   /* (first, looks: its first chart's number, its first conditional format's look's) */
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
	RowsOut o = rows_begin(t, nc);
	for (int r = 0; r <= last || !r; r++) {
		if (r == p->r0)
			zip_put(z, "<table:table-header-rows>");
		int h = r < t->nrh && t->rh[r] ? t->rh[r] : -t->defh, i = 0, end = row_filled(t, &o, r), over = row_joined(t, &o, r), hid = row_hidden(t, r), e = r + 1;
		const char *vis = !hid ? "" : hid & HID_FILTER ? " table:visibility=\"filter\"" : " table:visibility=\"collapse\"";
		while (i < nrows && rows[i] != h)
			i++;
		/* (rows with nothing, together: as far as the next with something, or where joined cells begin or end) */
		int until = o.next < t->nmerge ? t->merge[o.order[o.next]].r0 : ROWS;
		for (int k = 0; k < over; k++)
			until = t->merge[o.in[k]].r0 == r ? r : imin(until, t->merge[o.in[k]].r1 + 1);
		until = imin(until, h > 0 || hid ? r + 4095 : ROWS);   /* (what's said of more at once is taken for all the rest's, and only counted) */
		for (; end < 0 && e < until && e <= last && (e < t->nrh && t->rh[e] ? t->rh[e] : -t->defh) == h && row_hidden(t, e) == hid && e != p->r0 && !(p->r0 >= 0 && e == p->r1 + 1); e++) {
			if (row_filled(t, &o, e) >= 0)
				break;
			if (!(e & 255) && e + 255 <= last && e + 255 < until && e >= t->nrh && e >= t->nhid && e > p->r1 && !o.nhas)   /* (all of a block at once) */
				e += 255;
		}
		zip_printf(z, "<table:table-row table:style-name=\"ro%d\"%s", i, vis);
		if (e - r > 1)
			zip_printf(z, " table:number-rows-repeated=\"%d\"", e - r);
		zip_put(z, ">");
		int stop = over ? nc - 1 : end, at = 0;
		if (over)
			memset(o.who, 0, (size_t)nc * sizeof *o.who);
		for (int k = 0; k < over; k++)   /* (where some are over others: the last of them) */
			for (int c = t->merge[o.in[k]].c0; c <= t->merge[o.in[k]].c1; c++)
				o.who[c] = imax(o.who[c], o.in[k] + 1);
		for (int c = 0; c <= stop;) {
			Cell q = there(b, slot, r, c);
			const Rect *m = over && o.who[c] ? &t->merge[o.who[c] - 1] : NULL;
			int under = m && (r != m->r0 || c != m->c0), n = c + 1, most = q.st > 1 ? imin(stop, c + 1998) : stop;   /* (a look for more at once is taken for all the rest's) */
			while ((!m || under) && n <= most && !(over && o.who[n] != o.who[c]) && same_empty(q, there(b, slot, r, n))) {
				while (at < o.nhas && o.has[at] <= n)
					at++;
				n = over || q.st || n + 1 < t->ncst || at == o.nhas ? n + 1 : o.has[at];   /* (nothing before the next with something) */
			}
			cell_out(b, z, slot, r, c, q, n - c, under ? NULL : m, under);   /* (what's under a joined cell isn't seen, but it's there) */
			c = n;
		}
		if (stop < nc - 1)
			zip_printf(z, "<table:table-cell table:number-columns-repeated=\"%d\"/>", nc - 1 - stop);
		zip_put(z, "</table:table-row>"), r = e - 1;
		if (p->r0 >= 0 && r == p->r1)
			zip_put(z, "</table:table-header-rows>");
	}
	free(o.has), free(o.order), free(o.in), free(o.who);
	last = last < 0 ? 0 : last;
	if (t->defh && last + 1 < ROWS) {   /* (the rest of its rows, as high as they are) */
		int i = 0;
		while (i < nrows && rows[i] != -t->defh)
			i++;
		zip_printf(z, "<table:table-row table:style-name=\"ro%d\" table:number-rows-repeated=\"%d\"><table:table-cell table:number-columns-repeated=\"%d\"/></table:table-row>", i, ROWS - 1 - last, nc);
	}
	names_out(b, z, slot), conds_out_ods(b, z, slot, looks);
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

static void manifest(const Book *b, ZipOut *z, const Pics *pics)
{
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
	for (int i = 0; i < pics->n; i++)
		zip_printf(z, "<manifest:file-entry manifest:full-path=\"Pictures/image%d.%s\" manifest:media-type=\"%s\"/>", i + 1, pics->v[i]->kind, pic_type(pics->v[i]));
	zip_put(z, "</manifest:manifest>");
}

static void styles_out(const Book *b, ZipOut *z)
{
	int conds = 0;
	for (int i = 0; i < b->ntab; i++)
		conds |= b->tab[b->order[i]]->ncond;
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
}

/* the widths and the heights the sheets have, each once: a style's number is its place among them */
typedef struct { int *cols, *rows, nc, nr; } Sizes;
static Sizes sizes_of(const Book *b)
{
	Sizes u = {0};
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
	u.nc = distinct(cols, nc), u.nr = distinct(rows, nr), u.cols = cols, u.rows = rows;
	return u;
}

static void size_styles(ZipOut *z, const Sizes *u)
{
	for (int i = 0; i < u->nc; i++)
		zip_printf(z, "<style:style style:name=\"co%d\" style:family=\"table-column\"><style:table-column-properties style:column-width=\"%.4fin\"/></style:style>", i, (u->cols[i] ? u->cols[i] : USUAL_W) / 96.0);
	for (int i = 0; i < u->nr; i++)
		if (u->rows[i] < 0)
			zip_printf(z, "<style:style style:name=\"ro%d\" style:family=\"table-row\"><style:table-row-properties style:row-height=\"%.4fin\" style:use-optimal-row-height=\"true\"/></style:style>", i, -u->rows[i] / 96.0);
		else if (u->rows[i])
			zip_printf(z, "<style:style style:name=\"ro%d\" style:family=\"table-row\"><style:table-row-properties style:row-height=\"%.4fin\" style:use-optimal-row-height=\"false\"/></style:style>", i, u->rows[i] / 96.0);
		else
			zip_printf(z, "<style:style style:name=\"ro%d\" style:family=\"table-row\"><style:table-row-properties style:use-optimal-row-height=\"true\"/></style:style>", i);
}

static void sheet_styles(const Book *b, ZipOut *z)
{
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		zip_printf(z, "<style:style style:name=\"ta%d\" style:family=\"table\" style:master-page-name=\"Page%d\"><style:table-properties table:display=\"%s\"", i, i + 1, t->hidden ? "false" : "true");
		if (t->color)
			zip_printf(z, " tableooo:tab-color=\"#%06x\"", t->color & 0xffffff);
		zip_put(z, "/></style:style>");
	}
}

void border_ods(ZipOut *z, const Style *s, int i)
{
	static const char *const side[] = {"left", "top", "right", "bottom"};
	static const struct { const char *w, *k; } line[] = {{"", ""}, {"0.74pt", "solid"}, {"1.76pt", "solid"}, {"3pt", "solid"}, {"0.74pt", "dashed"}, {"0.74pt", "dotted"}, {"2.25pt", "double"}};
	zip_printf(z, " fo:border-%s=\"%s %s #%06x\"", side[i], line[s->border[i]].w, line[s->border[i]].k, s->bcolor[i]);
}

static void cell_styles(const Book *b, ZipOut *z)
{
	for (int i = 1; i < b->nstyle; i++) {
		static const char *const v[] = {"bottom", "middle", "top"}, *const h[] = {"", "start", "center", "end", "justify"};
		const Style *s = &b->style[i];
		zip_printf(z, "<style:style style:name=\"ce%d\" style:family=\"table-cell\" style:parent-style-name=\"Default\"", i);
		if (s->fmt)
			zip_printf(z, " style:data-style-name=\"N%d\"", s->fmt);
		zip_printf(z, "><style:table-cell-properties style:vertical-align=\"%s\"%s%s", v[s->v], s->flags & S_WRAP ? " fo:wrap-option=\"wrap\"" : "", s->h ? " style:text-align-source=\"fix\"" : "");
		if (s->flags & S_FILL)
			zip_printf(z, " fo:background-color=\"#%06x\"", s->fill);
		for (int k = 0; k < 4; k++)
			if (s->border[k])
				border_ods(z, s, k);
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
}

static void picture_styles(const Book *b, ZipOut *z)
{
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
}

/* filters; and tables, by their names */
static void database_ranges(const Book *b, ZipOut *z)
{
	int some = 0;
	for (int i = 0; i < b->ntab; i++) {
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
	zip_put(z, some ? "</table:database-ranges>" : "");
}

static void sheets_out(Book *b, ZipOut *z, const Pics *pics, const Sizes *u)
{
	for (int i = 0, first = 1, looks = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		write_tab(b, z, pics, b->order[i], i, u->cols, u->nc, u->rows, u->nr, first, looks);
		first += charts_in(t);
		for (int k = 0; k < t->ncond; k++)
			looks += t->cond[k].has != 0;
	}
}

/* the document itself. 0: there was no memory for it */
static int content_out(Book *b, ZipOut *z, const Pics *pics)
{
	zip_begin(z, "content.xml", 1);
	zip_printf(z, "%s<office:document-content " NS " xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><office:automatic-styles>", decl);
	Sizes u = sizes_of(b);
	size_styles(z, &u), sheet_styles(b, z);
	for (int i = 1; i < b->nfmt; i++)
		number_format(z, b->fmt[i], i);
	cell_styles(b, z), picture_styles(b, z);
	zip_put(z, "</office:automatic-styles><office:body><office:spreadsheet>");
	zip_printf(z, "<table:calculation-settings table:case-sensitive=\"false\" table:use-regular-expressions=\"false\" table:use-wildcards=\"true\">%s</table:calculation-settings>",
	           b->date1904 != 0 ? "<table:null-date table:date-value=\"1904-01-01\"/>" : "");   /* (* and ? in what's looked for, as Excel has them) */
	int ok = u.cols && u.rows;
	if (ok)
		sheets_out(b, z, pics, &u);
	names_out(b, z, -1), database_ranges(b, z);
	zip_put(z, "</office:spreadsheet></office:body></office:document-content>");
	free(u.cols), free(u.rows);
	return ok;
}

/* the charts, each a document of its own, and the pictures */
static void objects_out(const Book *b, ZipOut *z, const Pics *pics)
{
	for (int i = 0, n = 0; i < b->ntab; i++)
		for (int k = 0; k < b->tab[b->order[i]]->nchart; k++) {
			char name[40];
			if (b->tab[b->order[i]]->chart[k].pic)
				continue;
			snprintf(name, sizeof name, "Object %d/content.xml", ++n);
			zip_begin(z, name, 1);
			chart_out_ods(b, z, &b->tab[b->order[i]]->chart[k], NS);
		}
	for (int i = 0; i < pics->n; i++) {
		char name[64];
		snprintf(name, sizeof name, "Pictures/image%d.%s", i + 1, pics->v[i]->kind);
		zip_begin(z, name, strcmp(pics->v[i]->kind, "png") && strcmp(pics->v[i]->kind, "jpeg"));
		zip_write(z, pics->v[i]->data, pics->v[i]->n);
	}
}

static void settings_out(const Book *b, ZipOut *z)
{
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
}

int ods_save(Book *b, const char *path)
{
	ZipOut *z = zip_make(path);
	if (!z)
		return -1;
	zip_begin(z, "mimetype", 0);
	zip_put(z, "application/vnd.oasis.opendocument.spreadsheet");
	Pics pics = pics_of(b);
	manifest(b, z, &pics), styles_out(b, z);
	int ok = content_out(b, z, &pics);
	objects_out(b, z, &pics);
	free(pics.v);
	settings_out(b, z);
	return zip_make_end(z) != 0 || !ok ? -1 : 0;
}
