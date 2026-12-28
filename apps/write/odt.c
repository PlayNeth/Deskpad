/* OpenDocument text (.odt), read and written by us. */
#include "../show/art.h"
#include "lay.h"
#include "kept.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- read ---------- */

typedef struct { char name[96], show[96], parent[96], list[96], page[96]; int family; Ops ops; int outline, mine; int32_t width, height; CellLook cell; int line, align, breaks; uint32_t color; int own; const Node *draw; } OStyle;   /* (draw: a graphic one's, all it says; own: one a paragraph has for itself, not one with a name; family: p, t, T a table's, c its columns', r rows', e cells', g pictures') */
typedef struct { char name[96]; int list, now; } OList;   /* (now: the one its last list was, 0 none yet) */
typedef struct {
	Zip z;
	Doc *d;
	OStyle *st; int nst;
	OList *ls; int nls, last;        /* (last: the one looked for last) */
	struct { char name[64], file[64]; } font[256]; int nfont;
	char master[96];                 /* (the first page style: the one there is here) */
	int own, laid;
	Node **node; int nnode;          /* (what the shapes' styles say, and the gradients and the like they name) */
	Odf odf;                         /* (whose they are) */
	Drawn **wait; int nwait;         /* (those of a page, not in a paragraph: they go to the next) */
	struct { char id[64]; int kind, text; uint16_t rev; } *region; int nregion;   /* (what's changed, on the record: kind 0 put in, 1 taken out, 2 how it looks; text: what was taken out) */
	uint16_t rev;                    /* (the one we're in: put in) */
	int inner, room, root;           /* (how many tables in cells we're in, and how wide the cell is; which of the texts it's all in) */
	int taken;                       /* (we're in what was taken out) */
	int words, deep;                 /* (the text of the shape being read, if it's begun; how many shapes we're in) */
} In;

static int32_t tw(const char *v)   /* (a length, as twips) */
{
	char *e;
	if (!v)
		return 0;
	double d = 0, s = 1, f;
	const char *p = v;
	if (*p == '-')
		s = -1, p++;
	for (; isdigit((unsigned char)*p); p++)   /* (a dot, whatever the country) */
		d = d * 10 + (*p - '0');
	if (*p == '.')
		for (f = 0.1, p++; isdigit((unsigned char)*p); p++, f /= 10)
			d += f * (*p - '0');
	e = (char *)p;
	d *= !strncmp(e, "in", 2) ? 1440 : !strncmp(e, "cm", 2) ? 566.929 : !strncmp(e, "mm", 2) ? 56.6929 : !strncmp(e, "pt", 2) ? 20 : !strncmp(e, "pc", 2) ? 240 : !strncmp(e, "px", 2) ? 15 : 0;
	d *= s;
	return (int32_t)(d > 100000 ? 100000 : d < -100000 ? -100000 : d < 0 ? d - 0.5 : d + 0.5);
}

static uint32_t col(const char *v) { return v && *v == '#' && strlen(v) == 7 ? (uint32_t)strtoul(v + 1, NULL, 16) : AUTO_COLOR; }

static OStyle *style_by(In *in, const char *name, int family)
{
	for (int i = in->nst - 1; name && i >= 0; i--)
		if (in->st[i].family == family && !strcmp(in->st[i].name, name))
			return &in->st[i];
	return NULL;
}

static OStyle *parent_of(In *in, const OStyle *s)   /* (always one with a name) */
{
	for (int i = in->nst - 1; *s->parent && i >= 0; i--)
		if (in->st[i].family == s->family && !in->st[i].own && &in->st[i] != s && !strcmp(in->st[i].name, s->parent))
			return &in->st[i];
	return NULL;
}

static void style_on(In *in, const OStyle *s, Look *l, Set *set, int deep)
{
	if (!s || deep > 24)
		return;
	if (*s->parent)
		style_on(in, parent_of(in, s), l, set, deep + 1);
	ops_on(&s->ops, l, set, NULL);
}

static const char *font_for(const In *in, const char *n)
{
	for (int i = 0; i < in->nfont; i++)
		if (!strcmp(in->font[i].name, n))
			return in->font[i].file;
	return n;
}

static void letters_in(In *in, const Xml *x, Ops *o)
{
	const char *v;
	if ((v = xml_attr(x, "style:font-name")))
		op_add(o, O_FONT, 0, 0, font_for(in, v));
	else if ((v = xml_attr(x, "fo:font-family"))) {
		char f[64];
		snprintf(f, sizeof f, "%.*s", (int)strcspn(v + (*v == '\''), "',;"), v + (*v == '\''));
		op_add(o, O_FONT, 0, 0, f);
	}
	if ((v = xml_attr(x, "fo:font-size")) && !strchr(v, '%'))
		op_add(o, O_SIZE, (tw(v) + 5) / 10, 0, NULL);
	if ((v = xml_attr(x, "fo:font-weight")))
		op_add(o, O_FLAG, L_BOLD, !strcmp(v, "bold") || atoi(v) >= 600, NULL);
	if ((v = xml_attr(x, "fo:font-style")))
		op_add(o, O_FLAG, L_ITALIC, strcmp(v, "normal") != 0, NULL);
	if ((v = xml_attr(x, "style:text-underline-style")))
		op_add(o, O_FLAG, L_UNDER, strcmp(v, "none") != 0, NULL);
	if ((v = xml_attr(x, "style:text-line-through-style")))
		op_add(o, O_FLAG, L_STRIKE, strcmp(v, "none") != 0, NULL);
	if ((v = xml_attr(x, "fo:text-transform")))
		op_add(o, O_FLAG, L_CAPS, !strcmp(v, "uppercase"), NULL);
	if ((v = xml_attr(x, "fo:font-variant")))
		op_add(o, O_FLAG, L_SMALL, !strcmp(v, "small-caps"), NULL);
	if ((v = xml_attr(x, "style:text-position")))
		op_add(o, O_VERT, !strncmp(v, "super", 5) || (atoi(v) > 0 && strchr(v, '%')) ? L_SUP : !strncmp(v, "sub", 3) || *v == '-' ? L_SUB : 0, 0, NULL);
	if ((v = xml_attr(x, "fo:color")))
		op_add(o, O_COLOR, (int32_t)col(v), 0, NULL);
	if ((v = xml_attr(x, "style:use-window-font-color")) && *v == 't')
		op_add(o, O_COLOR, (int32_t)AUTO_COLOR, 0, NULL);
	if ((v = xml_attr(x, "fo:background-color")))
		op_add(o, O_BACK, (int32_t)col(v), 0, NULL);
	if ((v = xml_attr(x, "text:display")))
		op_add(o, O_HIDE, !strcmp(v, "none"), 0, NULL);
}

static void set_in(const Xml *x, Ops *o)
{
	const char *v;
	if ((v = xml_attr(x, "fo:margin-left")) || (v = xml_attr(x, "fo:margin")))
		op_add(o, O_LEFT, tw(v), 0, NULL);
	if ((v = xml_attr(x, "fo:margin-right")) || (v = xml_attr(x, "fo:margin")))
		op_add(o, O_RIGHT, tw(v), 0, NULL);
	if ((v = xml_attr(x, "fo:margin-top")) || (v = xml_attr(x, "fo:margin")))
		op_add(o, O_BEFORE, tw(v), 0, NULL);
	if ((v = xml_attr(x, "fo:margin-bottom")) || (v = xml_attr(x, "fo:margin")))
		op_add(o, O_AFTER, tw(v), 0, NULL);
	if ((v = xml_attr(x, "fo:text-indent")))
		op_add(o, O_FIRST, tw(v), 0, NULL);
	if ((v = xml_attr(x, "style:contextual-spacing")))
		op_add(o, O_TIGHT, *v == 't', 0, NULL);
	if ((v = xml_attr(x, "fo:line-height")))
		op_add(o, O_LINE, strchr(v, '%') ? atoi(v) * 240 / 100 : !strcmp(v, "normal") ? 240 : tw(v), strchr(v, '%') || !strcmp(v, "normal") ? SP_TIMES : SP_EXACT, NULL);
	if ((v = xml_attr(x, "style:line-height-at-least")))
		op_add(o, O_LINE, tw(v), SP_LEAST, NULL);
	if ((v = xml_attr(x, "fo:text-align")))
		op_add(o, O_ALIGN, !strcmp(v, "center") ? A_CENTER : !strcmp(v, "end") || !strcmp(v, "right") ? A_END : !strcmp(v, "justify") ? A_JUSTIFY : A_START, 0, NULL);
	if ((v = xml_attr(x, "style:writing-mode")))
		op_add(o, O_RTL, !strncmp(v, "rl", 2), 0, NULL);
	if ((v = xml_attr(x, "fo:keep-with-next")))
		op_add(o, O_KEEP, !strcmp(v, "always"), 0, NULL);
	if ((v = xml_attr(x, "fo:keep-together")))
		op_add(o, O_WHOLE, !strcmp(v, "always"), 0, NULL);
	if ((v = xml_attr(x, "fo:break-before")))
		op_add(o, O_BREAKS, !strcmp(v, "page"), 0, NULL);
	if ((v = xml_attr(x, "fo:background-color")))
		op_add(o, O_FILL, (int32_t)col(v), 0, NULL);
	if ((v = xml_attr(x, "fo:border-bottom")) || (v = xml_attr(x, "fo:border"))) {
		const char *c = strchr(v, '#');
		op_add(o, O_UNDERLINE, (int32_t)(strcmp(v, "none") ? col(c) == AUTO_COLOR ? 0 : col(c) : AUTO_COLOR), 0, NULL);
	}
}

static int border(const char *v, uint32_t *c)   /* ("0.5pt solid #000000": its width in eighths of a point) */
{
	if (!v || !strcmp(v, "none") || !strcmp(v, "hidden"))
		return 0;
	const char *h = strchr(v, '#');
	*c = h && col(h) != AUTO_COLOR ? col(h) : 0;
	int w = tw(v) * 8 / 20;
	return w < 2 ? 2 : w > 48 ? 48 : w;
}

static int family_of(const char *f)
{
	static const struct { const char *n; int k; } all[] = {{"paragraph", 'p'}, {"text", 't'}, {"table", 'T'}, {"table-column", 'c'}, {"table-row", 'r'}, {"table-cell", 'e'}, {"graphic", 'g'}};
	for (size_t i = 0; f && i < sizeof all / sizeof *all; i++)
		if (!strcmp(f, all[i].n))
			return all[i].k;
	return 0;
}

static Node *kept(In *in, Xml *x)   /* (all of what x has come to) */
{
	if (!(in->node = realloc(in->node, (size_t)(in->nnode + 1) * sizeof *in->node)))
		abort();
	return in->node[in->nnode++] = tree_from(x, NULL, NULL);
}

/* the styles in either of the files; and, of styles.xml, the page */
static void style_part(In *in, Xml *x, int k, OStyle **s, int *list, int *lvl)
{
	const char *n = x->name, *v;
	if (!strcmp(n, "office:automatic-styles"))
		in->own = k == XML_START;
	if (k == XML_END) {
		if (!strcmp(n, "style:style") || !strcmp(n, "style:default-style"))
			*s = NULL;
		else if (!strcmp(n, "text:list-style"))
			*list = -1;
		else if (!strncmp(n, "text:list-level-style", 21))
			*lvl = -1;
		return;
	}
	if (!strcmp(n, "style:columns") && (v = xml_attr(x, "fo:column-count")) && atoi(v) > 1)
		in->d->lost |= LOST_SECTIONS;
	if (!strcmp(n, "draw:gradient") || !strcmp(n, "draw:fill-image") || !strcmp(n, "draw:stroke-dash")) {
		(void)kept(in, x);
		return;
	}
	if (*s && (*s)->family == 'g' && !strcmp(n, "style:graphic-properties")) {
		(*s)->draw = kept(in, x);
		return;
	}
	if (!strcmp(n, "style:font-face") && in->nfont < 256 && (v = xml_attr(x, "style:name"))) {
		const char *f = xml_attr(x, "svg:font-family");
		snprintf(in->font[in->nfont].name, sizeof in->font->name, "%s", v);
		f = f ? f : v;
		snprintf(in->font[in->nfont++].file, sizeof in->font->file, "%.*s", (int)strcspn(f + (*f == '\''), "',;"), f + (*f == '\''));
	} else if (!strcmp(n, "style:style") || !strcmp(n, "style:default-style")) {
		int f = family_of(xml_attr(x, "style:family"));
		if (!f)
			return;
		if (!(in->st = realloc(in->st, (size_t)(in->nst + 1) * sizeof *in->st)))
			abort();
		OStyle *q = *s = &in->st[in->nst++];
		memset(q, 0, sizeof *q);
		q->family = f, q->mine = -1, q->own = in->own, q->cell = (CellLook){1, 1, 0, 0, AUTO_COLOR};
		snprintf(q->name, sizeof q->name, "%s", (v = xml_attr(x, "style:name")) ? v : "");
		snprintf(q->show, sizeof q->show, "%s", (v = xml_attr(x, "style:display-name")) ? v : q->name);
		snprintf(q->parent, sizeof q->parent, "%s", (v = xml_attr(x, "style:parent-style-name")) ? v : "");
		snprintf(q->list, sizeof q->list, "%s", (v = xml_attr(x, "style:list-style-name")) ? v : "");
		q->outline = (v = xml_attr(x, "style:default-outline-level")) ? atoi(v) : 0;
		if ((v = xml_attr(x, "style:master-page-name")) && *v && f == 'p')
			q->breaks = 1, snprintf(q->page, sizeof q->page, "%s", v);
	} else if (*s && !strcmp(n, "style:text-properties"))
		letters_in(in, x, &(*s)->ops);
	else if (*s && !strcmp(n, "style:paragraph-properties"))
		set_in(x, &(*s)->ops);
	else if (*s && !strcmp(n, "style:tab-stop")) {
		v = xml_attr(x, "style:type");
		const char *l = xml_attr(x, "style:leader-style");
		op_add(&(*s)->ops, O_TAB, tw(xml_attr(x, "style:position")), (v && !strcmp(v, "center") ? TAB_CENTER : v && !strcmp(v, "right") ? TAB_RIGHT : v && !strcmp(v, "char") ? TAB_DECIMAL : TAB_LEFT) | (l && strcmp(l, "none") ? 16 : 0), NULL);
	} else if (*s && !strcmp(n, "style:table-column-properties"))
		(*s)->width = tw(xml_attr(x, "style:column-width"));
	else if (*s && !strcmp(n, "style:table-row-properties"))
		(*s)->height = tw((v = xml_attr(x, "style:min-row-height")) ? v : xml_attr(x, "style:row-height"));
	else if (*s && !strcmp(n, "style:table-properties"))
		(*s)->align = (v = xml_attr(x, "table:align")) && !strcmp(v, "center") ? A_CENTER : v && !strcmp(v, "right") ? A_END : A_START, (*s)->width = tw(xml_attr(x, "style:width"));
	else if (*s && !strcmp(n, "style:table-cell-properties")) {
		(*s)->cell.fill = col(xml_attr(x, "fo:background-color"));
		(*s)->cell.valign = (v = xml_attr(x, "style:vertical-align")) && !strcmp(v, "middle") ? 1 : v && !strcmp(v, "bottom") ? 2 : 0;
		static const char *const b[] = {"fo:border", "fo:border-bottom", "fo:border-top", "fo:border-left", "fo:border-right"};
		for (int i = 0; i < 5 && !(*s)->line; i++)
			(*s)->line = border(xml_attr(x, b[i]), &(*s)->color);
	} else if (!strcmp(n, "text:list-style") && (v = xml_attr(x, "style:name"))) {
		List l;
		list_usual(&l, N_DECIMAL);
		for (int i = 0; i < 9; i++)
			l.lv[i].kind = N_NOTHING;
		if (!(in->ls = realloc(in->ls, (size_t)(in->nls + 1) * sizeof *in->ls)))
			abort();
		snprintf(in->ls[in->nls].name, sizeof in->ls->name, "%s", v);
		in->ls[in->nls].now = 0, *list = in->ls[in->nls++].list = doc_list(in->d, &l);
	} else if (*list > 0 && !strncmp(n, "text:list-level-style-", 22) && (v = xml_attr(x, "text:level"))) {
		*lvl = atoi(v);
		if (*lvl < 1 || *lvl > 9) {
			*lvl = -1;
			return;
		}
		--*lvl;
		ListLevel *q = &in->d->list[*list - 1].lv[*lvl];
		if (!strcmp(n + 22, "bullet")) {
			int len = 0;
			q->kind = N_BULLET, v = xml_attr(x, "text:bullet-char");
			uint32_t c = v && *v ? utf8_get(v, (int)strlen(v), &len) : 0x2022;
			q->text[utf8_put(c >= 0xe000 && c < 0xf900 ? 0x2022 : c, q->text)] = 0;
		} else if (!strcmp(n + 22, "number")) {
			const char *f = xml_attr(x, "style:num-format"), *a = xml_attr(x, "style:num-prefix"), *z = xml_attr(x, "style:num-suffix");
			int deep = (v = xml_attr(x, "text:display-levels")) ? atoi(v) : 1, at = 0;
			q->kind = !f || !*f ? N_NOTHING : *f == 'a' ? N_LOWER : *f == 'A' ? N_UPPER : *f == 'i' ? N_ROMAN : *f == 'I' ? N_BIG_ROMAN : N_DECIMAL;
			q->from = (v = xml_attr(x, "text:start-value")) ? atoi(v) : 1;
			text_whole(q->text, 32, a ? a : "", a ? strlen(a) : 0), at = (int)strlen(q->text);
			for (int i = *lvl - deep + 1; i <= *lvl; i++)
				if (i >= 0 && at < (int)sizeof q->text - 4)
					at += snprintf(q->text + at, sizeof q->text - (size_t)at, "%s%%%d", i > *lvl - deep + 1 && i ? "." : "", i + 1);
			text_whole(q->text + at, sizeof q->text - (size_t)at, z ? z : "", z ? strlen(z) : 0);
		}
	} else if (*list > 0 && *lvl >= 0 && !strcmp(n, "style:list-level-properties")) {
		ListLevel *q = &in->d->list[*list - 1].lv[*lvl];
		if ((v = xml_attr(x, "text:space-before")) || xml_attr(x, "text:min-label-width"))   /* (as it was before 1.2) */
			q->hang = tw(xml_attr(x, "text:min-label-width")), q->left = tw(v) + q->hang;
	} else if (*list > 0 && *lvl >= 0 && !strcmp(n, "style:list-level-label-alignment")) {
		ListLevel *q = &in->d->list[*list - 1].lv[*lvl];
		q->left = tw(xml_attr(x, "fo:margin-left")), q->hang = -tw(xml_attr(x, "fo:text-indent"));
	}
}

/* the list of that name that a text:list is: a new one of its own, when its numbers don't go on from those of the last */
static int list_by(In *in, const char *n, int anew)
{
	int i = in->nls - 1, counts = 0;
	while (n && i >= 0 && strcmp(in->ls[i].name, n))
		i--;
	if (!n || i < 0)
		return 0;
	OList *o = &in->ls[in->last = i];
	const List l = in->d->list[o->list - 1];
	for (int k = 0; k < 9; k++)
		counts |= l.lv[k].kind != N_BULLET && l.lv[k].kind != N_NOTHING;
	if (!o->now || !anew || !counts)
		return o->now = o->now ? o->now : o->list;
	return o->now = doc_list(in->d, &l);
}

/* ODF's names have what isn't a letter as _20_ */
static void unnamed(char *out, size_t n, const char *s)
{
	size_t k = 0;
	for (; *s && k + 2 < n; s++)
		if (*s == '_' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2]) && s[3] == '_') {
			char h[3] = {s[1], s[2], 0};
			k += (size_t)utf8_put((uint32_t)strtoul(h, NULL, 16), out + k), s += 3;
		} else
			out[k++] = *s;
	out[k] = 0;
}

static void styles_mine(In *in)
{
	static const struct { const char *name; int mine; } same[] = {{"Standard", ST_NORMAL}, {"Title", ST_TITLE}, {"Subtitle", ST_SUBTITLE}, {"Heading_20_1", ST_H1}, {"Heading_20_2", ST_H2}, {"Heading_20_3", ST_H3}, {"Heading_20_4", ST_H4}, {"Quotations", ST_QUOTE}};
	Doc *d = in->d;
	Look l = {.size = 24, .color = AUTO_COLOR, .back = AUTO_COLOR};
	Set s = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	look_font(&l, "Liberation Serif");
	style_on(in, style_by(in, "", 'p'), &l, &s, 0);
	Look nl = l;
	Set ns = s;
	style_on(in, style_by(in, "Standard", 'p'), &nl, &ns, 0);
	doc_styles(d, nl.font);
	d->style[ST_NORMAL].look = nl, d->style[ST_NORMAL].set = ns;
	for (int i = 0; i < in->nst; i++) {
		OStyle *o = &in->st[i];
		int m = -1;
		if (o->family != 'p' || !*o->name || o->own)
			continue;
		for (size_t q = 0; q < sizeof same / sizeof *same; q++)
			if (!strcmp(o->name, same[q].name))
				m = same[q].mine;
		if (m < 0) {
			if (d->nstyle >= 400)
				continue;
			char name[sizeof o->show];
			unnamed(name, sizeof name, o->show);
			(void)doc_style(d, name, o->name);
			m = d->nstyle - 1;
		}
		Style *t = &d->style[m];
		t->look = l, t->set = s, t->outline = m >= ST_H1 && m <= ST_H4 ? m - ST_H1 + 1 : o->outline;
		style_on(in, o, &t->look, &t->set, 0);
		t->set.style = (uint16_t)m, o->mine = m;
	}
}

/* ---------- what's drawn ---------- */

static int body_in(In *in, Xml *x, int text, const char *until, int first);

static const Node *style_of(void *arg, const char *family, const char *name)   /* (a gradient, a dash...) */
{
	const In *in = arg;
	for (int i = in->nnode - 1; name && i >= 0; i--)
		if (is(in->node[i], family) && at(in->node[i], "name") && !strcmp(at(in->node[i], "name"), name))
			return in->node[i];
	return NULL;
}

static int picture_of(void *arg, const char *href)
{
	In *in = arg;
	size_t n;
	const char *kind;
	int w, h, pic = 0;
	void *data = href ? zip_whole(&in->z, !strncmp(href, "./", 2) ? href + 2 : href, &n) : NULL;
	if (data && pic_kind(data, n, &kind, &w, &h))
		pic = doc_pic(in->d, data, n, kind, w, h);
	free(data);
	return pic;
}

static const char *const drawn_names[] = {"frame", "g", "custom-shape", "line", "rect", "ellipse", "circle", "connector", "path", "polygon", "polyline"};
static int is_drawn(const char *n)   /* (its name, with its prefix) */
{
	for (size_t i = 0; !strncmp(n, "draw:", 5) && i < sizeof drawn_names / sizeof *drawn_names; i++)
		if (!strcmp(n + 5, drawn_names[i]))
			return 1;
	return 0;
}

/* what's written in a shape, read as the rest of the document is: into a text of its own */
static int words_in(void *arg, Xml *x)
{
	In *in = arg;
	const char *n = x->name;
	if (!strncmp(n, "draw:", 5)) {
		in->words = is_drawn(n) || !strcmp(n, "draw:text-box") ? 0 : in->words;
		in->d->lost |= !strcmp(n, "draw:object") ? LOST_SHAPES : 0;
		return 0;
	}
	if (strcmp(n, "text:p") && strcmp(n, "text:h") && strcmp(n, "text:list") && strcmp(n, "table:table"))
		return 0;
	int text = in->words;
	if (!text && in->deep < 4)
		text = doc_text(in->d);
	else if (!text)   /* (a box in a box in a box...) */
		in->d->lost |= LOST_SHAPES, text = -1;
	if (text < 0) {
		for (int k, deep = 1; deep > 0 && (k = xml_next(x)) > 0;)
			deep += k == XML_START ? 1 : k == XML_END ? -1 : 0;
		return -1;
	}
	in->deep++, (void)body_in(in, x, text, "", 1), in->deep--;
	return in->words = text;
}

static int words_of(const Node *n)   /* (which text that was: 0 none) */
{
	int t = 0;
	for (const Node *k = n->kid; k && t <= 0; k = k->next)
		t = k->took > 0 ? k->took : k->name && strcmp(k->name, "frame") ? words_of(k) : 0;
	return t > 0 ? t : 0;
}

typedef struct { const char *anchor, *wrap, *through, *hp, *hr, *vp, *vr, *border, *back; double room[4]; } Goes;   /* (how a style has it go with the text) */

static void goes_in(const Node *g, Goes *o)
{
	static const char *const room[] = {"margin-left", "margin-top", "margin-right", "margin-bottom"};
	const struct { const char *k; const char **to; } all[] = {{"anchor-type", &o->anchor}, {"wrap", &o->wrap}, {"run-through", &o->through}, {"horizontal-pos", &o->hp}, {"horizontal-rel", &o->hr}, {"vertical-pos", &o->vp}, {"vertical-rel", &o->vr}, {"border", &o->border}, {"border-top", &o->border}, {"background-color", &o->back}};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		*all[i].to = at(g, all[i].k) ? at(g, all[i].k) : *all[i].to;
	for (int i = 0; i < 4; i++)
		o->room[i] = odf_lena(g, room[i], odf_lena(g, "margin", o->room[i]));
}

/* a shape's style and those it's made from, the farthest first */
static void styled(In *in, const Node *n, Graphic *w, Goes *o, Shape *s)
{
	const OStyle *up[24];
	int k = 0;
	for (const OStyle *q = style_by(in, at(n, "style-name"), 'g'); q && k < 24; q = parent_of(in, q))
		up[k++] = q;
	while (k-- > 0)
		if (up[k]->draw)
			odf_graphic(up[k]->draw, w, s), goes_in(up[k]->draw, o);
}

static int side_by(const char *v, const char *mid) { return !v || !strncmp(v, "from-", 5) ? PLACED : !strcmp(v, mid) ? AT_MIDDLE : !strcmp(v, "right") || !strcmp(v, "bottom") || !strcmp(v, "outside") ? AT_END : AT_START; }

static void placed_by(const Node *n, const Goes *o, Drawn *w, int frame)
{
	const char *a = at(n, "anchor-type") ? at(n, "anchor-type") : o->anchor, *z = at(n, "z-index");
	double k = z ? strtod(z, NULL) : 0;
	w->z = k > -1e9 && k < 1e9 ? (int)k : 0;
	if (a && !strcmp(a, "as-char")) {
		w->s->x = w->s->y = 0;
		return;
	}
	const char *wrap = o->wrap ? o->wrap : frame ? "parallel" : "run-through";
	w->go = !strcmp(wrap, "none") ? ABOVE_BELOW : strcmp(wrap, "run-through") ? AROUND : o->through && !strcmp(o->through, "background") ? BEHIND : IN_FRONT;
	w->side = !strcmp(wrap, "left") ? LEFT_ONLY : !strcmp(wrap, "right") ? RIGHT_ONLY : !strcmp(wrap, "biggest") ? WIDER_ONLY : BOTH_SIDES;
	for (int i = 0; i < 4; i++)
		w->room[i] = (float)(o->room[i] > 0 && o->room[i] < 1000 ? o->room[i] : 0);
	const char *page = a && !strcmp(a, "page") ? "page" : "", *h = o->hr ? o->hr : page, *v = o->vr ? o->vr : page;
	w->hof = !strcmp(h, "page") ? OF_PAGE : !strcmp(h, "page-content") ? OF_MARGIN : !strcmp(h, "char") ? OF_LINE : !strcmp(h, "page-start-margin") ? OF_BEFORE : !strcmp(h, "page-end-margin") ? OF_AFTER : OF_TEXT;
	w->vof = !strcmp(v, "page") ? OF_PAGE : !strcmp(v, "page-content") ? OF_MARGIN : !strcmp(v, "line") || !strcmp(v, "char") ? OF_LINE : OF_TEXT;
	if (w->vof == OF_LINE)   /* (up from it, as LibreOffice has it) */
		w->s->y = -w->s->y;
	w->hat = (uint8_t)side_by(o->hp, "center"), w->vat = (uint8_t)side_by(o->vp, "middle");
}

/* a shape, or a frame with text in it; o: how it goes with the text. NULL: nothing we have */
static Drawn *shape_in(In *in, const Node *n, Goes *o)
{
	const Node *box = is(n, "frame") ? kid(n, "text-box") : NULL, *desc = kid(n, "desc") ? kid(n, "desc") : kid(n, "title");
	Graphic g = {0};
	int known = box != NULL, text;
	for (size_t i = 2; i < sizeof drawn_names / sizeof *drawn_names; i++)
		known |= is(n, drawn_names[i]);
	if (!known)
		return NULL;
	Drawn *w = drawn_new(SH_SHAPE, 0, 0);
	Shape *s = w->s;
	styled(in, n, &g, o, s);
	odf_place(n, s);
	if (box && at(box, "min-height"))
		s->h = fmax(s->h, odf_lena(box, "min-height", 0)), s->fit = FIT_GROW;
	else if (box)
		s->fit = FIT_NONE;
	s->h = s->h <= 0 && box ? 20 : s->h, s->w = s->w <= 0 && box ? odf_lena(n, "min-width", 100) : s->w;
	odf_shape(n, s);
	if (!box)
		g.fill = g.fill ? g.fill : "solid", g.stroke = g.stroke ? g.stroke : "solid";
	s->fill = odf_paint(&in->odf, &g, (Paint){0}), odf_line(&in->odf, &g, s);
	if (box && o->border) {   /* (a frame's edge is a paragraph's kind of border) */
		uint32_t c;
		int wide = border(o->border, &c);
		s->line = wide ? c : AUTO_COLOR, s->line_w = wide ? (float)wide / 8 : 0.75f;
	}
	if (box && (!g.fill || !strcmp(g.fill, "none")) && o->back && col(o->back) != AUTO_COLOR)
		s->fill = paint_solid(col(o->back));
	if (at(n, "name"))
		text_whole(s->name, sizeof s->name, at(n, "name"), strlen(at(n, "name")));
	if (desc && desc->kid && desc->kid->text && !(s->alt = strdup(desc->kid->text)))
		abort();
	if ((text = words_of(n)) > 0) {
		const Text *t = &in->d->text[text];
		if (t->n > 1 || (t->n && t->p[0].n) || box)   /* (every line has an empty one) */
			w->text = text;
	}
	const Text *own = &in->d->text[w->text];
	if (w->text && (!own->n || own->p[own->n - 1].table))   /* (none at all: a list with nothing in it) */
		words_begin(in->d, w->text, own->n ? own->p[0].look : doc_look(in->d, &in->d->style[ST_NORMAL].look), doc_set(in->d, &in->d->style[ST_NORMAL].set));
	s->fit = s->fit == FIT_SHRINK ? FIT_NONE : s->fit;
	if (geom_open(s->geom) && !w->text)
		s->kind = SH_LINE;
	double *all[] = {&s->x, &s->y, &s->w, &s->h};
	for (int i = 0; i < 4; i++)
		*all[i] = clampd(*all[i], i < 2 ? -20000 : 0, 20000);
	return w;
}

static void drawn_put(In *in, Para *p, const Look *now, Drawn *w)
{
	Look l = *now;
	if (!p) {   /* (a page's own) */
		if (!(in->wait = realloc(in->wait, (size_t)(in->nwait + 1) * sizeof *in->wait)))
			abort();
		in->wait[in->nwait++] = w;
		return;
	}
	l.link = 0, l.pic = l.field = 0, l.drawn = (uint16_t)doc_drawn(in->d, w);
	if (l.drawn)
		para_add(p, OBJECT, 3, doc_look(in->d, &l));
}

typedef struct { Drawn **w; int n; } Many;
static void group_in(In *in, const Node *n, Many *m, int deep)
{
	for (const Node *k = n->kid; k && deep < 30; k = k->next) {
		Goes o = {0};
		Drawn *w = is(k, "g") ? NULL : shape_in(in, k, &o);
		if (is(k, "g"))
			group_in(in, k, m, deep + 1);
		else if (is(k, "frame") && !w && kid(k, "image")) {
			w = drawn_new(SH_SHAPE, 0, 0), odf_place(k, w->s);
			int pic = picture_of(in, at(kid(k, "image"), "href"));
			w->s->fill = (Paint){.kind = PAINT_PIC, .pic = pic}, in->d->lost |= pic ? 0 : LOST_SHAPES;
		}
		if (w) {
			if (!(m->w = realloc(m->w, (size_t)(m->n + 1) * sizeof *m->w)))
				abort();
			m->w[m->n++] = w;
		}
	}
}

/* what's drawn: into the paragraph (NULL: there's none, it's the page's) */
static void drawing_in(In *in, const Node *n, Para *p, const Look *now)
{
	Goes o = {0};
	if (!is(n, "g")) {
		Drawn *w = shape_in(in, n, &o);
		if (w)
			placed_by(n, &o, w, is(n, "frame")), drawn_put(in, p, now, w);
		return;
	}
	/* a group's, one by one, each at its own place; when text goes round it, or it's in its line, something that isn't seen takes its room */
	Many m = {0};
	Graphic g = {0};
	double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
	Drawn *all = drawn_new(SH_SHAPE, 0, 0);
	styled(in, n, &g, &o, NULL), placed_by(n, &o, all, 0), group_in(in, n, &m, 0);
	for (int i = 0; i < m.n; i++) {
		const Shape *s = m.w[i]->s;
		x0 = fmin(x0, s->x), y0 = fmin(y0, s->y), x1 = fmax(x1, s->x + s->w), y1 = fmax(y1, s->y + s->h);
	}
	int room = all->go == IN_LINE || all->go == AROUND || all->go == ABOVE_BELOW;
	for (int i = 0; i < m.n; i++) {
		Drawn *w = m.w[i];
		w->z = all->z, w->go = room ? IN_FRONT : all->go;
		if (all->go == IN_LINE)
			w->hof = w->vof = OF_LINE, w->s->x -= x0, w->s->y -= y0;
		else {
			double dx = all->hat ? w->s->x - x0 : w->s->x, dy = all->vat ? w->s->y - y0 : w->s->y;
			w->hof = all->hof, w->vof = all->vof, w->hat = all->hat, w->vat = all->vat, w->s->x = w->s->y = 0;
			drawn_placed(in->d, w, dx, dy, x1 - x0, y1 - y0);
		}
		drawn_put(in, p, now, w);
	}
	if (room && m.n) {
		all->s->x = x0, all->s->y = y0, all->s->w = x1 - x0, all->s->h = y1 - y0;
		drawn_put(in, p, now, all);
	} else
		drawn_free(all);
	free(m.w);
}

typedef struct { int style; uint32_t link; } Mark;   /* (a span: its style, or -1; the link it's in) */

/* a footnote or an endnote (x is at it): its text into one of its own, with its mark before it, which the file only has us know. Its number + 1 */
static int note_in(In *in, Xml *x)
{
	Doc *d = in->d;
	const char *v = xml_attr(x, "text:note-class");
	int n = doc_note(d, v && !strcmp(v, "endnote"), NULL);
	for (int k, deep = 1; deep > 0 && (k = xml_next(x)) > 0;) {
		if (k == XML_START && n && !strcmp(x->name, "text:note-citation") && (v = xml_attr(x, "text:label")))
			text_whole(d->note[n - 1].own, sizeof d->note->own, v, strlen(v));
		if (k == XML_START && n && !strcmp(x->name, "text:note-body")) {
			const int was = in->root, inner = in->inner;
			in->root = d->note[n - 1].text, in->inner = 0, (void)body_in(in, x, d->note[n - 1].text, "text:note-body", 0), in->root = was, in->inner = inner;
		} else
			deep += k == XML_START ? 1 : k == XML_END ? -1 : 0;
	}
	if (!n)
		return 0;
	Text *t = &d->text[d->note[n - 1].text];
	if (!t->n || t->p[0].table)
		return n;
	Look l = d->look[t->p[0].nrun ? t->p[0].run[0].look : t->p[0].look];
	l.pic = l.field = l.drawn = 0, l.link = 0;
	uint16_t plain = doc_look(d, &l);
	l.field = FIELD_MARK, l.note = (uint16_t)n, l.flags = (uint16_t)((l.flags & ~L_SUB) | L_SUP);
	para_put(&t->p[0], 0, " ", 1, plain), para_put(&t->p[0], 0, OBJECT, 3, doc_look(d, &l));
	return n;
}

/* what's on the record of changes: each region's number, whose it is, and what was taken out there. x: has come to it, and is left at its end */
static void regions_in(In *in, Xml *x)
{
	Doc *d = in->d;
	const char *v = xml_attr(x, "text:track-changes"), *n;
	char who[64] = "", when[24] = "";
	int kind = -1, text = 0, what = 0;   /* (what: whose letters come: 1 a name, 2 a date) */
	const uint16_t was = in->rev;
	const int root = in->root;
	if (in->root == BODY)
		d->tracking = !v || *v == 't';
	in->rev = 0;
	for (int k, deep = 1; deep > 0 && (k = xml_next(x)) > 0;) {
		n = x->name;
		if (k == XML_TEXT) {
			char *to = what == 1 ? who : when;
			size_t room = what == 1 ? sizeof who : sizeof when, at = strlen(to);
			if (what && at < room)
				text_whole(to + at, room - at, x->text, x->ntext);
			continue;
		}
		deep += k == XML_START ? 1 : -1;
		what = 0;
		if (!strcmp(n, "text:changed-region")) {
			if (k == XML_START) {
				if (!(in->region = realloc(in->region, (size_t)(in->nregion + 1) * sizeof *in->region)))
					abort();
				memset(&in->region[in->nregion], 0, sizeof *in->region);
				v = xml_attr(x, "text:id");
				v = v ? v : xml_attr(x, "xml:id");
				snprintf(in->region[in->nregion++].id, sizeof in->region->id, "%.63s", v ? v : "");
				*who = *when = 0, kind = -1, text = 0;
			} else if (in->nregion) {
				in->region[in->nregion - 1].kind = kind < 0 ? 2 : kind, in->region[in->nregion - 1].text = text;
				if (kind == 0 || kind == 1)
					in->region[in->nregion - 1].rev = doc_rev(d, kind, who, when);
				d->lost |= kind == 2 ? LOST_FORMAT : 0;
			}
		} else if (k != XML_START)
			continue;
		else if (!strcmp(n, "text:insertion") || !strcmp(n, "text:deletion") || !strcmp(n, "text:format-change"))
			kind = n[5] == 'i' ? 0 : n[5] == 'd' ? 1 : 2, text = kind == 1 ? doc_text(d) : 0;
		else if (!strcmp(n, "dc:creator"))
			what = 1;
		else if (!strcmp(n, "dc:date"))
			what = 2;
		else if (kind == 1 && strcmp(n, "office:change-info") && in->taken < 2)   /* (its paragraphs, or its lists, one by one) */
			in->taken++, (void)body_in(in, x, text, "", 1), in->taken--, deep--;
	}
	in->rev = was, in->root = root;
}

/* what was taken out, put back where it was, marked: the paragraph that goes on after it */
static Para *taken_out(Doc *d, Text *b, Para *p, int text, uint16_t rev)
{
	const Text *t = &d->text[text];
	const uint16_t set = p->set, look = p->look;
	const int first = !p->n;
	for (int i = 0; i < t->n; i++) {
		const Para *q = &t->p[i];
		if (i) {   /* (the end of the one before was taken out: this is another) */
			const Para like = *p;
			p->rev = rev, p = text_push(b);
			p->row = like.row, p->col = like.col;
			p->set = q->set, p->look = q->look;
		} else if (first && t->n > 1)
			p->set = q->set, p->look = q->look;
		for (int r = 0, a = 0; r < q->nrun; a = q->run[r++].end)
			para_add(p, q->t + a, q->run[r].end - a, look_rev(d, q->run[r].look, rev));
	}
	if (first && t->n > 1)
		p->set = set, p->look = look;
	return p;
}

/* the paragraphs of a text, as they're read */
typedef struct {
	In *in;
	Doc *d;
	int text;                        /* (which of the document's they go in) */
	Text *b;                         /* (that text: d->text may move) */
	Para *p;                         /* (the paragraph we're in, or NULL) */
	int within, skip;                /* (how many elements we're in; how deep in something that's left out) */
	int inp, sp;                     /* (in a paragraph; the last letter was a space, or there's none yet) */
	Mark span[64]; int ns;           /* (the letters' looks, one in another) */
	Look base, now;                  /* (the paragraph's letters; what's written now, by letters_now) */
	int lists[10], deep, deeper, item, in_item, anew;   /* (the list we're in at each level, and which level (deeper: how many past the ninth); in an item, that has a paragraph already; anew: its numbers begin again) */
	TableIn *tab;
	int nested, ncols, gone;         /* (nested: how deep in tables that aren't kept; gone: in a cell that's covered) */
	int downs[64], row_n, r0;        /* (how far down each column's cell goes on, and how wide: * 1000; how many rows alike, and where this one's cells begin) */
	CellLook cell;
} Body;

static uint16_t letters_now(Body *u)   /* (how what's written now looks: in u->now, and its number) */
{
	u->now = u->base, style_on(u->in, u->span[u->ns].style >= 0 ? &u->in->st[u->span[u->ns].style] : NULL, &u->now, NULL, 0), u->now.link = u->span[u->ns].link, u->now.rev = u->in->rev;
	return doc_look(u->d, &u->now);
}

static void words_in_body(Body *u, const Xml *x)
{
	if (u->skip || !u->inp || !u->p)
		return;
	for (size_t i = 0; i < x->ntext;) {   /* (its spaces and line ends are one space) */
		size_t e = i;
		while (e < x->ntext && !strchr(" \n\t\r", x->text[e]))
			e++;
		if (e > i)
			para_add(u->p, x->text + i, (int)(e - i), letters_now(u)), u->sp = 0;
		i = e;
		if (i < x->ntext) {
			if (!u->sp && u->p->n)
				para_add(u->p, " ", 1, letters_now(u));
			u->sp = 1;
			while (i < x->ntext && strchr(" \n\t\r", x->text[i]))
				i++;
		}
	}
}

static void note_put(Body *u, Xml *x)   /* (its number, where it is) */
{
	Doc *d = u->d;
	int o = note_in(u->in, x);
	u->within--, u->b = &d->text[u->text];   /* (there's another of them now) */
	if (!o) {
		d->lost |= LOST_NOTES;
		return;
	}
	(void)letters_now(u);
	u->now.field = FIELD_NOTE, u->now.note = (uint16_t)o, u->now.link = 0, u->now.flags = (uint16_t)((u->now.flags & ~L_SUB) | L_SUP);
	para_add(u->p, OBJECT, 3, doc_look(d, &u->now)), u->sp = 0;
}

/* something put in, or taken out, is here; or begins or ends */
static void change_at(Body *u, const Xml *x, const char *n)
{
	Doc *d = u->d;
	const char *v = xml_attr(x, "text:change-id");
	int q = 0, kind = n[11] == '-' ? n[12] == 's' ? 1 : 2 : 0;
	while (q < u->in->nregion && (!v || strcmp(u->in->region[q].id, v)))
		q++;
	if (q == u->in->nregion || u->in->region[q].kind != !kind || (!kind && u->in->region[q].text == u->text))   /* (nor what was taken out of itself) */
		return;
	if (kind)
		u->in->rev = kind == 1 ? u->in->region[q].rev : 0;
	else if (u->p)
		u->p = taken_out(d, u->b, u->p, u->in->region[q].text, u->in->region[q].rev), u->sp = 0;
	else   /* (a table, or what's between two of them) */
		d->lost |= LOST_CHANGES;
}

/* where a list's paragraph is, and its number */
static void para_listed(Body *u, const OStyle *ps, Set *s)
{
	Doc *d = u->d;
	const char *own = NULL;
	int far = 0;
	for (const OStyle *q = ps; q && !own && far++ < 24; q = parent_of(u->in, q))
		own = *q->list ? q->list : NULL;
	int l = u->lists[u->deep] ? u->lists[u->deep] : list_by(u->in, own, u->anew);
	u->lists[u->deep] = l, u->anew = 0;
	if (l) {
		const ListLevel *lv = &d->list[l - 1].lv[u->deep > 9 ? 8 : u->deep - 1];
		s->left = lv->left, s->first = -lv->hang;
		s->level = (uint8_t)(u->deep > 9 ? 8 : u->deep - 1);
		s->list = u->item && !u->in_item ? (uint16_t)l : 0;   /* (an item's other paragraphs: where its text is, with no number) */
		if (!s->list)
			s->first = 0;
		u->in_item = 1;
	}
}

/* right to left, its "start" is the left all the same: as LibreOffice has it */
static void rtl_aligned(const Body *u, const OStyle *ps, Set *s)
{
	int said = 0, far = 0;
	for (const OStyle *q = ps; q && !said && far++ < 24; q = parent_of(u->in, q))
		for (int i = 0; i < q->ops.n; i++)
			said |= q->ops.o[i].op == O_ALIGN;
	if (said && s->align != A_CENTER && s->align != A_JUSTIFY)
		s->align = s->align == A_START ? A_END : A_START;
}

static void para_begun(Body *u, const Xml *x, const char *n)
{
	Doc *d = u->d;
	const char *v;
	int heading = n[5] == 'h' ? (v = xml_attr(x, "text:outline-level")) ? atoi(v) : 1 : 0;
	u->p = text_push(u->b), u->inp = 1, u->sp = 1, u->ns = 0;
	if (u->tab)
		u->p->row = u->tab->r < 0 ? 0 : u->tab->r, u->p->col = u->tab->c;
	const OStyle *ps = style_by(u->in, xml_attr(x, "text:style-name"), 'p');
	int m = ps ? ps->mine : heading && heading <= 4 ? ST_H1 + heading - 1 : ST_NORMAL;
	const OStyle *up = ps;
	for (int q = 0; m < 0 && up && q < 20; q++)
		up = parent_of(u->in, up), m = up ? up->mine : -1;
	m = m < 0 ? ST_NORMAL : m;
	Set s = d->style[m].set;
	u->base = d->style[m].look;
	if (u->deep)
		para_listed(u, ps, &s);
	if (ps && ps->mine < 0) {
		Set own = s;
		Look lk = u->base;
		style_on(u->in, ps, &lk, &own, 0);
		/* (its own over the list's; what it has from its style is there already) */
		ops_on(&ps->ops, &u->base, &s, NULL);
		u->base = lk;
	}
	if (s.rtl)
		rtl_aligned(u, ps, &s);
	if (ps && ps->breaks && u->b->n > 1)
		s.breaks = 1;
	if (ps && *ps->page && strcmp(ps->page, u->in->master))   /* (pages of another kind) */
		d->lost |= LOST_SECTIONS;
	s.style = (uint16_t)m;
	u->p->set = doc_set(d, &s), u->p->look = doc_look(d, &u->base);
	d->style[m].used = 1;
	for (int i = 0; i < u->in->nwait && u->text == BODY; i++)
		drawn_put(u->in, u->p, &u->base, u->in->wait[i]);
	u->in->nwait = u->text == BODY ? 0 : u->in->nwait;
}

static void para_ended(Body *u)
{
	if (u->p && u->p->n && u->p->t[u->p->n - 1] == ' ' && u->sp)
		para_cut(u->p, u->p->n - 1, u->p->n);
	if (u->p && u->in->rev)
		u->p->rev = u->in->rev;
	u->inp = 0, u->p = NULL;
}

static void span_in(Body *u, const Xml *x, int go)
{
	Doc *d = u->d;
	if (go && u->ns < 63) {
		OStyle *q = style_by(u->in, xml_attr(x, "text:style-name"), 't');
		/* (within another: over it) */
		if (q && u->span[u->ns].style >= 0 && u->ns > 0) {
			(void)letters_now(u);
			u->base = u->now;
		}
		u->ns++, u->span[u->ns] = (Mark){q ? (int)(q - u->in->st) : -1, u->span[u->ns - 1].link};
	} else if (!go && u->ns)
		u->ns--;
	if (!u->ns && u->p)
		u->base = d->look[u->p->look];
}

static void link_in(Body *u, const Xml *x, int go)
{
	Doc *d = u->d;
	if (go && u->ns < 63) {
		const char *v = xml_attr(x, "xlink:href");
		u->ns++, u->span[u->ns] = (Mark){u->span[u->ns - 1].style, v ? doc_word(d, v) : 0}, d->lost |= v && *v == '#' ? LOST_FIELDS : 0;
	} else if (!go && u->ns)
		u->ns--;
}

static void field_in(Body *u, const Xml *x, const char *n)
{
	const char *v = xml_attr(x, "text:fixed");
	(void)letters_now(u);
	if (v && *v == 't')
		return;
	u->now.field = (uint16_t)(n[5] == 'p' ? n[10] == 'n' ? FIELD_PAGE : FIELD_PAGES : n[5] == 'd' ? FIELD_DATE : n[5] == 'f' ? FIELD_FILE : n[7] == 'm' ? FIELD_TIME : FIELD_TITLE);
	para_add(u->p, OBJECT, 3, doc_look(u->d, &u->now)), u->sp = 0;
	u->skip = 1;   /* (what it said) */
}

static void list_in(Body *u, const Xml *x, int go)
{
	if (go && u->deep < 9) {
		const char *v = xml_attr(x, "text:style-name");
		const char *on = xml_attr(x, "text:continue-numbering");
		if (!u->deep++)
			u->anew = !xml_attr(x, "text:continue-list") && !(on && *on == 't');
		u->lists[u->deep] = v ? list_by(u->in, v, u->anew) : u->deep > 1 ? u->lists[u->deep - 1] : 0;
		u->anew = v ? 0 : u->anew;
	} else if (go)   /* (deeper than lists go: at the ninth's) */
		u->deeper++;
	else if (u->deeper)
		u->deeper--;
	else if (u->deep)
		u->deep--;
	u->item = u->in_item = 0;
}

static void item_in(Body *u, const Xml *x, const char *n, int go)
{
	Doc *d = u->d;
	const char *v;
	u->item = go && n[10] == 'i', u->in_item = !go;
	if (go && u->deep && u->lists[u->deep] && (v = xml_attr(x, "text:start-value"))) {   /* (its numbers from there: a list of its own) */
		List l = d->list[u->lists[u->deep] - 1];
		l.lv[u->deep - 1].from = atoi(v), u->lists[u->deep] = doc_list(d, &l);
		if (u->deep == 1)   /* (and what goes on from it) */
			u->in->ls[u->in->last].now = u->lists[u->deep];
	}
}

static int body_in(In *in, Xml *x, int text, const char *until, int first);

static void table_in(Body *u, Xml *x, int go)   /* (it begins, or ends) */
{
	Doc *d = u->d;
	if (go && u->tab && !u->nested && u->in->inner < 6) {
		int inner = doc_text(d), room = u->in->room;
		u->in->room = u->tab->c < u->tab->nwidth && u->tab->width[u->tab->c] > 2 * u->tab->pad ? u->tab->width[u->tab->c] - 2 * u->tab->pad : 1440;
		u->in->inner++, (void)body_in(u->in, x, inner, "", 1), u->in->inner--, u->in->room = room;
		u->b = &d->text[u->text], u->within--;   /* (there are more of them now) */
		cells_put(d, u->text, inner, u->tab->r < 0 ? 0 : u->tab->r, u->tab->c), u->p = NULL, u->inp = 0;
	} else if (go && u->tab)
		u->nested++, d->lost |= LOST_TABLES;
	else if (go) {
		u->tab = tablein_new(u->b->n), u->ncols = 0;
		const OStyle *ts = style_by(u->in, xml_attr(x, "table:style-name"), 'T');
		u->tab->align = ts ? ts->align : A_START, u->tab->pad = 80;
		memset(u->downs, 0, sizeof u->downs);
	} else if (u->nested)
		u->nested--;
	else if (u->tab) {
		tablein_end(d, u->b, u->tab, u->in->inner ? u->in->room : (int)((d->page.w - d->page.left - d->page.right) * 20));
		u->tab = NULL;
	}
}

static void columns_in(Body *u, const Xml *x)
{
	const char *v;
	OStyle *q = style_by(u->in, xml_attr(x, "table:style-name"), 'c');
	int rep = (v = xml_attr(x, "table:number-columns-repeated")) ? atoi(v) : 1;
	for (int i = 0; i < rep && u->ncols < 63; i++)
		u->tab->width[u->ncols++] = q ? q->width : 0;
	u->tab->nwidth = u->ncols;
}

static void row_in(Body *u, const Xml *x, int go)
{
	const char *v;
	if (go) {
		OStyle *q = style_by(u->in, xml_attr(x, "table:style-name"), 'r');
		u->tab->r++, u->tab->c = 0, u->row_n = (v = xml_attr(x, "table:number-rows-repeated")) ? atoi(v) : 1, u->r0 = u->tab->ncell;
		if (q && u->tab->r < 2048)
			u->tab->height[u->tab->r] = q->height;
	} else
		for (int i = 1, m = u->tab->ncell; i < u->row_n && i < 200; i++) {   /* (the same row again: they're empty) */
			u->tab->r++;
			for (int q = u->r0; q < m; q++)
				u->tab->c = u->tab->cell[q].col, tablein_cell(u->tab, u->tab->cell[q].c);
		}
}

static void cell_begun(Body *u, const Xml *x, int over)   /* (over: it's covered by another) */
{
	const char *v;
	u->tab->r = u->tab->r < 0 ? 0 : u->tab->r;
	OStyle *q = style_by(u->in, xml_attr(x, "table:style-name"), 'e');
	int rep = (v = xml_attr(x, "table:number-columns-repeated")) ? atoi(v) : 1;
	u->cell = q ? q->cell : (CellLook){1, 1, 0, 0, AUTO_COLOR};
	if (q && q->line && !u->tab->line)
		u->tab->line = q->line, u->tab->color = q->color;
	if (over) {
		for (int i = 0; i < rep && u->tab->c < 63; i++, u->tab->c++)
			if (u->downs[u->tab->c] > 0) {
				int w = u->downs[u->tab->c] / 1000;
				u->downs[u->tab->c]--;
				if (w) {
					tablein_cell(u->tab, (CellLook){(uint8_t)w, 1, 2, 0, AUTO_COLOR});
					if (u->downs[u->tab->c] % 1000 == 0)
						u->downs[u->tab->c] = 0;
				}
			}
		u->gone = 1;
		return;
	}
	u->gone = 0;
	u->cell.across = (uint8_t)((v = xml_attr(x, "table:number-columns-spanned")) && atoi(v) > 0 && atoi(v) < 63 ? atoi(v) : 1);
	int down = (v = xml_attr(x, "table:number-rows-spanned")) && atoi(v) > 1 && atoi(v) < 250 ? atoi(v) : 1;
	if (down > 1 && u->tab->c < 63)
		u->downs[u->tab->c] = u->cell.across * 1000 + down - 1;
	for (int i = 1; i < rep && u->tab->c < 62; i++)
		tablein_cell(u->tab, u->cell), u->tab->c++;
}

/* what a table, its rows and its cells say of themselves. 0: it's something else */
static int table_part(Body *u, const Xml *x, const char *n, int go)
{
	if (!u->tab || u->nested)
		return 0;
	if (go && !strcmp(n, "table:table-column"))
		columns_in(u, x);
	else if (!strcmp(n, "table:table-header-rows"))
		u->tab->head |= go;
	else if (!strcmp(n, "table:table-row"))
		row_in(u, x, go);
	else if (!strcmp(n, "table:table-cell") || !strcmp(n, "table:covered-table-cell")) {
		int over = n[6] == 'c';
		if (go)
			cell_begun(u, x, over);
		else if (!over && !u->gone)
			tablein_cell(u->tab, u->cell), u->tab->c++;
		else
			u->gone = 0;
	} else
		return 0;
	return 1;
}

/* the picture in a drawing's frame */
static void picture_in(Body *u, const Node *t, const Node *q)
{
	Doc *d = u->d;
	const char *v, *kind;
	size_t len;
	int w, h, pw = tw(at(t, "width")), ph = tw(at(t, "height"));
	if (!is(q, "image") || !(v = at(q, "href")))
		return;
	void *data = zip_whole(&u->in->z, !strncmp(v, "./", 2) ? v + 2 : v, &len);
	if (data && pic_kind(data, len, &kind, &w, &h)) {
		Para *to = u->p ? u->p : text_push(u->b);
		if (!u->p)   /* (one of its own, on the page) */
			to->set = doc_set(d, &d->style[ST_NORMAL].set), to->look = doc_look(d, &u->base);
		(void)letters_now(u);
		u->now.pic = (uint16_t)doc_pic(d, data, len, kind, w, h), u->now.link = 0;
		u->now.pw = pw > 0 ? pw : w * 15, u->now.ph = ph > 0 ? ph : h * 15;
		if (u->now.pic)
			para_add(to, OBJECT, 3, doc_look(d, &u->now)), u->sp = 0;
	} else
		d->lost |= LOST_SHAPES;
	free(data);
}

static void drawn_in(Body *u, Xml *x)
{
	(void)letters_now(u);
	Look l = u->now;
	int was = u->in->words;
	u->in->words = 0;
	Node *t = tree_from(x, words_in, u->in);
	u->in->words = was, u->within--, u->b = &u->d->text[u->text];   /* (there may be more of them now) */
	if (!is(t, "frame") || kid(t, "text-box"))
		drawing_in(u->in, t, u->p, &l), u->sp = 0;
	for (const Node *q = is(t, "frame") ? t->kid : NULL; q; q = q->next)
		picture_in(u, t, q);
	tree_free(t);
}

/* an element begins (go) or ends: the first of these that it is */
static void body_part(Body *u, Xml *x, const char *n, int go)
{
	Doc *d = u->d;
	const char *v;
	if (!strcmp(n, "text:p") || !strcmp(n, "text:h")) {
		if (go)
			para_begun(u, x, n);
		else
			para_ended(u);
	} else if (!strcmp(n, "text:span"))
		span_in(u, x, go);
	else if (!strcmp(n, "text:a"))
		link_in(u, x, go);
	else if (go && u->p && !strcmp(n, "text:s")) {
		int c = (v = xml_attr(x, "text:c")) ? atoi(v) : 1;
		for (int i = 0; i < c && i < 1000; i++)
			para_add(u->p, " ", 1, letters_now(u));
		u->sp = 0;
	} else if (go && u->p && !strcmp(n, "text:tab"))
		para_add(u->p, "\t", 1, letters_now(u)), u->sp = 0;
	else if (go && u->p && !strcmp(n, "text:line-break"))
		para_add(u->p, "\n", 1, letters_now(u)), u->sp = 1;
	else if (go && u->p && (!strcmp(n, "text:page-number") || !strcmp(n, "text:page-count") || !strcmp(n, "text:date") || !strcmp(n, "text:time") || !strcmp(n, "text:file-name") || !strcmp(n, "text:title")))
		field_in(u, x, n);
	else if (!strcmp(n, "text:list"))
		list_in(u, x, go);
	else if (!strcmp(n, "text:list-item") || !strcmp(n, "text:list-header"))
		item_in(u, x, n, go);
	else if (!strcmp(n, "table:table"))
		table_in(u, x, go);
	else if (table_part(u, x, n, go))
		;
	else if (go && is_drawn(n))
		drawn_in(u, x);
	else if (go && (!strcmp(n, "text:bookmark-ref") || !strcmp(n, "text:reference-ref") || !strcmp(n, "text:sequence") || !strcmp(n, "text:sequence-ref") || !strcmp(n, "text:table-of-content") ||
	                !strcmp(n, "text:expression") || !strcmp(n, "text:variable-get") || !strcmp(n, "text:user-field-get") || !strcmp(n, "text:database-display")))
		d->lost |= LOST_FIELDS;
}

/* what's in an element, up to its end (until), into one of the document's texts; first: the one x is at, and nothing more */
static int body_in(In *in, Xml *x, int text, const char *until, int first)
{
	Doc *d = in->d;
	Body u = {.in = in, .d = d, .text = text, .b = &d->text[text], .span = {{-1, 0}}, .base = d->style[ST_NORMAL].look, .now = d->style[ST_NORMAL].look, .row_n = 1, .cell = {1, 1, 0, 0, AUTO_COLOR}};
	const int one = first;
	int k = 0;
	while (!(one && !first && !u.within) && (k = first ? XML_START : xml_next(x)) > 0) {
		first = 0, u.within += k == XML_START ? 1 : k == XML_END ? -1 : 0;
		if (k == XML_TEXT) {
			words_in_body(&u, x);
			continue;
		}
		const char *n = x->name;
		int go = k == XML_START;
		if (u.skip) {
			u.skip += go ? 1 : -1, d->lost |= go && !strcmp(n, "form:form") ? LOST_SHAPES : 0;
			continue;
		}
		if (!go && !strcmp(n, until))
			break;
		if (go && u.p && in->root == BODY && !in->deep && !strcmp(n, "text:note"))
			note_put(&u, x);
		else if (go && !strcmp(n, "text:tracked-changes"))
			regions_in(in, x), u.within--, u.b = &d->text[text];
		else if (go && (!strcmp(n, "text:change") || !strcmp(n, "text:change-start") || !strcmp(n, "text:change-end")))
			change_at(&u, x, n);
		else if (go && (!strcmp(n, "office:annotation") || !strcmp(n, "text:note") || !strcmp(n, "draw:object") || !strcmp(n, "text:sequence-decls") || !strcmp(n, "office:forms") ||
		                 !strcmp(n, "text:table-of-content-source") || !strcmp(n, "text:alphabetical-index-source"))) {
			d->lost |= n[5] == 'n' && *n == 't' ? LOST_NOTES : !strcmp(n, "office:annotation") ? LOST_COMMENTS : *n == 'd' ? LOST_SHAPES : 0;
			u.skip = 1;
		} else
			body_part(&u, x, n, go);
	}
	if (u.tab)
		tablein_end(d, u.b, u.tab, 9000);
	return k;
}

int odt_load(Doc *d, const char *path)
{
	In *in = calloc(1, sizeof *in);
	static const char *const files[] = {"styles.xml", "content.xml"};
	XmlPart f;
	Xml x;
	int k, bad = -1, master = 0, t = 0, nlay = 0, side = 0;
	if (!in)
		abort();
	in->d = d, in->odf = (Odf){in, style_of, picture_of};
	if (zip_open(&in->z, path) != 0) {
		free(in);
		return -1;
	}
	/* the styles of both first: each may use the other's; then what's written with them */
	for (int pass = 0; pass < 2; pass++) {
		OStyle *s = NULL;
		int list = -1, lvl = -1;
		if (!part_open(&in->z, files[pass], &f, &x))
			continue;
		while ((k = xml_next(&x)) > 0) {
			if (k == XML_TEXT)
				continue;
			if (!strcmp(x.name, "office:body") || !strcmp(x.name, "office:master-styles"))
				break;
			const char *v;
			if (k == XML_START && !strcmp(x.name, "text:notes-configuration") && (v = xml_attr(&x, "text:note-class"))) {
				const char *f = xml_attr(&x, "style:num-format");
				d->notes[!strcmp(v, "endnote")] = !f ? N_DECIMAL : *f == 'a' ? N_LOWER : *f == 'A' ? N_UPPER : *f == 'i' ? N_ROMAN : *f == 'I' ? N_BIG_ROMAN : N_DECIMAL;
			}
			if (!pass && !strcmp(x.name, "style:page-layout"))
				nlay += k == XML_START;
			if (k == XML_START && !strcmp(x.name, "style:page-layout-properties") && !pass && nlay == 1 && !in->laid) {
				Sheet *g = &d->page;
				if ((v = xml_attr(&x, "fo:page-width")))
					g->w = tw(v) / 20.0, g->h = tw(xml_attr(&x, "fo:page-height")) / 20.0;
				v = xml_attr(&x, "fo:margin");
				g->left = tw(xml_attr(&x, "fo:margin-left") ? xml_attr(&x, "fo:margin-left") : v) / 20.0, g->right = tw(xml_attr(&x, "fo:margin-right") ? xml_attr(&x, "fo:margin-right") : v) / 20.0;
				g->top = g->head = tw(xml_attr(&x, "fo:margin-top") ? xml_attr(&x, "fo:margin-top") : v) / 20.0, g->bottom = g->foot = tw(xml_attr(&x, "fo:margin-bottom") ? xml_attr(&x, "fo:margin-bottom") : v) / 20.0;
				if (g->w < 72 || g->h < 72 || g->w > 4000 || g->h > 4000)
					g->w = 595.3, g->h = 841.9;
				if (g->left < 0 || g->right < 0 || g->left + g->right > g->w - 36)
					g->left = g->right = 36;
				if (g->top < 0 || g->bottom < 0 || g->top + g->bottom > g->h - 72)
					g->top = g->bottom = g->head = g->foot = 36;
				g->across = g->w > g->h;
				in->laid = 1;
			}
			if (!pass && k == XML_START && nlay == 1 && (!strcmp(x.name, "style:header-style") || !strcmp(x.name, "style:footer-style")))
				side = x.name[6] == 'h' ? 1 : 2;
			if (!pass && k == XML_START && nlay == 1 && side && !strcmp(x.name, "style:header-footer-properties")) {   /* (the body's from where they end) */
				v = xml_attr(&x, "fo:min-height") ? xml_attr(&x, "fo:min-height") : xml_attr(&x, "svg:height");
				double more = tw(v) / 20.0, gap = tw(xml_attr(&x, side == 1 ? "fo:margin-bottom" : "fo:margin-top")) / 20.0;   /* (the room between is in the height) */
				more = more > gap ? more : gap;
				*(side == 1 ? &d->page.top : &d->page.bottom) += more > 0 && more < 400 ? more : 0;
			}
			style_part(in, &x, k, &s, &list, &lvl);
		}
		part_shut(d, &f, &x, k);
	}
	styles_mine(in);
	for (int pass = 0; pass < 2; pass++) {
		if (!part_open(&in->z, files[pass], &f, &x))
			continue;
		while ((k = xml_next(&x)) > 0) {
			const char *v;
			if (k != XML_START)
				continue;
			if (!pass && !strcmp(x.name, "style:master-page") && !master++)
				snprintf(in->master, sizeof in->master, "%s", (v = xml_attr(&x, "style:name")) ? v : "");
			else if (!pass && master == 1 && (!strncmp(x.name, "style:header", 12) || !strncmp(x.name, "style:footer", 12))) {
				int which = x.name[6] == 'h' ? HEADER : FOOTER;
				if (x.name[12] && strcmp(x.name + 12, "-first") && strcmp(x.name + 12, "-left"))
					continue;
				which += !x.name[12] ? 0 : x.name[13] == 'f' ? 2 : 4;
				v = xml_attr(&x, "style:display");
				char end[24];
				if (v && !strcmp(v, "false"))
					continue;
				snprintf(end, sizeof end, "%s", x.name);
				d->page.other_first |= which == FIRST_HEADER || which == FIRST_FOOTER, d->page.other_even |= which >= EVEN_HEADER;
				text_clear(&d->text[which]);
				in->root = which;
				if (body_in(in, &x, which, end, 0) <= 0) {   /* (cut short) */
					k = XML_BAD;
					break;
				}
			} else if (pass && !strcmp(x.name, "office:text")) {
				text_clear(&d->text[BODY]);
				bad = 0;
				in->root = BODY;
				if (body_in(in, &x, BODY, "office:text", 0) <= 0) {
					k = XML_BAD;
					break;
				}
			}
		}
		if (pass && k < 0 && !d->text[BODY].n)
			bad = -1;
		part_shut(d, &f, &x, k);
	}
	d->adds = 1;
	if (part_open(&in->z, "settings.xml", &f, &x)) {
		int it = 0;
		while ((k = xml_next(&x)) > 0)
			if (k == XML_TEXT && it)
				d->adds = x.ntext < 5 || strncmp(x.text, "false", 5);
			else if (k != XML_TEXT)
				it = k == XML_START && xml_attr(&x, "config:name") && !strcmp(xml_attr(&x, "config:name"), "AddParaTableSpacing");
		part_shut(d, &f, &x, k);
	}
	if (part_open(&in->z, "meta.xml", &f, &x)) {
		while ((k = xml_next(&x)) > 0)
			if (k != XML_TEXT)
				t = k != XML_START ? 0 : !strcmp(x.name, "dc:title") ? 1 : !strcmp(x.name, "meta:initial-creator") ? 2 : !strcmp(x.name, "meta:creation-date") ? 3 : 0;
			else if (t == 1)
				text_whole(d->title, 250, x.text, x.ntext);
			else if (t)
				text_whole(t == 2 ? d->author : d->made, t == 2 ? sizeof d->author : sizeof d->made, x.text, x.ntext);
		part_shut(d, &f, &x, k);
	}
	if (in->nwait) {   /* (a page's own, with nothing written after them) */
		const Look l = d->style[ST_NORMAL].look;
		words_begin(d, BODY, doc_look(d, &l), doc_set(d, &d->style[ST_NORMAL].set));
		for (int i = 0; i < in->nwait; i++)
			drawn_put(in, &d->text[BODY].p[d->text[BODY].n - 1], &l, in->wait[i]);
	}
	for (int i = 0; i < in->nst; i++)
		free(in->st[i].ops.o);
	for (int i = 0; i < in->nnode; i++)
		tree_free(in->node[i]);
	free(in->region), free(in->st), free(in->ls), free(in->node), free(in->wait);
	zip_close(&in->z), free(in);
	return bad;
}

/* ---------- written ---------- */

#define NS "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" " \
           "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" " \
           "xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" office:version=\"1.3\""
static const char decl[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";

static void inch(ZipOut *z, const char *k, int32_t t) { zip_printf(z, " %s=\"%s%d.%04din\"", k, t < 0 ? "-" : "", abs(t) / 1440, (int)((long long)(abs(t) % 1440) * 10000 / 1440)); }

static void look_out(ZipOut *z, const Look *l)
{
	zip_put(z, "<style:text-properties"), zip_attr(z, "style:font-name", l->font), zip_attr(z, "fo:font-family", l->font), zip_attr(z, "style:font-name-asian", l->font), zip_attr(z, "style:font-name-complex", l->font);
	const char *w = l->flags & L_BOLD ? "bold" : "normal", *i = l->flags & L_ITALIC ? "italic" : "normal";
	zip_printf(z, " fo:font-size=\"%d%spt\" style:font-size-asian=\"%d%spt\" style:font-size-complex=\"%d%spt\"", l->size / 2, l->size & 1 ? ".5" : "", l->size / 2, l->size & 1 ? ".5" : "", l->size / 2, l->size & 1 ? ".5" : "");
	zip_printf(z, " fo:font-weight=\"%s\" style:font-weight-asian=\"%s\" style:font-weight-complex=\"%s\" fo:font-style=\"%s\" style:font-style-asian=\"%s\" style:font-style-complex=\"%s\"", w, w, w, i, i, i);
	zip_put(z, l->flags & L_UNDER ? " style:text-underline-style=\"solid\" style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\"" : " style:text-underline-style=\"none\"");
	zip_put(z, l->flags & L_STRIKE ? " style:text-line-through-style=\"solid\"" : " style:text-line-through-style=\"none\"");
	zip_put(z, l->flags & L_SUP ? " style:text-position=\"super 58%\"" : l->flags & L_SUB ? " style:text-position=\"sub 58%\"" : " style:text-position=\"0% 100%\"");
	zip_printf(z, " fo:text-transform=\"%s\" fo:font-variant=\"%s\"", l->flags & L_CAPS ? "uppercase" : "none", l->flags & L_SMALL ? "small-caps" : "normal");
	if (l->color == AUTO_COLOR)
		zip_put(z, " style:use-window-font-color=\"true\"");
	else
		zip_printf(z, " fo:color=\"#%06x\"", l->color);
	zip_printf(z, l->back == AUTO_COLOR ? " fo:background-color=\"transparent\"/>" : " fo:background-color=\"#%06x\"/>", l->back);
}

static void set_out(ZipOut *z, const Set *s)
{
	static const char *const al[] = {"start", "center", "end", "justify"}, *const kind[] = {"left", "center", "right", "char"};
	zip_put(z, "<style:paragraph-properties");
	inch(z, "fo:margin-left", s->left), inch(z, "fo:margin-right", s->right), inch(z, "fo:text-indent", s->first), inch(z, "fo:margin-top", s->before), inch(z, "fo:margin-bottom", s->after);
	if (s->spacing == SP_TIMES)
		zip_printf(z, " fo:line-height=\"%d%%\"", (s->line * 100 + 120) / 240);
	else
		inch(z, s->spacing == SP_EXACT ? "fo:line-height" : "style:line-height-at-least", s->line);
	zip_printf(z, " fo:text-align=\"%s\" style:writing-mode=\"%s\" fo:keep-with-next=\"%s\" fo:keep-together=\"%s\" fo:break-before=\"%s\" style:contextual-spacing=\"%s\" fo:orphans=\"2\" fo:widows=\"2\"", s->rtl && s->align == A_START ? "end" : s->rtl && s->align == A_END ? "start" : al[s->align], s->rtl ? "rl-tb" : "lr-tb", s->keep ? "always" : "auto",
	           s->whole ? "always" : "auto", s->breaks ? "page" : "auto", s->tight ? "true" : "false");
	zip_printf(z, s->fill == AUTO_COLOR ? " fo:background-color=\"transparent\"" : " fo:background-color=\"#%06x\"", s->fill);
	if (s->rule != AUTO_COLOR)
		zip_printf(z, " fo:border-bottom=\"0.75pt solid #%06x\" fo:padding-bottom=\"0.02in\"", s->rule);
	zip_put(z, "><style:tab-stops>");
	for (int i = 0; i < s->ntab; i++) {
		zip_printf(z, "<style:tab-stop style:type=\"%s\"%s", kind[s->tab[i].kind], s->tab[i].kind == TAB_DECIMAL ? " style:char=\".\"" : "");
		if (s->tab[i].dots)
			zip_put(z, " style:leader-style=\"dotted\" style:leader-text=\".\"");
		inch(z, "style:position", s->tab[i].at), zip_put(z, "/>");
	}
	zip_put(z, "</style:tab-stops></style:paragraph-properties>");
}

static const char *const own_name[] = {"Standard", "Title", "Subtitle", "Heading_20_1", "Heading_20_2", "Heading_20_3", "Heading_20_4", "Quotations"};
static void style_name(ZipOut *z, const Doc *d, int i)
{
	if (i < ST_OWN) {
		zip_put(z, own_name[i]);
		return;
	}
	for (const char *p = d->style[i].id; *p; p++)   /* (letters and figures only) */
		if (isalnum((unsigned char)*p) || *p == '_' || *p == '-' || (unsigned char)*p > 127)
			zip_write(z, p, 1);
		else
			zip_printf(z, "_%02x_", (unsigned char)*p);
}

/* what's written in a document's body, or its header and footer: and in the shapes and notes there, and in theirs */
typedef struct { int *text, n; } Texts;
static void texts_with(const Doc *d, int text, Texts *t)
{
	if (!(t->text = realloc(t->text, (size_t)(t->n + 1) * sizeof *t->text)))
		abort();
	t->text[t->n++] = text;
	for (int i = 0; i < d->text[text].n && (d->ndrawn || d->nnote); i++)
		for (int r = 0; r < d->text[text].p[i].nrun; r++) {
			const Look *l = &d->look[d->text[text].p[i].run[r].look];
			if (l->drawn && d->drawn[l->drawn - 1]->text)
				texts_with(d, d->drawn[l->drawn - 1]->text, t);
			if (l->field == FIELD_NOTE && l->note && text == BODY)
				texts_with(d, d->note[l->note - 1].text, t);
		}
}

/* ---- changes on the record: while it's written, the texts that have some have points in their place (FIELD_POINT: pw which, note whose),
 * and what was taken out is in texts of its own, as it goes in the file ---- */
enum { AT_BEGIN = 1, AT_FINISH, AT_GONE };
typedef struct { uint16_t rev; int from, text; } Stretch;            /* (from: the text it's in; text: what was taken out) */
typedef struct { Stretch *r; int n; struct { int i; Text was; } *t; int nt, ntext; } Regions;

static void point_add(Doc *d, Para *p, int region, int what)
{
	Look l = d->look[p->nrun ? p->run[p->nrun - 1].look : p->look];
	l.pic = l.drawn = 0, l.link = 0, l.rev = 0, l.field = FIELD_POINT, l.note = (uint16_t)(region + 1), l.pw = what;
	para_add(p, OBJECT, 3, doc_look(d, &l));
}

static int region_new(Doc *d, Regions *o, uint16_t rev, int from)   /* (-1: there are too many) */
{
	if (o->n >= 65000)
		return -1;
	if (!(o->r = realloc(o->r, (size_t)(o->n + 1) * sizeof *o->r)))
		abort();
	o->r[o->n] = (Stretch){rev, from, rev_gone(d, rev) ? doc_text(d) : 0};
	return o->n++;
}

static Para *begun(Text *t, const Para *like, int cell)   /* (an empty one that's set as that one) */
{
	Para *q = text_push(t);
	q->set = like->set, q->look = like->look;
	if (cell)
		q->table = like->table, q->row = like->row, q->col = like->col;
	return q;
}

static void points_in(Doc *d, int text, Regions *o)
{
	const Text was = d->text[text];
	Text out = {0};
	int now = -1, join = 0;          /* (the region we're in) */
	uint16_t rev = 0;
	for (int i = 0; i < was.n; i++) {
		const Para *p = &was.p[i], *next = i + 1 < was.n ? p + 1 : NULL;
		const int whole = para_cells(d, p) != 0, on = next && next->table == p->table && next->row == p->row && next->col == p->col && !para_cells(d, next);   /* (on: another in the same cell) */
		Para *q = join ? &out.p[out.n - 1] : begun(&out, p, 1);
		if (join) {
			int some = 0;
			for (int r = 0; r < q->nrun; r++)
				some |= d->look[q->run[r].look].field != FIELD_POINT;
			if (!some)   /* (nothing's left of those before it: it's this one) */
				q->set = p->set, q->look = p->look;
			if (now >= 0)
				(void)begun(&d->text[o->r[now].text], p, 0);
		}
		for (int r = 0, a = 0; r <= p->nrun; r++) {   /* (its runs, and its end) */
			const int end = r == p->nrun;
			const uint16_t k = end ? 0 : p->run[r].look, own = whole ? 0 : end ? on ? p->rev : 0 : d->look[k].rev;
			if (own != rev) {
				if (now >= 0 && !rev_gone(d, rev))
					point_add(d, q, now, AT_FINISH);
				rev = own, now = rev ? region_new(d, o, rev, text) : -1;
				if (now >= 0)
					point_add(d, q, now, rev_gone(d, rev) ? AT_GONE : AT_BEGIN);
				if (now >= 0 && rev_gone(d, rev))
					(void)begun(&d->text[o->r[now].text], p, 0);
			}
			if (end)
				break;
			if (!rev_gone(d, rev))
				para_add(q, p->t + a, p->run[r].end - a, look_rev(d, k, 0));
			else if (now >= 0) {
				Text *t = &d->text[o->r[now].text];
				para_add(&t->p[t->n - 1], p->t + a, p->run[r].end - a, look_rev(d, k, 0));
			}
			a = p->run[r].end;
		}
		join = rev_gone(d, rev);
	}
	if (!(o->t = realloc(o->t, (size_t)(o->nt + 1) * sizeof *o->t)))
		abort();
	o->t[o->nt].i = text, o->t[o->nt++].was = was, d->text[text] = out;
}

static void points_make(Doc *d, Regions *o)
{
	*o = (Regions){.ntext = d->ntext};
	for (int i = 0; i < o->ntext && d->nrev; i++) {
		int some = 0;
		for (int k = 0; k < d->text[i].n && !some; k++) {
			some = d->text[i].p[k].rev;
			for (int r = 0; r < d->text[i].p[k].nrun; r++)
				some |= d->look[d->text[i].p[k].run[r].look].rev;
		}
		if (some)
			points_in(d, i, o);
	}
}

static void points_back(Doc *d, Regions *o)   /* (as it was) */
{
	for (int i = 0; i < o->nt; i++)
		text_clear(&d->text[o->t[i].i]), d->text[o->t[i].i] = o->t[i].was;
	for (; d->ntext > o->ntext; d->ntext--)
		text_clear(&d->text[d->ntext - 1]);
	free(o->r), free(o->t);
}

/* the automatic styles a text uses: a paragraph's by its setting and look together, a run's by its look */
typedef struct { uint8_t *look; struct { uint16_t set, look; } *p; int np; } Used;
static int pair_of(Used *u, uint16_t set, uint16_t look)
{
	static int last;
	if (last < u->np && u->p[last].set == set && u->p[last].look == look)
		return last;
	for (last = 0; last < u->np; last++)
		if (u->p[last].set == set && u->p[last].look == look)
			return last;
	if (!(u->p = realloc(u->p, (size_t)(u->np + 1) * sizeof *u->p)))
		abort();
	u->p[u->np].set = set, u->p[u->np].look = look;
	return u->np++;
}

static void auto_styles(ZipOut *z, Doc *d, const Texts *in, const Buf *shapes, Used *u, const char *pre)
{
	memset(u, 0, sizeof *u);
	if (!(u->look = calloc((size_t)d->nlook + 1, 1)))
		abort();
	for (int t = 0; t < in->n; t++)
		for (int i = 0; i < d->text[in->text[t]].n; i++) {
			const Para *p = &d->text[in->text[t]].p[i];
			(void)pair_of(u, p->set, p->look);
			for (int r = 0; r < p->nrun; r++)
				u->look[p->run[r].look] = 1;
		}
	for (int i = 0; i < u->np; i++) {
		const Set *s = &d->set[u->p[i].set];
		zip_printf(z, "<style:style style:name=\"%sP%d\" style:family=\"paragraph\" style:parent-style-name=\"", pre, i), style_name(z, d, s->style < d->nstyle ? s->style : 0), zip_put(z, "\">");
		set_out(z, s), look_out(z, &d->look[u->p[i].look]), zip_put(z, "</style:style>");
	}
	for (int i = 0; i < d->nlook; i++)
		if (u->look[i])
			zip_printf(z, "<style:style style:name=\"%sT%d\" style:family=\"text\">", pre, i), look_out(z, &d->look[i]), zip_put(z, "</style:style>");
	for (int i = 0; i < d->nlook; i++)
		if (u->look[i] && d->look[i].drawn && shapes[d->look[i].drawn - 1].p)
			zip_printf(z, "<style:style style:name=\"%sg%d\" style:family=\"graphic\">%s</style:style>", pre, d->look[i].drawn, shapes[d->look[i].drawn - 1].p);
}

/* ---- shapes ---- */

/* what the page doesn't say as we do, as places on it */
static Drawn *put_plainly(const Doc *d, int drawn)
{
	Drawn *w = drawn_copy(d->drawn[drawn - 1]);
	int of = w->vof;
	if (w->s->fit == FIT_GROW)
		w->s->h = drawn_tall((Doc *)d, drawn);
	if (w->go != IN_LINE && (of == OF_BEFORE || of == OF_AFTER)) {
		int hat = w->hat;
		double x = w->s->x;
		w->hat = PLACED, drawn_placed(d, w, 0, of == OF_AFTER ? d->page.h - d->page.bottom : 0, w->s->w, w->s->h);
		w->vof = OF_PAGE, w->hat = (uint8_t)hat, w->s->x = x;
	}
	return w;
}

/* a text box is a frame: it can have all in it that a page can */
static int framed(const Drawn *w) { return w->text && !strcmp(w->s->geom, "rect") && !w->s->npath && w->s->turn == 0; }

/* what its style says; common: the gradients and pictures it names, for everyone's */
static void drawn_style(const Doc *d, int drawn, Buf *b, Buf *common, int *shades)
{
	static const char *const wrap[] = {"parallel", "left", "right", "biggest"}, *const h[] = {"page", "page-content", "paragraph", "char", "page-start-margin", "page-end-margin"}, *const v[] = {"page", "page-content", "paragraph", "line", "page", "page"};
	static const char *const he[] = {"from-left", "left", "center", "right"}, *const ve[] = {"from-top", "top", "middle", "bottom"};
	Drawn *w = put_plainly(d, drawn);
	const Shape *s = w->s;
	buf_put(b, "<style:graphic-properties");
	if (w->go == IN_LINE)
		buf_put(b, " style:vertical-pos=\"top\" style:vertical-rel=\"baseline\"");
	else {
		buf_putf(b, " style:wrap=\"%s\" style:run-through=\"%s\" style:number-wrapped-paragraphs=\"no-limit\" style:flow-with-text=\"false\"", w->go == ABOVE_BELOW ? "none" : w->go == AROUND ? wrap[w->side] : "run-through", w->go == BEHIND ? "background" : "foreground");
		buf_putf(b, " style:horizontal-pos=\"%s\" style:horizontal-rel=\"%s\" style:vertical-pos=\"%s\" style:vertical-rel=\"%s\"", he[w->hat], h[w->hof], ve[w->vat], v[w->vof]);
		buf_putf(b, " fo:margin-left=\"%.4fcm\" fo:margin-top=\"%.4fcm\" fo:margin-right=\"%.4fcm\" fo:margin-bottom=\"%.4fcm\"", w->room[0] * 2.54 / 72, w->room[1] * 2.54 / 72, w->room[2] * 2.54 / 72, w->room[3] * 2.54 / 72);
	}
	odf_fill_out(b, common, shades, s->kind == SH_LINE || (s->fill.kind == PAINT_PIC && !s->fill.pic) ? &(Paint){0} : &s->fill, d, "Pictures/image");
	odf_line_out(b, s), odf_box_out(b, s);
	if (framed(w)) {
		if (s->line == AUTO_COLOR)
			buf_put(b, " fo:border=\"none\"");
		else
			buf_putf(b, " fo:border=\"%.2fpt %s #%06x\"", s->line_w, s->dash ? s->dash == 2 ? "dotted" : "dashed" : "solid", s->line & 0xffffff);
		if (s->fill.kind == PAINT_SOLID && !s->fill.clear)
			buf_putf(b, " fo:background-color=\"#%06x\"", s->fill.c & 0xffffff);
	}
	buf_put(b, "/>");
	drawn_free(w);
}

static void flow_out(ZipOut *z, const Doc *d, const Text *b, int a, int e, Used *u, const char *pre, uint8_t *seen);
static void text_out(ZipOut *z, const Doc *d, int text, Used *u, const char *pre);

static void drawn_out(ZipOut *z, const Doc *d, int drawn, Used *u, const char *pre)
{
	if (d->drawn[drawn - 1]->kept)   /* (a chart: it has no place for one from a Word file) */
		return;
	Drawn *w = put_plainly(d, drawn);
	const Shape *s = w->s;
	Buf b = {0};
	int frame = framed(w), line = s->kind == SH_LINE && !s->npath && s->turn == 0 && (!strcmp(s->geom, "line") || !strcmp(s->geom, "straightConnector1"));
	const char *tag = frame ? "frame" : line ? "line" : "custom-shape";
	buf_putf(&b, "<draw:%s draw:style-name=\"%sg%d\" text:anchor-type=\"%s\" draw:z-index=\"%d\"", tag, pre, drawn, w->go == IN_LINE ? "as-char" : w->hof == OF_LINE || w->vof == OF_LINE ? "char" : "paragraph", w->z < 0 ? 0 : w->z);
	if (*s->name)
		buf_put(&b, " draw:name=\""), buf_esc(&b, s->name, strlen(s->name)), buf_put(&b, "\"");
	if (w->go == IN_LINE)
		w->s->x = w->s->y = 0;
	else if (w->vof == OF_LINE)   /* (up from it: as LibreOffice has it) */
		w->s->y = -w->s->y;
	if (line) {
		double x0 = s->flipx ? s->x + s->w : s->x, x1 = s->flipx ? s->x : s->x + s->w, y0 = s->flipy ? s->y + s->h : s->y, y1 = s->flipy ? s->y : s->y + s->h;
		buf_putf(&b, " svg:x1=\"%.4fcm\" svg:y1=\"%.4fcm\" svg:x2=\"%.4fcm\" svg:y2=\"%.4fcm\"", x0 * 2.54 / 72, y0 * 2.54 / 72, x1 * 2.54 / 72, y1 * 2.54 / 72);
	} else
		odf_place_out(&b, s);
	buf_put(&b, frame || line ? ">" : " xmlns:deskpad=\"https://github.com/PlayNeth/Deskpad\">");
	if (frame)   /* (one that grows says how tall it is at least) */
		s->fit == FIT_GROW ? buf_putf(&b, "<draw:text-box fo:min-height=\"%.4fcm\">", 8 * 2.54 / 72) : buf_put(&b, "<draw:text-box>");
	else if (s->alt)
		buf_put(&b, "<svg:desc>"), buf_esc(&b, s->alt, strlen(s->alt)), buf_put(&b, "</svg:desc>");
	zip_write(z, b.p, b.n), b.n = 0;
	if (frame)
		text_out(z, d, w->text, u, pre), zip_put(z, "</draw:text-box>");
	else if (w->text) {   /* (only paragraphs go in one) */
		uint8_t *seen = calloc((size_t)d->nlist + 1, 1);
		if (!seen)
			abort();
		flow_out(z, d, &d->text[w->text], 0, d->text[w->text].n, u, pre, seen);
		free(seen);
	} else
		zip_put(z, "<text:p/>");
	if (frame && s->alt)
		buf_put(&b, "<svg:desc>"), buf_esc(&b, s->alt, strlen(s->alt)), buf_put(&b, "</svg:desc>");
	if (!frame && !line)
		odf_outline_out(&b, s);
	buf_putf(&b, "</draw:%s>", tag);
	zip_write(z, b.p, b.n), free(b.p);
	drawn_free(w);
}

static void letters_out(ZipOut *z, const char *s, int n, int *sp)   /* (sp: a space here would be lost) */
{
	for (int i = 0; i < n;) {
		int k = i;
		while (k < n && s[k] != ' ' && s[k] != '\t' && s[k] != '\n')
			k++;
		if (k > i)
			zip_text(z, s + i, (size_t)(k - i)), *sp = 0;
		i = k;
		if (i >= n)
			break;
		if (s[i] == '\t')
			zip_put(z, "<text:tab/>"), i++, *sp = 0;
		else if (s[i] == '\n')
			zip_put(z, "<text:line-break/>"), i++, *sp = 1;
		else {
			int c = 0;
			while (i < n && s[i] == ' ')
				c++, i++;
			if (!*sp && i < n)
				zip_put(z, " "), c--;
			if (c)
				zip_printf(z, "<text:s text:c=\"%d\"/>", c);
			*sp = 0;
		}
	}
}

static void note_out(ZipOut *z, const Doc *d, int note, Used *u, const char *pre)
{
	const Footnote *o = &d->note[note - 1];
	zip_printf(z, "<text:note text:id=\"%s%d\" text:note-class=\"%s\"><text:note-citation", o->end ? "edn" : "ftn", note, o->end ? "endnote" : "footnote");
	if (*o->own)
		zip_attr(z, "text:label", o->own);
	zip_put(z, ">"), *o->own ? zip_text(z, o->own, strlen(o->own)) : zip_printf(z, "%d", o->no ? o->no : 1);
	zip_put(z, "</text:note-citation><text:note-body>"), text_out(z, d, o->text, u, pre), zip_put(z, "</text:note-body></text:note>");
}

static int npicture;
static void words_para(ZipOut *z, const Doc *d, const Para *p, Used *u, const char *pre)   /* (one with no table in it) */
{
	static const char *const what[] = {"", "<text:page-number text:select-page=\"current\">1</text:page-number>", "<text:page-count>1</text:page-count>", "<text:date/>", "<text:time/>", "<text:file-name/>", "<text:title/>"};
	const Set *s = &d->set[p->set];
	int o = s->style < d->nstyle ? d->style[s->style].outline : 0, sp = 1, mark = 0;   /* (mark: a note's own is before it: it goes without saying, and the space after it) */
	if (o)
		zip_printf(z, "<text:h text:outline-level=\"%d\"", o);
	else
		zip_put(z, "<text:p");
	zip_printf(z, " text:style-name=\"%sP%d\">", pre, pair_of(u, p->set, p->look));
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		int e = p->run[r].end;
		if (l->field == FIELD_MARK) {
			mark = 1;
			continue;
		}
		if (l->field == FIELD_POINT) {
			zip_printf(z, "<text:change%s text:change-id=\"ct%d\"/>", l->pw == AT_BEGIN ? "-start" : l->pw == AT_FINISH ? "-end" : "", l->note);
			continue;
		}
		a += mark && (p->t[a] == ' ' || p->t[a] == '\t'), mark = 0;
		if (a == e)
			continue;
		if (l->link)
			zip_put(z, "<text:a xlink:type=\"simple\""), zip_attr(z, "xlink:href", d->word[l->link]), zip_put(z, ">");
		zip_printf(z, "<text:span text:style-name=\"%sT%d\">", pre, p->run[r].look);
		if ((l->pic || l->field || l->drawn) && !strncmp(p->t + a, OBJECT, 3))
			for (int i = a; i < e; i += 3) {
				if (l->drawn)
					drawn_out(z, d, l->drawn, u, pre);
				else if (l->field == FIELD_NOTE) {
					if (l->note)
						note_out(z, d, l->note, u, pre);
				} else if (l->field == FIELD_SUM) {
					const char *t = l->kept ? d->kept[l->kept - 1]->say : "";
					zip_text(z, t, strlen(t));
				} else if (l->field)
					zip_put(z, what[l->field]);
				else {
					npicture++;
					zip_printf(z, "<draw:frame draw:name=\"Picture %d\" text:anchor-type=\"as-char\" draw:style-name=\"fr\"", npicture), inch(z, "svg:width", l->pw), inch(z, "svg:height", l->ph);
					zip_printf(z, "><draw:image xlink:href=\"Pictures/image%d.%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/></draw:frame>", l->pic, d->pic[l->pic - 1].kind);
				}
				sp = 0;
			}
		else
			letters_out(z, p->t + a, e - a, &sp);
		zip_put(z, l->link ? "</text:span></text:a>" : "</text:span>");
	}
	zip_put(z, o ? "</text:h>" : "</text:p>");
}

static void part_out(ZipOut *z, const Doc *d, const Para *p, int a, int b, Used *u, const char *pre)
{
	Para q = para_copy(p);
	para_cut(&q, b, q.n), para_cut(&q, 0, a);
	words_para(z, d, &q, u, pre), para_free(&q);
}

static void para_out(ZipOut *z, const Doc *d, const Para *p, Used *u, const char *pre)   /* (what's before a table in it, the table, and what's after) */
{
	int a = 0, k = cells_from(d, p, 0);
	if (k < 0)
		words_para(z, d, p, u, pre);
	for (; k >= 0; a = k + 3, k = cells_from(d, p, a)) {
		if (k > a)
			part_out(z, d, p, a, k, u, pre);
		text_out(z, d, d->drawn[d->look[para_look_at(p, k)].drawn - 1]->text, u, pre);
	}
	if (a && a < p->n)
		part_out(z, d, p, a, p->n, u, pre);
}

/* paragraphs from a to b, those of a list within it: opened and shut as their levels ask */
static void flow_out(ZipOut *z, const Doc *d, const Text *b, int a, int e, Used *u, const char *pre, uint8_t *seen)
{
	int deep = 0, list = 0;
	for (int i = a; i < e; i++) {
		const Set *s = &d->set[b->p[i].set];
		int want = s->list ? s->level + 1 : 0;
		if (deep && (s->list != list || !want))
			for (; deep; deep--)
				zip_put(z, "</text:list-item></text:list>");
		if (want) {
			for (; deep > want; deep--)
				zip_put(z, "</text:list-item></text:list>");
			if (deep == want)
				zip_put(z, "</text:list-item><text:list-item>");
			for (; deep < want; deep++) {
				if (!deep)
					zip_printf(z, "<text:list text:style-name=\"L%d\"%s>", s->list, seen[s->list - 1] ? " text:continue-numbering=\"true\"" : ""), seen[s->list - 1] = 1;
				else
					zip_put(z, "<text:list>");
				zip_put(z, "<text:list-item>");
			}
			list = s->list;
		}
		para_out(z, d, &b->p[i], u, pre);
	}
	for (; deep; deep--)
		zip_put(z, "</text:list-item></text:list>");
}

/* the record of the changes in those texts, that comes before them */
static void regions_out(ZipOut *z, const Doc *d, const Regions *o, const Texts *in, Used *u, const char *pre)
{
	int any = 0;
	for (int i = 0; i < o->n; i++) {
		const Stretch *r = &o->r[i];
		const Revision *who = &d->rev[r->rev - 1];
		const char *kind = who->gone ? "deletion" : "insertion";
		int here = 0;
		for (int k = 0; k < in->n && !here; k++)
			here = in->text[k] == r->from;
		if (!here)
			continue;
		if (!any++)
			zip_printf(z, "<text:tracked-changes text:track-changes=\"%s\">", d->tracking ? "true" : "false");
		zip_printf(z, "<text:changed-region xml:id=\"ct%d\" text:id=\"ct%d\"><text:%s><office:change-info><dc:creator>", i + 1, i + 1, kind), zip_text(z, who->who, strlen(who->who)), zip_put(z, "</dc:creator>");
		if (time_said(who->when))
			zip_printf(z, "<dc:date>%.19s</dc:date>", who->when);
		zip_put(z, "</office:change-info>");
		if (who->gone)
			text_out(z, d, r->text, u, pre);
		zip_printf(z, "</text:%s></text:changed-region>", kind);
	}
	if (any || (d->tracking && *pre == 0))
		zip_put(z, any ? "</text:tracked-changes>" : "<text:tracked-changes text:track-changes=\"true\"/>");
}

static void text_out(ZipOut *z, const Doc *d, int text, Used *u, const char *pre)
{
	const Text *b = &d->text[text];
	uint8_t *seen = calloc((size_t)d->nlist + 1, 1);
	if (!seen)
		abort();
	for (int i = 0; i < b->n;) {
		int e = i, id = b->p[i].table;
		while (e < b->n && b->p[e].table == id)
			e++;
		if (!id) {
			flow_out(z, d, b, i, e, u, pre, seen);
			i = e;
			continue;
		}
		const Table *t = d->table[id - 1];
		zip_printf(z, "<table:table table:name=\"Table%d\" table:style-name=\"Tb%d\">", id, id);
		for (int c = 0; c < t->cols; c++)
			zip_printf(z, "<table:table-column table:style-name=\"Tb%d.c%d\"/>", id, c);
		for (int r = 0; r < t->rows; r++) {
			zip_printf(z, "%s<table:table-row table:style-name=\"Tb%d.r%d\">", t->head && !r ? "<table:table-header-rows>" : "", id, r);
			for (int c = 0; c < t->cols; c++) {
				const CellLook *k = cell_of(t, r, c);
				if (k->gone) {
					zip_put(z, "<table:covered-table-cell/>");
					continue;
				}
				zip_printf(z, "<table:table-cell table:style-name=\"Tb%d.e%d\" office:value-type=\"string\"", id, r * t->cols + c);
				if (k->across > 1 || k->down > 1)
					zip_printf(z, " table:number-columns-spanned=\"%d\" table:number-rows-spanned=\"%d\"", k->across, k->down);
				zip_put(z, ">");
				int q = i;
				while (q < e && b->p[q].row == r && b->p[q].col == c)
					q++;
				flow_out(z, d, b, i, q, u, pre, seen);
				i = q;
				zip_put(z, "</table:table-cell>");
			}
			zip_put(z, t->head && !r ? "</table:table-row></table:table-header-rows>" : "</table:table-row>");
		}
		zip_put(z, "</table:table>");
		i = e;
	}
	free(seen);
}

static void lists_out(ZipOut *z, const Doc *d)
{
	static const char *const fmt[] = {"", "1", "a", "A", "i", "I", ""};
	for (int i = 0; i < d->nlist; i++) {
		zip_printf(z, "<text:list-style style:name=\"L%d\">", i + 1);
		for (int k = 0; k < 9; k++) {
			const ListLevel *v = &d->list[i].lv[k];
			if (v->kind == N_BULLET)
				zip_printf(z, "<text:list-level-style-bullet text:level=\"%d\"", k + 1), zip_attr(z, "text:bullet-char", *v->text ? v->text : "\xe2\x80\xa2");
			else {
				char pre[sizeof v->text] = "", suf[sizeof v->text] = "";
				const char *a = strchr(v->text, '%'), *e = strrchr(v->text, '%');
				int deep = 0;
				for (const char *q = v->text; *q; q++)
					deep += *q == '%';
				if (a)
					snprintf(pre, sizeof pre, "%.*s", (int)(a - v->text), v->text), snprintf(suf, sizeof suf, "%s", strlen(e) > 2 ? e + 2 : "");
				zip_printf(z, "<text:list-level-style-number text:level=\"%d\" style:num-format=\"%s\" text:start-value=\"%d\"", k + 1, fmt[v->kind], v->from);
				zip_attr(z, "style:num-prefix", pre), zip_attr(z, "style:num-suffix", suf);
				if (deep > 1)
					zip_printf(z, " text:display-levels=\"%d\"", deep);
			}
			zip_put(z, "><style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\"><style:list-level-label-alignment text:label-followed-by=\"listtab\"");
			inch(z, "fo:text-indent", -v->hang), inch(z, "fo:margin-left", v->left), inch(z, "text:list-tab-stop-position", v->left);
			zip_put(z, v->kind == N_BULLET ? "/></style:list-level-properties></text:list-level-style-bullet>" : "/></style:list-level-properties></text:list-level-style-number>");
		}
		zip_put(z, "</text:list-style>");
	}
}

static void fonts_out(ZipOut *z, const Doc *d)
{
	zip_put(z, "<office:font-face-decls>");
	for (int i = 0; i < d->nlook; i++) {
		int k = 0;
		while (k < i && strcmp(d->look[k].font, d->look[i].font))
			k++;
		if (k == i)
			zip_put(z, "<style:font-face"), zip_attr(z, "style:name", d->look[i].font), zip_put(z, " svg:font-family=\"'"), zip_text(z, d->look[i].font, strlen(d->look[i].font)), zip_put(z, "'\"/>");
	}
	zip_put(z, "</office:font-face-decls>");
}

/* the styles of the tables those texts have */
static void tables_out(ZipOut *z, const Doc *d, const Texts *in)
{
	uint8_t *used = calloc((size_t)d->ntable + 1, 1);
	if (!used)
		abort();
	for (int k = 0; k < in->n; k++) {   /* (2: it's in a cell; 4: another is in one of its: its rows go on from page to page) */
		int w = drawn_with(d, in->text[k]), inner = w && d->drawn[w - 1]->cells;
		for (int i = 0; i < d->text[in->text[k]].n; i++) {
			const Para *p = &d->text[in->text[k]].p[i];
			if (p->table)
				used[p->table - 1] |= (uint8_t)(1 | inner << 1 | (cells_from(d, p, 0) >= 0) << 2);
		}
	}
	for (int i = 0; i < d->ntable; i++) {
		static const char *const va[] = {"top", "middle", "bottom"}, *const al[] = {"left", "center", "right", "left"};
		const Table *t = d->table[i];
		int32_t w = 0;
		if (!used[i])
			continue;
		for (int c = 0; c < t->cols; c++)
			w += t->width[c];
		zip_printf(z, "<style:style style:name=\"Tb%d\" style:family=\"table\"><style:table-properties table:border-model=\"collapsing\" table:align=\"%s\"", i + 1, al[t->align]), inch(z, "style:width", w);
		if (t->align == A_START)
			inch(z, "fo:margin-left", used[i] & 2 ? 0 : -t->pad);
		zip_put(z, "/></style:style>");
		for (int c = 0; c < t->cols; c++)
			zip_printf(z, "<style:style style:name=\"Tb%d.c%d\" style:family=\"table-column\"><style:table-column-properties", i + 1, c), inch(z, "style:column-width", t->width[c]), zip_put(z, "/></style:style>");
		for (int r = 0; r < t->rows; r++) {
			zip_printf(z, "<style:style style:name=\"Tb%d.r%d\" style:family=\"table-row\"><style:table-row-properties fo:keep-together=\"%s\"", i + 1, r, used[i] > 1 ? "auto" : "always");
			if (t->height[r])
				inch(z, "style:min-row-height", t->height[r]);
			zip_put(z, "/></style:style>");
		}
		for (int c = 0; c < t->rows * t->cols; c++) {
			const CellLook *k = &t->cell[c];
			if (k->gone)
				continue;
			zip_printf(z, "<style:style style:name=\"Tb%d.e%d\" style:family=\"table-cell\"><style:table-cell-properties style:vertical-align=\"%s\"", i + 1, c, va[k->valign % 3]);
			if (k->fill != AUTO_COLOR)
				zip_printf(z, " fo:background-color=\"#%06x\"", k->fill);
			if (t->line)
				zip_printf(z, " fo:border=\"%d.%03dpt solid #%06x\"", t->line / 8, t->line % 8 * 125, t->color);
			else
				zip_put(z, " fo:border=\"none\"");
			inch(z, "fo:padding-left", t->pad), inch(z, "fo:padding-right", t->pad), zip_put(z, " fo:padding-top=\"0in\" fo:padding-bottom=\"0in\"/></style:style>");
		}
	}
	free(used);
}

int odt_save(Doc *d, const char *path)
{
	static const char mime[] = "application/vnd.oasis.opendocument.text";
	ZipOut *z = zip_make(path);
	Used u;
	const Sheet *g = &d->page;
	if (!z)
		return -1;
	npicture = 0;
	Texts body = {0}, margins = {0};
	Buf common = {0}, *shapes = calloc((size_t)d->ndrawn + 1, sizeof *shapes);
	int shades = 0;
	if (!shapes)
		abort();
	uint8_t *pic = calloc((size_t)d->npic + 1, 1), *word = calloc((size_t)d->nword + 1, 1);
	if (!pic || !word)
		abort();
	used_in(d, pic, word), free(word);
	Regions changed;
	points_make(d, &changed);
	texts_with(d, BODY, &body);
	for (int t = HEADER; t < TEXTS; t++)
		if (margin_there(d, t))
			texts_with(d, t, &margins);
	for (int i = 0; i < changed.n; i++)   /* (and what was taken out of them) */
		if (changed.r[i].text) {
			int in = 0;
			for (int k = 0; k < body.n && !in; k++)
				in = body.text[k] == changed.r[i].from;
			texts_with(d, changed.r[i].text, in ? &body : &margins);
		}
	for (int q = 0; q < 2 && d->ndrawn; q++)   /* (the shapes there are, each once: their styles first, for what they name is with everyone's) */
		for (int t = 0; t < (q ? margins : body).n; t++)
			for (int i = 0, k = (q ? margins : body).text[t]; i < d->text[k].n; i++)
				for (int e = 0; e < d->text[k].p[i].nrun; e++) {
					int one = d->look[d->text[k].p[i].run[e].look].drawn;
					if (one && !shapes[one - 1].p && !d->drawn[one - 1]->cells)
						drawn_style(d, one, &shapes[one - 1], &common, &shades);
				}
	zip_begin(z, "mimetype", 0), zip_put(z, mime);
	zip_begin(z, "META-INF/manifest.xml", 1);
	zip_printf(z, "%s<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\"><manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"%s\"/>", decl, mime);
	zip_put(z, "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/><manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/><manifest:file-entry manifest:full-path=\"meta.xml\" manifest:media-type=\"text/xml\"/><manifest:file-entry manifest:full-path=\"settings.xml\" manifest:media-type=\"text/xml\"/>");
	for (int i = 0; i < d->npic; i++)
		if (pic[i])
			zip_printf(z, "<manifest:file-entry manifest:full-path=\"Pictures/image%d.%s\" manifest:media-type=\"image/%s%s\"/>", i + 1, d->pic[i].kind, pic_type(d->pic[i].kind), d->pic[i].kind);
	zip_put(z, "</manifest:manifest>");
	zip_begin(z, "settings.xml", 1);   /* (between paragraphs, what each asks for added, or the larger: its name says less) */
	zip_printf(z, "%s<office:document-settings " NS " xmlns:config=\"urn:oasis:names:tc:opendocument:xmlns:config:1.0\"><office:settings><config:config-item-set config:name=\"ooo:configuration-settings\">"
	              "<config:config-item config:name=\"AddParaTableSpacing\" config:type=\"boolean\">%s</config:config-item><config:config-item config:name=\"AddParaTableSpacingAtStart\" config:type=\"boolean\">true</config:config-item>"
	              "<config:config-item config:name=\"AddParaSpacingToTableCells\" config:type=\"boolean\">true</config:config-item></config:config-item-set></office:settings></office:document-settings>", decl, d->adds ? "true" : "false");
	zip_begin(z, "meta.xml", 1);
	zip_printf(z, "%s<office:document-meta " NS "><office:meta><dc:title>", decl), zip_text(z, d->title, strlen(d->title)), zip_put(z, "</dc:title>");
	if (*d->author)
		zip_put(z, "<meta:initial-creator>"), zip_text(z, d->author, strlen(d->author)), zip_put(z, "</meta:initial-creator>");
	if (time_said(d->made))
		zip_printf(z, "<meta:creation-date>%.19s</meta:creation-date>", d->made);
	zip_put(z, "</office:meta></office:document-meta>");
	/* the styles by name, the page, its header and footer */
	zip_begin(z, "styles.xml", 1);
	zip_printf(z, "%s<office:document-styles " NS ">", decl), fonts_out(z, d);
	zip_put(z, d->ndrawn ? "<office:styles xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\">" : "<office:styles>");
	if (d->ndrawn)
		zip_put(z, odf_tips), zip_write(z, buf_str(&common), common.n);
	zip_put(z, "<style:default-style style:family=\"paragraph\"><style:paragraph-properties style:tab-stop-distance=\"0.5in\"/>"), look_out(z, &d->style[ST_NORMAL].look), zip_put(z, "</style:default-style>");
	for (int i = 0; i < d->nstyle; i++) {
		const Style *s = &d->style[i];
		zip_put(z, "<style:style style:name=\""), style_name(z, d, i), zip_put(z, "\""), zip_attr(z, "style:display-name", i < ST_OWN ? i == ST_NORMAL ? "Standard" : i == ST_QUOTE ? "Quotations" : s->name : s->name);
		zip_put(z, " style:family=\"paragraph\"");
		if (i)
			zip_put(z, " style:parent-style-name=\"Standard\"");
		if (s->outline)
			zip_printf(z, " style:default-outline-level=\"%d\" style:next-style-name=\"Standard\"", s->outline);
		zip_put(z, " style:class=\"text\">"), set_out(z, &s->set), look_out(z, &s->look), zip_put(z, "</style:style>");
	}
	lists_out(z, d);
	static const char *const by[] = {"1", "1", "a", "A", "i", "I", "1"};
	for (int i = 0; i < 2 && d->nnote; i++)
		zip_printf(z, "%s<text:notes-configuration text:note-class=\"%s\" text:citation-style-name=\"NoteNumber\" text:citation-body-style-name=\"NoteNumber\" style:num-suffix=\" \" style:num-format=\"%s\" text:start-value=\"0\"%s/>", i ? "" : "<style:style style:name=\"NoteNumber\" style:family=\"text\"><style:text-properties style:text-position=\"super 58%\"/></style:style>", i ? "endnote" : "footnote", by[d->notes[i]], i ? "" : " text:footnotes-position=\"page\" text:start-numbering-at=\"document\"");
	zip_put(z, "</office:styles><office:automatic-styles>");
	auto_styles(z, d, &margins, shapes, &u, "M"), tables_out(z, d, &margins);
	int hd = 0, ft = 0;
	for (int t = HEADER; t < TEXTS; t++)   /* (one of the first page's or the even ones' has to have the usual one as well) */
		if (text_filled(d, t) && margin_there(d, t))
			*(t & 1 ? &hd : &ft) = 1;
	zip_put(z, "<style:page-layout style:name=\"pm\"><style:page-layout-properties");
	inch(z, "fo:page-width", (int32_t)(g->w * 20)), inch(z, "fo:page-height", (int32_t)(g->h * 20)), inch(z, "fo:margin-left", (int32_t)(g->left * 20)), inch(z, "fo:margin-right", (int32_t)(g->right * 20));
	inch(z, "fo:margin-top", (int32_t)((hd ? g->head : g->top) * 20)), inch(z, "fo:margin-bottom", (int32_t)((ft ? g->foot : g->bottom) * 20));
	zip_printf(z, " style:print-orientation=\"%s\"/><style:header-style>", g->w > g->h ? "landscape" : "portrait");
	if (hd)   /* (from its top to where the body begins) */
		zip_put(z, "<style:header-footer-properties"), inch(z, "fo:min-height", (int32_t)((g->top - g->head > 8 ? g->top - g->head : 8) * 20)), zip_put(z, " fo:margin-bottom=\"0in\" style:dynamic-spacing=\"false\"/>");
	zip_put(z, "</style:header-style><style:footer-style>");
	if (ft)
		zip_put(z, "<style:header-footer-properties"), inch(z, "fo:min-height", (int32_t)((g->bottom - g->foot > 8 ? g->bottom - g->foot : 8) * 20)), zip_put(z, " fo:margin-top=\"0in\" style:dynamic-spacing=\"false\"/>");
	zip_put(z, "</style:footer-style></style:page-layout></office:automatic-styles><office:master-styles><style:master-page style:name=\"Standard\" style:page-layout-name=\"pm\">");
	static const char *const own[] = {"", "-first", "-left"}, *const side_of[] = {"footer", "header"};
	static const int turn[] = {0, 2, 1};   /* (the even ones' before the first's: in the order there has to be) */
	for (int m = 1; m >= 0; m--)
		for (int k = 0; (m ? hd : ft) && k < 3; k++) {
			int t = (m ? HEADER : FOOTER) + 2 * turn[k];
			if ((turn[k] == 1 && !g->other_first) || (turn[k] == 2 && !g->other_even))
				continue;
			Texts with = {0};
			texts_with(d, t, &with);
			zip_printf(z, "<style:%s%s>", side_of[m], own[turn[k]]), regions_out(z, d, &changed, &with, &u, "M"), text_out(z, d, t, &u, "M"), free(with.text), zip_printf(z, "</style:%s%s>", side_of[m], own[turn[k]]);
		}
	zip_put(z, "</style:master-page></office:master-styles></office:document-styles>");
	free(u.look), free(u.p);
	/* what's written */
	zip_begin(z, "content.xml", 1);
	zip_printf(z, "%s<office:document-content " NS ">", decl), fonts_out(z, d), zip_put(z, "<office:automatic-styles>");
	auto_styles(z, d, &body, shapes, &u, "");
	zip_put(z, "<style:style style:name=\"fr\" style:family=\"graphic\"><style:graphic-properties style:vertical-pos=\"top\" style:vertical-rel=\"baseline\" fo:padding=\"0in\" fo:border=\"none\"/></style:style>");
	tables_out(z, d, &body);
	zip_put(z, "</office:automatic-styles><office:body><office:text>");
	regions_out(z, d, &changed, &body, &u, ""), text_out(z, d, BODY, &u, "");
	zip_put(z, "</office:text></office:body></office:document-content>");
	free(u.look), free(u.p);
	for (int i = 0; i < d->npic; i++) {
		char name[64];
		if (!pic[i])
			continue;
		snprintf(name, sizeof name, "Pictures/image%d.%s", i + 1, d->pic[i].kind);
		zip_begin(z, name, 0), zip_write(z, d->pic[i].data, d->pic[i].n);
	}
	for (int i = 0; i < d->ndrawn; i++)
		free(shapes[i].p);
	free(pic), free(shapes), free(common.p), free(body.text), free(margins.text);
	points_back(d, &changed);
	return zip_make_end(z);
}
