/* A .docx's styles, its lists, and what its parts lead to. What a style says is kept as a list of what it sets, so one made
 * from another is the other's list and then its own; the document has the result. */
#include "docxin.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

int on_at(const Xml *x)
{
	const char *v = xml_at(x, "val");
	return !v || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "off") && strcmp(v, "none"));
}

int32_t num_at(const Xml *x, const char *k, int32_t none)
{
	const char *v = xml_at(x, k);
	return v && (isdigit((unsigned char)*v) || *v == '-') ? (int32_t)fmin(fmax(strtod(v, NULL), -2e9), 2e9) : none;
}

/* one of a run's or a paragraph's settings, as what it does */
void setting_in(In *in, const Xml *x, const char *n, Ops *o)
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
		op_add(o, O_FLAG, L_BOLD, on_at(x), NULL);
	else if (!strcmp(n, "i"))
		op_add(o, O_FLAG, L_ITALIC, on_at(x), NULL);
	else if (!strcmp(n, "u"))
		op_add(o, O_FLAG, L_UNDER, v && on_at(x), NULL);
	else if (!strcmp(n, "strike") || !strcmp(n, "dstrike"))
		op_add(o, O_FLAG, L_STRIKE, on_at(x), NULL);
	else if (!strcmp(n, "caps"))
		op_add(o, O_FLAG, L_CAPS, on_at(x), NULL);
	else if (!strcmp(n, "smallCaps"))
		op_add(o, O_FLAG, L_SMALL, on_at(x), NULL);
	else if (!strcmp(n, "vanish"))
		op_add(o, O_HIDE, on_at(x), 0, NULL);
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
		op_add(o, O_RTL, on_at(x), 0, NULL);
	else if (!strcmp(n, "keepNext"))
		op_add(o, O_KEEP, on_at(x), 0, NULL);
	else if (!strcmp(n, "keepLines"))
		op_add(o, O_WHOLE, on_at(x), 0, NULL);
	else if (!strcmp(n, "pageBreakBefore"))
		op_add(o, O_BREAKS, on_at(x), 0, NULL);
	else if (!strcmp(n, "contextualSpacing"))
		op_add(o, O_TIGHT, on_at(x), 0, NULL);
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

WStyle *style_by(In *in, const char *id, int kind)
{
	for (int i = 0; id && i < in->nst; i++)
		if (in->st[i].kind == kind && !strcmp(in->st[i].id, id))
			return &in->st[i];
	return NULL;
}

void style_on(In *in, const WStyle *s, Look *l, Set *set, int deep)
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
void parts_on(In *in, const WStyle *s, unsigned which, Look *l, Set *set)
{
	const WStyle *up[24];
	int n = 0;
	for (; s && n < 24; s = *s->base ? style_by(in, s->base, 't') : NULL)
		up[n++] = s;
	for (int k = P_ALL + 1; k < PARTS; k++)
		for (int i = n - 1; which >> k & 1 && i >= 0; i--)
			ops_on(&up[i]->part[k].ops, l, set, NULL);
}

uint32_t parts_fill(In *in, const WStyle *s, unsigned which)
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

void rels_in(In *in, const char *name)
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

const Rel *rel_by(const In *in, const char *id)
{
	for (int i = 0; id && i < in->nrel; i++)
		if (!strcmp(in->rel[i].id, id))
			return &in->rel[i];
	return NULL;
}

void theme_in(In *in)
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

uint32_t shade_at(const Xml *x)
{
	const char *f = xml_at(x, "fill");
	return f && strcmp(f, "auto") ? hex(f, AUTO_COLOR) : AUTO_COLOR;
}

int border_at(const Xml *x, uint32_t *c)
{
	const char *v = xml_at(x, "val");
	if (!v || !strcmp(v, "nil") || !strcmp(v, "none"))
		return 0;
	*c = hex(xml_at(x, "color"), 0);
	int w = num_at(x, "sz", 4);
	return w < 1 ? 4 : w > 48 ? 48 : w;
}

void styles_in(In *in)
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
			int w = border_at(&x, &c);
			if (w && !part && (!s->line || !strcmp(n, "insideH")))
				s->line = w, s->color = c;
		} else if (k == XML_START && s && bord == 2) {
			uint32_t c;
			if (!strcmp(n, "bottom") && border_at(&x, &c))
				op_add(&s->ops, O_UNDERLINE, (int32_t)c, 0, NULL);
		} else if (k == XML_START && s && !strcmp(n, "shd")) {
			if (box && part < PARTS)
				s->part[part].fill = shade_at(&x);
			else if (!box && part < PARTS)
				op_add(part ? &s->part[part].ops : &s->ops, letters ? O_BACK : O_FILL, (int32_t)shade_at(&x), 0, NULL);
		} else if (k == XML_START && s && box && (!strcmp(n, "tblStyleRowBandSize") || !strcmp(n, "tblStyleColBandSize")))
			s->bands[n[8] == 'C'] = num_at(&x, "val", 0);
		else if (k == XML_START && (s || defaults) && !box && part < PARTS)
			setting_in(in, &x, n, defaults ? &in->defaults : part ? &s->part[part].ops : &s->ops);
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

void numbering_in(In *in)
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
void styles_mine(In *in)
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
