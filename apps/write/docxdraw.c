/* What's drawn in a .docx: pictures, shapes and what's written in them, as Word has them now and as it had them before 2010. */
#include "../works/plotfile.h"
#include "docxin.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- what's drawn ---------- */

uint32_t theme_color(void *arg, const char *n, uint32_t ph)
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
int picture_by(void *in, const char *id) { int w, h; return picture_in(in, id, &w, &h); }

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

void past_it(Xml *x)
{
	for (int k, deep = 1; deep > 0 && (k = xml_next(x)) > 0;)
		deep += k == XML_START ? 1 : k == XML_END ? -1 : 0;
}

/* ---------- what's kept as it is (kept.h) ---------- */

const char *rel_to(void *arg, const char *id, const char **kind, int *out)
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
int words_in(void *arg, Xml *x)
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

static void called_in(Shape *s, const Node *n)   /* (its name, and what it shows) */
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
	called_in(s, kid(n, "cNvPr")), art_box(kid(n, "bodyPr"), s);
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
	art_place(kid_at(n, "spPr/xfrm"), w->s), art_line(&in->art, kid_at(n, "spPr/ln"), 0, w->s), called_in(w->s, kid_at(n, "nvPicPr/cNvPr"));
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

void drawing_in(In *in, const Node *dr, Para *p, const Look *now)
{
	for (const Node *n = dr->kid; n; n = n->next) {
		const Node *gd = kid_at(n, "graphic/graphicData"), *e = kid(n, "extent");
		double cx = at_num(e, "cx", 0), cy = at_num(e, "cy", 0);
		if (gd && gd->took >= KEPT_FROM) {
			Drawn *w = gd->took > KEPT_FROM ? drawn_new(SH_SHAPE, clampd(cx / EMU, 4, 3000), clampd(cy / EMU, 4, 3000)) : NULL;
			if (w) {
				Kept *k = in->d->kept[(w->kept = gd->took - KEPT_FROM) - 1];
				k->w = w->s->w, k->h = w->s->h;
				w->s->x = w->s->y = 0, called_in(w->s, kid(n, "docPr")), anchor_in(n, w), drawn_put(in, p, now, w);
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
				w->s->x = w->s->y = 0, called_in(w->s, kid(n, "docPr")), anchor_in(n, w);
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
	called_in(s, n);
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

void vml_in(In *in, const Node *pict, Para *p, const Look *now, int kept)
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
