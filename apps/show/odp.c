/* OpenDocument's presentations, read (.odp): each slide, what its master page and the styles give it said in its shapes. */
#include "../works/plotfile.h"
#include "deckfile.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name, *family; const Node *n; int scope; } StyleAt;   /* (scope: 0 the slides' own, 1 the masters' own, 2 everyone's) */
typedef struct {
	Deck *d;
	const Zip *z;
	StyleAt *s; int ns, cs;
	const Node *defaults[2];         /* (a graphic's, a paragraph's) */
	const Node *styles, *content;
	Node *parts;                     /* (META-INF/manifest.xml, once it's been asked for) */
	struct { const char *name; int design; Shape foot[3]; int has[3]; } master[200]; int nmaster;
	struct { char name[200]; int pic; } pics[1000]; int npics;
	int scope;
	Odf odf;                         /* (whose styles and pictures they are) */
	const char *footer, *date;       /* (a slide's, when it has its own) */
	struct { const char *name; int id; } *page; int npage;   /* (the slides there are, known before they're read: for links to them) */
	uint32_t under;                  /* (the link of the draw:a we're in; 0: in none) */
} In;

static int same(const char *a, const char *b) { return a && b && !strcmp(a, b); }
static int32_t tw(double pt) { return (int32_t)lround(pt * 20); }

/* ---------- styles ---------- */

static void style_put(In *in, const Node *n, const char *name, const char *family, int scope)
{
	if (!name)
		return;
	if (in->ns == in->cs && !(in->s = realloc(in->s, (size_t)(in->cs = in->cs ? in->cs * 2 : 256) * sizeof *in->s)))
		abort();
	in->s[in->ns++] = (StyleAt){name, family ? family : n->name, n, scope};
}

static void styles_of(In *in, const Node *from, int scope)
{
	for (const Node *n = from ? from->kid : NULL; n; n = n->next) {
		if (!n->name)
			continue;
		if (is(n, "style") || is(n, "page-layout") || is(n, "list-style") || is(n, "master-page"))
			style_put(in, n, at(n, "name"), at(n, "family"), scope);
		else if (is(n, "gradient") || is(n, "fill-image") || is(n, "marker") || is(n, "stroke-dash"))
			style_put(in, n, at(n, "name"), NULL, scope);
		else if (is(n, "default-style"))
			in->defaults[same(at(n, "family"), "paragraph")] = same(at(n, "family"), "graphic") || same(at(n, "family"), "paragraph") ? n : in->defaults[same(at(n, "family"), "paragraph")];
	}
}

static const Node *style(const In *in, const char *family, const char *name)
{
	const Node *f = NULL;
	for (int i = 0; name && i < in->ns; i++)
		if (!strcmp(in->s[i].name, name) && !strcmp(in->s[i].family, family)) {
			if (in->s[i].scope == in->scope)
				return in->s[i].n;
			if (in->s[i].scope == 2)
				f = in->s[i].n;
		}
	return f;
}

/* a style and those it's made from, the farthest off first */
static int chain(const In *in, const char *family, const char *name, const Node **out, int max)
{
	const Node *up[32];
	int n = 0;
	for (const Node *s = style(in, family, name); s && n < 32; s = style(in, family, at(s, "parent-style-name"))) {
		int again = 0;
		for (int i = 0; i < n; i++)
			again |= up[i] == s;
		if (again)
			break;
		up[n++] = s;
	}
	n = n > max ? max : n;
	for (int i = 0; i < n; i++)
		out[i] = up[n - 1 - i];
	return n;
}

static void look_in(const In *in, const Node *t, Look *l)
{
	const char *v;
	if (!t)
		return;
	if ((v = at(t, "font-family")) || (v = at(t, "font-name"))) {
		char f[64];
		if (!at(t, "font-family")) {   /* (its face, by the name the file gives it) */
			const Node *of[2] = {kid(in->content, "font-face-decls"), kid(in->styles, "font-face-decls")};
			for (int i = 0; i < 2; i++)
				for (const Node *k = of[i] ? of[i]->kid : NULL; k; k = k->next)
					if (same(at(k, "name"), v) && at(k, "font-family")) {
						v = at(k, "font-family"), i = 2;
						break;
					}
		}
		snprintf(f, sizeof f, "%.*s", (int)strcspn(v + (*v == '\'' || *v == '"'), "',;\""), v + (*v == '\'' || *v == '"'));
		look_font(l, f);
	}
	if ((v = at(t, "font-size"))) {
		double k = strchr(v, '%') ? l->size * strtod(v, NULL) / 100 : odf_len(v, 18) * 2;
		l->size = (uint16_t)fmin(fmax(k + 0.5, 2), 1600);
	}
	if ((v = at(t, "font-weight")))
		l->flags = (uint16_t)(!strcmp(v, "bold") || atoi(v) >= 600 ? l->flags | L_BOLD : l->flags & ~L_BOLD);
	if ((v = at(t, "font-style")))
		l->flags = (uint16_t)(!strcmp(v, "normal") ? l->flags & ~L_ITALIC : l->flags | L_ITALIC);
	if ((v = at(t, "text-underline-style")))
		l->flags = (uint16_t)(!strcmp(v, "none") ? l->flags & ~L_UNDER : l->flags | L_UNDER);
	if ((v = at(t, "text-line-through-style")) || (v = at(t, "text-line-through-type")))
		l->flags = (uint16_t)(!strcmp(v, "none") ? l->flags & ~L_STRIKE : l->flags | L_STRIKE);
	if ((v = at(t, "text-transform")))
		l->flags = (uint16_t)(!strcmp(v, "uppercase") ? l->flags | L_CAPS : l->flags & ~L_CAPS);
	if ((v = at(t, "font-variant")))
		l->flags = (uint16_t)(!strcmp(v, "small-caps") ? l->flags | L_SMALL : l->flags & ~L_SMALL);
	if ((v = at(t, "text-position")))
		l->flags = (uint16_t)((l->flags & ~(L_SUP | L_SUB)) | (!strncmp(v, "super", 5) || atoi(v) > 0 ? L_SUP : !strncmp(v, "sub", 3) || atoi(v) < 0 ? L_SUB : 0));
	if ((v = at(t, "color")))
		l->color = odf_color(v, l->color);
	if ((v = at(t, "use-window-font-color")) && !strcmp(v, "true"))
		l->color = AUTO_COLOR;
	if ((v = at(t, "background-color")))
		l->back = odf_color(v, AUTO_COLOR);
}

static void set_in(const Node *p, Set *s)
{
	const char *v;
	if (!p)
		return;
	if ((v = at(p, "margin-left")))
		s->left = tw(odf_len(v, 0));
	if ((v = at(p, "margin-right")))
		s->right = tw(odf_len(v, 0));
	if ((v = at(p, "text-indent")))
		s->first = tw(odf_len(v, 0));
	if ((v = at(p, "margin-top")))
		s->before = tw(odf_len(v, 0));
	if ((v = at(p, "margin-bottom")))
		s->after = tw(odf_len(v, 0));
	if ((v = at(p, "line-height")) && strcmp(v, "normal"))
		s->spacing = strchr(v, '%') ? SP_TIMES : SP_EXACT, s->line = strchr(v, '%') ? (int32_t)(strtod(v, NULL) * 2.4 + 0.5) : tw(odf_len(v, 12));
	if ((v = at(p, "line-height-at-least")))
		s->spacing = SP_LEAST, s->line = tw(odf_len(v, 12));
	if ((v = at(p, "writing-mode")))
		s->rtl = !strncmp(v, "rl", 2);
	if ((v = at(p, "text-align")))
		s->align = !strcmp(v, "center") ? A_CENTER : !strcmp(v, "justify") ? A_JUSTIFY : !strcmp(v, "end") || !strcmp(v, "right") ? A_END : A_START;
	if (kid(p, "tab-stops"))
		s->ntab = 0;
	for (const Node *t = kid(p, "tab-stops") ? kid(p, "tab-stops")->kid : NULL; t && s->ntab < MAX_TABS; t = t->next)
		if (is(t, "tab-stop")) {
			const char *k = at(t, "type");
			s->tab[s->ntab++] = (TabStop){tw(odf_lena(t, "position", 0)), same(k, "center") ? TAB_CENTER : same(k, "right") ? TAB_RIGHT : same(k, "char") ? TAB_DECIMAL : TAB_LEFT, 0};
		}
}

/* ---------- pictures ---------- */

static int picture_in(In *in, const char *name)
{
	size_t n;
	const char *kind;
	int w, h, pic = 0;
	if (!name)
		return 0;
	name += !strncmp(name, "./", 2) ? 2 : 0;
	for (int i = 0; i < in->npics; i++)
		if (!strcmp(in->pics[i].name, name))
			return in->pics[i].pic;
	void *data = zip_whole(in->z, name, &n);
	if (data && pic_kind(data, n, &kind, &w, &h))
		pic = doc_pic(in->d->pool, data, n, kind, w, h);
	else
		in->d->lost |= LOST_OTHER;
	free(data);
	if (in->npics < 1000)
		snprintf(in->pics[in->npics].name, sizeof in->pics->name, "%.199s", name), in->pics[in->npics++].pic = pic;
	return pic;
}

static int picture_by(void *in, const char *href) { return picture_in(in, href); }
static const Node *style_by(void *in, const char *family, const char *name) { return style(in, family, name); }

/* ---------- text ---------- */

typedef struct { const Node *g[34]; int n; const char *family, *name; int outline, notes; char master[80]; } Base;   /* (the styles the text goes by, before its paragraphs' own) */

static const Node *level_of(const Node *ls, int lv)
{
	for (const Node *n = ls ? ls->kid : NULL; n; n = n->next)
		if (n->name && !strncmp(n->name, "list-level-style", 16) && (int)at_num(n, "level", 0) == lv + 1)
			return n;
	return NULL;
}

/* from: what each level's told to begin with, 0 where nothing is */
static void list_set(In *in, const Node *ls, int lv, const int *from, Set *s)
{
	const Node *v = level_of(ls, lv);
	if (!v)
		return;
	const Node *p = kid(v, "list-level-properties"), *a = kid(p, "list-level-label-alignment");
	const char *t = at(v, "bullet-char"), *f = at(v, "num-format"), *su = at(v, "num-suffix"), *face = at(kid(v, "text-properties"), "font-family");
	double before = odf_lena(p, "space-before", 0), wide = odf_lena(p, "min-label-width", 0);
	if (a)
		s->left = tw(odf_lena(a, "margin-left", 0)), s->first = tw(odf_lena(a, "text-indent", 0));
	else
		s->left += tw(before + wide), s->first = -tw(wide);
	s->level = (uint8_t)lv;
	List l;
	int kind = is(v, "list-level-style-bullet") ? N_BULLET : is(v, "list-level-style-image") ? N_BULLET : !f || !*f ? -1 : *f == 'a' ? N_LOWER : *f == 'A' ? N_UPPER : *f == 'i' ? N_ROMAN : *f == 'I' ? N_BIG_ROMAN : N_DECIMAL;
	if (kind < 0 || (kind == N_BULLET && t && (!*t || !strcmp(t, " ")))) {
		s->list = 0;
		return;
	}
	list_usual(&l, kind);
	for (int i = 0; i < 9; i++)
		if (kind == N_BULLET) {
			int n;
			uint32_t c = t ? utf8_get(t, (int)strlen(t), &n) : 0x2022;
			(void)face;
			c = c >= 0xf000 && c < 0xf100 ? 0x2022 : c == 0x25cf ? 0x2022 : c;   /* (StarSymbol's own) */
			l.lv[i].text[utf8_put(c, l.lv[i].text)] = 0;
		} else
			l.lv[i].kind = (uint8_t)kind, l.lv[i].from = from[i] > 0 ? from[i] : (int)fmin(fmax(at_num(level_of(ls, i), "start-value", 1), 1), 30000), snprintf(l.lv[i].text, sizeof l.lv[i].text, "%%%d%.4s", i + 1, su ? su : "");
	s->list = deck_list(in->d, &l);
}

/* an address as a word of the pool's: "#page3", another slide by its name, as links to it are kept here; "#action?jump=...",
 * what LibreOffice says for the next one and such */
static uint32_t link_in(In *in, const char *to)
{
	char t[300];
	size_t n = 0;
	if (*to != '#')
		return doc_word(in->d->pool, to);
	const char *jump = strstr(to, "?jump=");
	for (int i = 0; jump && i < JUMPS; i++)
		if (!strcmp(jump + 6, jumps[i].pptx))
			return doc_word(in->d->pool, jumps[i].to);
	for (const char *p = to + 1; *p && n < sizeof t - 1; p++) {   /* (%20, in some) */
		int c = *p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]);
		char hex[3] = {c ? p[1] : 0, c ? p[2] : 0, 0};
		t[n++] = c ? (char)strtol(hex, NULL, 16) : *p, p += c ? 2 : 0;
	}
	t[n] = 0;
	for (int i = 0; i < in->npage; i++) {
		char usual[24];
		snprintf(usual, sizeof usual, "page%d", i + 1);
		const char *name = in->page[i].name ? in->page[i].name : usual;
		if (!strcmp(name, t) || !strcmp(name, to + 1)) {
			snprintf(t, sizeof t, "#slide-%d", in->page[i].id);
			return doc_word(in->d->pool, t);
		}
	}
	return doc_word(in->d->pool, to);
}

/* what a click on a shape does; 0 when it's nothing we do (which is said to be lost) */
static uint32_t click_in(In *in, const Node *of)
{
	uint32_t to = 0;
	for (const Node *n = of ? of->kid : NULL; n; n = n->next) {
		const char *when = at(n, "event-name"), *act = at(n, "action"), *href = at(n, "href");
		uint32_t had = to;
		if (!n->name)
			continue;
		if (is(n, "event-listener") && when && strstr(when, "click") && act && !to) {
			for (int i = 0; i < JUMPS; i++)
				to = strcmp(act, jumps[i].odp) ? to : doc_word(in->d->pool, jumps[i].to);
			if (!to && !strcmp(act, "show") && href && *href)
				to = link_in(in, href);
		}
		if (to == had && !same(act, "none"))
			in->d->lost |= LOST_LINKS;
	}
	return to;
}

static void spans(In *in, const Node *n, Look l, Para *p, int deep)
{
	Doc *d = in->d->pool;
	for (const Node *k = n->kid; k; k = k->next) {
		if (!k->name) {   /* (any run of blanks is one) */
			const char *t = k->text;
			uint16_t lk = doc_look(d, &l);
			for (size_t i = 0; t[i];) {
				if (strchr(" \t\r\n", t[i])) {
					while (t[i] && strchr(" \t\r\n", t[i]))
						i++;
					if (p->n && p->t[p->n - 1] != ' ' && p->t[p->n - 1] != '\n')
						para_add(p, " ", 1, lk);
					continue;
				}
				size_t m = strcspn(t + i, " \t\r\n");
				para_add(p, t + i, (int)m, lk), i += m;
			}
			continue;
		}
		if (is(k, "span") && deep < 30) {
			const Node *c[32];
			int m = chain(in, "text", at(k, "style-name"), c, 32);
			Look o = l;
			for (int i = 0; i < m; i++)
				look_in(in, kid(c[i], "text-properties"), &o);
			spans(in, k, o, p, deep + 1);
		} else if (is(k, "a") && deep < 30) {
			Look o = l;
			if (at(k, "href") && *at(k, "href"))
				o.link = link_in(in, at(k, "href"));
			spans(in, k, o, p, deep + 1);
		} else if (is(k, "s")) {
			for (int i = (int)fmin(at_num(k, "c", 1), 10000); i > 0; i--)
				para_add(p, " ", 1, doc_look(d, &l));
		} else if (is(k, "tab"))
			para_add(p, "\t", 1, doc_look(d, &l));
		else if (is(k, "line-break"))
			para_add(p, "\n", 1, doc_look(d, &l));
		else if (is(k, "page-number") || is(k, "date") || is(k, "time") || is(k, "date-time") || is(k, "page-count") || is(k, "file-name") || is(k, "title") || is(k, "footer")) {
			Look o = l;
			const char *fix = at(k, "fixed"), *own = is(k, "footer") ? in->footer : is(k, "date-time") ? in->date : NULL;
			if (is(k, "footer") || own) {
				if (own)
					para_add(p, own, (int)strlen(own), doc_look(d, &l));
				continue;
			}
			if (same(fix, "true")) {
				if (deep < 30)
					spans(in, k, l, p, deep + 1);
				continue;
			}
			o.field = is(k, "page-number") ? FIELD_PAGE : is(k, "page-count") ? FIELD_PAGES : is(k, "time") ? FIELD_TIME : is(k, "file-name") ? FIELD_FILE : is(k, "title") ? FIELD_TITLE : FIELD_DATE;
			para_add(p, OBJECT, 3, doc_look(d, &o));
		} else if (is(k, "annotation"))
			in->d->lost |= LOST_NOTE;
		else if (deep < 30)
			spans(in, k, l, p, deep + 1);
	}
}

static void one_para(In *in, const Node *n, const Base *b, const Node *ls, int lv, const int *from, Text *out)
{
	Look l = {.size = b->notes ? 24 : 36, .color = AUTO_COLOR, .back = AUTO_COLOR};
	Set s = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	const Node *c[32], *level;
	static const int none[9];
	look_font(&l, "Liberation Sans");
	for (int i = 0; i < 2 && !b->notes; i++)
		look_in(in, kid(in->defaults[i], "text-properties"), &l), set_in(kid(in->defaults[i], "paragraph-properties"), &s);
	for (int i = 0; i < b->n; i++)
		look_in(in, kid(b->g[i], "text-properties"), &l), set_in(kid(b->g[i], "paragraph-properties"), &s);
	if (b->outline && lv > 0) {   /* (deeper in: the outline's next styles, after the first's) */
		char name[120];
		for (int k = 2; k <= lv + 1 && k <= 9; k++) {
			snprintf(name, sizeof name, "%s%d", b->master, k);
			const Node *o = style(in, "presentation", name);
			look_in(in, kid(o, "text-properties"), &l), set_in(kid(o, "paragraph-properties"), &s);
		}
	}
	int m = chain(in, "paragraph", at(n, "style-name"), c, 32);
	for (int i = 0; i < m; i++)
		look_in(in, kid(c[i], "text-properties"), &l), set_in(kid(c[i], "paragraph-properties"), &s);
	if (lv >= 0) {
		if (!ls)
			for (int i = b->n - 1; i >= 0 && !ls; i--)
				ls = kid_at(b->g[i], "graphic-properties/list-style");
		level = level_of(ls, lv);
		if (level)
			s.left = 0, s.first = 0;
		list_set(in, ls, lv, from ? from : none, &s);
	}
	if (s.rtl && (s.align == A_START || s.align == A_END))   /* (LibreOffice's "start" is the left there too; ours is where the text starts) */
		s.align = s.align == A_START ? A_END : A_START;
	Para *p = text_push(out);
	Look plain = l;
	spans(in, n, l, p, 0);
	p->set = doc_set(in->d->pool, &s), p->look = p->n ? para_look_at(p, p->n - 1) : doc_look(in->d->pool, &plain);
	if (!p->n && kid(n, "span")) {   /* (an empty one keeps the look it'd be typed in) */
		m = chain(in, "text", at(kid(n, "span"), "style-name"), c, 32);
		for (int i = 0; i < m; i++)
			look_in(in, kid(c[i], "text-properties"), &plain);
		p->look = doc_look(in->d->pool, &plain);
	}
}

static void text_in(In *in, const Node *n, const Base *b, const Node *ls, int lv, int *from, Text *out, int deep)
{
	int none[9] = {0};
	from = from ? from : none;
	for (const Node *k = n ? n->kid : NULL; k; k = k->next) {
		if (is(k, "p") || is(k, "h"))
			one_para(in, k, b, ls, lv, from, out);
		else if (is(k, "list") && deep < 40) {
			const Node *own = style(in, "list-style", at(k, "style-name"));
			for (const Node *i = k->kid; i; i = i->next)
				if (is(i, "list-item") || is(i, "list-header")) {
					const char *sv = at(i, "start-value");
					if (sv && lv < 8)   /* (and those after it go on from there) */
						from[lv + 1] = atoi(sv) > 0 && atoi(sv) < 30000 ? atoi(sv) : 1;
					text_in(in, i, b, own ? own : ls, is(i, "list-header") ? lv : lv + 1, from, out, deep + 1);
				}
			for (int i = lv + 1; i < 9; i++)
				from[i] = 0;
		}
	}
}

/* ---------- charts ---------- */

/* one that's within the file ("./Object 1"), with all that its folder has */
static ChartDoc *chart_in(In *in, const char *href)
{
	char dir[200], path[240];
	if (!href || *href == '/' || strstr(href, "..") || strchr(href, ':') || strlen(href) > 180)
		return NULL;
	snprintf(dir, sizeof dir, "%s", href + (strncmp(href, "./", 2) ? 0 : 2));
	size_t l = strlen(dir);
	while (l && dir[l - 1] == '/')
		dir[--l] = 0;
	if (!l)
		return NULL;
	ChartDoc *c = calloc(1, sizeof *c);
	if (!c)
		abort();
	c->ref = 1, c->from = DECK_ODP, c->plot.ink = 0xff000000u, c->plot.size = 10, c->plot.head = 13, c->plot.pen = 1;
	snprintf(path, sizeof path, "%s/content.xml", dir);
	if (plot_in_odf(in->z, path, 1, &c->plot) < 0) {
		chart_drop(c);
		return NULL;
	}
	if (!in->parts)
		in->parts = tree_read(in->z, "META-INF/manifest.xml");
	snprintf(path, sizeof path, "ObjectReplacements/%s", dir);
	for (const Node *n = in->parts ? in->parts->kid : NULL; n && c->npart < 64; n = n->next) {
		const char *p = at(n, "full-path"), *t = at(n, "media-type");
		int own = p && !strncmp(p, dir, l) && p[l] == '/', stand = p && !strcmp(p, path);   /* (its picture, for those who can't draw it) */
		if (!own && !stand)
			continue;
		size_t size = 0;
		void *data = own && !p[l + 1] ? NULL : zip_whole(in->z, p, &size);
		if (!data && !(own && !p[l + 1]))
			continue;
		ChartPart *k = chart_part(c, stand ? "ObjectReplacements" : "", own ? p + l + 1 : "", t ? t : "");
		k->data = data, k->n = size;
	}
	return c;
}

/* ---------- shapes ---------- */

typedef void (*Taken)(In *in, void *arg, Shape s, const char *what);

static void table_in(In *in, const Node *t, const Base *b, Shape *s)
{
	int rows = 0, cols = 0, cw = 0;
	int32_t width[128] = {0};
	for (const Node *n = t->kid; n; n = n->next)
		if (is(n, "table-column"))
			for (int k = (int)at_num(n, "number-columns-repeated", 1); k > 0 && cw < 128; k--)
				width[cw++] = tw(odf_lena(kid(style(in, "table-column", at(n, "style-name")), "table-column-properties"), "column-width", 72));
	const Node *in_rows[2000];
	for (const Node *n = t->kid; n; n = n->next) {
		const Node *g = is(n, "table-header-rows") || is(n, "table-rows") ? n->kid : is(n, "table-row") ? n : NULL;
		for (; g && rows < 2000; g = g->next) {
			if (is(g, "table-row")) {
				int c = 0;
				in_rows[rows++] = g;
				for (const Node *k = g->kid; k; k = k->next)
					c += is(k, "table-cell") || is(k, "covered-table-cell") ? (int)fmin(fmax(at_num(k, "number-columns-repeated", 1), 1), 128) : 0;
				cols = c > cols ? c : cols;
			}
			if (is(n, "table-row"))
				break;
		}
	}
	if (cols > 128 || rows == 2000 || rows * cols > 20000)
		in->d->lost |= LOST_CELLS;
	cols = cols > 128 ? 128 : cols;
	if (rows < 1 || cols < 1 || rows * cols > 20000)
		return;
	const char *line = NULL;                 /* (what's said of the lines: ours has one kind for all of them) */
	Table *o = s->table = table_new(rows, cols, 0);
	s->kind = SH_TABLE, s->fill = (Paint){0}, s->line = AUTO_COLOR;
	o->line = 0, o->pad = 144;
	for (int c = 0; c < cols; c++)
		o->width[c] = width[c] ? width[c] : tw(s->w / cols);
	for (int r = 0; r < rows; r++) {
		int c = 0;
		o->height[r] = tw(odf_lena(kid(style(in, "table-row", at(in_rows[r], "style-name")), "table-row-properties"), "row-height", 0));
		const char *rowcell = at(in_rows[r], "default-cell-style-name");
		for (const Node *k = in_rows[r]->kid; k; k = k->next) {
			int gone = is(k, "covered-table-cell"), rep = (int)fmin(fmax(at_num(k, "number-columns-repeated", 1), 1), 128);
			if (!is(k, "table-cell") && !gone)
				continue;
			for (; rep > 0 && c < cols; rep--, c++) {
				CellLook *l = cell_of(o, r, c);
				const Node *ch[32];
				Base cb = {0};
				Graphic w = {0};
				const char *edge[4] = {NULL};
				int over = (int)at_num(k, "number-columns-spanned", 1), down = (int)at_num(k, "number-rows-spanned", 1), n = chain(in, "table-cell", at(k, "style-name") ? at(k, "style-name") : rowcell, ch, 32);
				l->across = (uint8_t)(over < 1 ? 1 : over > cols - c ? cols - c : over), l->down = (uint8_t)(down < 1 ? 1 : down > rows - r ? rows - r : down > 250 ? 250 : down), l->gone = (uint8_t)gone;
				Shape tmp = shape_new(SH_SHAPE, 0, 0, 0, 0);
				for (int i = 0; i < n; i++) {
					const Node *pp = kid(ch[i], "paragraph-properties"), *gp = kid(ch[i], "graphic-properties");
					static const char *const side[] = {"border", "border-left", "border-top", "border-right", "border-bottom"};
					odf_graphic(gp, &w, &tmp);
					cb.g[cb.n++] = ch[i];
					for (int j = 0; j < 5; j++) {   /* (all of them, or one side's) */
						const char *v = at(pp, side[j]) ? at(pp, side[j]) : at(kid(ch[i], "table-cell-properties"), side[j]);
						for (int e = j ? j - 1 : 0; v && e < (j ? j : 4); e++)
							edge[e] = v;
					}
					const char *bg = at(kid(ch[i], "table-cell-properties"), "background-color");
					if (bg && *bg == '#')
						w.fill = "solid", w.color = bg;
				}
				for (int e = 0; e < 4 && !gone; e++) {
					const char *v = edge[e], *h = v ? strchr(v, '#') : NULL;
					if (v && line && strcmp(v, line))
						in->d->lost |= LOST_CELLS;
					line = v ? v : line;
					if (h && !o->line)
						o->line = (int16_t)fmin(fmax(odf_len(v, 0.5) * 8 + 0.5, 1), 800), o->color = odf_color(h, 0);
				}
				Paint f = odf_paint(&in->odf, &w, (Paint){0});
				l->fill = f.kind == PAINT_NONE ? AUTO_COLOR : f.kind == PAINT_SOLID ? f.c : f.nstop ? f.stop[0].c : AUTO_COLOR, l->valign = tmp.valign;
				if (n && tmp.in[0] != 7.2f)
					o->pad = tw(tmp.in[0]);
				if (gone)
					continue;
				int had = s->text.n;
				(void)b;
				text_in(in, k, &cb, NULL, -1, NULL, &s->text, 0);
				if (s->text.n == had) {
					Node none = {0};
					one_para(in, &none, &cb, NULL, -1, NULL, &s->text);
				}
				for (int i = had; i < s->text.n; i++)
					s->text.p[i].table = 1, s->text.p[i].row = (int16_t)r, s->text.p[i].col = (int16_t)c;
			}
		}
	}
}

static void colored(In *in, Shape *s)   /* (the colour that goes by what's behind: black here) */
{
	for (int i = 0; i < s->text.n; i++)
		for (int r = -1; r < s->text.p[i].nrun; r++) {
			uint16_t *lk = r < 0 ? &s->text.p[i].look : &s->text.p[i].run[r].look;
			Look o = in->d->pool->look[*lk];
			if (o.color == AUTO_COLOR)
				o.color = o.link ? 0x0563c1 : 0, *lk = doc_look(in->d->pool, &o);
		}
}

static void shapes_in(In *in, const Node *from, Taken take, void *arg, int deep)
{
	for (const Node *n = from ? from->kid : NULL; n; n = n->next) {
		if (!n->name)
			continue;
		if (is(n, "g") || is(n, "a")) {
			uint32_t had = in->under;
			if (is(n, "a") && at(n, "href") && *at(n, "href"))
				in->under = link_in(in, at(n, "href"));
			if (deep < 40)
				shapes_in(in, n, take, arg, deep + 1);
			in->under = had;
			continue;
		}
		int frame = is(n, "frame"), line = is(n, "line") || is(n, "connector") || is(n, "measure");
		if (!frame && !line && !is(n, "custom-shape") && !is(n, "rect") && !is(n, "ellipse") && !is(n, "circle") && !is(n, "polyline") && !is(n, "polygon") && !is(n, "path") && !is(n, "regular-polygon"))
			continue;
		const char *pn = at(n, "class") ? at(n, "class") : NULL, *family = "graphic", *name = NULL;
		Shape s = shape_new(line ? SH_LINE : SH_SHAPE, 0, 0, 0, 0);
		const Node *g[32], *box = kid(n, "text-box"), *image = kid(n, "image"), *tbl = kid(n, "table"), *obj = kid(n, "object") ? kid(n, "object") : kid(n, "object-ole");
		/* (its style: draw:style-name or presentation:style-name, whose prefixes are gone: by which has it) */
		for (int i = 0; i < n->nat && !name; i++)
			if (!strcmp(n->at[i].k, "style-name")) {
				name = n->at[i].v;
				if (pn || !style(in, "graphic", name))
					family = style(in, "presentation", name) ? "presentation" : "graphic";
			}
		s.link = click_in(in, kid(n, "event-listeners"));
		s.link = s.link ? s.link : in->under;
		Base b = {.family = family, .name = name};
		int ng = chain(in, family, name, g, 32);
		Graphic w = {0};
		b.n = 0;
		s.in[0] = s.in[2] = 7.2f, s.in[1] = s.in[3] = 3.6f;
		odf_graphic(kid(in->defaults[0], "graphic-properties"), &w, &s);
		w.fill = frame ? "none" : w.fill ? w.fill : "solid", w.stroke = frame ? "none" : w.stroke ? w.stroke : "solid";
		for (int i = 0; i < ng; i++) {
			odf_graphic(kid(g[i], "graphic-properties"), &w, &s), b.g[b.n++] = g[i];
			const char *sn = at(g[i], "name");
			size_t l = sn ? strlen(sn) : 0;
			if (l > 9 && !strcmp(sn + l - 9, "-outline1"))
				b.outline = 1, snprintf(b.master, sizeof b.master, "%.*s", (int)(l - 1 < 79 ? l - 1 : 79), sn);
		}
		odf_place(n, &s);
		if (at(n, "name"))
			snprintf(s.name, sizeof s.name, "%.63s", at(n, "name"));
		const Node *desc = kid(n, "desc") ? kid(n, "desc") : kid(n, "title");
		if (desc && desc->kid && desc->kid->text && !(s.alt = strdup(desc->kid->text)))
			abort();
		if (line) {
			double x0 = odf_lena(n, "x1", 0), y0 = odf_lena(n, "y1", 0), x1 = odf_lena(n, "x2", 0), y1 = odf_lena(n, "y2", 0);
			const char *t = at(n, "type");
			s.x = fmin(x0, x1), s.y = fmin(y0, y1), s.w = fabs(x1 - x0), s.h = fabs(y1 - y0), s.flipx = x1 < x0, s.flipy = y1 < y0;
			if (is(n, "connector") && !same(t, "line") && s.w > 1 && s.h > 1) {
				double q[8];
				snprintf(s.geom, sizeof s.geom, same(t, "curve") ? "curvedConnector3" : "bentConnector3");
				if (odf_numbers(at(n, "adjusted"), q))
					s.adj[0] = (int)q[0], s.nadj = 1;
			}
		} else if (is(n, "ellipse") || is(n, "circle"))
			snprintf(s.geom, sizeof s.geom, "ellipse");
		else if (is(n, "rect")) {
			double r = odf_lena(n, "corner-radius", 0);
			if (r > 0)
				snprintf(s.geom, sizeof s.geom, "roundRect"), s.adj[0] = (int)(fmin(r / fmax(fmin(s.w, s.h), 1), 0.5) * 1e5), s.nadj = 1;
		} else if (is(n, "custom-shape"))
			odf_custom(kid(n, "enhanced-geometry"), &s);
		else if (is(n, "path"))
			*s.geom = 0, odf_svg(&s, at(n, "d"), at(n, "viewBox"));
		else if (is(n, "polygon") || is(n, "polyline")) {
			const char *p = at(n, "points"), *vb = at(n, "viewBox");
			double q[4] = {0, 0, 1, 1}, x, y;
			*s.geom = 0;
			if (vb)
				(void)sscanf(vb, "%lf %lf %lf %lf", &q[0], &q[1], &q[2], &q[3]);
			for (int i = 0, k; p && sscanf(p, " %lf , %lf%n", &x, &y, &k) == 2; i++, p += k)
				path_point(&s, (x - q[0]) / (q[2] > 0 ? q[2] : 1), (y - q[1]) / (q[3] > 0 ? q[3] : 1), i ? P_LINE : P_MOVE);
			if (is(n, "polygon"))
				path_point(&s, 0, 0, P_CLOSE);
			else
				snprintf(s.geom, sizeof s.geom, "line");   /* (open: nothing inside it) */
		}
		if (!*s.geom && !s.npath)
			snprintf(s.geom, sizeof s.geom, "rect");
		s.fill = odf_paint(&in->odf, &w, (Paint){0});
		odf_line(&in->odf, &w, &s);
		const char *what = pn ? pn : "";
		if (frame) {
			s.hold = same(pn, "title") ? HOLD_TITLE : same(pn, "subtitle") ? HOLD_SUBTITLE : same(pn, "outline") || (same(pn, "object") && box) ? HOLD_BODY : same(pn, "date-time") ? HOLD_DATE : same(pn, "footer") ? HOLD_FOOTER : same(pn, "page-number") ? HOLD_NUMBER : HOLD_NONE;
			if (box && (at(box, "min-height") || s.h < 1))
				s.h = fmax(s.h, odf_lena(box, "min-height", 0)), s.fit = s.fit == FIT_NONE ? FIT_GROW : s.fit;
		}
		if (tbl) {
			table_in(in, tbl, &b, &s);
			if (!s.table) {
				shape_free(&s);
				continue;
			}
		} else if (frame && !box) {   /* (a picture, or what stands for a chart or a film) */
			if (obj && (s.chart = chart_in(in, at(obj, "href")))) {
				s.kind = SH_CHART, s.hold = 0, s.fill = (Paint){0}, s.line = AUTO_COLOR, s.turn = 0;
				take(in, arg, s, what);
				continue;
			}
			const char *href = at(image, "href");
			for (const Node *k = n->kid; k && (!href || !picture_in(in, href)); k = k->next)   /* (the first of its pictures that we have a way to show) */
				if (is(k, "image"))
					href = at(k, "href");
			if (obj)
				in->d->lost |= LOST_CHARTS;
			if (kid(n, "plugin"))
				in->d->lost |= LOST_MEDIA;
			s.kind = SH_PIC, s.pic = picture_in(in, href), s.hold = 0;
			if (!s.pic) {
				if (!obj && !kid(n, "plugin") && href)
					in->d->lost |= LOST_OTHER;
				shape_free(&s);
				continue;
			}
			const Pic *im = &in->d->pool->pic[s.pic - 1];   /* (its parts cut off: as lengths, at the picture's own size) */
			double pw = im->w * 0.75, ph = im->h * 0.75;
			s.crop[0] = (float)(s.crop[0] / pw), s.crop[2] = (float)(s.crop[2] / pw), s.crop[1] = (float)(s.crop[1] / ph), s.crop[3] = (float)(s.crop[3] / ph);
			for (int i = 0; i < 4; i++)
				s.crop[i] = s.crop[i] < 0.001f || s.crop[i] >= 0.99f ? 0 : s.crop[i];
			s.fill = (Paint){0};
		} else if (!line) {
			int blank = same(at(n, "placeholder"), "true");
			text_in(in, box ? box : n, &b, NULL, -1, NULL, &s.text, 0);
			if (blank)
				text_clear(&s.text);
			if (!s.text.n && s.hold) {
				Node none = {0};
				one_para(in, &none, &b, NULL, s.hold == HOLD_BODY ? 0 : -1, NULL, &s.text);
			}
			if (s.hold && s.fit == FIT_NONE)
				s.fit = FIT_SHRINK;
			if (s.hold && s.fit == FIT_GROW)   /* (a title's box: as big as it's drawn) */
				s.fit = FIT_SHRINK;
			if (!frame && s.fit == FIT_GROW)
				s.fit = FIT_NONE;
		}
		colored(in, &s);
		if (!line && !s.pic && !s.table && !s.fill.kind && s.line == AUTO_COLOR && !s.text.n) {
			shape_free(&s);
			continue;
		}
		Shape words = shape_new(SH_SHAPE, s.x, s.y, s.w, s.h);
		if (line) {   /* (what's written on it: ours can't, so a text box over its middle) */
			text_in(in, n, &b, NULL, -1, NULL, &words.text, 0);
			for (int i = 0; i < words.text.n; i++) {
				Set q = in->d->pool->set[words.text.p[i].set];
				q.align = A_CENTER, words.text.p[i].set = doc_set(in->d->pool, &q);
			}
			colored(in, &words);
			words.valign = 1, words.w = fmax(s.w, 72), words.h = fmax(s.h, 30), words.x -= (words.w - s.w) / 2, words.y -= (words.h - s.h) / 2;
		}
		take(in, arg, s, what);
		if (!shape_blank(&words))
			take(in, arg, words, what);
		else
			shape_free(&words);
	}
}

/* ---------- masters and slides ---------- */

static Paint page_back(In *in, const char *name)   /* (a page's style: what's behind it) */
{
	Graphic w = {0};
	const Node *c[32];
	int n = chain(in, "drawing-page", name, c, 32);
	for (int i = 0; i < n; i++)
		odf_graphic(kid(c[i], "drawing-page-properties"), &w, NULL);
	return odf_paint(&in->odf, &w, (Paint){0});
}

typedef struct { Design *g; int at; } ToMaster;
static void to_master(In *in, void *arg, Shape s, const char *what)
{
	ToMaster *m = arg;
	Design *g = m->g;
	int foot = s.hold == HOLD_DATE ? 0 : s.hold == HOLD_FOOTER ? 1 : s.hold == HOLD_NUMBER ? 2 : -1;
	if (foot >= 0) {   /* (on the slides that want it) */
		if (!in->master[m->at].has[foot])
			in->master[m->at].foot[foot] = s, in->master[m->at].has[foot] = 1;
		else
			shape_free(&s);
		return;
	}
	if (s.hold) {
		int k = s.hold == HOLD_TITLE ? 2 : 3;
		if (s.hold != HOLD_SUBTITLE)
			g->at[k][0] = s.x, g->at[k][1] = s.y, g->at[k][2] = s.w, g->at[k][3] = s.h;
		shape_free(&s);
		return;
	}
	if (!strcmp(what, "page") || !strcmp(what, "notes") || !strcmp(what, "handout") || !strcmp(what, "header")) {
		shape_free(&s);
		return;
	}
	if (!(g->s = realloc(g->s, (size_t)(g->n + 1) * sizeof *g->s)))
		abort();
	g->s[g->n++] = s;
}

static void style_text(In *in, const char *master, const char *which, Look *l, Set *s)
{
	char name[200];
	const Node *c[32];
	snprintf(name, sizeof name, "%.150s-%s", master, which);
	int n = chain(in, "presentation", name, c, 32);
	look_in(in, kid(in->defaults[0], "text-properties"), l);
	for (int i = 0; i < n; i++)
		look_in(in, kid(c[i], "text-properties"), l), set_in(kid(c[i], "paragraph-properties"), s);
}

static int master_of(In *in, const char *name)
{
	for (int i = 0; i < in->nmaster; i++)
		if (!strcmp(in->master[i].name, name ? name : ""))
			return i;
	if (in->nmaster == 200)
		return 0;
	const Node *m = NULL;
	Deck *d = in->d;
	Design g;
	int was = in->scope, k = in->nmaster++;
	double W = d->w, H = d->h, e = W * 0.05;
	for (int i = 0; i < in->ns; i++)
		if (!strcmp(in->s[i].family, "master-page") && name && !strcmp(in->s[i].name, name))
			m = in->s[i].n;
	in->scope = 1;
	in->master[k].name = name ? name : "";
	memset(&g, 0, sizeof g);
	static const uint32_t usual[C_COLORS] = {0, 0xffffff, 0x44546a, 0xe7e6e6, 0x729fcf, 0xed7d31, 0x81aca6, 0xffc000, 0x3465a4, 0x70ad47, 0x0563c1, 0x954f72};
	memcpy(g.color, usual, sizeof usual);
	const char *shown = at(m, "display-name") ? at(m, "display-name") : name;
	snprintf(g.name, sizeof g.name, "%.63s", shown ? shown : "");
	const double at0[4][4] = {{e, H * 0.22, W - 2 * e, H * 0.28}, {e, H * 0.53, W - 2 * e, H * 0.2}, {e, H * 0.04, W - 2 * e, H * 0.165}, {e, H * 0.235, W - 2 * e, H * 0.58}};
	memcpy(g.at, at0, sizeof at0);
	g.back = page_back(in, at(m, "style-name"));
	if (!g.back.kind) {
		char b[200];
		Graphic w = {0};
		const Node *c[32];
		snprintf(b, sizeof b, "%.150s-background", name ? name : "");
		int n = chain(in, "presentation", b, c, 32);
		for (int i = 0; i < n; i++)
			odf_graphic(kid(c[i], "graphic-properties"), &w, NULL);
		g.back = odf_paint(&in->odf, &w, (Paint){0});
	}
	if (!g.back.kind)
		g.back = paint_solid(0xffffff);
	ToMaster t = {&g, k};
	shapes_in(in, m, to_master, &t, 0);
	Look a = {.size = 88, .color = AUTO_COLOR, .back = AUTO_COLOR}, b = {.size = 56, .color = AUTO_COLOR, .back = AUTO_COLOR};
	Set s = {.align = A_CENTER}, q = {0};
	look_font(&a, "Liberation Sans"), look_font(&b, "Liberation Sans");
	style_text(in, name ? name : "", "title", &a, &s), style_text(in, name ? name : "", "outline1", &b, &q);
	g.title = a.color == AUTO_COLOR ? 0 : a.color, g.words = b.color == AUTO_COLOR ? 0 : b.color, g.title_align = s.align, g.align = A_CENTER, g.bold = (a.flags & L_BOLD) != 0;
	g.size[0] = a.size > 100 ? a.size : a.size * 6 / 5, g.size[1] = a.size, g.size[2] = b.size;
	snprintf(g.head, sizeof g.head, "%s", a.font), snprintf(g.body, sizeof g.body, "%s", b.font);
	g.color[C_DARK1] = g.words, g.color[C_LIGHT1] = g.back.kind == PAINT_SOLID ? g.back.c : 0xffffff, g.color[C_DARK2] = g.title;
	const char *own = at(m, "colors"), *f = at(m, "first");
	for (int i = 0; own && i < C_COLORS + 2; i++) {   /* (a file of ours: its palette) */
		char *z;
		uint32_t c = (uint32_t)strtoul(own, &z, 16) & 0xffffff;
		if (z == own)
			break;
		*(i < C_COLORS ? &g.color[i] : i == C_COLORS ? &g.title : &g.words) = c, own = z;
	}
	for (int i = 0; f && i < 9; i++) {
		char *z;
		double v = strtod(f, &z);
		if (z == f || !(v >= -10000 && v <= 10000))
			break;
		if (i < 8)
			g.at[i / 4][i % 4] = v;
		else
			g.size[0] = v < 8 ? 8 : (int)v;
		f = z;
	}
	in->master[k].design = deck_design(d, &g);
	in->scope = was;
	return k;
}

static void to_slide(In *in, void *arg, Shape s, const char *what)
{
	(void)in;
	if (!strcmp(what, "page") || !strcmp(what, "notes"))
		shape_free(&s);
	else
		slide_add(arg, s);
}

static const char *decl(const In *in, const char *kind, const char *name)
{
	const Node *p = kid_at(in->content, "body/presentation");
	for (const Node *n = p ? p->kid : NULL; n && name; n = n->next)
		if (is(n, kind) && same(at(n, "name"), name) && n->kid && n->kid->text)
			return n->kid->text;
	return NULL;
}

static int turn_named(const char *t)
{
	return !t ? TRANS_NONE : strstr(t, "push") ? TRANS_PUSH : strstr(t, "slideWipe") ? TRANS_COVER : strstr(t, "arnDoor") || strstr(t, "split") ? TRANS_SPLIT : strstr(t, "ipe") ? TRANS_WIPE : strstr(t, "over") || strstr(t, "move") ? TRANS_COVER : TRANS_FADE;
}

static void slide_in(In *in, const Node *n)
{
	Deck *d = in->d;
	const char *sn = NULL, *v;
	Slide *s = slide_new(d);
	s->id = in->page[d->n].id;
	in->footer = in->date = NULL;            /* (the master's own, till this one's are put in it) */
	int m = master_of(in, at(n, "master-page-name")), show[3] = {0};
	static const char *const says[] = {"display-date-time", "display-footer", "display-page-number"};
	s->design = in->master[m].design;
	sn = at(n, "style-name");
	in->scope = 0;
	s->back = page_back(in, sn);
	const Node *c[32];
	int k = chain(in, "drawing-page", sn, c, 32);
	for (int i = 0; i < k; i++) {
		const Node *p = kid(c[i], "drawing-page-properties");
		if ((v = at(p, "visibility")))
			s->hidden = !strcmp(v, "hidden");
		if ((v = at(p, "background-objects-visible")))
			s->plain = !strcmp(v, "false");
		for (int j = 0; j < 3; j++)
			if ((v = at(p, says[j])))
				show[j] = !strcmp(v, "true");
		if ((v = at(p, "type")) && *v)   /* (smil:type) */
			s->trans = turn_named(v);
		if ((v = at(p, "transition-style")) && strcmp(v, "none"))
			s->trans = turn_named(v);
		if ((v = at(p, "transition-speed")))
			s->secs = !strcmp(v, "slow") ? 1.5f : !strcmp(v, "medium") ? 0.8f : 0.5f;
		if (same(at(p, "transition-type"), "automatic") && (v = at(p, "duration"))) {   /* (PT00H00M05S) */
			int h = 0, mi = 0;
			double se = 0;
			if (sscanf(v, "PT%dH%dM%lf", &h, &mi, &se) == 3)
				s->stay = (float)fmin(fmax(h * 3600.0 + mi * 60.0 + se, 0), 86400);
		}
	}
	for (const Node *a = kid(n, "par") ? kid(n, "par")->kid : NULL; a; a = a->next) {
		const Node *f = kid(a, "transitionFilter");
		if (f) {
			s->trans = turn_named(at(f, "type"));
			s->secs = (float)fmin(fmax(at(f, "dur") ? strtod(at(f, "dur"), NULL) : 0.7, 0.1), 10);
		}
		if (is(a, "seq") && a->kid)
			d->lost |= LOST_MOTION;
	}
	in->footer = decl(in, "footer-decl", at(n, "use-footer-name")), in->date = decl(in, "date-time-decl", at(n, "use-date-time-name"));
	shapes_in(in, n, to_slide, s, 0);
	for (int i = 0; i < 3; i++)
		if (show[i] && in->master[m].has[i]) {   /* (what the master says at its foot, as this slide has it) */
			Shape f = shape_copy(&in->master[m].foot[i]);
			const char *says_ = i == 1 ? in->footer : !i ? in->date : NULL;
			if (i == 1 && (!says_ || !f.text.n)) {
				shape_free(&f);
				continue;
			}
			if (says_ && f.text.n) {
				Look l = d->pool->look[f.text.p[0].look];
				l.field = 0, para_cut(&f.text.p[0], 0, f.text.p[0].n);
				f.text.p[0].look = doc_look(d->pool, &l), para_add(&f.text.p[0], says_, (int)strlen(says_), f.text.p[0].look);
			}
			slide_add(s, f);
		}
	int t = 0, b = 0, sub = 0;
	for (int i = 0; i < s->n; i++)
		t += s->s[i].hold == HOLD_TITLE, b += s->s[i].hold == HOLD_BODY, sub += s->s[i].hold == HOLD_SUBTITLE;
	s->layout = sub ? LAY_TITLE : b > 1 ? LAY_TWO : b ? LAY_CONTENT : t ? LAY_HEAD : LAY_EMPTY;
	const Node *notes = kid(n, "notes");
	for (const Node *f = notes ? notes->kid : NULL; f; f = f->next)
		if (is(f, "frame") && same(at(f, "class"), "notes") && kid(f, "text-box")) {
			Text got = {0};
			Base none = {.notes = 1};
			text_in(in, kid(f, "text-box"), &none, NULL, -1, NULL, &got, 0);
			for (int i = 0; i < got.n; i++) {   /* (no lists there) */
				Set q = d->pool->set[got.p[i].set];
				q.list = 0, got.p[i].set = doc_set(d->pool, &q);
			}
			if (got.n)
				text_clear(&s->notes), s->notes = got;
		}
	deck_put(d, d->n, s);
}

static int macros(const Zip *z)   /* (a library that has any: every file has the list of them. It has a DTD, which our reader won't take) */
{
	size_t n;
	int some = 0;
	char *list = zip_whole(z, "Basic/script-lc.xml", &n);
	for (const char *p = list; p && !some && (p = strstr(p, "library:name=\""));) {
		char part[300];
		size_t l = strcspn(p += 14, "\"");
		snprintf(part, sizeof part, "Basic/%.*s/script-lb.xml", (int)(l < 250 ? l : 250), p);
		char *of = zip_whole(z, part, &n);
		some = of && strstr(of, "<library:element");
		free(of);
	}
	free(list);
	return some;
}

int odp_load(Deck *d, const Zip *z)
{
	Node *content = tree_read(z, "content.xml"), *styles = tree_read(z, "styles.xml"), *meta = tree_read(z, "meta.xml");
	const Node *p = kid_at(content, "body/presentation");
	int bad = -1;
	if (p) {
		In *in = calloc(1, sizeof *in);
		if (!in)
			abort();
		in->d = d, in->z = z, in->content = content, in->styles = styles, in->odf = (Odf){in, style_by, picture_by};
		styles_of(in, kid(styles, "styles"), 2), styles_of(in, kid(styles, "automatic-styles"), 1), styles_of(in, kid(styles, "master-styles"), 2), styles_of(in, kid(content, "automatic-styles"), 0);
		const Node *first = kid(p, "page");
		const char *mn = at(first, "master-page-name");
		for (int i = 0; i < in->ns; i++)
			if (!strcmp(in->s[i].family, "master-page") && (!mn || !strcmp(in->s[i].name, mn))) {
				in->scope = 1;
				const Node *l = kid(style(in, "page-layout", at(in->s[i].n, "page-layout-name")), "page-layout-properties");
				d->w = fmin(fmax(odf_lena(l, "page-width", 793.7), 72), 4000), d->h = fmin(fmax(odf_lena(l, "page-height", 446.5), 72), 4000);
				break;
			}
		for (const Node *n = p->kid; n && in->npage < 5000; n = n->next)
			if (is(n, "page")) {
				if (!(in->page = realloc(in->page, (size_t)(in->npage + 1) * sizeof *in->page)))
					abort();
				in->page[in->npage].name = at(n, "name"), in->page[in->npage++].id = slide_id();
			}
		for (const Node *n = p->kid; n && d->n < in->npage; n = n->next)
			if (is(n, "page"))
				slide_in(in, n);
		d->lost |= macros(z) ? LOST_CODE : 0;
		const Node *t = kid_at(meta, "meta/title");
		if (t && t->kid && t->kid->text)
			snprintf(d->title, sizeof d->title, "%.255s", t->kid->text);
		for (int i = 0; i < in->nmaster; i++)
			for (int k = 0; k < 3; k++)
				if (in->master[i].has[k])
					shape_free(&in->master[i].foot[k]);
		tree_free(in->parts), free(in->page), free(in->s), free(in);
		bad = 0;
	}
	tree_free(content), tree_free(styles), tree_free(meta);
	return bad;
}
