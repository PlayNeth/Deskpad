/* Word's files (.docx), read and written by us. What a style says is kept as a list of what it sets, so one made from
 * another is the other's list and then its own; the document has the result. */
#include "files.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the parts of a table that its style can give looks of their own: each over those before it */
enum { P_ALL, P_VBAND1, P_VBAND2, P_BAND1, P_BAND2, P_LAST_COL, P_FIRST_COL, P_LAST_ROW, P_FIRST_ROW, PARTS };
typedef struct { Ops ops; uint32_t fill; } Part;   /* (P_ALL's ops are the style's) */
typedef struct { char id[64], name[64], base[64]; int kind; Ops ops; Part part[PARTS]; int bands[2]; int line; uint32_t color; int mine; } WStyle;   /* (kind: p, c, t; bands: how many rows, columns in one; mine: the document's, -1) */
typedef struct { char id[32], to[600]; int out; } Rel;
typedef struct { ListLevel lv[9]; int nlv, id; char style[9][64]; } Abstract;
typedef struct { int id, abs, from[9], list; } Num;
typedef struct {
	Zip z;
	Doc *d;
	WStyle *st; int nst;
	Rel *rel; int nrel;
	Abstract *ab; int nab;
	Num *num; int nnum;
	Ops defaults;
	Look base;                       /* (what they come to) */
	char major[48], minor[48];
	uint32_t theme[12];
	char head[2][64], other[4][64];  /* (the header's and footer's relation; the first page's, and the even ones') */
	int evens;
} In;

static uint32_t hex(const char *s, uint32_t none) { return s && strlen(s) == 6 && isxdigit((unsigned char)*s) ? (uint32_t)strtoul(s, NULL, 16) : none; }

static uint32_t named(const char *s)   /* (Word's highlighters) */
{
	static const struct { const char *n; uint32_t c; } k[] = {{"yellow", 0xffff00}, {"green", 0x00ff00}, {"cyan", 0x00ffff}, {"magenta", 0xff00ff}, {"blue", 0x0000ff}, {"red", 0xff0000}, {"darkBlue", 0x000080}, {"darkCyan", 0x008080},
		{"darkGreen", 0x008000}, {"darkMagenta", 0x800080}, {"darkRed", 0x800000}, {"darkYellow", 0x808000}, {"darkGray", 0x808080}, {"lightGray", 0xc0c0c0}, {"black", 0}, {"white", 0xffffff}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (!strcmp(s, k[i].n))
			return k[i].c;
	return AUTO_COLOR;
}

static int on(const Xml *x)   /* (<w:b/>, <w:b w:val="0"/>) */
{
	const char *v = xml_at(x, "val");
	return !v || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "off") && strcmp(v, "none"));
}

static int32_t num_at(const Xml *x, const char *k, int32_t none)
{
	const char *v = xml_at(x, k);
	return v && (isdigit((unsigned char)*v) || *v == '-') ? (int32_t)strtod(v, NULL) : none;
}

/* one of a run's or a paragraph's settings, as what it does */
static void setting(In *in, const Xml *x, const char *n, Ops *o)
{
	const char *v = xml_at(x, "val"), *a;
	if (!strcmp(n, "rFonts")) {
		if ((a = xml_at(x, "asciiTheme")) || (a = xml_at(x, "hAnsiTheme")))
			a = !strncmp(a, "major", 5) ? in->major : in->minor;
		else if (!(a = xml_at(x, "ascii")))
			a = xml_at(x, "hAnsi");
		if (a && *a)
			op_add(o, O_FONT, 0, 0, a);
	} else if (!strcmp(n, "sz") && v)
		op_add(o, O_SIZE, atoi(v), 0, NULL);
	else if (!strcmp(n, "b"))
		op_add(o, O_FLAG, L_BOLD, on(x), NULL);
	else if (!strcmp(n, "i"))
		op_add(o, O_FLAG, L_ITALIC, on(x), NULL);
	else if (!strcmp(n, "u"))
		op_add(o, O_FLAG, L_UNDER, v && on(x), NULL);
	else if (!strcmp(n, "strike") || !strcmp(n, "dstrike"))
		op_add(o, O_FLAG, L_STRIKE, on(x), NULL);
	else if (!strcmp(n, "caps"))
		op_add(o, O_FLAG, L_CAPS, on(x), NULL);
	else if (!strcmp(n, "smallCaps"))
		op_add(o, O_FLAG, L_SMALL, on(x), NULL);
	else if (!strcmp(n, "vanish"))
		op_add(o, O_HIDE, on(x), 0, NULL);
	else if (!strcmp(n, "color") && v)
		op_add(o, O_COLOR, (int32_t)hex(v, AUTO_COLOR), 0, NULL);
	else if (!strcmp(n, "highlight") && v)
		op_add(o, O_BACK, (int32_t)named(v), 0, NULL);
	else if (!strcmp(n, "vertAlign") && v)
		op_add(o, O_VERT, !strcmp(v, "superscript") ? L_SUP : !strcmp(v, "subscript") ? L_SUB : 0, 0, NULL);
	else if (!strcmp(n, "ind")) {
		int32_t k;
		if ((k = num_at(x, "left", INT32_MIN)) != INT32_MIN || (k = num_at(x, "start", INT32_MIN)) != INT32_MIN)
			op_add(o, O_LEFT, k, 0, NULL);
		if ((k = num_at(x, "right", INT32_MIN)) != INT32_MIN || (k = num_at(x, "end", INT32_MIN)) != INT32_MIN)
			op_add(o, O_RIGHT, k, 0, NULL);
		if ((k = num_at(x, "hanging", INT32_MIN)) != INT32_MIN)
			op_add(o, O_FIRST, -k, 0, NULL);
		else if ((k = num_at(x, "firstLine", INT32_MIN)) != INT32_MIN)
			op_add(o, O_FIRST, k, 0, NULL);
	} else if (!strcmp(n, "spacing") && !v) {
		int32_t k;
		if ((k = num_at(x, "before", -1)) >= 0)
			op_add(o, O_BEFORE, k, 0, NULL);
		if ((k = num_at(x, "after", -1)) >= 0)
			op_add(o, O_AFTER, k, 0, NULL);
		if ((k = num_at(x, "line", 0)) > 0) {
			a = xml_at(x, "lineRule");
			op_add(o, O_LINE, k, a && !strcmp(a, "exact") ? SP_EXACT : a && !strcmp(a, "atLeast") ? SP_LEAST : SP_TIMES, NULL);
		}
	} else if (!strcmp(n, "jc") && v)
		op_add(o, O_ALIGN, !strcmp(v, "center") ? A_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? A_END : !strcmp(v, "both") || !strcmp(v, "distribute") ? A_JUSTIFY : A_START, !strcmp(v, "right") || !strcmp(v, "left"), NULL);
	else if (!strcmp(n, "bidi"))
		op_add(o, O_RTL, on(x), 0, NULL);
	else if (!strcmp(n, "keepNext"))
		op_add(o, O_KEEP, on(x), 0, NULL);
	else if (!strcmp(n, "keepLines"))
		op_add(o, O_WHOLE, on(x), 0, NULL);
	else if (!strcmp(n, "pageBreakBefore"))
		op_add(o, O_BREAKS, on(x), 0, NULL);
	else if (!strcmp(n, "contextualSpacing"))
		op_add(o, O_TIGHT, on(x), 0, NULL);
	else if (!strcmp(n, "numId") && v)
		{
		int list = 0;
		for (int q = 0; q < in->nnum; q++)
			if (in->num[q].id == atoi(v))
				list = in->num[q].list;
		op_add(o, O_NUM, list, 0, NULL);
	}
	else if (!strcmp(n, "ilvl") && v)
		op_add(o, O_LEVEL, atoi(v), 0, NULL);
	else if (!strcmp(n, "outlineLvl") && v)
		op_add(o, O_OUTLINE, atoi(v) < 9 ? atoi(v) + 1 : 0, 0, NULL);
	else if (!strcmp(n, "tab") && v && xml_at(x, "pos"))
		op_add(o, O_TAB, num_at(x, "pos", 0), !strcmp(v, "clear") ? 256 : (!strcmp(v, "center") ? TAB_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? TAB_RIGHT : !strcmp(v, "decimal") ? TAB_DECIMAL : TAB_LEFT) |
		       ((a = xml_at(x, "leader")) && strcmp(a, "none") ? 16 : 0), NULL);
}

static WStyle *style_by(In *in, const char *id, int kind)
{
	for (int i = 0; id && i < in->nst; i++)
		if (in->st[i].kind == kind && !strcmp(in->st[i].id, id))
			return &in->st[i];
	return NULL;
}

static void style_on(In *in, const WStyle *s, Look *l, Set *set, int deep)
{
	if (!s || deep > 24)
		return;
	if (*s->base)
		style_on(in, style_by(in, s->base, s->kind), l, set, deep + 1);
	/* a list the style's in: its indents first, those the style gives over them */
	for (int i = 0; set && i < s->ops.n; i++)
		if (s->ops.o[i].op == O_NUM || s->ops.o[i].op == O_LEVEL) {
			Ops one = {&s->ops.o[i], 1, 1};
			ops_on(&one, NULL, set, NULL);
			if (set->list) {
				const ListLevel *v = &in->d->list[set->list - 1].lv[set->level];
				set->left = v->left, set->first = -v->hang;
			}
		}
	ops_on(&s->ops, l, set, NULL);
}

/* what a table's style gives some of its parts (which: 1 << P_...), over what it gives all of it */
static void parts_on(In *in, const WStyle *s, unsigned which, Look *l, Set *set)
{
	const WStyle *up[24];
	int n = 0;
	for (; s && n < 24; s = *s->base ? style_by(in, s->base, 't') : NULL)
		up[n++] = s;
	for (int k = P_ALL + 1; k < PARTS; k++)
		for (int i = n - 1; which >> k & 1 && i >= 0; i--)
			ops_on(&up[i]->part[k].ops, l, set, NULL);
}

static uint32_t parts_fill(In *in, const WStyle *s, unsigned which)
{
	for (int k = PARTS - 1; k >= 0; k--) {
		int deep = 0;
		for (const WStyle *w = which >> k & 1 ? s : NULL; w && deep++ < 24; w = *w->base ? style_by(in, w->base, 't') : NULL)
			if (w->part[k].fill != AUTO_COLOR)
				return w->part[k].fill;
	}
	return AUTO_COLOR;
}

/* ---------- the parts beside the text ---------- */

static void rels_in(In *in, const char *name)
{
	XmlPart f;
	Xml x;
	int k;
	in->nrel = 0;
	if (!part_open(&in->z, name, &f, &x))
		return;
	while ((k = xml_next(&x)) > 0)
		if (k == XML_START && !strcmp(xml_local(x.name), "Relationship") && xml_at(&x, "Id") && xml_at(&x, "Target")) {
			const char *g = xml_at(&x, "Target"), *m = xml_at(&x, "TargetMode");
			if (!(in->rel = realloc(in->rel, (size_t)(in->nrel + 1) * sizeof *in->rel)))
				abort();
			Rel *r = &in->rel[in->nrel++];
			r->out = m && !strcmp(m, "External");
			snprintf(r->id, sizeof r->id, "%s", xml_at(&x, "Id"));
			snprintf(r->to, sizeof r->to, "%s%s", r->out || *g == '/' ? "" : "word/", *g == '/' && !r->out ? g + 1 : g);
		}
	part_shut(in->d, &f, &x, k);
}

static const Rel *rel_by(const In *in, const char *id)
{
	for (int i = 0; id && i < in->nrel; i++)
		if (!strcmp(in->rel[i].id, id))
			return &in->rel[i];
	return NULL;
}

static void theme_in(In *in)
{
	XmlPart f;
	Xml x;
	int k, which = 0;
	snprintf(in->minor, sizeof in->minor, "Calibri"), snprintf(in->major, sizeof in->major, "Calibri Light");
	if (!part_open(&in->z, "word/theme/theme1.xml", &f, &x))
		return;
	while ((k = xml_next(&x)) > 0) {
		const char *n = k == XML_TEXT ? "" : xml_local(x.name), *t;
		if (!strcmp(n, "majorFont"))
			which = k == XML_START ? 1 : 0;
		else if (!strcmp(n, "minorFont"))
			which = k == XML_START ? 2 : 0;
		else if (which && k == XML_START && !strcmp(n, "latin") && (t = xml_at(&x, "typeface")) && *t)
			snprintf(which == 1 ? in->major : in->minor, sizeof in->major, "%s", t);
	}
	part_shut(in->d, &f, &x, k);
}

static uint32_t shade(const Xml *x)
{
	const char *f = xml_at(x, "fill");
	return f && strcmp(f, "auto") ? hex(f, AUTO_COLOR) : AUTO_COLOR;
}

static int border(const Xml *x, uint32_t *c)   /* (its width, eighths of a point; 0: none) */
{
	const char *v = xml_at(x, "val");
	if (!v || !strcmp(v, "nil") || !strcmp(v, "none"))
		return 0;
	*c = hex(xml_at(x, "color"), 0);
	int w = num_at(x, "sz", 4);
	return w < 1 ? 4 : w > 48 ? 48 : w;
}

static void styles_in(In *in)
{
	XmlPart f;
	Xml x;
	int k, defaults = 0, part = 0, bord = 0, letters = 0, box = 0;   /* (part: which of a table's; PARTS: one we haven't; bord: within its borders; box: within what it, a row or a cell is like) */
	WStyle *s = NULL;
	if (!part_open(&in->z, "word/styles.xml", &f, &x))
		return;
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *n = xml_local(x.name), *v;
		if (!strcmp(n, "docDefaults"))
			defaults = k == XML_START;
		else if (!strcmp(n, "style")) {
			s = NULL;
			const char *t = k == XML_START ? xml_at(&x, "type") : NULL;
			if (t && xml_at(&x, "styleId")) {
				if (!(in->st = realloc(in->st, (size_t)(in->nst + 1) * sizeof *in->st)))
					abort();
				s = &in->st[in->nst++];
				memset(s, 0, sizeof *s);
				s->kind = *t == 'p' ? 'p' : *t == 'c' ? 'c' : *t == 't' ? 't' : 'n', s->mine = -1;
				for (int i = 0; i < PARTS; i++)
					s->part[i].fill = AUTO_COLOR;
				snprintf(s->id, sizeof s->id, "%s", xml_at(&x, "styleId"));
			}
		} else if (!strcmp(n, "tblStylePr")) {
			static const char *const names[PARTS] = {"", "band1Vert", "band2Vert", "band1Horz", "band2Horz", "lastCol", "firstCol", "lastRow", "firstRow"};
			v = k == XML_START ? xml_at(&x, "type") : NULL, part = k == XML_START ? PARTS : P_ALL;
			for (int i = 1; v && i < PARTS; i++)
				part = strcmp(names[i], v) ? part : i;
		} else if (!strcmp(n, "tblPr") || !strcmp(n, "trPr") || !strcmp(n, "tcPr"))
			box = k == XML_START;
		else if (!strcmp(n, "tblBorders") || !strcmp(n, "tcBorders") || !strcmp(n, "pBdr"))
			bord = k == XML_START ? *n == 'p' ? 2 : 1 : 0;
		else if (!strcmp(n, "rPr"))
			letters = k == XML_START;
		else if (k == XML_START && s && !strcmp(n, "name") && (v = xml_at(&x, "val")))
			snprintf(s->name, sizeof s->name, "%s", v);
		else if (k == XML_START && s && !strcmp(n, "basedOn") && (v = xml_at(&x, "val")))
			snprintf(s->base, sizeof s->base, "%s", v);
		else if (k == XML_START && s && bord == 1 && s->kind == 't') {
			uint32_t c = 0;
			int w = border(&x, &c);
			if (w && !part && (!s->line || !strcmp(n, "insideH")))
				s->line = w, s->color = c;
		} else if (k == XML_START && s && bord == 2) {
			uint32_t c;
			if (!strcmp(n, "bottom") && border(&x, &c))
				op_add(&s->ops, O_UNDERLINE, (int32_t)c, 0, NULL);
		} else if (k == XML_START && s && !strcmp(n, "shd")) {
			if (box && part < PARTS)
				s->part[part].fill = shade(&x);
			else if (!box && part < PARTS)
				op_add(part ? &s->part[part].ops : &s->ops, letters ? O_BACK : O_FILL, (int32_t)shade(&x), 0, NULL);
		} else if (k == XML_START && s && box && (!strcmp(n, "tblStyleRowBandSize") || !strcmp(n, "tblStyleColBandSize")))
			s->bands[n[8] == 'C'] = num_at(&x, "val", 0);
		else if (k == XML_START && (s || defaults) && !box && part < PARTS)
			setting(in, &x, n, defaults ? &in->defaults : part ? &s->part[part].ops : &s->ops);
	}
	part_shut(in->d, &f, &x, k);
}

static int symbol_of(uint32_t c)   /* (the bullets that Word takes from Symbol and Wingdings) */
{
	switch (c & 0xff) {
	case 0xb7: return 0x2022;
	case 0xa7: return 0x25aa;
	case 0xa8: return 0x25a1;
	case 0xd8: return 0x27a2;
	case 0xfc: return 0x2713;
	case 0x76: return 0x2756;
	case 0xe0: return 0x2192;
	default: return 0x2022;
	}
}

static void numbering_in(In *in)
{
	XmlPart f;
	Xml x;
	int k, over = -1;
	Abstract *a = NULL;
	Num *m = NULL;
	ListLevel *v = NULL;
	if (!part_open(&in->z, "word/numbering.xml", &f, &x))
		return;
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *n = xml_local(x.name), *t = xml_at(&x, "val");
		if (k == XML_END) {
			if (!strcmp(n, "abstractNum"))
				a = NULL;
			else if (!strcmp(n, "num"))
				m = NULL;
			else if (!strcmp(n, "lvl"))
				v = NULL;
			continue;
		}
		if (!strcmp(n, "abstractNum")) {
			if (!(in->ab = realloc(in->ab, (size_t)(in->nab + 1) * sizeof *in->ab)))
				abort();
			a = &in->ab[in->nab++];
			memset(a, 0, sizeof *a);
			a->id = num_at(&x, "abstractNumId", -1);
			for (int i = 0; i < 9; i++)
				a->lv[i] = (ListLevel){N_NOTHING, "", 720 * (i + 1), 360, 1};
		} else if (!strcmp(n, "num")) {
			if (!(in->num = realloc(in->num, (size_t)(in->nnum + 1) * sizeof *in->num)))
				abort();
			m = &in->num[in->nnum++];
			*m = (Num){.id = num_at(&x, "numId", -1), .abs = -1};
			for (int i = 0; i < 9; i++)
				m->from[i] = -1;
		} else if (!strcmp(n, "abstractNumId") && m)
			m->abs = t ? atoi(t) : -1;
		else if (!strcmp(n, "lvlOverride"))
			over = num_at(&x, "ilvl", 0);
		else if (!strcmp(n, "startOverride") && m && over >= 0 && over < 9)
			m->from[over] = t ? atoi(t) : 1;
		else if (!strcmp(n, "lvl") && a) {
			int i = num_at(&x, "ilvl", 0);
			v = i >= 0 && i < 9 ? &a->lv[i] : NULL;
		} else if (v && !strcmp(n, "start"))
			v->from = t ? atoi(t) : 1;
		else if (v && !strcmp(n, "numFmt") && t)
			v->kind = !strcmp(t, "bullet") ? N_BULLET : !strcmp(t, "lowerLetter") ? N_LOWER : !strcmp(t, "upperLetter") ? N_UPPER : !strcmp(t, "lowerRoman") ? N_ROMAN : !strcmp(t, "upperRoman") ? N_BIG_ROMAN : !strcmp(t, "none") ? N_NOTHING : N_DECIMAL;
		else if (v && !strcmp(n, "lvlText") && t) {
			int len;
			uint32_t c = utf8_get(t, (int)strlen(t), &len);
			if (v->kind == N_BULLET && (c >= 0xf000 && c <= 0xf0ff))
				v->text[utf8_put((uint32_t)symbol_of(c), v->text)] = 0;
			else if (v->kind == N_BULLET && !strcmp(t, "o"))
				snprintf(v->text, sizeof v->text, "\xe2\x97\xa6");
			else
				snprintf(v->text, sizeof v->text, "%s", t);
		} else if (v && !strcmp(n, "ind")) {
			v->left = num_at(&x, "left", num_at(&x, "start", v->left));
			v->hang = num_at(&x, "hanging", -num_at(&x, "firstLine", 0));
		}
	}
	part_shut(in->d, &f, &x, k);
	for (int i = 0; i < in->nnum; i++)
		for (int q = 0; q < in->nab; q++)
			if (in->ab[q].id == in->num[i].abs) {
				List l;
				memcpy(l.lv, in->ab[q].lv, sizeof l.lv);
				for (int e = 0; e < 9; e++)
					if (in->num[i].from[e] >= 0)
						l.lv[e].from = in->num[i].from[e];
				in->num[i].list = doc_list(in->d, &l);
			}
	/* (two that are the same list, going on from each other, are one to Word: the same abstract, not begun again) */
	for (int i = 0; i < in->nnum; i++)
		for (int q = 0; q < i; q++)
			if (in->num[q].abs == in->num[i].abs && in->num[i].from[0] < 0) {
				in->num[i].list = in->num[q].list;
				break;
			}
}

/* the document's own styles, from the file's */
static void styles_mine(In *in)
{
	static const struct { const char *name; int mine; } same[] = {{"normal", ST_NORMAL}, {"title", ST_TITLE}, {"subtitle", ST_SUBTITLE}, {"heading 1", ST_H1}, {"heading 2", ST_H2}, {"heading 3", ST_H3}, {"heading 4", ST_H4}, {"quote", ST_QUOTE}};
	Doc *d = in->d;
	Look l = {.size = 20, .color = AUTO_COLOR, .back = AUTO_COLOR};
	Set s = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	look_font(&l, "Times New Roman");
	ops_on(&in->defaults, &l, &s, NULL);
	in->base = l;
	Look nl = l;
	Set ns = s;
	for (int i = 0; i < in->nst; i++)
		if (in->st[i].kind == 'p' && !strcasecmp(in->st[i].name, "normal"))
			style_on(in, &in->st[i], &nl, &ns, 0);
	doc_styles(d, nl.font);
	d->style[ST_NORMAL].look = nl, d->style[ST_NORMAL].set = ns;
	for (int i = 0; i < in->nst; i++) {
		WStyle *w = &in->st[i];
		int m = -1;
		if (w->kind != 'p')
			continue;
		for (size_t q = 0; q < sizeof same / sizeof *same; q++)
			if (!strcasecmp(w->name, same[q].name))
				m = same[q].mine;
		if (m < 0) {
			if (d->nstyle >= 400)
				continue;
			(void)doc_style(d, *w->name ? w->name : w->id, w->id);
			m = d->nstyle - 1;
		}
		Style *t = &d->style[m];
		snprintf(t->id, sizeof t->id, "%s", w->id);
		t->look = l, t->set = s, t->outline = 0;
		style_on(in, w, &t->look, &t->set, 0);
		int deep = 0;
		for (const WStyle *b = w; b && !t->outline && deep++ < 24; b = *b->base ? style_by(in, b->base, 'p') : NULL)
			for (int q = 0; q < b->ops.n; q++)
				if (b->ops.o[q].op == O_OUTLINE)
					t->outline = b->ops.o[q].v;
		t->set.style = (uint16_t)m;
		w->mine = m;
	}
}

/* ---------- the text ---------- */

typedef struct { int kind, keep; char what[300]; } Fld;   /* (kind: 0 its instructions are being read, 1 its result; keep: the result's shown) */

/* what the letters are like where we are; tab: the table's style, which: the parts of it (what the paragraph's own style says is over
   both) */
static void look_now(In *in, const char *pstyle, const char *rstyle, const WStyle *tab, unsigned which, const WStyle *normal, const Ops *direct, Look *l, int *hide)
{
	const WStyle *w = style_by(in, pstyle, 'p');
	if (tab) {
		*l = in->base;
		style_on(in, tab, l, NULL, 0), parts_on(in, tab, which, l, NULL), style_on(in, w ? w : normal, l, NULL, 0);
	} else
		*l = in->d->style[w && w->mine >= 0 ? w->mine : ST_NORMAL].look;
	if (rstyle)
		style_on(in, style_by(in, rstyle, 'c'), l, NULL, 0);
	*hide = 0;
	ops_on(direct, l, NULL, hide);
}

/* a table being read, as its style sees it: what it goes by (w:tblLook), and how many rows it has (0: not known) */
typedef struct { const WStyle *style; int look, rows, bands[2]; } Styled;
enum { BY_FIRST_ROW = 0x20, BY_LAST_ROW = 0x40, BY_FIRST_COL = 0x80, BY_LAST_COL = 0x100, NO_BANDS = 0x200, NO_VBANDS = 0x400 };

static unsigned parts_at(const Styled *s, const TableIn *t, int across)
{
	int first = (s->look & BY_FIRST_ROW) != 0, side = (s->look & BY_FIRST_COL) != 0;
	int top = first && t->r <= 0, foot = s->look & BY_LAST_ROW && s->rows > 1 && t->r == s->rows - 1, left = side && !t->c, right = s->look & BY_LAST_COL && t->nwidth > 1 && t->c + across >= t->nwidth;
	unsigned which = 1u << P_ALL | (unsigned)top << P_FIRST_ROW | (unsigned)foot << P_LAST_ROW | (unsigned)left << P_FIRST_COL | (unsigned)right << P_LAST_COL;
	if (!(s->look & NO_BANDS) && !top && !foot && t->r >= first)
		which |= 1u << ((t->r - first) / s->bands[0] % 2 ? P_BAND2 : P_BAND1);
	if (!(s->look & NO_VBANDS) && !left && !right)
		which |= 1u << ((t->c - side) / s->bands[1] % 2 ? P_VBAND2 : P_VBAND1);
	return which;
}

/* what's in the text but isn't read: what stands in for something else, what's gone, what it was before */
static int left_out(const char *n)
{
	static const char *const names[] = {"Fallback", "txbxContent", "del", "moveFrom", "pPrChange", "rPrChange", "tblPrChange", "tcPrChange", "sectPrChange", "tblPrEx"};
	for (size_t i = 0; i < sizeof names / sizeof *names; i++)
		if (!strcmp(n, names[i]))
			return 1;
	return 0;
}

/* how many rows each of a part's tables has (a last row's looks are its own from its beginning): made when one asks */
static int *rows_in(In *in, const char *name, int *n)
{
	XmlPart f;
	Xml x;
	int k, skip = 0, deep = 0, *rows = NULL;
	*n = 0;
	if (!part_open(&in->z, name, &f, &x))
		return NULL;
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *t = xml_local(x.name);
		int go = k == XML_START;
		if (skip || (go && left_out(t)))
			skip += go ? 1 : -1;
		else if (!strcmp(t, "tbl")) {
			if (go && !deep++) {
				if (!(rows = realloc(rows, (size_t)(*n + 1) * sizeof *rows)))
					abort();
				rows[(*n)++] = 0;
			} else if (!go && deep)
				deep--;
		} else if (go && deep == 1 && !strcmp(t, "tr"))
			rows[*n - 1]++;
	}
	part_shut(in->d, &f, &x, k);
	return rows;
}

static int picture(In *in, const char *id, double cx, double cy, Look *l)
{
	const Rel *r = rel_by(in, id);
	size_t n;
	const char *kind;
	int w, h, ok = 0;
	void *data = r && !r->out ? zip_whole(&in->z, r->to, &n) : NULL;
	if (data && pic_kind(data, n, &kind, &w, &h)) {
		int p = doc_pic(in->d, data, n, kind, w, h);
		if (p) {
			l->pic = (uint16_t)p, ok = 1;
			l->pw = cx > 0 ? (int32_t)(cx / 635) : w * 15, l->ph = cy > 0 ? (int32_t)(cy / 635) : h * 15;
			l->pw = l->pw > 31000 ? 31000 : l->pw < 20 ? 20 : l->pw, l->ph = l->ph > 31000 ? 31000 : l->ph < 20 ? 20 : l->ph;
		}
	}
	free(data);
	return ok;
}

static int field_kind(const char *w)
{
	while (*w == ' ')
		w++;
	static const struct { const char *n; int k; } f[] = {{"PAGE", FIELD_PAGE}, {"NUMPAGES", FIELD_PAGES}, {"DATE", FIELD_DATE}, {"TIME", FIELD_TIME}, {"FILENAME", FIELD_FILE}, {"TITLE", FIELD_TITLE}};
	for (size_t i = 0; i < sizeof f / sizeof *f; i++) {
		size_t n = strlen(f[i].n);
		if (!strncasecmp(w, f[i].n, n) && !isalpha((unsigned char)w[n]))
			return f[i].k;
	}
	return 0;
}

static void text_in(In *in, const char *name, int text)
{
	XmlPart f;
	Xml x;
	Doc *d = in->d;
	Text *b = &d->text[text];
	Ops pp = {0}, rp = {0}, mark = {0};
	char pstyle[64] = "", rstyle[64] = "", field_link[600] = "";
	int k, skip = 0, inp = 0, inr = 0, ppr = 0, rpr = 0, t = 0, instr = 0, nested = 0, hide = 0, breaks = 0, bord = 0, sect = 0, tabs = 0, tcell = 0, tcb = 0, shaded = 0, ntab = 0, nrows = -1, *rows = NULL;   /* (nrows -1: not counted yet) */
	uint32_t link = 0;
	Fld fld[8];
	int nfld = 0;
	TableIn *tab = NULL;
	const WStyle *normal = NULL;
	Styled ts = {0};
	CellLook cell = {1, 1, 0, 0, AUTO_COLOR};
	double cx = 0, cy = 0;
	Look now = {0};
	Para *p = NULL;
	if (!part_open(&in->z, name, &f, &x))
		return;
	text_clear(b);
	for (int i = 0; i < in->nst; i++)
		normal = in->st[i].kind == 'p' && !strcasecmp(in->st[i].name, "normal") ? &in->st[i] : normal;
#define SKIPPED (nfld > 0 && !(fld[nfld - 1].kind == 1 && fld[nfld - 1].keep))
#define LOOK() look_now(in, pstyle, *rstyle ? rstyle : NULL, tab && !nested ? ts.style : NULL, tab && ts.style ? parts_at(&ts, tab, cell.across) : 0, normal, &rp, &now, &hide), now.link = link ? link : *field_link ? doc_word(d, field_link) : 0
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT) {
			if (instr && nfld) {
				size_t at = strlen(fld[nfld - 1].what);
				snprintf(fld[nfld - 1].what + at, sizeof fld->what - at, "%.*s", (int)x.ntext, x.text);
			} else if (t && p && !hide && !SKIPPED && !skip) {
				LOOK();
				para_add(p, x.text, (int)x.ntext, doc_look(d, &now));
			}
			continue;
		}
		const char *n = xml_local(x.name), *v;
		int go = k == XML_START;
		if (skip) {
			skip += go ? 1 : -1;
			continue;
		}
		if (go && left_out(n)) {
			d->lost |= *n == 't' && n[1] == 'x' ? LOST_SHAPES : *n == 'F' ? 0 : LOST_CHANGES;
			skip = 1;
			continue;
		}
		if (!strcmp(n, "ins") && go && inp)
			d->lost |= LOST_CHANGES;
		if (!strcmp(n, "tbl")) {
			if (go && tab)
				nested++, d->lost |= LOST_TABLES;
			else if (go) {
				tab = tablein_new(b->n), ts = (Styled){.look = BY_FIRST_ROW, .bands = {1, 1}}, ntab++;
			} else if (nested)
				nested--;
			else if (tab) {
				tablein_end(d, b, tab, (int)((d->page.w - d->page.left - d->page.right) * 20));
				tab = NULL;
			}
		} else if (tab && !nested && !strcmp(n, "tblStyle") && go) {
			ts.style = style_by(in, xml_at(&x, "val"), 't');
			int deep = 0, line = 0, bands[2] = {0, 0};
			for (const WStyle *w = ts.style; w && deep++ < 24; w = *w->base ? style_by(in, w->base, 't') : NULL) {   /* (the nearest that says) */
				if (w->line && !line)
					line = tab->line = w->line, tab->color = w->color;
				for (int i = 0; i < 2; i++)
					if (!bands[i] && w->bands[i] > 0)
						bands[i] = ts.bands[i] = w->bands[i];
			}
		} else if (tab && !nested && go && !strcmp(n, "tblLook")) {
			static const char *const by[] = {"firstRow", "lastRow", "firstColumn", "lastColumn", "noHBand", "noVBand"};
			if ((v = xml_at(&x, "val")))
				ts.look = (int)strtoul(v, NULL, 16);
			for (int i = 0; i < 6; i++)
				if ((v = xml_at(&x, by[i])))
					ts.look = *v == '1' || *v == 't' || !strcmp(v, "on") ? ts.look | BY_FIRST_ROW << i : ts.look & ~(BY_FIRST_ROW << i);
			if (ts.style && ts.look & BY_LAST_ROW) {
				if (nrows < 0)
					rows = rows_in(in, name, &nrows);
				ts.rows = ntab <= nrows ? rows[ntab - 1] : 0;
			}
		} else if (tab && !nested && go && !strcmp(n, "gridCol")) {
			if (tab->nwidth < 63)
				tab->width[tab->nwidth++] = num_at(&x, "w", 0);
		} else if (tab && !nested && go && !strcmp(n, "tr")) {
			tab->r++, tab->c = 0, tcell = 0;
		} else if (tab && !nested && go && !strcmp(n, "gridBefore"))
			tab->c = num_at(&x, "val", 0) > 0 && num_at(&x, "val", 0) < 60 ? num_at(&x, "val", 0) : 0;
		else if (tab && !nested && go && !strcmp(n, "trHeight")) {
			if (tab->r < 2048)
				tab->height[tab->r] = num_at(&x, "val", 0);
		} else if (tab && !nested && go && !strcmp(n, "tblHeader"))
			tab->head |= tab->r == 0;
		else if (tab && !nested && !strcmp(n, "tc")) {
			if (go) {
				tab->r = tab->r < 0 ? 0 : tab->r;
				cell = (CellLook){1, 1, 0, 0, AUTO_COLOR};
				tcell = 1, shaded = 0;
			} else {
				if (!shaded && ts.style)
					cell.fill = parts_fill(in, ts.style, parts_at(&ts, tab, cell.across));
				tablein_cell(tab, cell), tab->c += cell.across, tcell = 0;
			}
		} else if (tab && !nested && go && tcell && !inp && !strcmp(n, "gridSpan"))
			cell.across = (uint8_t)(num_at(&x, "val", 1) < 1 ? 1 : num_at(&x, "val", 1) > 63 ? 63 : num_at(&x, "val", 1));
		else if (tab && !nested && go && tcell && !inp && !strcmp(n, "vMerge"))
			cell.gone = (v = xml_at(&x, "val")) && !strcmp(v, "restart") ? 0 : 2;
		else if (tab && !nested && go && tcell && !inp && !strcmp(n, "vAlign"))
			cell.valign = (v = xml_at(&x, "val")) && !strcmp(v, "center") ? 1 : v && !strcmp(v, "bottom") ? 2 : 0;
		else if (tab && !nested && go && !inp && !strcmp(n, "shd")) {
			if (tcell)
				cell.fill = shade(&x), shaded = 1;
		} else if (tab && !nested && !inp && (!strcmp(n, "tblBorders") || !strcmp(n, "tcBorders")))
			tcb = go ? *(n + 1) == 'b' ? 1 : 2 : 0;
		else if (tab && !nested && go && tcb) {
			uint32_t c = 0;
			int w = border(&x, &c);
			if (tcb == 1 && (!strcmp(n, "insideH") || !strcmp(n, "bottom") || !strcmp(n, "top")))
				tab->line = w ? w : !strcmp(n, "insideH") ? 0 : tab->line, tab->color = w ? c : tab->color;
			else if (tcb == 2 && w && !tab->line)
				tab->line = w, tab->color = c;
		} else if (tab && !nested && go && !inp && tab->r < 0 && !strcmp(n, "jc"))
			tab->align = (v = xml_at(&x, "val")) && !strcmp(v, "center") ? A_CENTER : v && (!strcmp(v, "right") || !strcmp(v, "end")) ? A_END : A_START;
		else if (!strcmp(n, "p")) {
			if (go) {
				p = text_push(b), inp = 1, inr = 0, link = 0;
				if (tab)
					p->row = tab->r < 0 ? 0 : tab->r, p->col = tab->c;
				pp.n = rp.n = mark.n = 0, *pstyle = *rstyle = 0;
			} else if (p) {
				WStyle *w = style_by(in, pstyle, 'p');
				int m = w && w->mine >= 0 ? w->mine : ST_NORMAL, was = breaks;
				Set s = d->style[m].set;
				if (tab && ts.style) {   /* (in a table: what the table's style sets, under what its own does) */
					s = (Set){.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
					ops_on(&in->defaults, NULL, &s, NULL), style_on(in, ts.style, NULL, &s, 0), parts_on(in, ts.style, nested ? 0 : parts_at(&ts, tab, cell.across), NULL, &s), style_on(in, w ? w : normal, NULL, &s, 0);
				}
				int numbered = 0;
				for (int i = 0; i < pp.n; i++)
					numbered |= pp.o[i].op == O_NUM || pp.o[i].op == O_LEVEL;
				if (numbered) {   /* (its list's indents, and then its own) */
					for (int i = 0; i < pp.n; i++)
						if (pp.o[i].op == O_NUM || pp.o[i].op == O_LEVEL) {
							Ops one = {&pp.o[i], 1, 1};
							ops_on(&one, NULL, &s, NULL);
						}
					if (s.list)
						s.left = d->list[s.list - 1].lv[s.level].left, s.first = -d->list[s.list - 1].lv[s.level].hang;
					else
						s.left = s.first = 0;
				}
				ops_on(&pp, NULL, &s, NULL);
				if (s.rtl)   /* (Word's "left" there is where it starts) */
					for (int i = 0; i < pp.n; i++)
						if (pp.o[i].op == O_ALIGN && pp.o[i].w)
							s.align = s.align == A_START ? A_START : A_END;
				s.style = (uint16_t)m, s.breaks |= breaks == 2;
				s.left = s.left < -7000 ? -7000 : s.left > 20000 ? 20000 : s.left;
				p->set = doc_set(d, &s), breaks = 0;
				rp.n = 0, *rstyle = 0;
				for (int i = 0; i < mark.n; i++)
					op_add(&rp, mark.o[i].op, mark.o[i].v, mark.o[i].w, mark.o[i].s);
				LOOK();
				now.link = 0;
				p->look = doc_look(d, &now);
				d->style[m].used = 1;
				if (was == 2 && !p->n && b->n > 1) {   /* (nothing after a page break: it's the next one that goes to the page) */
					para_free(&b->p[--b->n]);
					breaks = 2;
				}
				inp = 0, p = NULL;
			}
		} else if (!strcmp(n, "pPr"))
			ppr = go;
		else if (!strcmp(n, "pBdr"))
			bord = go;
		else if (bord && go) {
			uint32_t c;
			if (!strcmp(n, "bottom") && border(&x, &c))
				op_add(&pp, O_UNDERLINE, (int32_t)c, 0, NULL);
		} else if (!strcmp(n, "tabs"))
			tabs = go;
		else if (!strcmp(n, "sectPr")) {
			if (go && ppr)
				d->lost |= LOST_SECTIONS;
			sect = go;
		} else if (sect && go) {
			if (!strcmp(n, "pgSz")) {
				double w = num_at(&x, "w", 11906) / 20.0, h = num_at(&x, "h", 16838) / 20.0;
				if (w >= 72 && h >= 72 && w < 4000 && h < 4000)
					d->page.w = w, d->page.h = h, d->page.across = w > h;
			} else if (!strcmp(n, "pgMar")) {
				Sheet *g = &d->page;
				g->left = num_at(&x, "left", 1440) / 20.0, g->right = num_at(&x, "right", 1440) / 20.0, g->top = abs(num_at(&x, "top", 1440)) / 20.0, g->bottom = abs(num_at(&x, "bottom", 1440)) / 20.0;
				g->head = num_at(&x, "header", 720) / 20.0, g->foot = num_at(&x, "footer", 720) / 20.0;
				if (g->left + g->right > g->w - 36)
					g->left = g->right = 36;
				if (g->top + g->bottom > g->h - 72)
					g->top = g->bottom = 36;
			} else if (!strcmp(n, "titlePg"))
				d->page.other_first = on(&x);
			else if ((!strcmp(n, "headerReference") || !strcmp(n, "footerReference")) && xml_at(&x, "id")) {
				v = xml_at(&x, "type");
				int which = !v || !strcmp(v, "default") ? -1 : *v == 'e' ? 2 : 0;
				snprintf(which < 0 ? in->head[*n == 'f'] : in->other[which + (*n == 'f')], sizeof *in->head, "%.63s", xml_at(&x, "id"));
			} else if (!strcmp(n, "cols") && num_at(&x, "num", 1) > 1)
				d->lost |= LOST_SECTIONS;
		} else if (!strcmp(n, "rPr"))
			rpr = go;
		else if (ppr && go && rpr) {
			if (strcmp(n, "tab"))
				setting(in, &x, n, &mark);
			if (!strcmp(n, "shd"))
				op_add(&mark, O_BACK, (int32_t)shade(&x), 0, NULL);
		} else if (ppr && go) {
			if (!strcmp(n, "pStyle") && (v = xml_at(&x, "val")))
				snprintf(pstyle, sizeof pstyle, "%s", v);
			else if (!strcmp(n, "shd"))
				op_add(&pp, O_FILL, (int32_t)shade(&x), 0, NULL);
			else if (strcmp(n, "tab") || tabs)
				setting(in, &x, n, &pp);
		} else if (!strcmp(n, "r")) {
			inr = go;
			if (go)
				rp.n = 0, *rstyle = 0, hide = 0;
		} else if (inr && rpr && go) {
			if (!strcmp(n, "rStyle") && (v = xml_at(&x, "val")))
				snprintf(rstyle, sizeof rstyle, "%s", v);
			else if (!strcmp(n, "shd"))
				op_add(&rp, O_BACK, (int32_t)shade(&x), 0, NULL);
			else
				setting(in, &x, n, &rp);
			for (int i = rp.n; go && i == rp.n && i; i = 0)
				if (rp.o[i - 1].op == O_HIDE)
					hide = rp.o[i - 1].v;
		} else if (!strcmp(n, "hyperlink")) {
			const Rel *r = go ? rel_by(in, xml_at(&x, "id")) : NULL;
			char to[700];
			link = 0;
			if (go) {
				v = xml_at(&x, "anchor");
				snprintf(to, sizeof to, "%s%s%.60s", r ? r->to : "", v ? "#" : "", v ? v : "");
				link = *to ? doc_word(d, to) : 0, d->lost |= *to == '#' ? LOST_FIELDS : 0;
			}
		} else if (!strcmp(n, "fldSimple")) {
			if (go && nfld < 8) {
				Fld *q = &fld[nfld++];
				*q = (Fld){.kind = 1};
				snprintf(q->what, sizeof q->what, "%s", xml_at(&x, "instr") ? xml_at(&x, "instr") : "");
				int fk = field_kind(q->what);
				q->keep = !fk, d->lost |= fk || strstr(q->what, "HYPERLINK") ? 0 : LOST_FIELDS;
				if (fk && p) {
					LOOK();
					now.field = (uint16_t)fk, para_add(p, OBJECT, 3, doc_look(d, &now));
				}
			} else if (!go && nfld)
				nfld--;
		} else if (inr && go && !strcmp(n, "fldChar") && (v = xml_at(&x, "fldCharType"))) {
			if (!strcmp(v, "begin")) {
				if (nfld < 8)
					fld[nfld++] = (Fld){0};
			} else if (nfld && !strcmp(v, "separate")) {
				Fld *q = &fld[nfld - 1];
				int fk = field_kind(q->what);
				const char *h = strstr(q->what, "HYPERLINK");
				q->kind = 1, q->keep = !fk && !(nfld > 1 && !fld[nfld - 2].keep), d->lost |= fk || h ? 0 : LOST_FIELDS;
				if (h && (h = strchr(h, '"')))
					snprintf(field_link, sizeof field_link, "%.*s", (int)strcspn(h + 1, "\""), h + 1);
				if (fk && p) {
					LOOK();
					now.field = (uint16_t)fk, para_add(p, OBJECT, 3, doc_look(d, &now));
				}
			} else if (nfld && !strcmp(v, "end")) {
				Fld *q = &fld[nfld - 1];
				int fk = q->kind ? 0 : field_kind(q->what);
				if (fk && p) {
					LOOK();
					now.field = (uint16_t)fk, para_add(p, OBJECT, 3, doc_look(d, &now));
				}
				nfld--, *field_link = 0;
			}
		} else if (!strcmp(n, "instrText"))
			instr = go;
		else if (inr && !strcmp(n, "t"))
			t = go;
		else if (inr && go && p && !hide && !SKIPPED && (!strcmp(n, "tab") || !strcmp(n, "ptab"))) {
			LOOK();
			para_add(p, "\t", 1, doc_look(d, &now));
		} else if (inr && go && p && !hide && !SKIPPED && (!strcmp(n, "br") || !strcmp(n, "cr"))) {
			v = xml_at(&x, "type");
			if (v && !strcmp(v, "page") && !tab) {   /* (what follows is another paragraph, at the top of a page) */
				WStyle *w = style_by(in, pstyle, 'p');
				Set s = d->style[w && w->mine >= 0 ? w->mine : ST_NORMAL].set;
				ops_on(&pp, NULL, &s, NULL);
				s.style = (uint16_t)(w && w->mine >= 0 ? w->mine : ST_NORMAL), s.breaks |= breaks == 2;
				int empty = !p->n;
				LOOK();
				if (empty && b->n > 1 && !b->p[b->n - 2].table && !s.list) {   /* (a paragraph with nothing before the break: only the break) */
					breaks = 2;
				} else {
					s.after = 0;
					p->set = doc_set(d, &s), p->look = doc_look(d, &now);
					p = text_push(b), breaks = 2;
				}
			} else if (!v || strcmp(v, "column")) {
				LOOK();
				para_add(p, "\n", 1, doc_look(d, &now));
			}
		} else if (inr && go && p && !hide && !SKIPPED && !strcmp(n, "noBreakHyphen")) {
			LOOK();
			para_add(p, "\xe2\x80\x91", 3, doc_look(d, &now));
		} else if (inr && go && p && !hide && !SKIPPED && !strcmp(n, "sym") && (v = xml_at(&x, "char"))) {
			char o[5];
			const char *font = xml_at(&x, "font");
			int c = (int)(strtoul(v, NULL, 16) & 0xffff), is = symbol_char(c, font ? font : "");
			LOOK();
			if (is == c && font)   /* (one of that font's own) */
				look_font(&now, font);
			para_add(p, o, utf8_put((uint32_t)is, o), doc_look(d, &now));
		} else if (go && (!strcmp(n, "footnoteReference") || !strcmp(n, "endnoteReference")))
			d->lost |= LOST_NOTES;
		else if (go && !strcmp(n, "commentReference"))
			d->lost |= LOST_COMMENTS;
		else if (go && !strcmp(n, "oMath"))
			d->lost |= LOST_SHAPES;
		else if (go && (!strcmp(n, "extent")))
			cx = xml_at(&x, "cx") ? strtod(xml_at(&x, "cx"), NULL) : 0, cy = xml_at(&x, "cy") ? strtod(xml_at(&x, "cy"), NULL) : 0;
		else if (go && !strcmp(n, "shape") && (v = xml_at(&x, "style"))) {   /* (an old picture's: "width:100pt;height:50pt") */
			const char *a = strstr(v, "width:"), *z = strstr(v, "height:");
			cx = a ? strtod(a + 6, NULL) * 12700 : 0, cy = z ? strtod(z + 7, NULL) * 12700 : 0;
		} else if (go && p && !hide && !SKIPPED && (!strcmp(n, "blip") || !strcmp(n, "imagedata"))) {
			v = xml_at(&x, *n == 'b' ? "embed" : "id");
			LOOK();
			if (v && picture(in, v, cx, cy, &now))
				now.link = 0, para_add(p, OBJECT, 3, doc_look(d, &now));
			else
				d->lost |= LOST_SHAPES;
		} else if (go && (!strcmp(n, "wsp") || !strcmp(n, "wgp") || !strcmp(n, "chart") || !strcmp(n, "relIds")))
			d->lost |= LOST_SHAPES;
	}
#undef LOOK
#undef SKIPPED
	if (tab)   /* (a file cut short) */
		tablein_end(d, b, tab, 9000);
	part_shut(d, &f, &x, k), free(pp.o), free(rp.o), free(mark.o), free(rows);
}

/* whether a header that isn't kept has anything in it (many are there only to leave a page without one) */
static int says(In *in, const char *id)
{
	const Rel *r = *id ? rel_by(in, id) : NULL;
	XmlPart f;
	Xml x;
	int k, t = 0, some = 0;
	if (!r || !part_open(&in->z, r->to, &f, &x))
		return 0;
	while ((k = xml_next(&x)) > 0)
		if (k == XML_TEXT)
			some |= t;
		else {
			const char *n = xml_local(x.name);
			t = k == XML_START && !strcmp(n, "t"), some |= !strcmp(n, "drawing") || !strcmp(n, "pict") || !strcmp(n, "fldChar") || !strcmp(n, "fldSimple");
		}
	part_shut(in->d, &f, &x, k);
	return some;
}

int docx_load(Doc *d, const char *path)
{
	In in = {.d = d};
	XmlPart f;
	ZipIn macros;
	Xml x;
	int k, t = 0;
	if (zip_open(&in.z, path) != 0)
		return -1;
	theme_in(&in), numbering_in(&in), styles_in(&in), styles_mine(&in);
	d->page.w = 612, d->page.h = 792;
	rels_in(&in, "word/_rels/document.xml.rels");
	text_in(&in, "word/document.xml", BODY);
	int bad = d->text[BODY].n == 0;
	for (int i = 0; i < 2; i++) {
		const Rel *r = *in.head[i] ? rel_by(&in, in.head[i]) : NULL;
		char to[600], rels[700];
		if (!r)
			continue;
		snprintf(to, sizeof to, "%s", r->to);
		Rel *was = in.rel;
		int nwas = in.nrel;
		in.rel = NULL;
		const char *base = strrchr(to, '/');
		snprintf(rels, sizeof rels, "word/_rels/%.500s.rels", base ? base + 1 : to);
		rels_in(&in, rels);
		text_in(&in, to, HEADER + i);
		free(in.rel);
		in.rel = was, in.nrel = nwas;
	}
	for (int i = HEADER; i < TEXTS; i++)
		if (!d->text[i].n) {
			Para *p = text_push(&d->text[i]);
			Set s = d->style[ST_NORMAL].set;
			s.after = 0, s.line = 240, s.spacing = SP_TIMES;
			p->look = doc_look(d, &d->style[ST_NORMAL].look), p->set = doc_set(d, &s);
		}
	if (part_open(&in.z, "docProps/core.xml", &f, &x)) {
		while ((k = xml_next(&x)) > 0)
			if (k != XML_TEXT)
				t = k == XML_START ? *xml_local(x.name) == 't' ? 1 : !strcmp(xml_local(x.name), "creator") ? 2 : !strcmp(xml_local(x.name), "created") ? 3 : 0 : 0;
			else if (t == 1)
				text_whole(d->title, 250, x.text, x.ntext);
			else if (t)
				text_whole(t == 2 ? d->author : d->made, t == 2 ? sizeof d->author : sizeof d->made, x.text, x.ntext);
		part_shut(d, &f, &x, k);
	}
	if (part_open(&in.z, "word/settings.xml", &f, &x)) {
		while ((k = xml_next(&x)) > 0)
			if (k == XML_START && !strcmp(xml_local(x.name), "doNotUseHTMLParagraphAutoSpacing"))
				d->adds = on(&x);
			else if (k == XML_START && !strcmp(xml_local(x.name), "evenAndOddHeaders"))
				in.evens = on(&x);
		part_shut(d, &f, &x, k);
	}
	for (int i = 0; i < 4; i++)
		if ((i < 2 ? d->page.other_first : in.evens) && says(&in, in.other[i]))
			d->lost |= LOST_SECTIONS;
	if (zip_entry(&in.z, "word/vbaProject.bin", &macros) == 0)
		d->lost |= LOST_MACROS, zip_end(&macros);
	for (int i = 0; i < in.nst; i++) {
		free(in.st[i].ops.o);
		for (int k = 0; k < PARTS; k++)
			free(in.st[i].part[k].ops.o);
	}
	free(in.st), free(in.rel), free(in.ab), free(in.num), free(in.defaults.o);
	zip_close(&in.z);
	return bad ? -1 : 0;
}

/* ---------- written ---------- */

#define W "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
#define R "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
static const char decl[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

static void onoff(ZipOut *z, unsigned now, unsigned was, unsigned bit, const char *n)
{
	if ((now ^ was) & bit)
		zip_printf(z, "<w:%s%s/>", n, now & bit ? "" : " w:val=\"0\"");
}

/* what a look has that `was` hasn't (NULL: all of it) */
static void look_out(ZipOut *z, const Look *l, const Look *was)
{
	static const Look none = {.color = AUTO_COLOR, .back = AUTO_COLOR};
	int all = !was;
	was = was ? was : &none;
	if (all || strcmp(l->font, was->font)) {
		zip_put(z, "<w:rFonts"), zip_attr(z, "w:ascii", l->font), zip_attr(z, "w:hAnsi", l->font), zip_attr(z, "w:cs", l->font), zip_attr(z, "w:eastAsia", l->font), zip_put(z, "/>");
	}
	if ((l->flags ^ was->flags) & L_BOLD)
		onoff(z, l->flags, was->flags, L_BOLD, "b"), onoff(z, l->flags, was->flags, L_BOLD, "bCs");
	if ((l->flags ^ was->flags) & L_ITALIC)
		onoff(z, l->flags, was->flags, L_ITALIC, "i"), onoff(z, l->flags, was->flags, L_ITALIC, "iCs");
	onoff(z, l->flags, was->flags, L_CAPS, "caps"), onoff(z, l->flags, was->flags, L_SMALL, "smallCaps"), onoff(z, l->flags, was->flags, L_STRIKE, "strike");
	if (l->color != was->color) {
		if (l->color == AUTO_COLOR)
			zip_put(z, "<w:color w:val=\"auto\"/>");
		else
			zip_printf(z, "<w:color w:val=\"%06X\"/>", l->color);
	}
	if (all || l->size != was->size)
		zip_printf(z, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", l->size, l->size);
	if ((l->flags ^ was->flags) & L_UNDER)
		zip_printf(z, "<w:u w:val=\"%s\"/>", l->flags & L_UNDER ? "single" : "none");
	if (l->back != was->back)
		zip_printf(z, l->back == AUTO_COLOR ? "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"auto\"/>" : "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", l->back);
	if ((l->flags ^ was->flags) & (L_SUP | L_SUB))
		zip_printf(z, "<w:vertAlign w:val=\"%s\"/>", l->flags & L_SUP ? "superscript" : l->flags & L_SUB ? "subscript" : "baseline");
}

static void set_out(ZipOut *z, const Set *s, const Set *was, int outline)
{
	static const Set none = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	static const char *const al[] = {"start", "center", "end", "both"}, *const rule[] = {"auto", "exact", "atLeast"}, *const kind[] = {"left", "center", "right", "decimal"};
	int style = !was;
	was = was ? was : &none;
	if (s->keep != was->keep)
		zip_printf(z, "<w:keepNext w:val=\"%d\"/>", s->keep);
	if (s->whole != was->whole)
		zip_printf(z, "<w:keepLines w:val=\"%d\"/>", s->whole);
	if (s->breaks != was->breaks)
		zip_printf(z, "<w:pageBreakBefore w:val=\"%d\"/>", s->breaks);
	if (s->list != was->list || (s->list && s->level != was->level))
		zip_printf(z, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", s->level, s->list);
	if (s->rule != was->rule)
		zip_printf(z, s->rule == AUTO_COLOR ? "<w:pBdr><w:bottom w:val=\"nil\"/></w:pBdr>" : "<w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" w:color=\"%06X\"/></w:pBdr>", s->rule);
	if (s->fill != was->fill)
		zip_printf(z, s->fill == AUTO_COLOR ? "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"auto\"/>" : "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", s->fill);
	if (s->ntab != was->ntab || memcmp(s->tab, was->tab, sizeof s->tab)) {
		zip_put(z, "<w:tabs>");
		for (int i = 0; i < was->ntab; i++)
			zip_printf(z, "<w:tab w:val=\"clear\" w:pos=\"%d\"/>", was->tab[i].at);
		for (int i = 0; i < s->ntab; i++)
			zip_printf(z, "<w:tab w:val=\"%s\"%s w:pos=\"%d\"/>", kind[s->tab[i].kind], s->tab[i].dots ? " w:leader=\"dot\"" : "", s->tab[i].at);
		zip_put(z, "</w:tabs>");
	}
	if (s->rtl != was->rtl)
		zip_printf(z, "<w:bidi w:val=\"%d\"/>", s->rtl);
	if (s->before != was->before || s->after != was->after || s->line != was->line || s->spacing != was->spacing)
		zip_printf(z, "<w:spacing w:before=\"%d\" w:after=\"%d\" w:line=\"%d\" w:lineRule=\"%s\"/>", s->before, s->after, s->line, rule[s->spacing]);
	if (s->left != was->left || s->right != was->right || s->first != was->first || s->list != was->list || s->level != was->level)
		zip_printf(z, "<w:ind w:left=\"%d\" w:right=\"%d\" w:%s=\"%d\"/>", s->left, s->right, s->first < 0 ? "hanging" : "firstLine", abs(s->first));
	if (s->tight != was->tight)
		zip_printf(z, "<w:contextualSpacing w:val=\"%d\"/>", s->tight);
	if (s->align != was->align)
		zip_printf(z, "<w:jc w:val=\"%s\"/>", al[s->align]);
	if (style && outline)
		zip_printf(z, "<w:outlineLvl w:val=\"%d\"/>", outline - 1);
}

static const char *const style_word[] = {"Normal", "Title", "Subtitle", "heading 1", "heading 2", "heading 3", "heading 4", "Quote"};

static void styles_out(ZipOut *z, const Doc *d)
{
	zip_begin(z, "word/styles.xml", 1);
	zip_printf(z, "%s<w:styles xmlns:w=\"" W "\"><w:docDefaults><w:rPrDefault><w:rPr>", decl);
	look_out(z, &d->style[ST_NORMAL].look, NULL);
	zip_put(z, "</w:rPr></w:rPrDefault><w:pPrDefault/></w:docDefaults>");
	for (int i = 0; i < d->nstyle; i++) {
		const Style *s = &d->style[i];
		zip_printf(z, "<w:style w:type=\"paragraph\"%s%s", i ? "" : " w:default=\"1\"", i >= ST_OWN ? " w:customStyle=\"1\"" : ""), zip_attr(z, "w:styleId", s->id), zip_put(z, "><w:name");
		zip_attr(z, "w:val", i < ST_OWN ? style_word[i] : s->name), zip_put(z, "/>");
		if (i)
			zip_put(z, "<w:basedOn"), zip_attr(z, "w:val", d->style[ST_NORMAL].id), zip_put(z, "/><w:next"), zip_attr(z, "w:val", d->style[s->outline || i <= ST_SUBTITLE ? ST_NORMAL : i].id), zip_put(z, "/>");
		zip_put(z, "<w:qFormat/><w:pPr>");
		set_out(z, &s->set, i ? &d->style[ST_NORMAL].set : NULL, i ? 0 : s->outline);
		if (i && s->outline)
			zip_printf(z, "<w:outlineLvl w:val=\"%d\"/>", s->outline - 1);
		zip_put(z, "</w:pPr><w:rPr>");
		look_out(z, &s->look, i ? &d->style[ST_NORMAL].look : NULL);
		zip_put(z, "</w:rPr></w:style>");
	}
	zip_put(z, "<w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\"><w:name w:val=\"Normal Table\"/><w:tblPr><w:tblInd w:w=\"0\" w:type=\"dxa\"/><w:tblCellMar><w:top w:w=\"0\" w:type=\"dxa\"/><w:left w:w=\"108\" w:type=\"dxa\"/>"
	           "<w:bottom w:w=\"0\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr></w:style></w:styles>");
}

static void numbering_out(ZipOut *z, const Doc *d)
{
	static const char *const fmt[] = {"bullet", "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman", "none"};
	zip_begin(z, "word/numbering.xml", 1);
	zip_printf(z, "%s<w:numbering xmlns:w=\"" W "\">", decl);
	for (int i = 0; i < d->nlist; i++) {
		zip_printf(z, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"multilevel\"/>", i);
		for (int k = 0; k < 9; k++) {
			const ListLevel *v = &d->list[i].lv[k];
			zip_printf(z, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"%d\"/><w:numFmt w:val=\"%s\"/><w:lvlText", k, v->from, fmt[v->kind]), zip_attr(z, "w:val", v->text);
			zip_printf(z, "/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"%d\"/></w:pPr></w:lvl>", v->left, v->hang);
		}
		zip_put(z, "</w:abstractNum>");
	}
	for (int i = 0; i < d->nlist; i++)
		zip_printf(z, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/></w:num>", i + 1, i);
	zip_put(z, "</w:numbering>");
}

static void run_open(ZipOut *z, const Look *l, const Look *was)
{
	zip_put(z, "<w:r><w:rPr>"), look_out(z, l, was), zip_put(z, "</w:rPr>");
}

static int npicture;
static void para_out(ZipOut *z, const Doc *d, const Para *p)
{
	static const char *const what[] = {"", "PAGE", "NUMPAGES", "DATE", "TIME", "FILENAME", "TITLE"};
	const Set *s = &d->set[p->set];
	const Style *st = &d->style[s->style < d->nstyle ? s->style : 0];
	uint32_t link = 0;
	zip_put(z, "<w:p><w:pPr>");
	if (s->style)
		zip_put(z, "<w:pStyle"), zip_attr(z, "w:val", st->id), zip_put(z, "/>");
	set_out(z, s, &st->set, 0);
	zip_put(z, "<w:rPr>"), look_out(z, &d->look[p->look], &st->look), zip_put(z, "</w:rPr></w:pPr>");
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		int e = p->run[r].end;
		if (l->link != link) {
			if (link)
				zip_put(z, "</w:hyperlink>");
			link = l->link;
			if (link && *d->word[link] == '#')
				zip_put(z, "<w:hyperlink"), zip_attr(z, "w:anchor", d->word[link] + 1), zip_put(z, ">");
			else if (link)
				zip_printf(z, "<w:hyperlink r:id=\"link%u\">", link);
		}
		for (int i = a; i < e;) {
			int k = i;
			run_open(z, l, &st->look);
			if (!strncmp(p->t + i, OBJECT, 3) && (l->pic || l->field)) {
				if (l->field) {
					zip_put(z, "<w:fldChar w:fldCharType=\"begin\"/></w:r>"), run_open(z, l, &st->look);
					zip_printf(z, "<w:instrText xml:space=\"preserve\"> %s </w:instrText></w:r>", what[l->field]), run_open(z, l, &st->look);
					zip_put(z, "<w:fldChar w:fldCharType=\"separate\"/></w:r>"), run_open(z, l, &st->look);
					zip_put(z, "<w:t>1</w:t></w:r>"), run_open(z, l, &st->look);
					zip_put(z, "<w:fldChar w:fldCharType=\"end\"/></w:r>");
				} else {
					long cx = (long)l->pw * 635, cy = (long)l->ph * 635;
					npicture++;
					zip_printf(z, "<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/>", cx, cy, npicture, npicture);
					zip_printf(z, "<a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
					              "<pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"Picture %d\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"pic%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/>"
					              "<a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>", npicture, npicture, l->pic, cx, cy);
				}
				i += 3;
				continue;
			}
			if (p->t[i] == '\t' || p->t[i] == '\n') {
				zip_put(z, p->t[i] == '\t' ? "<w:tab/></w:r>" : "<w:br/></w:r>"), i++;
				continue;
			}
			while (k < e && p->t[k] != '\t' && p->t[k] != '\n' && (k == i || strncmp(p->t + k, OBJECT, 3)))
				k++;
			zip_put(z, "<w:t xml:space=\"preserve\">"), zip_text(z, p->t + i, (size_t)(k - i)), zip_put(z, "</w:t></w:r>");
			i = k;
		}
	}
	zip_put(z, link ? "</w:hyperlink></w:p>" : "</w:p>");
}

static void text_out(ZipOut *z, const Doc *d, int text)
{
	const Text *b = &d->text[text];
	static const char *const jc[] = {"left", "center", "right", "left"}, *const va[] = {"top", "center", "bottom"};
	for (int i = 0; i < b->n;) {
		const Para *p = &b->p[i];
		if (!p->table) {
			para_out(z, d, p), i++;
			continue;
		}
		const Table *t = d->table[p->table - 1];
		int id = p->table;
		int32_t sum = 0;
		for (int c = 0; c < t->cols; c++)
			sum += t->width[c];
		zip_printf(z, "<w:tbl><w:tblPr><w:tblW w:w=\"%d\" w:type=\"dxa\"/><w:jc w:val=\"%s\"/>", sum, jc[t->align]);
		zip_put(z, "<w:tblBorders>");
		static const char *const side[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
		for (int k = 0; k < 6; k++)
			if (t->line)
				zip_printf(z, "<w:%s w:val=\"single\" w:sz=\"%d\" w:space=\"0\" w:color=\"%06X\"/>", side[k], t->line, t->color);
			else
				zip_printf(z, "<w:%s w:val=\"nil\"/>", side[k]);
		zip_printf(z, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"%d\" w:type=\"dxa\"/><w:right w:w=\"%d\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>", t->pad, t->pad);
		for (int c = 0; c < t->cols; c++)
			zip_printf(z, "<w:gridCol w:w=\"%d\"/>", t->width[c]);
		zip_put(z, "</w:tblGrid>");
		for (int r = 0; r < t->rows; r++) {
			zip_put(z, "<w:tr><w:trPr>");
			if (t->height[r])
				zip_printf(z, "<w:trHeight w:val=\"%d\"/>", t->height[r]);
			zip_put(z, t->head && !r ? "<w:tblHeader/></w:trPr>" : "</w:trPr>");
			for (int c = 0; c < t->cols; c++) {
				const CellLook *k = cell_of(t, r, c);
				if (k->gone == 1)
					continue;
				int32_t w = 0;
				for (int q = c; q < t->cols && q < c + k->across; q++)
					w += t->width[q];
				zip_printf(z, "<w:tc><w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/>", w);
				if (k->across > 1)
					zip_printf(z, "<w:gridSpan w:val=\"%d\"/>", k->across);
				if (k->down > 1 || k->gone == 2)
					zip_put(z, k->gone ? "<w:vMerge/>" : "<w:vMerge w:val=\"restart\"/>");
				if (k->fill != AUTO_COLOR)
					zip_printf(z, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", k->fill);
				zip_printf(z, "<w:vAlign w:val=\"%s\"/></w:tcPr>", va[k->valign % 3]);
				int any = 0;
				for (; i < b->n && b->p[i].table == id && b->p[i].row == r && b->p[i].col == c; i++)
					para_out(z, d, &b->p[i]), any = 1;
				zip_put(z, any ? "</w:tc>" : "<w:p/></w:tc>");
			}
			zip_put(z, "</w:tr>");
		}
		zip_put(z, "</w:tbl>");
		while (i < b->n && b->p[i].table == id)   /* (none are left; were one, it'd go round for ever) */
			i++;
	}
}

static void rels_out(ZipOut *z, const Doc *d, const char *name, int body, const uint8_t *pic, const uint8_t *word)
{
	zip_begin(z, name, 1);
	zip_printf(z, "%s<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", decl);
	if (body) {
		zip_put(z, "<Relationship Id=\"s1\" Type=\"" R "/styles\" Target=\"styles.xml\"/><Relationship Id=\"s2\" Type=\"" R "/numbering\" Target=\"numbering.xml\"/><Relationship Id=\"s3\" Type=\"" R "/settings\" Target=\"settings.xml\"/>");
		if (text_filled(d, HEADER))
			zip_put(z, "<Relationship Id=\"h1\" Type=\"" R "/header\" Target=\"header1.xml\"/>");
		if (text_filled(d, FOOTER))
			zip_put(z, "<Relationship Id=\"f1\" Type=\"" R "/footer\" Target=\"footer1.xml\"/>");
	}
	for (int i = 0; i < d->npic; i++)
		if (pic[i])
			zip_printf(z, "<Relationship Id=\"pic%d\" Type=\"" R "/image\" Target=\"media/image%d.%s\"/>", i + 1, i + 1, d->pic[i].kind);
	for (int i = 1; i < d->nword; i++)
		if (word[i] && *d->word[i] != '#')
			zip_printf(z, "<Relationship Id=\"link%d\" Type=\"" R "/hyperlink\" TargetMode=\"External\"", i), zip_attr(z, "Target", d->word[i]), zip_put(z, "/>");
	zip_put(z, "</Relationships>");
}

int docx_save(Doc *d, const char *path)
{
	static const char *const part[] = {"document", "hdr", "ftr"}, *const file[] = {"word/document.xml", "word/header1.xml", "word/footer1.xml"}, *const rels[] = {"word/_rels/document.xml.rels", "word/_rels/header1.xml.rels", "word/_rels/footer1.xml.rels"};
	ZipOut *z = zip_make(path);
	if (!z)
		return -1;
	npicture = 0;
	uint8_t *pic = calloc((size_t)d->npic + 1, 1), *word = calloc((size_t)d->nword + 1, 1);
	if (!pic || !word)
		abort();
	used_in(d, pic, word);
	zip_begin(z, "[Content_Types].xml", 1);
	zip_printf(z, "%s<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	              "<Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/>", decl);
	static const char wm[] = "application/vnd.openxmlformats-officedocument.wordprocessingml.";
	zip_printf(z, "<Override PartName=\"/word/document.xml\" ContentType=\"%sdocument.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"%sstyles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"%snumbering+xml\"/>"
	              "<Override PartName=\"/word/settings.xml\" ContentType=\"%ssettings+xml\"/>", wm, wm, wm, wm);
	if (text_filled(d, HEADER))
		zip_printf(z, "<Override PartName=\"/word/header1.xml\" ContentType=\"%sheader+xml\"/>", wm);
	if (text_filled(d, FOOTER))
		zip_printf(z, "<Override PartName=\"/word/footer1.xml\" ContentType=\"%sfooter+xml\"/>", wm);
	zip_put(z, "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/></Types>");
	zip_begin(z, "_rels/.rels", 1);
	zip_printf(z, "%s<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"r1\" Type=\"" R "/officeDocument\" Target=\"word/document.xml\"/>"
	              "<Relationship Id=\"r2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>", decl);
	zip_begin(z, "docProps/core.xml", 1);
	zip_printf(z, "%s<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>", decl);
	zip_text(z, d->title, strlen(d->title)), zip_put(z, "</dc:title>");
	if (*d->author)
		zip_put(z, "<dc:creator>"), zip_text(z, d->author, strlen(d->author)), zip_put(z, "</dc:creator>");
	if (time_said(d->made))
		zip_printf(z, "<dcterms:created xsi:type=\"dcterms:W3CDTF\">%.19sZ</dcterms:created>", d->made);
	zip_put(z, "</cp:coreProperties>");
	for (int i = 0; i < TEXTS; i++) {
		if (i && !text_filled(d, i))
			continue;
		rels_out(z, d, rels[i], i == BODY, pic, word);
		zip_begin(z, file[i], 1);
		zip_printf(z, "%s<w:%s xmlns:w=\"" W "\" xmlns:r=\"" R "\" xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\">%s", decl, part[i], i ? "" : "<w:body>");
		text_out(z, d, i);
		if (i == BODY) {
			const Sheet *g = &d->page;
			zip_put(z, "<w:sectPr>");
			if (text_filled(d, HEADER))
				zip_put(z, "<w:headerReference w:type=\"default\" r:id=\"h1\"/>");
			if (text_filled(d, FOOTER))
				zip_put(z, "<w:footerReference w:type=\"default\" r:id=\"f1\"/>");
			zip_printf(z, "<w:pgSz w:w=\"%.0f\" w:h=\"%.0f\"%s/><w:pgMar w:top=\"%.0f\" w:right=\"%.0f\" w:bottom=\"%.0f\" w:left=\"%.0f\" w:header=\"%.0f\" w:footer=\"%.0f\" w:gutter=\"0\"/>%s</w:sectPr></w:body>", g->w * 20, g->h * 20,
			           g->w > g->h ? " w:orient=\"landscape\"" : "", g->top * 20, g->right * 20, g->bottom * 20, g->left * 20, g->head * 20, g->foot * 20, g->other_first ? "<w:titlePg/>" : "");
		}
		zip_printf(z, "</w:%s>", part[i]);
	}
	styles_out(z, d), numbering_out(z, d);
	zip_begin(z, "word/settings.xml", 1);
	zip_printf(z, "%s<w:settings xmlns:w=\"" W "\"><w:defaultTabStop w:val=\"720\"/><w:compat>%s<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat></w:settings>", decl, d->adds ? "<w:doNotUseHTMLParagraphAutoSpacing/>" : "");
	for (int i = 0; i < d->npic; i++) {
		char name[64];
		if (!pic[i])
			continue;
		snprintf(name, sizeof name, "word/media/image%d.%s", i + 1, d->pic[i].kind);
		zip_begin(z, name, 0), zip_write(z, d->pic[i].data, d->pic[i].n);
	}
	free(pic), free(word);
	return zip_make_end(z);
}
