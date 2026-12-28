/* Word's files (.docx), read and written by us. What a style says is kept as a list of what it sets, so one made from
 * another is the other's list and then its own; the document has the result. */
#include "../show/art.h"
#include "../works/metafile.h"
#include "../works/plotfile.h"
#include "lay.h"
#include "kept.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the parts of a table that its style can give looks of their own: each over those before it */
enum { P_ALL, P_VBAND1, P_VBAND2, P_BAND1, P_BAND2, P_LAST_COL, P_FIRST_COL, P_LAST_ROW, P_FIRST_ROW, PARTS };
typedef struct { Ops ops; uint32_t fill; } Part;   /* (P_ALL's ops are the style's) */
typedef struct { char id[64], name[64], base[64]; int kind; Ops ops; Part part[PARTS]; int bands[2]; int line; uint32_t color; int mine; } WStyle;   /* (kind: p, c, t; bands: how many rows, columns in one; mine: the document's, -1) */
typedef struct { char id[64], to[LINK_MOST], kind[200]; int out; } Rel;
typedef struct { ListLevel lv[9]; int nlv, id; char style[9][64]; } Abstract;
typedef struct { int id, abs, from[9], list; } Num;
typedef struct { Drawn *w; double x, y, gw, gh, wide; } GroupPart;   /* (wide: a part of the page's width) */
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
	float lines[3];                  /* (how wide its three kinds of line are) */
	Art art;                         /* (whose colours and pictures shapes have) */
	GroupPart *part; int npart;      /* (what was in groups: where in them) */
	int deep, inner, root;           /* (how many shapes what's being read is in, how many tables in cells; which of the texts it's all in) */
	struct { char id[32]; int note; } *ref; int nref;   /* (a note's number, met in the text: which one it is there) */
	int noting;                      /* (the note that's being read, + 1) */
	Names names;                     /* (the prefixes there are, where it's reading) */
	char head[2][64], other[4][64];  /* (the header's and footer's relation; the first page's, and the even ones') */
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
	return v && (isdigit((unsigned char)*v) || *v == '-') ? (int32_t)fmin(fmax(strtod(v, NULL), -2e9), 2e9) : none;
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
			snprintf(r->kind, sizeof r->kind, "%s", xml_at(&x, "Type") ? xml_at(&x, "Type") : "");
			if (r->out)
				text_whole(r->to, sizeof r->to, g, strlen(g));
			else
				snprintf(r->to, sizeof r->to, "%s%s", *g == '/' ? "" : "word/", *g == '/' ? g + 1 : g);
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
	uint32_t *color = NULL;
	int nline = 0, lines = 0;
	static const char *const names[] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
	static const uint32_t usual[] = {0, 0xffffff, 0x44546a, 0xe7e6e6, 0x4472c4, 0xed7d31, 0xa5a5a5, 0xffc000, 0x5b9bd5, 0x70ad47, 0x0563c1, 0x954f72};
	memcpy(in->theme, usual, sizeof in->theme);
	in->lines[0] = 0.5f, in->lines[1] = 1, in->lines[2] = 1.5f;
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
			text_whole(which == 1 ? in->major : in->minor, sizeof in->major, t, strlen(t));
		else if (!strcmp(n, "lnStyleLst"))
			lines = k == XML_START;
		else if (lines && k == XML_START && nline < 3 && !strcmp(n, "ln"))
			in->lines[nline++] = (float)num_at(&x, "w", 9525) / 12700;
		for (int i = 0; i < 12; i++)   /* (its colours: each with one in it) */
			color = !strcmp(n, names[i]) ? k == XML_START ? &in->theme[i] : NULL : color;
		if (color && k == XML_START && (t = xml_at(&x, *n == 's' && n[1] == 'y' ? "lastClr" : "val")) && hex(t, AUTO_COLOR) != AUTO_COLOR)
			*color = hex(t, 0), color = NULL;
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
				v = xml_at(&x, "styleId"), text_whole(s->id, sizeof s->id, v, strlen(v));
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
			text_whole(s->name, sizeof s->name, v, strlen(v));
		else if (k == XML_START && s && !strcmp(n, "basedOn") && (v = xml_at(&x, "val")))
			text_whole(s->base, sizeof s->base, v, strlen(v));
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
				text_whole(v->text, sizeof v->text, t, strlen(t));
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
		strcpy(t->id, w->id);   /* (as much room as it has there) */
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

typedef struct { int kind, keep; char what[LINK_MOST + 100]; } Fld;   /* (kind: 0 its instructions are being read, 1 its result; keep: the result's shown) */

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
	static const char *const names[] = {"Fallback", "txbxContent", "pPrChange", "rPrChange", "tblPrChange", "tcPrChange", "sectPrChange", "tblPrEx", "tblGridChange", "numberingChange"};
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

/* ---------- what's drawn ---------- */

#define EMU 12700.0
static int body_in(In *in, Xml *x, const char *name, int text, const char *until, int begun);

static uint32_t theme_color(void *arg, const char *n, uint32_t ph)
{
	static const char *const names[] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"}, *const as[] = {"tx1", "bg1", "tx2", "bg2"};
	const In *in = arg;
	for (int i = 0; i < 12; i++)
		if (!strcmp(n, names[i]) || (i < 4 && !strcmp(n, as[i])))
			return in->theme[i];
	return ph;
}

static int picture_in(In *in, const char *id, int *w, int *h)   /* (its number + 1; 0: it can't be shown) */
{
	const Rel *r = rel_by(in, id);
	size_t n;
	const char *kind;
	int p = 0;
	void *data = r && !r->out ? zip_whole(&in->z, r->to, &n) : NULL;
	if (data && pic_kind(data, n, &kind, w, h))
		p = doc_pic(in->d, data, n, kind, *w, *h);
	free(data);
	return p;
}
static int picture_by(void *in, const char *id) { int w, h; return picture_in(in, id, &w, &h); }

static int picture(In *in, const char *id, double cx, double cy, Look *l)
{
	int w, h, p = picture_in(in, id, &w, &h);
	if (!p)
		return 0;
	l->pic = (uint16_t)p;
	l->pw = cx > 0 ? (int32_t)(cx / 635) : w * 15, l->ph = cy > 0 ? (int32_t)(cy / 635) : h * 15;
	l->pw = l->pw > 31000 ? 31000 : l->pw < 20 ? 20 : l->pw, l->ph = l->ph > 31000 ? 31000 : l->ph < 20 ? 20 : l->ph;
	return 1;
}

static void past_it(Xml *x)   /* (what x has come to: to its end) */
{
	for (int k, deep = 1; deep > 0 && (k = xml_next(x)) > 0;)
		deep += k == XML_START ? 1 : k == XML_END ? -1 : 0;
}

/* ---------- what's kept as it is (kept.h) ---------- */

static const char *rel_to(void *arg, const char *id, const char **kind, int *out)
{
	const Rel *r = rel_by(arg, id);
	if (r)
		*kind = r->kind, *out = r->out;
	return r ? r->to : NULL;
}

/* a chart as it shows it: its colours are the document's */
static void chart_seen(In *in, Kept *k)
{
	const KeptPart *c = kept_part(k, "/chart");
	const char *to = NULL;
	for (int i = 0; i < k->nlink && !to; i++)
		if (c && k->link[i].part >= 0 && &k->part[k->link[i].part] == c)
			to = rel_by(in, k->link[i].id)->to;
	Plot *p = to ? calloc(1, sizeof *p) : NULL;
	if (!p)
		return;
	p->ink = 0xff000000u | in->theme[0], p->size = 10, p->head = 14, p->pen = 1, p->nwheel = 12;
	snprintf(p->font, sizeof p->font, "%s", in->minor);
	for (int i = 0; i < 6; i++)   /* (the theme's six, then those darker) */
		p->wheel[i] = in->theme[4 + i], p->wheel[6 + i] = color_lum(in->theme[4 + i], 1, 0.6, 0);
	k->plot = p;
	if (plot_in_xml(&in->z, to, in->theme, 1, p) < 0)
		plot_free(p), free(p), k->plot = NULL;
}

static Drawn *shape_in(In *in, const Node *n, const Group *g, double cx, double cy);

/* a diagram as Word last drew it: shapes, with their words in the middle */
static void diagram_seen(In *in, Kept *k)
{
	const KeptPart *d = kept_part(k, "/diagramDrawing");
	Node *t = d ? kept_tree(d->data, d->n, NULL, NULL) : NULL;
	Group g = {.sx = 1, .sy = 1};
	snprintf(k->font, sizeof k->font, "%s", in->minor);
	for (const Node *n = kid(t, "spTree") ? kid(t, "spTree")->kid : NULL; n && k->ns < 500; n = n->next) {
		const Node *body = kid(n, "txBody"), *rp = NULL;
		if (!is(n, "sp"))
			continue;
		Drawn *w = shape_in(in, n, &g, 0, 0);
		KeptShape s = {.s = *w->s, .size = 12, .c = 0};
		Buf b = {0};
		(void)art_color_of(&in->art, kid_at(n, "style/fontRef"), 0, &s.c, NULL);
		for (const Node *p = body ? body->kid : NULL; p; p = p->next) {
			if (!is(p, "p"))
				continue;
			buf_put(&b, b.n ? "\n" : "");
			for (const Node *r = p->kid; r; r = r->next) {
				const Node *l = is(r, "r") ? kid(r, "t") : NULL;
				rp = rp ? rp : is(r, "r") ? kid(r, "rPr") : NULL;
				buf_put(&b, is(r, "br") ? "\n" : "");
				for (l = l ? l->kid : NULL; l; l = l->next)
					buf_put(&b, l->text ? l->text : "");
			}
		}
		(void)art_color_of(&in->art, kid(rp, "solidFill"), 0, &s.c, NULL);
		s.size = (float)clampd(at_num(rp, "sz", 1200) / 100, 1, 400);
		const Node *place = kid(n, "txXfrm");
		Shape o = {.x = s.s.x, .y = s.s.y, .w = s.s.w, .h = s.s.h};
		if (place)
			art_place(place, &o);
		s.x = o.x + 3, s.y = o.y + 2, s.w = o.w - 6, s.h = o.h - 4, s.t = b.p;
		k->s = grown(k->s, (size_t)(k->ns + 1) * sizeof *k->s), k->s[k->ns++] = s;
		free(w->s), free(w);   /* (its outline and its name are the other's now) */
	}
	tree_free(t);
}

/* what's drawn that isn't ours (x has come to its graphicData): its number + 1, or 0 when it can't be kept, and KEPT_FROM to that: a text's
   number is never so high */
enum { KEPT_FROM = 0x1000000 };
static int graphic_kept(In *in, Xml *x)
{
	const char *uri = xml_at(x, "uri");
	Kept *k = kept_new(!uri ? KEPT_OTHER : strstr(uri, "/chart") ? KEPT_CHART : strstr(uri, "/diagram") ? KEPT_DIAGRAM : KEPT_OTHER);
	if (kept_xml(k, x, &in->names) || kept_parts(k, &in->z, rel_to, in)) {
		kept_drop(k);
		return KEPT_FROM;
	}
	if (k->what == KEPT_CHART)
		chart_seen(in, k);
	else if (k->what == KEPT_DIAGRAM)
		diagram_seen(in, k);
	return KEPT_FROM + kept_put(in->d, k);
}

static int graphic_ours(const char *uri)
{
	static const char *const known[] = {"/picture", "/wordprocessingShape", "/wordprocessingGroup", "/wordprocessingCanvas"};
	size_t l = strlen(uri);
	for (size_t i = 0; i < sizeof known / sizeof *known; i++)
		if (l > strlen(known[i]) && !strcmp(uri + l - strlen(known[i]), known[i]))
			return 1;
	return 0;
}

/* what's written in a shape, read as the rest of the document is: into a text of its own */
static int words_in(void *arg, Xml *x)
{
	In *in = arg;
	const char *n = xml_local(x->name);
	names_seen(&in->names, x);
	if (!strcmp(n, "graphicData") && xml_at(x, "uri") && !graphic_ours(xml_at(x, "uri")))
		return graphic_kept(in, x);
	if (strcmp(n, "txbxContent")) {
		if (strcmp(n, "Fallback"))
			return 0;
		past_it(x);
		return -1;
	}
	if (in->deep >= 4) {   /* (a box in a box in a box...) */
		in->d->lost |= LOST_SHAPES, past_it(x);
		return -1;
	}
	int t = doc_text(in->d);
	in->deep++, (void)body_in(in, x, NULL, t, "txbxContent", 0), in->deep--;
	return t;
}

/* a shape with its text: what's written in it that has no colour of its own has the shape's */
static void words_on(In *in, Drawn *w, int text, uint32_t c)
{
	Doc *d = in->d;
	if (text < TEXTS)
		return;
	Text *t = &d->text[text];
	if (!t->n)
		words_begin(d, text, doc_look(d, &d->style[ST_NORMAL].look), doc_set(d, &d->style[ST_NORMAL].set));
	if (t->n && t->p[t->n - 1].table)   /* (after a table, a line) */
		words_begin(d, text, t->p[t->n - 1].look, doc_set(d, &d->style[ST_NORMAL].set));
	w->text = text;
	for (int i = 0; c != AUTO_COLOR && i < t->n; i++)
		for (int r = -1; r < t->p[i].nrun; r++) {
			uint16_t *k = r < 0 ? &t->p[i].look : &t->p[i].run[r].look;
			Look l = d->look[*k];
			if (l.color == AUTO_COLOR && !l.link)
				l.color = c, *k = doc_look(d, &l);
		}
}

static void called(Shape *s, const Node *n)   /* (its name, and what it shows) */
{
	const char *v;
	if ((v = at(n, "name")))
		text_whole(s->name, sizeof s->name, v, strlen(v));
	if (((v = at(n, "descr")) || (v = at(n, "alt"))) && *v && !s->alt && !(s->alt = strdup(v)))
		abort();
}

/* one of Word's own (wps:wsp), g: the groups it's in; cx, cy: how big it's said to be outside it */
static Drawn *shape_in(In *in, const Node *n, const Group *g, double cx, double cy)
{
	const Node *pr = kid(n, "spPr"), *st = kid(n, "style"), *tx = kid_at(n, "txbx/txbxContent"), *ln = kid(pr, "ln"), *cut = kid_at(pr, "blipFill/srcRect");
	static const char *const side[] = {"l", "t", "r", "b"};
	Drawn *w = drawn_new(SH_SHAPE, cx, cy);
	Shape *s = w->s;
	uint32_t c = 0, letters = AUTO_COLOR;
	art_place(kid(pr, "xfrm"), s);
	if (s->w <= 0 && s->h <= 0)
		s->w = cx, s->h = cy;
	int li = (int)at_num(kid(st, "lnRef"), "idx", 0);
	if (li > 0 && art_color_of(&in->art, kid(st, "lnRef"), 0, &c, NULL))   /* (the theme's own looks for a shape) */
		s->line = c, s->line_w = in->lines[li > 3 ? 2 : li - 1];
	if (at_num(kid(st, "fillRef"), "idx", 0) > 0 && art_color_of(&in->art, kid(st, "fillRef"), 0, &c, NULL))
		s->fill = paint_solid(c);
	if (art_color_of(&in->art, kid(st, "fontRef"), 0, &c, NULL) && c != in->theme[0])
		letters = c;
	art_fill(&in->art, pr, 0, &s->fill, g ? &g->fill : NULL), art_line(&in->art, ln, 0, s), art_outline(pr, s);
	for (int i = 0; i < 4 && cut; i++)
		s->crop[i] = (float)clampd(at_num(cut, side[i], 0) / 100000, 0, 0.99);
	s->shadow = kid_at(pr, "effectLst/outerShdw") != NULL;
	called(s, kid(n, "cNvPr")), art_box(kid(n, "bodyPr"), s);
	s->fit = s->fit == FIT_SHRINK ? FIT_NONE : s->fit;
	words_on(in, w, tx ? tx->took : 0, letters);
	if (geom_open(s->geom) && !s->npath && !w->text) {
		s->kind = SH_LINE;
		if (s->line == AUTO_COLOR && !kid(ln, "noFill"))
			s->line = 0;
	}
	art_group_on(g, s);
	return w;
}

static Drawn *grouped_picture(In *in, const Node *n, const Group *g)
{
	const Node *b = kid(n, "blipFill"), *cut = kid(b, "srcRect");
	static const char *const side[] = {"l", "t", "r", "b"};
	Drawn *w = drawn_new(SH_SHAPE, 0, 0);
	int pic = picture_by(in, at(kid(b, "blip"), "r:embed"));
	art_place(kid_at(n, "spPr/xfrm"), w->s), art_line(&in->art, kid_at(n, "spPr/ln"), 0, w->s), called(w->s, kid_at(n, "nvPicPr/cNvPr"));
	in->d->lost |= pic ? 0 : LOST_SHAPES;
	w->s->fill = (Paint){.kind = PAINT_PIC, .pic = pic};
	for (int i = 0; i < 4 && cut; i++)
		w->s->crop[i] = (float)clampd(at_num(cut, side[i], 0) / 100000, 0, 0.99);
	art_group_on(g, w->s);
	return w;
}

typedef struct { Drawn **w; int n; } Many;
static void many_add(Many *m, Drawn *w)
{
	if (!(m->w = realloc(m->w, (size_t)(m->n + 1) * sizeof *m->w)))
		abort();
	m->w[m->n++] = w;
}

static void group_in(In *in, const Node *n, const Group *g, Many *m, int deep)
{
	for (const Node *k = n->kid; k && deep < 30; k = k->next)
		if (is(k, "wsp"))
			many_add(m, shape_in(in, k, g, 0, 0));
		else if (is(k, "pic"))
			many_add(m, grouped_picture(in, k, g));
		else if (is(k, "grpSp") || is(k, "wgp")) {
			Group own = art_group(&in->art, kid(k, "grpSpPr"), g);
			group_in(in, k, &own, m, deep + 1);
		} else if (is(k, "AlternateContent") || is(k, "Choice"))
			group_in(in, k, g, m, deep + 1);
		else if (is(k, "graphicFrame") || is(k, "contentPart"))
			in->d->lost |= LOST_SHAPES;
}

static int from_in(const char *v)   /* (what a place is counted from) */
{
	static const struct { const char *n; int of; } k[] = {{"page", OF_PAGE}, {"margin", OF_MARGIN}, {"column", OF_TEXT}, {"paragraph", OF_TEXT}, {"character", OF_LINE}, {"line", OF_LINE}, {"leftMargin", OF_BEFORE}, {"topMargin", OF_BEFORE}, {"insideMargin", OF_BEFORE}, {"rightMargin", OF_AFTER}, {"bottomMargin", OF_AFTER}, {"outsideMargin", OF_AFTER},
		/* (and as VML says them) */
		{"text", OF_TEXT}, {"char", OF_LINE}, {"left-margin-area", OF_BEFORE}, {"top-margin-area", OF_BEFORE}, {"inner-margin-area", OF_BEFORE}, {"right-margin-area", OF_AFTER}, {"bottom-margin-area", OF_AFTER}, {"outer-margin-area", OF_AFTER}};
	for (size_t i = 0; v && i < sizeof k / sizeof *k; i++)
		if (!strcmp(k[i].n, v))
			return k[i].of;
	return OF_TEXT;
}

static int end_in(const char *v) { return !v || !strcmp(v, "absolute") ? PLACED : !strcmp(v, "center") ? AT_MIDDLE : !strcmp(v, "right") || !strcmp(v, "bottom") || !strcmp(v, "outside") ? AT_END : AT_START; }

static const char *text_of(const Node *n) { return n && n->kid && n->kid->text ? n->kid->text : NULL; }

static int height_in(const char *v)   /* (which is over which: as large as Word's numbers may be) */
{
	double k = v ? strtod(v, NULL) : 0;
	return (int)clampd(k == k ? k : 0, -2e9, 2e9);
}

/* where an anchor puts what's in it, and how the text goes by it (wp:inline, wp:anchor) */
static void anchor_in(const Node *n, Drawn *w)
{
	static const char *const room[] = {"distL", "distT", "distR", "distB"};
	const Node *h = kid(n, "positionH"), *v = kid(n, "positionV"), *sq = kid(n, "wrapSquare") ? kid(n, "wrapSquare") : kid(n, "wrapTight") ? kid(n, "wrapTight") : kid(n, "wrapThrough");
	const char *t = at(n, "behindDoc"), *x, *y;
	if (!is(n, "anchor"))
		return;
	w->go = sq ? AROUND : kid(n, "wrapTopAndBottom") ? ABOVE_BELOW : t && (*t == '1' || *t == 't') ? BEHIND : IN_FRONT;
	t = at(sq, "wrapText");
	w->side = !t || !strcmp(t, "bothSides") ? BOTH_SIDES : !strcmp(t, "left") ? LEFT_ONLY : !strcmp(t, "right") ? RIGHT_ONLY : WIDER_ONLY;
	for (int i = 0; i < 4; i++)
		w->room[i] = (float)clampd(at_num(n, room[i], 0) / EMU, 0, 1000);
	w->hof = (uint8_t)from_in(at(h, "relativeFrom")), w->vof = (uint8_t)from_in(at(v, "relativeFrom"));
	w->hat = (uint8_t)end_in(text_of(kid(h, "align"))), w->vat = (uint8_t)end_in(text_of(kid(v, "align")));
	x = text_of(kid(h, "posOffset")), y = text_of(kid(v, "posOffset"));
	w->s->x = x ? strtod(x, NULL) / EMU : 0, w->s->y = y ? strtod(y, NULL) / EMU : 0;
	if ((t = at(n, "simplePos")) && (*t == '1' || *t == 't'))
		w->hof = w->vof = OF_PAGE, w->hat = w->vat = PLACED, w->s->x = at_num(kid(n, "simplePos"), "x", 0) / EMU, w->s->y = at_num(kid(n, "simplePos"), "y", 0) / EMU;
	w->z = height_in(at(n, "relativeHeight"));
}

static int sound(double v, double far) { return v == v && v > -far && v < far; }

static void drawn_put(In *in, Para *p, const Look *now, Drawn *w)
{
	Look l = *now;
	Shape *s = w->s;
	double *all[] = {&s->x, &s->y, &s->w, &s->h, &s->turn};
	for (int i = 0; i < 5; i++)
		*all[i] = sound(*all[i], 20000) ? *all[i] : 0;
	s->w = s->w < 0 ? 0 : s->w, s->h = s->h < 0 ? 0 : s->h;
	l.link = 0, l.pic = l.field = 0, l.drawn = (uint16_t)doc_drawn(in->d, w);
	if (l.drawn)
		para_add(p, OBJECT, 3, doc_look(in->d, &l));
}

/* what was a group, in the paragraph one by one: each at its own place in it. at: where the group itself goes, how big it is. When text
   goes round it, or it's in its line, something that isn't seen takes its room */
static void many_put(In *in, Para *p, const Look *now, Many *m, Drawn *at_)
{
	int room = at_->go == IN_LINE || at_->go == AROUND || at_->go == ABOVE_BELOW;
	for (int i = 0; i < m->n; i++) {
		Drawn *w = m->w[i];
		double x = w->s->x, y = w->s->y;
		w->go = room ? IN_FRONT : at_->go, w->z = at_->z;
		w->hof = at_->hof, w->vof = at_->vof, w->hat = at_->hat, w->vat = at_->vat, w->s->x = at_->s->x, w->s->y = at_->s->y;
		if (at_->go == IN_LINE)   /* (from the line's top: it's as tall as what isn't seen) */
			w->hof = w->vof = OF_LINE, w->hat = w->vat = PLACED, w->s->x = x, w->s->y = y;
		drawn_put(in, p, now, w);
		if (at_->go != IN_LINE) {   /* (its page may not be known yet) */
			if (!(in->part = realloc(in->part, (size_t)(in->npart + 1) * sizeof *in->part)))
				abort();
			in->part[in->npart++] = (GroupPart){w, x, y, at_->s->w, at_->s->h, 0};
		}
	}
	if (room && m->n)
		drawn_put(in, p, now, at_);
	else
		drawn_free(at_);
	free(m->w);
}

static void drawing_in(In *in, const Node *dr, Para *p, const Look *now)
{
	for (const Node *n = dr->kid; n; n = n->next) {
		const Node *gd = kid_at(n, "graphic/graphicData"), *e = kid(n, "extent");
		double cx = at_num(e, "cx", 0), cy = at_num(e, "cy", 0);
		if (gd && gd->took >= KEPT_FROM) {
			Drawn *w = gd->took > KEPT_FROM ? drawn_new(SH_SHAPE, clampd(cx / EMU, 4, 3000), clampd(cy / EMU, 4, 3000)) : NULL;
			if (w) {
				Kept *k = in->d->kept[(w->kept = gd->took - KEPT_FROM) - 1];
				k->w = w->s->w, k->h = w->s->h;
				w->s->x = w->s->y = 0, called(w->s, kid(n, "docPr")), anchor_in(n, w), drawn_put(in, p, now, w);
			} else
				in->d->lost |= LOST_SHAPES;
			continue;
		}
		for (const Node *k = gd ? gd->kid : NULL; k; k = k->next) {
			if (is(k, "pic")) {   /* (in its line, wherever it's anchored) */
				Look l = *now;
				l.link = 0;
				if (picture(in, at(kid_at(k, "blipFill/blip"), "r:embed"), cx, cy, &l))
					para_add(p, OBJECT, 3, doc_look(in->d, &l));
				else
					in->d->lost |= LOST_SHAPES;
			} else if (is(k, "wsp")) {
				Drawn *w = shape_in(in, k, NULL, cx / EMU, cy / EMU);
				w->s->x = w->s->y = 0, called(w->s, kid(n, "docPr")), anchor_in(n, w);
				drawn_put(in, p, now, w);
			} else if (is(k, "wgp") || is(k, "wpc")) {
				Many m = {0};
				Group g = is(k, "wgp") ? art_group(&in->art, kid(k, "grpSpPr"), NULL) : (Group){.w = cx / EMU, .h = cy / EMU, .sx = 1, .sy = 1};
				Drawn *w = drawn_new(SH_SHAPE, cx / EMU, cy / EMU);
				g.sx *= g.w > 0 && cx > 0 ? cx / EMU / g.w : 1, g.sy *= g.h > 0 && cy > 0 ? cy / EMU / g.h : 1;
				g.ox = g.oy = 0, g.w = cx / EMU, g.h = cy / EMU;
				anchor_in(n, w), group_in(in, k, &g, &m, 0), many_put(in, p, now, &m, w);
			} else if (k->name)
				in->d->lost |= LOST_SHAPES;
		}
	}
}

/* ---------- as Word had them before 2010: VML ---------- */

/* one of a style's ("position:absolute;width:12pt"), in out */
static const char *of_style(const char *style, const char *key, char *out, size_t n)
{
	size_t l = strlen(key);
	*out = 0;
	for (const char *p = style; p && *p; p = strchr(p, ';') ? strchr(p, ';') + 1 : NULL) {
		p += strspn(p, " \t\n");
		if (strncmp(p, key, l) || p[l + strspn(p + l, " ")] != ':')
			continue;
		p += l + strspn(p + l, " ") + 1, p += strspn(p, " ");
		snprintf(out, n, "%.*s", (int)strcspn(p, ";"), p);
	}
	return *out ? out : NULL;
}

static double vml_len(const char *v, double other)   /* (points) */
{
	char *e;
	double k = v ? strtod(v, &e) : 0;
	if (!v || e == v || !sound(k, 1e9))
		return other;
	return !strncmp(e, "in", 2) ? k * 72 : !strncmp(e, "cm", 2) ? k * 72 / 2.54 : !strncmp(e, "mm", 2) ? k * 72 / 25.4 : !strncmp(e, "px", 2) ? k * 0.75 : !strncmp(e, "pc", 2) ? k * 12 : k;
}

static double style_len(const char *style, const char *key, double other)
{
	char t[64];
	return vml_len(of_style(style, key, t, sizeof t), other);
}

static uint32_t vml_color(const char *v, uint32_t other)
{
	static const struct { const char *n; uint32_t c; } k[] = {{"black", 0}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"gray", 0x808080}, {"silver", 0xc0c0c0}, {"navy", 0x000080}, {"maroon", 0x800000}, {"teal", 0x008080}, {"purple", 0x800080}, {"olive", 0x808000}, {"lime", 0x00ff00},
		{"aqua", 0x00ffff}, {"fuchsia", 0xff00ff}};
	if (!v)
		return other;
	size_t n = strcspn(v, " [");
	if (*v == '#' && n == 7)
		return (uint32_t)strtoul(v + 1, NULL, 16);
	if (*v == '#' && n == 4) {   /* (#f00) */
		uint32_t c = (uint32_t)strtoul(v + 1, NULL, 16);
		return (c >> 8 & 15) * 0x110000 | (c >> 4 & 15) * 0x1100 | (c & 15) * 0x11;
	}
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (strlen(k[i].n) == n && !strncasecmp(k[i].n, v, n))
			return k[i].c;
	return other;
}

static const char *vml_geom(int spt)
{
	static const struct { int n; const char *g; } k[] = {{2, "roundRect"}, {3, "ellipse"}, {4, "diamond"}, {5, "triangle"}, {6, "rtTriangle"}, {7, "parallelogram"}, {8, "trapezoid"}, {9, "hexagon"}, {10, "octagon"}, {11, "plus"}, {12, "star5"}, {13, "rightArrow"}, {15, "homePlate"}, {16, "cube"}, {20, "line"}, {22, "can"}, {23, "donut"},
		{32, "straightConnector1"}, {33, "bentConnector2"}, {34, "bentConnector3"}, {37, "curvedConnector2"}, {38, "curvedConnector3"}, {55, "chevron"}, {56, "pentagon"}, {58, "star8"}, {59, "star16"}, {60, "star32"}, {61, "wedgeRectCallout"}, {62, "wedgeRoundRectCallout"}, {63, "wedgeEllipseCallout"}, {66, "leftArrow"}, {67, "downArrow"},
		{68, "upArrow"}, {69, "leftRightArrow"}, {70, "upDownArrow"}, {73, "lightningBolt"}, {74, "heart"}, {85, "leftBracket"}, {86, "rightBracket"}, {87, "leftBrace"}, {88, "rightBrace"}, {92, "star24"}, {94, "notchedRightArrow"}, {96, "smileyFace"}, {110, "flowChartDecision"}, {111, "flowChartInputOutput"}, {114, "flowChartDocument"},
		{116, "flowChartTerminator"}, {117, "flowChartPreparation"}, {120, "flowChartConnector"}, {132, "flowChartMagneticDisk"}, {176, "flowChartAlternateProcess"}, {183, "sun"}, {184, "moon"}, {187, "star4"}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (k[i].n == spt)
			return k[i].g;
	return "rect";
}

/* its own path ("m0,0l100,0r0,50xe"), in the coordinates it has: only one that says its numbers outright */
static void vml_path(Shape *s, const char *p, const char *size)
{
	double w = 1000, h = 1000, x = 0, y = 0;
	if (!p || strpbrk(p, "@#") || (size && sscanf(size, "%lf , %lf", &w, &h) != 2) || w <= 0 || h <= 0)
		return;
	for (char op = 0; *p;) {
		double q[6] = {0};
		p += strspn(p, " \t\n");
		if (!strncmp(p, "nf", 2) || !strncmp(p, "ns", 2)) {
			p += 2;
			continue;
		}
		if (isalpha((unsigned char)*p))
			op = *p++;
		if (op == 'x')
			path_point(s, 0, 0, P_CLOSE);
		if (!op || !strchr("mlcrtv", op)) {
			p += strcspn(p, "mlcrtvx"), op = *p ? op : 0;
			if (!*p)
				break;
			continue;
		}
		int need = strchr("cv", op) ? 6 : 2, some = 0;
		for (int i = 0; i < need; i++) {   /* (one left out is 0) */
			char *e;
			p += strspn(p, " ");
			q[i] = strtod(p, &e), some |= e > p, p = e + strspn(e, " ");
			if (*p == ',' && i + 1 < need)
				p++, some = 1;
		}
		if (strchr("rtv", op))
			for (int i = 0; i < need; i += 2)
				q[i] += x, q[i + 1] += y;
		for (int i = 0; i < need; i++)
			q[i] = clampd(q[i], -1e7, 1e7);
		if (need == 6)
			path_curve(s, x / w, y / h, (const double[]){q[0] / w, q[1] / h, q[2] / w, q[3] / h, q[4] / w, q[5] / h});
		else
			path_point(s, q[0] / w, q[1] / h, op == 'm' || op == 't' ? P_MOVE : P_LINE);
		x = q[need - 2], y = q[need - 1];
		op = op == 'm' ? 'l' : op == 't' ? 'r' : op;
		if (*p == ',')
			p++;
		else if (!some)
			p += *p != 0 && !isalpha((unsigned char)*p);
	}
}

static int yes(const char *v, int other) { return v ? *v == 't' || *v == '1' || !strcmp(v, "on") : other; }

/* letters drawn as big as their box (a page's "DRAFT"): a text in it */
static void letters_drawn(In *in, Drawn *w, const Node *tp, uint32_t c, double clear)
{
	Doc *d = in->d;
	Look l = d->style[ST_NORMAL].look;
	Set k = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR, .align = A_CENTER};
	const char *t = at(tp, "string"), *st = at(tp, "style");
	char f[64];
	if (!t || !*t)
		return;
	if (of_style(st, "font-family", f, sizeof f)) {
		size_t n = strcspn(f + (*f == '"' || *f == '\''), "\"',;");
		memmove(f, f + (*f == '"' || *f == '\''), n), f[n] = 0, look_font(&l, f);
	}
	l.flags = of_style(st, "font-weight", f, sizeof f) && !strcmp(f, "bold") ? L_BOLD : 0;
	l.size = 200, l.link = 0, l.back = AUTO_COLOR, l.color = 0;
	for (int i = 0; i < 24; i += 8)   /* (seen through: as it'd be on white) */
		l.color |= (uint32_t)((c >> i & 255) * (1 - clear) + 255 * clear + 0.5) << i;
	double wide = look_width(&l, t, (int)strlen(t));
	l.size = (uint16_t)clampd(fmin(200 * w->s->w * 0.98 / (wide > 1 ? wide : 1), w->s->h * 1.7), 4, 1600);
	int text = doc_text(d);
	words_begin(d, text, doc_look(d, &l), doc_set(d, &k)), para_add(&d->text[text].p[0], t, (int)strlen(t), doc_look(d, &l));
	w->text = text, w->s->valign = 1, w->s->in[0] = w->s->in[1] = w->s->in[2] = w->s->in[3] = 0;
	w->s->fill = (Paint){0}, w->s->line = AUTO_COLOR, strcpy(w->s->geom, "rect"), w->s->fit = FIT_NONE;
}

static void vml_look(In *in, const Node *n, Drawn *w)   /* (its fill, line and text) */
{
	static const struct { const char *n; int k; } tips[] = {{"block", TIP_ARROW}, {"classic", TIP_ARROW}, {"open", TIP_OPEN}, {"oval", TIP_ROUND}, {"diamond", TIP_DIAMOND}};
	Shape *s = w->s;
	const Node *f = kid(n, "fill"), *k = kid(n, "stroke"), *tb = kid(n, "textbox"), *tx = kid(tb, "txbxContent"), *tp = kid(n, "textpath");
	const char *v = at(f, "opacity") ? at(f, "opacity") : at(n, "opacity");
	uint32_t c = vml_color(at(n, "fillcolor") ? at(n, "fillcolor") : at(f, "color"), 0xffffff);
	double clear = 1 - clampd(v && *v ? strtod(v, NULL) / (v[strlen(v) - 1] == 'f' ? 65536 : strchr(v, '%') ? 100 : 1) : 1, 0, 1);
	if (yes(at(n, "filled"), yes(at(f, "on"), 1)) && !geom_open(s->geom)) {
		s->fill = paint_solid(c), s->fill.clear = (uint8_t)(clear * 100);
		if ((v = at(f, "type")) && !strncmp(v, "gradient", 8))
			s->fill = (Paint){.kind = strstr(v, "adial") ? PAINT_ROUND : PAINT_SHADE, .nstop = 2, .c = c, .angle = (int16_t)(90 - (int)clampd(at_num(f, "angle", 0), -360, 360)), .stop = {{c, 0}, {vml_color(at(f, "color2"), 0xffffff), 100}}, .clear = s->fill.clear};
		else if (v && (!strcmp(v, "frame") || !strcmp(v, "tile")) && at(f, "r:id")) {
			int pic = picture_by(in, at(f, "r:id"));
			s->fill = pic ? (Paint){.kind = PAINT_PIC, .pic = pic} : s->fill;
		}
	}
	if (yes(at(n, "stroked"), yes(at(k, "on"), 1)))
		s->line = vml_color(at(n, "strokecolor") ? at(n, "strokecolor") : at(k, "color"), 0), s->line_w = (float)clampd(vml_len(at(n, "strokeweight") ? at(n, "strokeweight") : at(k, "weight"), 0.75), 0.25, 100);
	if ((v = at(k, "dashstyle")) && strcmp(v, "solid"))
		s->dash = strstr(v, "ash") ? 1 : 2;
	for (int e = 0; e < 2; e++)
		for (size_t i = 0; (v = at(k, e ? "endarrow" : "startarrow")) && i < sizeof tips / sizeof *tips; i++)
			if (!strcmp(tips[i].n, v))
				*(e ? &s->tip1 : &s->tip0) = (uint8_t)tips[i].k;
	s->shadow = kid(n, "shadow") && yes(at(kid(n, "shadow"), "on"), 0);
	if ((v = at(tb, "inset")))
		for (int i = 0; i < 4 && v; i++, v = strchr(v, ',') ? strchr(v, ',') + 1 : NULL)
			s->in[i] = (float)clampd(vml_len(v, s->in[i]), 0, 1000);
	char t[64];
	if (of_style(at(tb, "style"), "mso-fit-shape-to-text", t, sizeof t) && *t == 't')
		s->fit = FIT_GROW;
	if (of_style(at(n, "style"), "v-text-anchor", t, sizeof t))
		s->valign = !strncmp(t, "middle", 6) ? 1 : !strncmp(t, "bottom", 6) ? 2 : 0;
	if (tp)
		letters_drawn(in, w, tp, c, clear);
	else
		words_on(in, w, tx ? tx->took : 0, AUTO_COLOR);
	if (geom_open(s->geom) && !w->text)
		s->kind = SH_LINE;
}

/* one of them; g: the group it's in, whose measures its are in. NULL: it isn't one, or it's a picture (in *pic: its node) */
static Drawn *vml_one(In *in, const Node *n, const Group *g, const Node **pic)
{
	const char *st = at(n, "style"), *v = at(n, "type"), *type = v && strrchr(v, 't') ? strrchr(v, 't') + 1 : NULL;
	char t[64];
	double q[4] = {0};
	int line = is(n, "line"), spt = type ? atoi(type) : (int)clampd(at_num(n, "spt", 0), 0, 1000);
	if ((!is(n, "shape") && !is(n, "rect") && !is(n, "roundrect") && !is(n, "oval") && !line && !is(n, "polyline")) || (of_style(st, "visibility", t, sizeof t) && !strcmp(t, "hidden")))
		return NULL;
	if (kid(n, "imagedata") && !g) {
		*pic = n;
		return NULL;
	}
	Drawn *w = drawn_new(SH_SHAPE, style_len(st, "width", 0), style_len(st, "height", 0));
	Shape *s = w->s;
	s->x = style_len(st, g ? "left" : "margin-left", 0), s->y = style_len(st, g ? "top" : "margin-top", 0);
	snprintf(s->geom, sizeof s->geom, "%s", is(n, "oval") ? "ellipse" : is(n, "roundrect") ? "roundRect" : line ? "line" : is(n, "shape") ? vml_geom(spt) : "rect");
	if (is(n, "roundrect") && (v = at(n, "arcsize")))
		s->nadj = 1, s->adj[0] = (int)(clampd(strtod(v, NULL) / (strchr(v, 'f') ? 65536 : strchr(v, '%') ? 100 : 1), 0, 0.5) * 1e5);
	if (line) {
		for (int i = 0; i < 2; i++)
			if ((v = at(n, i ? "to" : "from")))
				q[2 * i] = vml_len(v, 0), q[2 * i + 1] = strchr(v, ',') ? vml_len(strchr(v, ',') + 1, 0) : 0;
		s->x += q[0] < q[2] ? q[0] : q[2], s->y += q[1] < q[3] ? q[1] : q[3], s->w = fabs(q[2] - q[0]), s->h = fabs(q[3] - q[1]), s->flipx = q[2] < q[0], s->flipy = q[3] < q[1];
	}
	if (is(n, "shape") && !type && at(n, "path"))
		vml_path(s, at(n, "path"), at(n, "coordsize"));
	if (of_style(st, "flip", t, sizeof t))
		s->flipx ^= strchr(t, 'x') != NULL, s->flipy ^= strchr(t, 'y') != NULL;
	if (of_style(st, "rotation", t, sizeof t))
		s->turn = strtod(t, NULL) / (strstr(t, "fd") ? 65536 : 1), s->turn = sound(s->turn, 1e6) ? fmod(fmod(s->turn, 360) + 360, 360) : 0;
	called(s, n);
	if ((v = at(n, "id")) && !*s->name && *v != '_')
		text_whole(s->name, sizeof s->name, v, strlen(v));
	if (kid(n, "imagedata")) {
		int p = picture_by(in, at(kid(n, "imagedata"), "r:id"));
		s->fill = (Paint){.kind = PAINT_PIC, .pic = p}, in->d->lost |= p ? 0 : LOST_SHAPES;
	} else
		vml_look(in, n, w);
	art_group_on(g, s);
	return w;
}

static Group vml_group(const Node *n, const Group *up, double x, double y, double w, double h)
{
	double o[2] = {0, 0}, z[2] = {1000, 1000};
	if (at(n, "coordorigin"))
		(void)sscanf(at(n, "coordorigin"), "%lf , %lf", &o[0], &o[1]);
	if (at(n, "coordsize"))
		(void)sscanf(at(n, "coordsize"), "%lf , %lf", &z[0], &z[1]);
	return (Group){.up = up, .ox = x, .oy = y, .w = w, .h = h, .cx = o[0], .cy = o[1], .sx = z[0] > 0 ? w / z[0] : 1, .sy = z[1] > 0 ? h / z[1] : 1};
}

static void vml_many(In *in, const Node *n, const Group *g, Many *m, int deep)
{
	for (const Node *k = n->kid; k && deep < 30; k = k->next)
		if (is(k, "group")) {
			const char *st = at(k, "style");
			Group own = vml_group(k, g, style_len(st, "left", 0), style_len(st, "top", 0), style_len(st, "width", 0), style_len(st, "height", 0));
			vml_many(in, k, &own, m, deep + 1);
		} else {
			const Node *pic = NULL;
			Drawn *w = vml_one(in, k, g, &pic);
			if (w)
				many_add(m, w);
		}
}

static void vml_place(const Node *n, Drawn *w)   /* (where it goes, as its style has it) */
{
	static const char *const room[] = {"mso-wrap-distance-left", "mso-wrap-distance-top", "mso-wrap-distance-right", "mso-wrap-distance-bottom"};
	const char *st = at(n, "style"), *wrap = at(kid(n, "wrap"), "type"), *v = at(kid(n, "wrap"), "side");
	char t[64];
	if (!of_style(st, "position", t, sizeof t) || strcmp(t, "absolute")) {
		w->s->x = w->s->y = 0;
		return;
	}
	w->z = height_in(of_style(st, "z-index", t, sizeof t));
	w->go = !wrap || !strcmp(wrap, "none") ? w->z < 0 ? BEHIND : IN_FRONT : !strcmp(wrap, "topAndBottom") ? ABOVE_BELOW : AROUND;
	w->side = !v || !strcmp(v, "both") ? BOTH_SIDES : !strcmp(v, "left") ? LEFT_ONLY : !strcmp(v, "right") ? RIGHT_ONLY : WIDER_ONLY;
	for (int i = 0; i < 4; i++)
		w->room[i] = (float)clampd(style_len(st, room[i], i & 1 ? 0 : 9), 0, 1000);
	w->hof = (uint8_t)from_in(of_style(st, "mso-position-horizontal-relative", t, sizeof t)), w->hat = (uint8_t)end_in(of_style(st, "mso-position-horizontal", t, sizeof t));
	w->vof = (uint8_t)from_in(of_style(st, "mso-position-vertical-relative", t, sizeof t)), w->vat = (uint8_t)end_in(of_style(st, "mso-position-vertical", t, sizeof t));
}

static void vml_in(In *in, const Node *pict, Para *p, const Look *now, int kept)   /* (kept: the object it's the picture of) */
{
	for (const Node *n = pict->kid; n; n = n->next) {
		const Node *pic = NULL;
		const char *st = at(n, "style");
		if (is(n, "group")) {
			Many m = {0};
			Drawn *w = drawn_new(SH_SHAPE, style_len(st, "width", 0), style_len(st, "height", 0));
			w->s->x = style_len(st, "margin-left", 0), w->s->y = style_len(st, "margin-top", 0);
			Group g = vml_group(n, NULL, 0, 0, w->s->w, w->s->h);
			vml_place(n, w), vml_many(in, n, &g, &m, 0), many_put(in, p, now, &m, w);
			continue;
		}
		Drawn *w = vml_one(in, n, NULL, &pic);
		if (pic) {
			Look l = *now;
			l.link = 0;
			if (picture(in, at(kid(pic, "imagedata"), "r:id"), style_len(st, "width", 0) * EMU, style_len(st, "height", 0) * EMU, &l))
				l.kept = (uint16_t)kept, kept = 0, para_add(p, OBJECT, 3, doc_look(in->d, &l));
			else
				in->d->lost |= LOST_SHAPES;
		} else if (w) {
			vml_place(n, w);
			if (yes(at(n, "hr"), 0)) {   /* (a line across the page) */
				w->go = IN_LINE, w->s->line = AUTO_COLOR;
				if (w->s->w <= 0) {
					if (!(in->part = realloc(in->part, (size_t)(in->npart + 1) * sizeof *in->part)))
						abort();
					in->part[in->npart++] = (GroupPart){.w = w, .wide = clampd(at_num(n, "hrpct", 1000), 1, 1000) / 1000};
				}
			}
			drawn_put(in, p, now, w);
		}
	}
	in->d->lost |= kept ? LOST_OBJECTS : 0;   /* (it has no picture to stand for it) */
}

/* ---------- notes ---------- */

static int numbered_by(const char *v)
{
	static const char *const n[] = {"lowerLetter", "upperLetter", "lowerRoman", "upperRoman"};
	for (int i = 0; v && i < 4; i++)
		if (!strcmp(v, n[i]))
			return N_LOWER + i;
	return N_DECIMAL;
}

/* a note's number come to in the text: the note, its text to be read later. Its number + 1 */
static int note_met(In *in, int end, const char *id)
{
	int n = id ? doc_note(in->d, end, NULL) : 0;
	if (!n)
		return 0;
	if (!(in->nref & 63) && !(in->ref = realloc(in->ref, (size_t)(in->nref + 64) * sizeof *in->ref)))
		abort();
	snprintf(in->ref[in->nref].id, sizeof in->ref->id, "%.31s", id), in->ref[in->nref++].note = n;
	return n;
}

/* the paragraphs of a part of the document, as they're read */
typedef struct {
	In *in;
	Doc *d;
	const char *name;                /* (the part) */
	int text;                        /* (which of the document's texts they go in) */
	Text *b;                         /* (that text: d->text may move) */
	Para *p;                         /* (the paragraph we're in, or NULL) */
	int skip;                        /* (how deep in something that's left out) */
	/* a paragraph's */
	int inp, ppr, bord, tabs, breaks;   /* (in it; in its settings, their lines, their tab stops; breaks: a page has ended: 2, the next one is on another) */
	char pstyle[64];
	Ops pp, mark;                    /* (what its settings say; and of its end's letters) */
	uint16_t rev[2], end;            /* (the change we're in: put in, taken out; and this paragraph's end's) */
	/* its letters' */
	int inr, rpr, in_t, hide, own;   /* (own: a note whose own mark comes next) */
	char rstyle[64];
	Ops rp;
	uint32_t link;
	Look now;
	const WStyle *normal;
	/* fields, one in another */
	Fld fld[8]; int nfld, instr;
	char field_link[LINK_MOST];
	/* a table's */
	TableIn *tab;
	int one, nested, ntab, nrows, *rows;   /* (one: it's all there is, a table in a cell so wide; nested: how deep in others that aren't kept; ntab: which one it is; nrows: how many each of them has, in rows; -1: not counted yet) */
	int tcell, tcb, shaded;          /* (in a cell; in its lines, 1, or a cell's, 2; the cell says what's behind it) */
	Styled ts;
	CellLook cell;
	/* the page's */
	int sect, kinds;                 /* (kinds: how notes are numbered is being said, 1 + end) */
} Body;

static int skipped(const Body *u)   /* (in a field's instructions, or in what it shows, which we work out ourselves) */
{
	return u->nfld > 0 && !(u->fld[u->nfld - 1].kind == 1 && u->fld[u->nfld - 1].keep);
}

static void look_there(Body *u)   /* (in now: how what's written there looks) */
{
	look_now(u->in, u->pstyle, *u->rstyle ? u->rstyle : NULL, u->tab && !u->nested ? u->ts.style : NULL, u->tab && u->ts.style ? parts_at(&u->ts, u->tab, u->cell.across) : 0, u->normal, &u->rp, &u->now, &u->hide);
	u->now.link = u->link ? u->link : *u->field_link ? doc_word(u->d, u->field_link) : 0, u->now.rev = u->rev[1] ? u->rev[1] : u->rev[0];
}

static void words_in_body(Body *u, const Xml *x)
{
	Doc *d = u->d;
	if (u->instr && u->nfld) {
		size_t at = strlen(u->fld[u->nfld - 1].what);
		text_whole(u->fld[u->nfld - 1].what + at, sizeof u->fld->what - at, x->text, x->ntext);
	} else if (u->in_t && u->p && u->hide && !skipped(u) && !u->skip)
		d->lost |= LOST_UNSEEN;
	else if (u->in_t && u->p && !skipped(u) && !u->skip) {
		look_there(u);
		if (u->own)
			text_whole(d->note[u->own - 1].own, sizeof d->note->own, x->text, x->ntext), u->own = 0;
		else
			para_add(u->p, x->text, (int)x->ntext, doc_look(d, &u->now));
	}
}

/* put in or taken out, on the record (what's moved: out of one place, into another) */
static void change_in(Body *u, const Xml *x, const char *n, int go)
{
	Doc *d = u->d;
	int out = *n == 'd' || n[4] == 'F';
	if (!u->inp)   /* (rows, or what's between paragraphs) */
		d->lost |= go && u->tab ? LOST_FORMAT : 0;
	else if (u->ppr)
		u->end = go ? doc_rev(d, out, xml_at(x, "author"), xml_at(x, "date")) : u->end;
	else if (go || u->rev[out])
		u->rev[out] = go ? doc_rev(d, out, xml_at(x, "author"), xml_at(x, "date")) : 0;
}

static int body_in(In *in, Xml *x, const char *name, int text, const char *until, int begun);

static int table_in(Body *u, Xml *x, int go)   /* (it begins, or ends. 1: it was all we were to read) */
{
	Doc *d = u->d;
	if (go && u->tab && !u->nested && u->in->inner < 6) {
		int inner = doc_text(d), wide = u->tab->c < u->tab->nwidth ? u->tab->width[u->tab->c] - 2 * u->tab->pad : 0;
		u->in->inner++, (void)body_in(u->in, x, NULL, inner, NULL, wide > 0 ? wide : 1440), u->in->inner--;
		u->b = &d->text[u->text];   /* (there are more of them now) */
		cells_put(d, u->text, inner, u->tab->r < 0 ? 0 : u->tab->r, u->tab->c), u->p = NULL, u->inp = 0;
	} else if (go && u->tab)
		u->nested++, d->lost |= LOST_TABLES;
	else if (go) {
		u->tab = tablein_new(u->b->n), u->ts = (Styled){.look = BY_FIRST_ROW, .bands = {1, 1}}, u->ntab++;
	} else if (u->nested)
		u->nested--;
	else if (u->tab) {
		tablein_end(d, u->b, u->tab, u->one ? u->one : (int)((d->page.w - d->page.left - d->page.right) * 20));
		u->tab = NULL;
		if (u->one)
			return 1;
	}
	return 0;
}

static void table_style(Body *u, const Xml *x)
{
	u->ts.style = style_by(u->in, xml_at(x, "val"), 't');
	int deep = 0, line = 0, bands[2] = {0, 0};
	for (const WStyle *w = u->ts.style; w && deep++ < 24; w = *w->base ? style_by(u->in, w->base, 't') : NULL) {   /* (the nearest that says) */
		if (w->line && !line)
			line = u->tab->line = w->line, u->tab->color = w->color;
		for (int i = 0; i < 2; i++)
			if (!bands[i] && w->bands[i] > 0)
				bands[i] = u->ts.bands[i] = w->bands[i];
	}
}

static void table_parts(Body *u, const Xml *x)   /* (which of its parts stand out) */
{
	const char *v;
	static const char *const by[] = {"firstRow", "lastRow", "firstColumn", "lastColumn", "noHBand", "noVBand"};
	if ((v = xml_at(x, "val")))
		u->ts.look = (int)strtoul(v, NULL, 16);
	for (int i = 0; i < 6; i++)
		if ((v = xml_at(x, by[i])))
			u->ts.look = *v == '1' || *v == 't' || !strcmp(v, "on") ? u->ts.look | BY_FIRST_ROW << i : u->ts.look & ~(BY_FIRST_ROW << i);
	if (u->ts.style && u->ts.look & BY_LAST_ROW) {
		if (u->nrows < 0 && u->name)
			u->rows = rows_in(u->in, u->name, &u->nrows);
		u->ts.rows = u->rows && u->ntab <= u->nrows ? u->rows[u->ntab - 1] : 0;
	}
}

static void cell_in(Body *u, int go)   /* (it begins, or ends) */
{
	if (go) {
		u->tab->r = u->tab->r < 0 ? 0 : u->tab->r;
		u->cell = (CellLook){1, 1, 0, 0, AUTO_COLOR};
		u->tcell = 1, u->shaded = 0;
	} else {
		if (!u->shaded && u->ts.style)
			u->cell.fill = parts_fill(u->in, u->ts.style, parts_at(&u->ts, u->tab, u->cell.across));
		tablein_cell(u->tab, u->cell), u->tab->c += u->cell.across, u->tcell = 0;
	}
}

static void table_lines(Body *u, const Xml *x, const char *n)
{
	uint32_t c = 0;
	int w = border(x, &c);
	if (u->tcb == 1 && (!strcmp(n, "insideH") || !strcmp(n, "bottom") || !strcmp(n, "top")))
		u->tab->line = w ? w : !strcmp(n, "insideH") ? 0 : u->tab->line, u->tab->color = w ? c : u->tab->color;
	else if (u->tcb == 2 && w && !u->tab->line)
		u->tab->line = w, u->tab->color = c;
}

/* what a table, its rows and its cells say of themselves. 0: it's something else */
static int table_part(Body *u, const Xml *x, const char *n, int go)
{
	const char *v;
	if (!u->tab || u->nested)
		return 0;
	if (!strcmp(n, "tblStyle") && go)
		table_style(u, x);
	else if (go && !strcmp(n, "tblLook"))
		table_parts(u, x);
	else if (go && !strcmp(n, "gridCol")) {
		if (u->tab->nwidth < 63)
			u->tab->width[u->tab->nwidth++] = num_at(x, "w", 0);
	} else if (go && !strcmp(n, "tr")) {
		u->tab->r++, u->tab->c = 0, u->tcell = 0;
	} else if (go && !strcmp(n, "gridBefore"))
		u->tab->c = num_at(x, "val", 0) > 0 && num_at(x, "val", 0) < 60 ? num_at(x, "val", 0) : 0;
	else if (go && !strcmp(n, "trHeight")) {
		if (u->tab->r >= 0 && u->tab->r < 2048)
			u->tab->height[u->tab->r] = num_at(x, "val", 0);
	} else if (go && !strcmp(n, "tblHeader"))
		u->tab->head |= u->tab->r == 0;
	else if (!strcmp(n, "tc"))
		cell_in(u, go);
	else if (go && u->tcell && !u->inp && !strcmp(n, "gridSpan"))
		u->cell.across = (uint8_t)(num_at(x, "val", 1) < 1 ? 1 : num_at(x, "val", 1) > 63 ? 63 : num_at(x, "val", 1));
	else if (go && u->tcell && !u->inp && !strcmp(n, "vMerge"))
		u->cell.gone = (v = xml_at(x, "val")) && !strcmp(v, "restart") ? 0 : 2;
	else if (go && u->tcell && !u->inp && !strcmp(n, "vAlign"))
		u->cell.valign = (v = xml_at(x, "val")) && !strcmp(v, "center") ? 1 : v && !strcmp(v, "bottom") ? 2 : 0;
	else if (go && !u->inp && !strcmp(n, "shd")) {
		if (u->tcell)
			u->cell.fill = shade(x), u->shaded = 1;
	} else if (!u->inp && (!strcmp(n, "tblBorders") || !strcmp(n, "tcBorders")))
		u->tcb = go ? *(n + 1) == 'b' ? 1 : 2 : 0;
	else if (go && u->tcb)
		table_lines(u, x, n);
	else if (go && !u->inp && u->tab->r < 0 && !strcmp(n, "jc"))
		u->tab->align = (v = xml_at(x, "val")) && !strcmp(v, "center") ? A_CENTER : v && (!strcmp(v, "right") || !strcmp(v, "end")) ? A_END : A_START;
	else
		return 0;
	return 1;
}

static void para_begun(Body *u)
{
	u->p = text_push(u->b), u->inp = 1, u->inr = 0, u->link = 0, u->rev[0] = u->rev[1] = u->end = 0;
	if (u->tab)
		u->p->row = u->tab->r < 0 ? 0 : u->tab->r, u->p->col = u->tab->c;
	u->pp.n = u->rp.n = u->mark.n = 0, *u->pstyle = *u->rstyle = 0;
}

/* how it's set: its style, its list's indents, and what it says itself */
static Set para_set(Body *u, const WStyle *w, int m)
{
	Doc *d = u->d;
	Set s = d->style[m].set;
	if (u->tab && u->ts.style) {   /* (in a table: what the table's style sets, under what its own does) */
		s = (Set){.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
		ops_on(&u->in->defaults, NULL, &s, NULL), style_on(u->in, u->ts.style, NULL, &s, 0), parts_on(u->in, u->ts.style, u->nested ? 0 : parts_at(&u->ts, u->tab, u->cell.across), NULL, &s), style_on(u->in, w ? w : u->normal, NULL, &s, 0);
	}
	int numbered = 0;
	for (int i = 0; i < u->pp.n; i++)
		numbered |= u->pp.o[i].op == O_NUM || u->pp.o[i].op == O_LEVEL;
	if (numbered) {   /* (its list's indents, and then its own) */
		for (int i = 0; i < u->pp.n; i++)
			if (u->pp.o[i].op == O_NUM || u->pp.o[i].op == O_LEVEL) {
				Ops only = {&u->pp.o[i], 1, 1};
				ops_on(&only, NULL, &s, NULL);
			}
		if (s.list)
			s.left = d->list[s.list - 1].lv[s.level].left, s.first = -d->list[s.list - 1].lv[s.level].hang;
		else
			s.left = s.first = 0;
	}
	ops_on(&u->pp, NULL, &s, NULL);
	if (s.rtl)   /* (Word's "left" there is where it starts) */
		for (int i = 0; i < u->pp.n; i++)
			if (u->pp.o[i].op == O_ALIGN && u->pp.o[i].w)
				s.align = s.align == A_START ? A_START : A_END;
	s.style = (uint16_t)m, s.breaks |= u->breaks == 2;
	s.left = s.left < -7000 ? -7000 : s.left > 20000 ? 20000 : s.left;
	return s;
}

static void para_ended(Body *u)
{
	Doc *d = u->d;
	WStyle *w = style_by(u->in, u->pstyle, 'p');
	int m = w && w->mine >= 0 ? w->mine : ST_NORMAL, was = u->breaks;
	Set s = para_set(u, w, m);
	u->p->set = doc_set(d, &s), u->breaks = 0;
	u->rp.n = 0, *u->rstyle = 0;
	for (int i = 0; i < u->mark.n; i++)
		op_add(&u->rp, u->mark.o[i].op, u->mark.o[i].v, u->mark.o[i].w, u->mark.o[i].s);
	look_there(u);
	u->now.link = 0, u->now.rev = 0;
	u->p->look = doc_look(d, &u->now), u->p->rev = u->end;
	d->style[m].used = 1;
	if (was == 2 && !u->p->n && u->b->n > 1) {   /* (nothing after a page break: it's the next one that goes to the page) */
		para_free(&u->b->p[--u->b->n]);
		u->breaks = 2;
	}
	u->inp = 0, u->p = NULL;
}

/* what a section says: its page, its headers and footers */
static void section_part(Body *u, const Xml *x, const char *n)
{
	Doc *d = u->d;
	const char *v;
	if (u->kinds && !strcmp(n, "numFmt"))
		d->notes[u->kinds - 1] = numbered_by(xml_at(x, "val"));
	else if (!strcmp(n, "pgSz")) {
		double w = num_at(x, "w", 11906) / 20.0, h = num_at(x, "h", 16838) / 20.0;
		if (w >= 72 && h >= 72 && w < 4000 && h < 4000)
			d->page.w = w, d->page.h = h, d->page.across = w > h;
	} else if (!strcmp(n, "pgMar")) {
		Sheet *g = &d->page;
		g->left = num_at(x, "left", 1440) / 20.0, g->right = num_at(x, "right", 1440) / 20.0, g->top = abs(num_at(x, "top", 1440)) / 20.0, g->bottom = abs(num_at(x, "bottom", 1440)) / 20.0;
		g->head = num_at(x, "header", 720) / 20.0, g->foot = num_at(x, "footer", 720) / 20.0;
		if (g->left + g->right > g->w - 36)
			g->left = g->right = 36;
		if (g->top + g->bottom > g->h - 72)
			g->top = g->bottom = 36;
	} else if (!strcmp(n, "titlePg"))
		d->page.other_first = on(x);
	else if ((!strcmp(n, "headerReference") || !strcmp(n, "footerReference")) && xml_at(x, "id")) {
		v = xml_at(x, "type");
		int which = !v || !strcmp(v, "default") ? -1 : *v == 'e' ? 2 : 0;
		snprintf(which < 0 ? u->in->head[*n == 'f'] : u->in->other[which + (*n == 'f')], sizeof *u->in->head, "%.63s", xml_at(x, "id"));
	} else if (!strcmp(n, "cols") && num_at(x, "num", 1) > 1)
		d->lost |= LOST_SECTIONS;
}

static void letters_setting(Body *u, const Xml *x, const char *n)
{
	const char *v;
	if (!strcmp(n, "rStyle") && (v = xml_at(x, "val")))
		text_whole(u->rstyle, sizeof u->rstyle, v, strlen(v));
	else if (!strcmp(n, "shd"))
		op_add(&u->rp, O_BACK, (int32_t)shade(x), 0, NULL);
	else
		setting(u->in, x, n, &u->rp);
	for (int i = u->rp.n; i == u->rp.n && i; i = 0)
		if (u->rp.o[i - 1].op == O_HIDE)
			u->hide = u->rp.o[i - 1].v;
}

static void link_in(Body *u, const Xml *x, int go)
{
	Doc *d = u->d;
	const char *v;
	const Rel *r = go ? rel_by(u->in, xml_at(x, "id")) : NULL;
	Buf to = {0};
	u->link = 0;
	if (go) {
		if (r)
			buf_add(&to, r->to, strlen(r->to));
		if ((v = xml_at(x, "anchor")))
			buf_add(&to, "#", 1), buf_add(&to, v, strlen(v));
		u->link = to.n ? doc_word(d, to.p) : 0, d->lost |= *buf_str(&to) == '#' ? LOST_FIELDS : 0;
		free(to.p);
	}
}

static void field_put(Body *u, int kind)
{
	look_there(u);
	u->now.field = (uint16_t)kind, para_add(u->p, OBJECT, 3, doc_look(u->d, &u->now));
}

static void field_in(Body *u, const Xml *x, int go)   /* (one that says it all in one piece) */
{
	Doc *d = u->d;
	if (go && u->nfld < 8) {
		Fld *q = &u->fld[u->nfld++];
		*q = (Fld){.kind = 1};
		snprintf(q->what, sizeof q->what, "%s", xml_at(x, "instr") ? xml_at(x, "instr") : "");
		int fk = field_kind(q->what);
		q->keep = !fk, d->lost |= fk || strstr(q->what, "HYPERLINK") ? 0 : LOST_FIELDS;
		if (fk && u->p)
			field_put(u, fk);
	} else if (!go && u->nfld)
		u->nfld--;
}

static void field_part(Body *u, const char *v)   /* (one in pieces: what it is, what it shows, its end) */
{
	Doc *d = u->d;
	if (!strcmp(v, "begin")) {
		if (u->nfld < 8)
			u->fld[u->nfld++] = (Fld){0};
	} else if (u->nfld && !strcmp(v, "separate")) {
		Fld *q = &u->fld[u->nfld - 1];
		int fk = field_kind(q->what);
		const char *h = strstr(q->what, "HYPERLINK");
		q->kind = 1, q->keep = !fk && !(u->nfld > 1 && !u->fld[u->nfld - 2].keep), d->lost |= fk || h ? 0 : LOST_FIELDS;
		if (h)
			link_said(h, u->field_link, sizeof u->field_link), d->lost |= *u->field_link == '#' ? LOST_FIELDS : 0;
		if (fk && u->p)
			field_put(u, fk);
	} else if (u->nfld && !strcmp(v, "end")) {
		Fld *q = &u->fld[u->nfld - 1];
		int fk = q->kind ? 0 : field_kind(q->what);
		if (fk && u->p)
			field_put(u, fk);
		u->nfld--, *u->field_link = 0;
	}
}

static void break_in(Body *u, const Xml *x)   /* (of a line, or of a page) */
{
	Doc *d = u->d;
	const char *v = xml_at(x, "type");
	if (v && !strcmp(v, "page") && !u->tab) {   /* (what follows is another paragraph, at the top of a page) */
		WStyle *w = style_by(u->in, u->pstyle, 'p');
		Set s = d->style[w && w->mine >= 0 ? w->mine : ST_NORMAL].set;
		ops_on(&u->pp, NULL, &s, NULL);
		s.style = (uint16_t)(w && w->mine >= 0 ? w->mine : ST_NORMAL), s.breaks |= u->breaks == 2;
		int empty = !u->p->n;
		look_there(u);
		if (empty && u->b->n > 1 && !u->b->p[u->b->n - 2].table && !s.list) {   /* (a paragraph with nothing before the break: only the break) */
			u->breaks = 2;
		} else {
			s.after = 0;
			u->p->set = doc_set(d, &s), u->p->look = doc_look(d, &u->now);
			u->p = text_push(u->b), u->breaks = 2;
		}
	} else if (!v || strcmp(v, "column")) {
		look_there(u);
		para_add(u->p, "\n", 1, doc_look(d, &u->now));
	}
}

static void symbol_in(Body *u, const Xml *x, const char *v)
{
	Doc *d = u->d;
	char o[5];
	const char *font = xml_at(x, "font");
	int c = (int)(strtoul(v, NULL, 16) & 0xffff), is = symbol_char(c, font ? font : "");
	look_there(u);
	if (is == c && font)   /* (one of that font's own) */
		look_font(&u->now, font);
	para_add(u->p, o, utf8_put((uint32_t)is, o), doc_look(d, &u->now));
}

/* what's among a run's letters and isn't one. 0: it's something else, or it isn't shown */
static int letters_part(Body *u, const Xml *x, const char *n)
{
	const char *v;
	if (!u->inr || !u->p || u->hide || skipped(u))
		return 0;
	if (!strcmp(n, "tab") || !strcmp(n, "ptab"))
		look_there(u), para_add(u->p, "\t", 1, doc_look(u->d, &u->now));
	else if (!strcmp(n, "br") || !strcmp(n, "cr"))
		break_in(u, x);
	else if (!strcmp(n, "noBreakHyphen"))
		look_there(u), para_add(u->p, "\xe2\x80\x91", 3, doc_look(u->d, &u->now));
	else if (!strcmp(n, "sym") && (v = xml_at(x, "char")))
		symbol_in(u, x, v);
	else
		return 0;
	return 1;
}

static void note_in(Body *u, const Xml *x, const char *n)
{
	Doc *d = u->d;
	const char *v;
	if (!u->p || u->hide || skipped(u))
		return;
	int note = u->in->root == BODY && !u->in->deep ? note_met(u->in, *n == 'e', xml_at(x, "id")) : 0;
	u->b = &d->text[u->text];   /* (there's another of them now) */
	if (!note) {
		d->lost |= LOST_NOTES;
		return;
	}
	look_there(u);
	u->now.field = FIELD_NOTE, u->now.note = (uint16_t)note, u->now.link = 0, para_add(u->p, OBJECT, 3, doc_look(d, &u->now));
	u->own = (v = xml_at(x, "customMarkFollows")) && (*v == '1' || *v == 't' || !strcmp(v, "on")) ? note : 0;
}

static void drawn_in(Body *u, Xml *x, const char *n)
{
	Doc *d = u->d;
	int vml = *n != 'd', seen = u->p && !u->hide && !skipped(u);
	look_there(u);
	Look l = u->now;
	Kept *k = *n == 'o' ? kept_new(KEPT_OBJECT) : NULL;
	int kept = k ? kept_xml(k, x, &u->in->names) : 0;
	Node *t = k ? kept_tree(k->xml.p, k->xml.n, NULL, NULL) : tree_from(x, words_in, u->in);
	if (k) {   /* (another program's: its picture's shown. One that only has a picture is one) */
		const char *v;
		for (int i = 0; i < k->nlink; i++) {   /* (its relations by their own names again, to find the picture) */
			char m[16];
			snprintf(m, sizeof m, "%c%03d", KEPT_MARK, i % 1000);
			for (Node *a = t ? t->kid : NULL; a; a = a->next)
				for (Node *b = a->kid; b; b = b->next)
					for (int j = 0; j < b->nat; j++)
						if (!strcmp(b->at[j].v, m) && (v = strdup(k->link[i].id)))
							free(b->at[j].v), b->at[j].v = (char *)v;
		}
		int ole = kid(t, "OLEObject") || kid(t, "objectEmbed") || kid(t, "objectLink");
		if (!ole || !seen || kept || kept_parts(k, &u->in->z, rel_to, u->in))
			d->lost |= ole && seen ? LOST_OBJECTS : 0, kept_drop(k), kept = 0;
		else
			kept = kept_put(d, k);
	}
	u->b = &d->text[u->text];   /* (there may be more of them now) */
	if (seen)
		vml ? vml_in(u->in, t, u->p, &l, kept) : drawing_in(u->in, t, u->p, &l);
	u->b = &d->text[u->text];   /* (and more yet: a watermark's words) */
	tree_free(t);
}

/* an equation (x is at it, and then past it) */
static void sum_there(Body *u, Xml *x)
{
	Doc *d = u->d;
	Kept *k = kept_new(KEPT_SUM);
	int bad = kept_xml(k, x, &u->in->names) || kept_parts(k, &u->in->z, rel_to, u->in);
	u->rp.n = 0, *u->rstyle = 0, u->hide = 0;
	if (bad || !u->p || skipped(u)) {
		d->lost |= bad ? LOST_SHAPES : 0, kept_drop(k);
		return;
	}
	Node *t = kept_tree(k->xml.p, k->xml.n, NULL, NULL);
	k->say = sum_said(t), tree_free(t);
	look_there(u);
	Look l = u->now;
	l.field = FIELD_SUM, l.kept = (uint16_t)kept_put(d, k), l.link = 0;
	if (l.kept)
		para_add(u->p, OBJECT, 3, doc_look(d, &l));
	else
		d->lost |= LOST_SHAPES;
}

/* an element begins (go) or ends: the first of these that it is */
static void body_part(Body *u, Xml *x, const char *n, int go)
{
	Doc *d = u->d;
	const char *v;
	if (table_part(u, x, n, go))
		return;
	if (!strcmp(n, "p")) {
		if (go)
			para_begun(u);
		else if (u->p)
			para_ended(u);
	} else if (!strcmp(n, "pPr"))
		u->ppr = go;
	else if (!strcmp(n, "pBdr"))
		u->bord = go;
	else if (u->bord && go) {
		uint32_t c;
		if (!strcmp(n, "bottom") && border(x, &c))
			op_add(&u->pp, O_UNDERLINE, (int32_t)c, 0, NULL);
	} else if (!strcmp(n, "tabs"))
		u->tabs = go;
	else if (!strcmp(n, "sectPr")) {
		if (go && u->ppr)
			d->lost |= LOST_SECTIONS;
		u->sect = go;
	} else if (u->sect && (!strcmp(n, "footnotePr") || !strcmp(n, "endnotePr")))
		u->kinds = go ? *n == 'f' ? 1 : 2 : 0;
	else if (u->sect && go)
		section_part(u, x, n);
	else if (!strcmp(n, "rPr"))
		u->rpr = go;
	else if (u->ppr && go && u->rpr) {
		if (strcmp(n, "tab"))
			setting(u->in, x, n, &u->mark);
		if (!strcmp(n, "shd"))
			op_add(&u->mark, O_BACK, (int32_t)shade(x), 0, NULL);
	} else if (u->ppr && go) {
		if (!strcmp(n, "pStyle") && (v = xml_at(x, "val")))
			text_whole(u->pstyle, sizeof u->pstyle, v, strlen(v));
		else if (!strcmp(n, "shd"))
			op_add(&u->pp, O_FILL, (int32_t)shade(x), 0, NULL);
		else if (strcmp(n, "tab") || u->tabs)
			setting(u->in, x, n, &u->pp);
	} else if (!strcmp(n, "r")) {
		u->inr = go, u->own = 0;
		if (go)
			u->rp.n = 0, *u->rstyle = 0, u->hide = 0;
	} else if (u->inr && u->rpr && go)
		letters_setting(u, x, n);
	else if (!strcmp(n, "hyperlink"))
		link_in(u, x, go);
	else if (!strcmp(n, "fldSimple"))
		field_in(u, x, go);
	else if (u->inr && go && !strcmp(n, "fldChar") && (v = xml_at(x, "fldCharType")))
		field_part(u, v);
	else if (!strcmp(n, "instrText") || !strcmp(n, "delInstrText"))
		u->instr = go;
	else if (u->inr && (!strcmp(n, "t") || !strcmp(n, "delText")))
		u->in_t = go;
	else if (go && letters_part(u, x, n))
		;
	else if (u->inr && go && (!strcmp(n, "footnoteReference") || !strcmp(n, "endnoteReference")))
		note_in(u, x, n);
	else if (u->inr && go && u->p && u->in->noting && !u->hide && (!strcmp(n, "footnoteRef") || !strcmp(n, "endnoteRef"))) {
		look_there(u);
		u->now.field = FIELD_MARK, u->now.note = (uint16_t)u->in->noting, para_add(u->p, OBJECT, 3, doc_look(d, &u->now));
	} else if (go && !strcmp(n, "commentReference"))
		d->lost |= LOST_COMMENTS;
	else if (go && (!strcmp(n, "oMath") || !strcmp(n, "oMathPara")))
		sum_there(u, x);
	else if (go && (!strcmp(n, "drawing") || !strcmp(n, "pict") || !strcmp(n, "object")))
		drawn_in(u, x, n);
}

/* the paragraphs of a part (name), or (until) of an element of one: into one of the document's texts. begun: it's a table in a cell, that
   x has come to; how wide the cell is */
static int body_in(In *in, Xml *x, const char *name, int text, const char *until, int begun)
{
	Body u = {.in = in, .d = in->d, .name = name, .text = text, .b = &in->d->text[text], .one = begun, .nrows = -1, .cell = {1, 1, 0, 0, AUTO_COLOR}};
	int k;
	text_clear(u.b);
	for (int i = 0; i < in->nst; i++)
		u.normal = in->st[i].kind == 'p' && !strcasecmp(in->st[i].name, "normal") ? &in->st[i] : u.normal;
	while ((k = begun ? XML_START : xml_next(x)) > 0) {
		begun = 0;
		if (k == XML_TEXT) {
			words_in_body(&u, x);
			continue;
		}
		const char *n = xml_local(x->name);
		int go = k == XML_START;
		if (go)
			names_seen(&in->names, x);
		if (u.skip) {
			u.skip += go ? 1 : -1;
			continue;
		}
		if (!go && until && !strcmp(n, until))
			break;
		if (go && left_out(n))
			in->d->lost |= *n == 't' && n[1] == 'x' ? LOST_SHAPES : *n == 'F' ? 0 : LOST_FORMAT, u.skip = 1;
		else if (!strcmp(n, "ins") || !strcmp(n, "del") || !strcmp(n, "moveFrom") || !strcmp(n, "moveTo"))
			change_in(&u, x, n, go);
		else if (strcmp(n, "tbl"))
			body_part(&u, x, n, go);
		else if (table_in(&u, x, go))
			break;
	}
	if (u.tab)   /* (a file cut short) */
		tablein_end(in->d, u.b, u.tab, 9000);
	free(u.pp.o), free(u.rp.o), free(u.mark.o), free(u.rows);
	return k;
}

static void text_in(In *in, const char *name, int text)
{
	XmlPart f;
	Xml x;
	if (part_open(&in->z, name, &f, &x))
		in->root = text, part_shut(in->d, &f, &x, body_in(in, &x, name, text, NULL, 0));
}

/* the notes' texts: footnotes.xml, or endnotes.xml */
static void notes_in(In *in, int end)
{
	Doc *d = in->d;
	const char *part = end ? "word/endnotes.xml" : "word/footnotes.xml", *each = end ? "endnote" : "footnote", *v;
	XmlPart f;
	Xml x;
	int k, some = 0;
	for (int i = 0; i < in->nref; i++)
		some |= d->note[in->ref[i].note - 1].end == end;
	if (!some || !part_open(&in->z, part, &f, &x))
		return;
	while ((k = xml_next(&x)) > 0) {
		if (k != XML_START || strcmp(xml_local(x.name), each))
			continue;
		int n = 0;
		for (int i = 0; (v = xml_at(&x, "id")) && i < in->nref && !n; i++)
			if (d->note[in->ref[i].note - 1].end == end && !strcmp(in->ref[i].id, v) && !d->text[d->note[in->ref[i].note - 1].text].n)
				n = in->ref[i].note;
		if (!n) {
			past_it(&x);
			continue;
		}
		in->noting = in->root = n, (void)body_in(in, &x, NULL, d->note[n - 1].text, each, 0), in->noting = 0;
	}
	part_shut(d, &f, &x, k);
}

/* a part with relations of its own: a header or a footer (text), or the notes (0) */
static void part_in(In *in, const char *part, int text, int end)
{
	char rels[700];
	const char *base = strrchr(part, '/');
	Rel *was = in->rel;
	int nwas = in->nrel;
	in->rel = NULL;
	snprintf(rels, sizeof rels, "word/_rels/%.500s.rels", base ? base + 1 : part);
	rels_in(in, rels);
	if (text)
		text_in(in, part, text);
	else
		notes_in(in, end);
	free(in->rel);
	in->rel = was, in->nrel = nwas;
}

int docx_load(Doc *d, const char *path)
{
	In in = {.d = d};
	XmlPart f;
	ZipIn macros;
	Xml x;
	int k, t = 0, kinds = 0;
	if (zip_open(&in.z, path) != 0)
		return -1;
	theme_in(&in), numbering_in(&in), styles_in(&in), styles_mine(&in);
	d->page.w = 612, d->page.h = 792;
	in.art = (Art){&in, theme_color, picture_by};
	rels_in(&in, "word/_rels/document.xml.rels");
	text_in(&in, "word/document.xml", BODY);
	int bad = d->text[BODY].n == 0;
	if (part_open(&in.z, "word/settings.xml", &f, &x)) {
		while ((k = xml_next(&x)) > 0)
			if (k == XML_START && !strcmp(xml_local(x.name), "doNotUseHTMLParagraphAutoSpacing"))
				d->adds = on(&x);
			else if (k == XML_START && !strcmp(xml_local(x.name), "evenAndOddHeaders"))
				d->page.other_even = on(&x);
			else if (k == XML_START && !strcmp(xml_local(x.name), "trackRevisions"))
				d->tracking = on(&x);
			else if (k != XML_TEXT && (!strcmp(xml_local(x.name), "footnotePr") || !strcmp(xml_local(x.name), "endnotePr")))
				kinds = k == XML_START ? *xml_local(x.name) == 'f' ? 1 : 2 : 0;
			else if (k == XML_START && kinds && !strcmp(xml_local(x.name), "numFmt"))
				d->notes[kinds - 1] = numbered_by(xml_at(&x, "val"));
		part_shut(d, &f, &x, k);
	}
	for (int i = 0; i < TEXTS - HEADER; i++) {
		const char *own = i < 2 ? in.head[i] : in.other[i - 2];
		const Rel *r = *own && margin_there(d, HEADER + i) ? rel_by(&in, own) : NULL;
		char to[LINK_MOST];
		if (!r)
			continue;
		snprintf(to, sizeof to, "%s", r->to);
		part_in(&in, to, HEADER + i, 0);
	}
	part_in(&in, "word/footnotes.xml", 0, 0), part_in(&in, "word/endnotes.xml", 0, 1);
	for (int i = 0; i < d->nnote; i++)
		note_marked(d, i + 1);
	free(in.ref);
	for (int i = 0; i < in.npart; i++)   /* (the page's known now) */
		if (in.part[i].wide > 0)
			in.part[i].w->s->w = (d->page.w - d->page.left - d->page.right) * in.part[i].wide;
		else
			drawn_placed(d, in.part[i].w, in.part[i].x, in.part[i].y, in.part[i].gw, in.part[i].gh);
	free(in.part);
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
	if (zip_entry(&in.z, "word/vbaProject.bin", &macros) == 0)
		d->lost |= LOST_MACROS, zip_end(&macros);
	for (int i = 0; i < in.nst; i++) {
		free(in.st[i].ops.o);
		for (int k = 0; k < PARTS; k++)
			free(in.st[i].part[k].ops.o);
	}
	names_free(&in.names), free(in.st), free(in.rel), free(in.ab), free(in.num), free(in.defaults.o);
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
	if (d->nnote)
		zip_put(z, "<w:style w:type=\"character\" w:styleId=\"NoteNumber\"><w:name w:val=\"footnote reference\"/><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr></w:style>");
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
			zip_printf(z, "/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:%s=\"%d\"/></w:pPr></w:lvl>", v->left, v->hang < 0 ? "firstLine" : "hanging", abs(v->hang));
		}
		zip_put(z, "</w:abstractNum>");
	}
	for (int i = 0; i < d->nlist; i++)
		zip_printf(z, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/></w:num>", i + 1, i);
	zip_put(z, "</w:numbering>");
}

static void run_open(ZipOut *z, const Look *l, const Look *was)
{
	zip_put(z, l->field >= FIELD_NOTE ? "<w:r><w:rPr><w:rStyle w:val=\"NoteNumber\"/>" : "<w:r><w:rPr>"), look_out(z, l, was), zip_put(z, "</w:rPr>");
}

static int npicture, nested, noting, nrev;   /* (nested: we're in a shape's text; noting: in a note's; nrev: how many changes have been told of) */
static void rev_tag(ZipOut *z, const Doc *d, uint16_t rev, const char *end)   /* (end: "" or, with nothing in it, "/") */
{
	const Revision *r = &d->rev[rev - 1];
	zip_printf(z, "<w:%s w:id=\"%d\"", r->gone ? "del" : "ins", 1000 + nrev++), zip_attr(z, "w:author", *r->who ? r->who : "?");
	if (time_said(r->when))
		zip_printf(z, " w:date=\"%.19sZ\"", r->when);
	zip_printf(z, "%s>", end);
}
static void text_out(ZipOut *z, const Doc *d, int text);

static void words_out(ZipOut *z, const Doc *d, int text)   /* (only its letters, in a run that's open: Word has no text box in another) */
{
	const Text *t = &d->text[text];
	for (int i = 0; i < t->n; i++) {
		const Para *p = &t->p[i];
		if (i)
			zip_put(z, "<w:br/>");
		for (int a = 0, k; a < p->n; a = k) {
			for (k = a; k < p->n && p->t[k] != '\t' && p->t[k] != '\n' && strncmp(p->t + k, OBJECT, 3); k++)
				;
			if (k > a)
				zip_put(z, "<w:t xml:space=\"preserve\">"), zip_text(z, p->t + a, (size_t)(k - a)), zip_put(z, "</w:t>");
			else
				k += p->t[k] == '\t' || p->t[k] == '\n' ? 1 : 3;
		}
	}
}

/* a shape, in a run that's open */
static void drawn_out(ZipOut *z, const Doc *d, int drawn)
{
	static const char *const h[] = {"page", "margin", "column", "character", "leftMargin", "rightMargin"}, *const v[] = {"page", "margin", "paragraph", "line", "topMargin", "bottomMargin"};
	static const char *const he[] = {"", "left", "center", "right"}, *const ve[] = {"", "top", "center", "bottom"}, *const sides[] = {"bothSides", "left", "right", "largest"}, *const an[] = {"t", "ctr", "b"};
#define E(v) lround((v) * EMU)
	const Drawn *w = d->drawn[drawn - 1];
	const Shape *s = w->s;
	char t[96], pic[24];
	int in = w->go == IN_LINE, id = ++npicture;
	double tall = s->fit == FIT_GROW ? drawn_tall((Doc *)d, drawn) : s->h;
	if (nested && w->text) {
		words_out(z, d, w->text), zip_put(z, "</w:r>");
		return;
	}
	zip_put(z, w->kept ? "<w:drawing>" : "<mc:AlternateContent><mc:Choice Requires=\"wps\"><w:drawing>");
	if (in)
		zip_put(z, "<wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">");
	else {
		zip_printf(z, "<wp:anchor distT=\"%ld\" distB=\"%ld\" distL=\"%ld\" distR=\"%ld\" simplePos=\"0\" relativeHeight=\"%d\" behindDoc=\"%d\" locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>", E(w->room[1]), E(w->room[3]), E(w->room[0]), E(w->room[2]), w->z < 0 ? w->z + 2000000000 : w->z, w->go == BEHIND);
		zip_printf(z, "<wp:positionH relativeFrom=\"%s\">", h[w->hof]);
		w->hat ? zip_printf(z, "<wp:align>%s</wp:align>", he[w->hat]) : zip_printf(z, "<wp:posOffset>%ld</wp:posOffset>", E(s->x));
		zip_printf(z, "</wp:positionH><wp:positionV relativeFrom=\"%s\">", v[w->vof]);
		w->vat ? zip_printf(z, "<wp:align>%s</wp:align>", ve[w->vat]) : zip_printf(z, "<wp:posOffset>%ld</wp:posOffset>", E(s->y));
		zip_put(z, "</wp:positionV>");
	}
	zip_printf(z, "<wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>", E(s->w), E(tall));
	if (w->go == AROUND)
		zip_printf(z, "<wp:wrapSquare wrapText=\"%s\"/>", sides[w->side]);
	else if (!in)
		zip_put(z, w->go == ABOVE_BELOW ? "<wp:wrapTopAndBottom/>" : "<wp:wrapNone/>");
	snprintf(t, sizeof t, *s->name ? "%s" : "%.60s %d", *s->name ? s->name : w->kept ? "Object" : s->kind == SH_LINE ? "Line" : w->text ? "Text Box" : "Shape", id);
	zip_printf(z, "<wp:docPr id=\"%d\"", id), zip_attr(z, "name", t);
	if (s->alt)
		zip_attr(z, "descr", s->alt);
	if (w->kept) {   /* (as it came, in the place and of the size it has now) */
		zip_put(z, "/><wp:cNvGraphicFramePr/><a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"), kept_out(z, d, w->kept);
		zip_printf(z, "</a:graphic></wp:%s></w:drawing></w:r>", in ? "inline" : "anchor");
		return;
	}
	zip_put(z, "/><wp:cNvGraphicFramePr/><a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:graphicData uri=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"><wps:wsp>");
	zip_put(z, s->kind == SH_LINE ? "<wps:cNvCnPr/>" : w->text && !strcmp(s->geom, "rect") ? "<wps:cNvSpPr txBox=\"1\"/>" : "<wps:cNvSpPr/>");
	zip_put(z, "<wps:spPr><a:xfrm");
	if (fabs(s->turn) > 0.001)
		zip_printf(z, " rot=\"%ld\"", lround(s->turn * 60000));
	zip_printf(z, "%s%s><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm>", s->flipx ? " flipH=\"1\"" : "", s->flipy ? " flipV=\"1\"" : "", E(s->w), E(tall));
	art_outline_out(z, s);
	snprintf(pic, sizeof pic, "pic%d", s->fill.pic);
	if (s->fill.kind == PAINT_PIC && !s->fill.pic)
		zip_put(z, "<a:noFill/>");
	else if (s->fill.kind == PAINT_PIC && (s->crop[0] > 0 || s->crop[1] > 0 || s->crop[2] > 0 || s->crop[3] > 0))
		zip_printf(z, "<a:blipFill><a:blip r:embed=\"%s\"/><a:srcRect l=\"%ld\" t=\"%ld\" r=\"%ld\" b=\"%ld\"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>", pic, lround(s->crop[0] * 1e5), lround(s->crop[1] * 1e5), lround(s->crop[2] * 1e5), lround(s->crop[3] * 1e5));
	else if (s->kind != SH_LINE)
		art_fill_out(z, &s->fill, pic);
	art_line_out(z, s);
	if (s->shadow)
		zip_put(z, "<a:effectLst><a:outerShdw blurRad=\"50800\" dist=\"38100\" dir=\"2700000\" algn=\"tl\" rotWithShape=\"0\"><a:srgbClr val=\"000000\"><a:alpha val=\"40000\"/></a:srgbClr></a:outerShdw></a:effectLst>");
	zip_put(z, "</wps:spPr>");
	if (w->text)
		zip_put(z, "<wps:txbx><w:txbxContent>"), nested++, text_out(z, d, w->text), nested--, zip_put(z, "</w:txbxContent></wps:txbx>");
	zip_printf(z, "<wps:bodyPr rot=\"0\" vert=\"horz\" wrap=\"%s\" lIns=\"%ld\" tIns=\"%ld\" rIns=\"%ld\" bIns=\"%ld\" anchor=\"%s\" anchorCtr=\"0\">%s</wps:bodyPr>", s->wrap ? "square" : "none", E(s->in[0]), E(s->in[1]), E(s->in[2]), E(s->in[3]), an[s->valign > 2 ? 0 : s->valign], s->fit == FIT_GROW ? "<a:spAutoFit/>" : "<a:noAutofit/>");
	zip_printf(z, "</wps:wsp></a:graphicData></a:graphic></wp:%s></w:drawing></mc:Choice></mc:AlternateContent></w:r>", in ? "inline" : "anchor");
#undef E
}

/* a note's number, or the mark its text begins with, in a run that's open */
static void note_out(ZipOut *z, const Doc *d, const Look *l)
{
	const Footnote *o = l->note ? &d->note[l->note - 1] : NULL;
	const char *own = o && *o->own ? o->own : NULL, *k = o && o->end ? "end" : "foot";
	if (o && l->field == FIELD_NOTE && !noting)
		zip_printf(z, "<w:%snoteReference%s w:id=\"%d\"/>", k, own ? " w:customMarkFollows=\"1\"" : "", l->note);
	else if (o && !own && noting)
		zip_printf(z, "<w:%snoteRef/>", k);
	if (own)
		zip_put(z, "<w:t xml:space=\"preserve\">"), zip_text(z, own, strlen(own)), zip_put(z, "</w:t>");
	zip_put(z, "</w:r>");
}

static void words_para(ZipOut *z, const Doc *d, const Para *p)   /* (one with no table in it) */
{
	static const char *const what[] = {"", "PAGE", "NUMPAGES", "DATE", "TIME", "FILENAME", "TITLE"};
	const Set *s = &d->set[p->set];
	const Style *st = &d->style[s->style < d->nstyle ? s->style : 0];
	uint32_t link = 0;
	uint16_t rev = 0;
	zip_put(z, "<w:p><w:pPr>");
	if (s->style)
		zip_put(z, "<w:pStyle"), zip_attr(z, "w:val", st->id), zip_put(z, "/>");
	set_out(z, s, &st->set, 0);
	zip_put(z, "<w:rPr>");
	if (p->rev)
		rev_tag(z, d, p->rev, "/");
	look_out(z, &d->look[p->look], &st->look), zip_put(z, "</w:rPr></w:pPr>");
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		int e = p->run[r].end;
		if (rev && (l->link != link || l->rev != rev))
			zip_put(z, rev_gone(d, rev) ? "</w:del>" : "</w:ins>"), rev = 0;
		if (l->link != link) {
			if (link)
				zip_put(z, "</w:hyperlink>");
			link = l->link;
			if (link && *d->word[link] == '#')
				zip_put(z, "<w:hyperlink"), zip_attr(z, "w:anchor", d->word[link] + 1), zip_put(z, ">");
			else if (link)
				zip_printf(z, "<w:hyperlink r:id=\"link%u\">", link);
		}
		if (l->rev && !rev)
			rev_tag(z, d, rev = l->rev, "");
		const int gone = rev_gone(d, rev);
		for (int i = a; i < e;) {
			int k = i;
			if (l->field == FIELD_SUM && !strncmp(p->t + i, OBJECT, 3)) {   /* (it isn't in a run) */
				if (l->kept)
					kept_out(z, d, l->kept);
				i += 3;
				continue;
			}
			run_open(z, l, &st->look);
			if (!strncmp(p->t + i, OBJECT, 3) && (l->pic || l->field || l->drawn)) {
				if (l->drawn)
					drawn_out(z, d, l->drawn);
				else if (l->field >= FIELD_NOTE)
					note_out(z, d, l);
				else if (l->field) {
					zip_put(z, "<w:fldChar w:fldCharType=\"begin\"/></w:r>"), run_open(z, l, &st->look);
					zip_printf(z, "<w:%s xml:space=\"preserve\"> %s </w:%s></w:r>", gone ? "delInstrText" : "instrText", what[l->field], gone ? "delInstrText" : "instrText"), run_open(z, l, &st->look);
					zip_put(z, "<w:fldChar w:fldCharType=\"separate\"/></w:r>"), run_open(z, l, &st->look);
					zip_put(z, gone ? "<w:delText>1</w:delText></w:r>" : "<w:t>1</w:t></w:r>"), run_open(z, l, &st->look);
					zip_put(z, "<w:fldChar w:fldCharType=\"end\"/></w:r>");
				} else if (l->kept)
					kept_out(z, d, l->kept), zip_put(z, "</w:r>");
				else {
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
			zip_put(z, gone ? "<w:delText xml:space=\"preserve\">" : "<w:t xml:space=\"preserve\">"), zip_text(z, p->t + i, (size_t)(k - i)), zip_put(z, gone ? "</w:delText></w:r>" : "</w:t></w:r>");
			i = k;
		}
	}
	if (rev)
		zip_put(z, rev_gone(d, rev) ? "</w:del>" : "</w:ins>");
	zip_put(z, link ? "</w:hyperlink></w:p>" : "</w:p>");
}

static void part_out(ZipOut *z, const Doc *d, const Para *p, int a, int b)
{
	Para q = para_copy(p);
	q.rev = b < q.n ? 0 : q.rev;
	para_cut(&q, b, q.n), para_cut(&q, 0, a);
	words_para(z, d, &q), para_free(&q);
}

/* a paragraph: what's before a table in it, the table, and what's after. 1: a table was the last of it */
static int para_out(ZipOut *z, const Doc *d, const Para *p)
{
	int a = 0, k = cells_from(d, p, 0);
	if (k < 0)
		words_para(z, d, p);
	for (; k >= 0; a = k + 3, k = cells_from(d, p, a)) {
		if (k > a)
			part_out(z, d, p, a, k);
		text_out(z, d, d->drawn[d->look[para_look_at(p, k)].drawn - 1]->text);
	}
	if (a && a < p->n)
		part_out(z, d, p, a, p->n);
	return a && a == p->n;
}

static void text_out(ZipOut *z, const Doc *d, int text)
{
	const Text *b = &d->text[text];
	static const char *const jc[] = {"left", "center", "right", "left"}, *const va[] = {"top", "center", "bottom"};
	for (int i = 0; i < b->n;) {
		const Para *p = &b->p[i];
		if (!p->table) {
			if (para_out(z, d, p) && (i + 1 == b->n || b->p[i + 1].table))
				zip_put(z, "<w:p/>");
			i++;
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
					any = !para_out(z, d, &b->p[i]);
				zip_put(z, any ? "</w:tc>" : "<w:p/></w:tc>");   /* (a cell ends with a paragraph, always) */
			}
			zip_put(z, "</w:tr>");
		}
		zip_put(z, "</w:tbl>");
		while (i < b->n && b->p[i].table == id)   /* (none are left; were one, it'd go round for ever) */
			i++;
	}
}

static const char *const margin[] = {"footer", "header"};   /* (by a text's number: header1.xml is what's on most pages, 2 the first's, 3 the even ones') */
static const char *const notes_part[] = {"footnotes", "endnotes"};
static void numbers_out(ZipOut *z, const Doc *d, const int *nnote, int all)   /* (how the notes are numbered; all: and what's between them and the text) */
{
	static const char *const fmt[] = {"decimal", "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman", "decimal"};
	for (int i = 0; i < 2; i++)
		if (nnote[i])
			zip_printf(z, "<w:%snotePr><w:numFmt w:val=\"%s\"/>%s</w:%snotePr>", i ? "end" : "foot", fmt[d->notes[i]], !all ? "" : i ? "<w:endnote w:id=\"-1\"/><w:endnote w:id=\"0\"/>" : "<w:footnote w:id=\"-1\"/><w:footnote w:id=\"0\"/>", i ? "end" : "foot");
}
static int margin_kept(const Doc *d, int t) { return text_filled(d, t) && margin_there(d, t); }

static void rels_out(ZipOut *z, const Doc *d, const char *name, int body, const int *nnote, const uint8_t *pic, const uint8_t *word, const uint8_t *kept)
{
	zip_begin(z, name, 1);
	zip_printf(z, "%s<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", decl);
	if (body) {
		zip_put(z, "<Relationship Id=\"s1\" Type=\"" R "/styles\" Target=\"styles.xml\"/><Relationship Id=\"s2\" Type=\"" R "/numbering\" Target=\"numbering.xml\"/><Relationship Id=\"s3\" Type=\"" R "/settings\" Target=\"settings.xml\"/>");
		for (int t = HEADER; t < TEXTS; t++)
			if (margin_kept(d, t))
				zip_printf(z, "<Relationship Id=\"%c%d\" Type=\"" R "/%s\" Target=\"%s%d.xml\"/>", t & 1 ? 'h' : 'f', (t + 1) / 2, margin[t & 1], margin[t & 1], (t + 1) / 2);
		for (int i = 0; i < 2; i++)
			if (nnote[i])
				zip_printf(z, "<Relationship Id=\"n%d\" Type=\"" R "/%s\" Target=\"%s.xml\"/>", i, notes_part[i], notes_part[i]);
	}
	for (int i = 0; i < d->npic; i++)
		if (pic[i])
			zip_printf(z, "<Relationship Id=\"pic%d\" Type=\"" R "/image\" Target=\"media/image%d.%s\"/>", i + 1, i + 1, d->pic[i].kind);
	for (int i = 1; i < d->nword; i++)
		if (word[i] && *d->word[i] != '#')
			zip_printf(z, "<Relationship Id=\"link%d\" Type=\"" R "/hyperlink\" TargetMode=\"External\"", i), zip_attr(z, "Target", d->word[i]), zip_put(z, "/>");
	kept_rels_out(z, d, kept);
	zip_put(z, "</Relationships>");
}

static void part_begin(ZipOut *z, const Doc *d, const char *part)   /* (its first tag, with all the names it may use) */
{
	zip_printf(z, "%s<w:%s xmlns:w=\"" W "\" xmlns:r=\"" R "\" xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\"%s>", decl, part, d->ndrawn ? " xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\" xmlns:wps=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"" : "");
}

int docx_save(Doc *d, const char *path)
{
	ZipOut *z = zip_make(path);
	if (!z)
		return -1;
	npicture = nested = noting = nrev = 0;
	int nnote[2], *note[2] = {notes_used(d, 0, &nnote[0]), notes_used(d, 1, &nnote[1])};
	uint8_t *pic = calloc((size_t)d->npic + 1, 1), *word = calloc((size_t)d->nword + 1, 1), *kept = calloc((size_t)d->nkept + 1, 1), *there = calloc((size_t)d->nkept + 1, 1);   /* (there: in one of its parts) */
	if (!pic || !word || !kept || !there)
		abort();
	used_in(d, pic, word);
	for (int t = 0; t < TEXTS; t++)
		(void)(!t || margin_kept(d, t) ? kept_in(d, t, kept) : 0);
	zip_begin(z, "[Content_Types].xml", 1);
	zip_printf(z, "%s<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	              PIC_TYPES, decl);
	static const char wm[] = "application/vnd.openxmlformats-officedocument.wordprocessingml.";
	zip_printf(z, "<Override PartName=\"/word/document.xml\" ContentType=\"%sdocument.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"%sstyles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"%snumbering+xml\"/>"
	              "<Override PartName=\"/word/settings.xml\" ContentType=\"%ssettings+xml\"/>", wm, wm, wm, wm);
	for (int t = HEADER; t < TEXTS; t++)
		if (margin_kept(d, t))
			zip_printf(z, "<Override PartName=\"/word/%s%d.xml\" ContentType=\"%s%s+xml\"/>", margin[t & 1], (t + 1) / 2, wm, margin[t & 1]);
	for (int i = 0; i < 2; i++)
		if (nnote[i])
			zip_printf(z, "<Override PartName=\"/word/%s.xml\" ContentType=\"%s%s+xml\"/>", notes_part[i], wm, notes_part[i]);
	kept_types_out(z, d, kept);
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
		char name[64];
		const char *part = !i ? "document" : i & 1 ? "hdr" : "ftr";
		if (i && !margin_kept(d, i))
			continue;
		snprintf(name, sizeof name, i ? "word/_rels/%s%d.xml.rels" : "word/_rels/document.xml.rels", margin[i & 1], (i + 1) / 2);
		memset(there, 0, (size_t)d->nkept + 1), (void)kept_here(d, i, there);
		rels_out(z, d, name, i == BODY, nnote, pic, word, there);
		snprintf(name, sizeof name, i ? "word/%s%d.xml" : "word/document.xml", margin[i & 1], (i + 1) / 2);
		zip_begin(z, name, 1);
		part_begin(z, d, part), zip_put(z, i ? "" : "<w:body>");
		text_out(z, d, i);
		if (i == BODY) {
			const Sheet *g = &d->page;
			zip_put(z, "<w:sectPr>");
			static const char *const type[] = {"default", "first", "even"};
			for (int t = HEADER; t < TEXTS; t++)
				if (margin_kept(d, t))
					zip_printf(z, "<w:%sReference w:type=\"%s\" r:id=\"%c%d\"/>", margin[t & 1], type[(t - 1) / 2], t & 1 ? 'h' : 'f', (t + 1) / 2);
			numbers_out(z, d, nnote, 0);
			zip_printf(z, "<w:pgSz w:w=\"%.0f\" w:h=\"%.0f\"%s/><w:pgMar w:top=\"%.0f\" w:right=\"%.0f\" w:bottom=\"%.0f\" w:left=\"%.0f\" w:header=\"%.0f\" w:footer=\"%.0f\" w:gutter=\"0\"/>%s</w:sectPr></w:body>", g->w * 20, g->h * 20,
			           g->w > g->h ? " w:orient=\"landscape\"" : "", g->top * 20, g->right * 20, g->bottom * 20, g->left * 20, g->head * 20, g->foot * 20, g->other_first ? "<w:titlePg/>" : "");
		}
		zip_printf(z, "</w:%s>", part);
	}
	for (int i = 0; i < 2; i++) {
		char name[64];
		if (!nnote[i])
			continue;
		snprintf(name, sizeof name, "word/_rels/%s.xml.rels", notes_part[i]);
		memset(there, 0, (size_t)d->nkept + 1);
		for (int k = 0; k < nnote[i]; k++)
			(void)kept_here(d, d->note[note[i][k] - 1].text, there);
		rels_out(z, d, name, 0, nnote, pic, word, there);
		snprintf(name, sizeof name, "word/%s.xml", notes_part[i]), zip_begin(z, name, 1);
		part_begin(z, d, notes_part[i]);
		static const char *const bar[] = {"separator", "continuationSeparator"};
		for (int k = 0; k < 2; k++)   /* (the lines above them) */
			zip_printf(z, "<w:%snote w:type=\"%s\" w:id=\"%d\"><w:p><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr><w:r><w:%s/></w:r></w:p></w:%snote>", i ? "end" : "foot", bar[k], k - 1, bar[k], i ? "end" : "foot");
		noting = 1;
		for (int k = 0; k < nnote[i]; k++)
			zip_printf(z, "<w:%snote w:id=\"%d\">", i ? "end" : "foot", note[i][k]), text_out(z, d, d->note[note[i][k] - 1].text), zip_printf(z, "</w:%snote>", i ? "end" : "foot");
		noting = 0;
		zip_printf(z, "</w:%s>", notes_part[i]);
	}
	styles_out(z, d), numbering_out(z, d);
	zip_begin(z, "word/settings.xml", 1);
	zip_printf(z, "%s<w:settings xmlns:w=\"" W "\">%s<w:defaultTabStop w:val=\"720\"/>%s", decl, d->tracking ? "<w:trackRevisions/>" : "", d->page.other_even ? "<w:evenAndOddHeaders/>" : "");
	numbers_out(z, d, nnote, 1);
	zip_printf(z, "<w:compat>%s<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat></w:settings>", d->adds ? "<w:doNotUseHTMLParagraphAutoSpacing/>" : "");
	for (int i = 0; i < d->npic; i++) {
		char name[64];
		if (!pic[i])
			continue;
		snprintf(name, sizeof name, "word/media/image%d.%s", i + 1, d->pic[i].kind);
		zip_begin(z, name, 0), zip_write(z, d->pic[i].data, d->pic[i].n);
	}
	kept_parts_out(z, d, kept);
	free(pic), free(word), free(kept), free(there), free(note[0]), free(note[1]);
	return zip_make_end(z);
}
