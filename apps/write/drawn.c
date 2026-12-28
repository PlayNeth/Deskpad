/* The document's shapes, in the window: put in, chosen, moved, sized, and how the text goes by them. */
#include "../../common/i18n.h"
#include "../show/art.h"
#include "write.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* the shape that's chosen, by itself; its number + 1 */
int drawn_chosen(void)
{
	Pos a = first(), b = last();
	if (a.p != b.p || b.at - a.at != 3 || strncmp(para_at(a.p)->t + a.at, OBJECT, 3))
		return 0;
	int k = doc->look[para_look_at(para_at(a.p), a.at)].drawn;
	return k && doc->drawn[k - 1]->cells ? 0 : k;   /* (a table in a cell is chosen as letters are) */
}

int cells_now(void)
{
	int k = text >= TEXTS ? drawn_with(doc, text) : 0;
	return k && doc->drawn[k - 1]->cells ? k : 0;
}
int drawn_now(void) { return text >= TEXTS ? cells_now() ? 0 : drawn_with(doc, text) : drawn_chosen(); }

const Put *drawn_put(int drawn)   /* (where it is; NULL: it's within another) */
{
	lay_out(doc);
	for (int i = 0; drawn && i < lay.nput; i++)
		if (lay.put[i].drawn == drawn)
			return &lay.put[i];
	return NULL;
}

/* chosen, wherever it is */
void drawn_choose(int drawn)
{
	const Put *q = drawn_put(drawn);
	if (!q)
		return;
	const Put p = *q;
	text_go(p.text, p.page < 0 ? page_now() : p.page);
	anchor = (Pos){p.p, p.at}, caret = (Pos){p.p, p.at + 3}, at_end = 0;
	edit_closed(), refresh();
}

/* into it, to type; one with nothing written in it has its first line made */
void drawn_enter(int drawn)
{
	const Drawn *w = doc->drawn[drawn - 1];
	const Put *q = drawn_put(drawn);
	if (!q || w->s->kind == SH_LINE || w->kept)
		return;
	int page = q->page < 0 ? page_now() : q->page;
	if (!w->text) {
		Look l = doc->style[ST_NORMAL].look;
		Set s = doc->style[ST_NORMAL].set;
		Drawn *n = drawn_copy(w);
		s.after = 0, s.line = 240, s.spacing = SP_TIMES, s.align = A_CENTER, s.style = ST_NORMAL;
		n->text = doc_text(doc), n->s->valign = 1;
		words_begin(doc, n->text, doc_look(doc, &l), doc_set(doc, &s));
		edit_begin(doc, _("Shape"));
		edit_keep(doc, q->text, q->p, 1);
		edit_drawn(doc, drawn, n), w = n;
		edit_end(doc);
	}
	lay_out(doc);
	text_go(w->text, page);
}

/* changed: f does it, to a copy that takes its place */
static void changed(int drawn, void (*f)(Drawn *w, const void *arg), const void *arg, const char *what)
{
	const Put *q = drawn_put(drawn);
	if (!q)
		return;
	Drawn *n = drawn_copy(doc->drawn[drawn - 1]);
	f(n, arg);
	edit_begin(doc, what);
	edit_keep(doc, q->text, q->p, 1);
	edit_drawn(doc, drawn, n);
	edit_end(doc);
	in_sight(), refresh();
}

/* where the paragraph it's in has its column and its top (0: it isn't on that page, or it's a header's) */
static int beside(const Put *q, double *x, double *y, int page)
{
	if (q->text != BODY)
		return 0;
	const Spot *s = &lay.body.spot[lay.body.first[q->p]];
	const Laid *l = doc->text[BODY].p[q->p].laid;
	*x = s->x, *y = s->y - (l->round ? l->line[0].skip : 0);
	return s->page == page;
}

typedef struct { double x, y, w, h; int hof, vof; } There;
static void there(Drawn *w, const void *arg)
{
	const There *t = arg;
	Shape *s = w->s;
	s->w = t->w;
	if (fabs(s->h - t->h) > 0.01)   /* (taller or shorter than its text: as it's told) */
		s->h = t->h, s->fit = FIT_NONE;
	if (w->go != IN_LINE)
		s->x = t->x, s->y = t->y, w->hof = (uint8_t)t->hof, w->vof = (uint8_t)t->vof, w->hat = w->vat = PLACED;
}

/* a place on its page, as its shape says it: from what it was counted from, when that can be */
static There there_at(int drawn, const Put *q, int page, double x, double y, double w, double h)
{
	const Drawn *o = doc->drawn[drawn - 1];
	double px = 0, py = 0;
	int by = beside(q, &px, &py, page);
	There t = {.w = w, .h = h, .hof = OF_PAGE, .vof = OF_PAGE};
	if (o->hof == OF_TEXT || o->hof == OF_LINE || o->hof == OF_MARGIN)
		t.hof = by ? OF_TEXT : OF_MARGIN;
	if ((o->vof == OF_TEXT || o->vof == OF_LINE) && by)
		t.vof = OF_TEXT;
	t.x = x - (t.hof == OF_TEXT ? px : t.hof == OF_MARGIN ? doc->page.left : 0), t.y = y - (t.vof == OF_TEXT ? py : 0);
	return t;
}

void drawn_size(int drawn, double x, double y, double w, double h)
{
	const Put *q = drawn_put(drawn);
	if (!q)
		return;
	if (doc->drawn[drawn - 1]->s->fit == FIT_GROW && fabs(h - q->h) < 1)   /* (only wider: it still grows) */
		h = doc->drawn[drawn - 1]->s->h;
	There t = there_at(drawn, q, q->page, x, y, w, h);
	changed(drawn, there, &t, _("Size"));
}

/* to a place on a page. On another than it was: to a paragraph there; one in its line: to a place in the text */
void drawn_move(int drawn, int page, double x, double y)
{
	const Put *q = drawn_put(drawn);
	if (!q)
		return;
	const Put was = *q;
	int line = !was.floats, end;
	if (line && doc->drawn[drawn - 1]->go != IN_LINE)   /* (in a cell, where it can't go anywhere else) */
		return;
	if (!line && (was.page == page || was.page < 0)) {
		There t = there_at(drawn, q, was.page, x, y, doc->drawn[drawn - 1]->s->w, doc->drawn[drawn - 1]->s->h);
		changed(drawn, there, &t, _("Move"));
		return;
	}
	if (text != was.text)
		drawn_choose(drawn);
	Pos to = pos_at(page, x + (line ? 0 : was.w / 2), y + (line ? was.h - 2 : 4), &end);
	if (!line)
		to.at = 0;
	if (to.p == was.p && to.at >= was.at && to.at <= was.at + 3)
		return;
	uint16_t look = para_look_at(para_at(was.p), was.at);
	const int tracking = doc->tracking;   /* (where it is isn't on the record) */
	doc->tracking = 0;
	edit_begin(doc, _("Move"));
	(void)text_delete(doc, text, (Pos){was.p, was.at}, (Pos){was.p, was.at + 3});
	to.at -= to.p == was.p && to.at > was.at ? 3 : 0;
	edit_keep(doc, text, to.p, 1), para_put(para_at(to.p), to.at, OBJECT, 3, look);
	if (!line) {
		lay_out(doc);
		q = drawn_put(drawn);
		There t = there_at(drawn, q ? q : &was, page, x, y, doc->drawn[drawn - 1]->s->w, doc->drawn[drawn - 1]->s->h);
		Drawn *n = drawn_copy(doc->drawn[drawn - 1]);
		there(n, &t), edit_drawn(doc, drawn, n);
	}
	edit_end(doc);
	doc->tracking = tracking;
	anchor = to, caret = (Pos){to.p, to.at + 3}, at_end = 0;
	edit_closed(), moved();
}

/* ---- how it looks, and how the text goes by it ---- */

static void goes(Drawn *w, const void *arg)
{
	int go = *(const int *)arg, was = w->go;
	w->go = (uint8_t)go;
	if (was == IN_LINE && go != IN_LINE)   /* (out of its line: where it was, more or less) */
		w->hof = w->vof = OF_TEXT, w->hat = w->vat = PLACED, w->s->x = w->s->y = 0;
}
void drawn_go(int drawn, int go)
{
	const Put *q = drawn_put(drawn);
	if (!q)
		return;
	double x = 0, y = 0;
	int line = !q->floats && go != IN_LINE && beside(q, &x, &y, q->page);
	There t = {q->x - x, q->y - y, doc->drawn[drawn - 1]->s->w, doc->drawn[drawn - 1]->s->h, OF_TEXT, OF_TEXT};
	changed(drawn, goes, &go, _("Text Around It"));
	if (line)
		edit_join(doc), changed(drawn, there, &t, _("Text Around It"));
}

static void filled(Drawn *w, const void *arg) { w->s->fill = *(const int *)arg < 0 ? (Paint){0} : paint_solid((uint32_t)*(const int *)arg); }
static void lined(Drawn *w, const void *arg) { w->s->line = *(const int *)arg < 0 ? AUTO_COLOR : (uint32_t)*(const int *)arg; }
void drawn_fill(int drawn, int c) { if (!doc->drawn[drawn - 1]->kept) changed(drawn, filled, &c, _("Fill Color")); }
void drawn_line(int drawn, int c) { if (!doc->drawn[drawn - 1]->kept) changed(drawn, lined, &c, _("Line Color")); }
int drawn_filled(int drawn) { return doc->drawn[drawn - 1]->kept || doc->drawn[drawn - 1]->s->fill.kind != PAINT_NONE || doc->drawn[drawn - 1]->s->pic; }
double drawn_turn(int drawn) { return doc->drawn[drawn - 1]->s->turn; }
void drawn_ends(int drawn, double *ax, double *ay, double *bx, double *by)
{
	const Shape *s = doc->drawn[drawn - 1]->s;
	*ax = s->flipx ? s->w : 0, *bx = s->flipx ? 0 : s->w, *ay = s->flipy ? s->h : 0, *by = s->flipy ? 0 : s->h;
}
int drawn_is_line(int drawn) { return doc->drawn[drawn - 1]->s->kind == SH_LINE; }
int drawn_fill_now(int drawn) { return doc->drawn[drawn - 1]->s->fill.kind == PAINT_SOLID ? (int)doc->drawn[drawn - 1]->s->fill.c : -1; }
int drawn_line_now(int drawn) { return doc->drawn[drawn - 1]->s->line == AUTO_COLOR ? -1 : (int)doc->drawn[drawn - 1]->s->line; }

/* one more, by where the caret is: a text box to type in, or a shape ("line", "arrow", or its outline's name) */
void drawn_insert(const char *geom)
{
	int box = !geom, arrow = geom && !strcmp(geom, "arrow"), line = arrow || (geom && !strcmp(geom, "line")), top = 0;
	if (text >= TEXTS)
		return;
	Drawn *w = drawn_new(line ? SH_LINE : SH_SHAPE, box ? 170 : 120, box ? 50 : line ? 0 : 80);
	Shape *s = w->s;
	if (geom && !line)
		snprintf(s->geom, sizeof s->geom, "%s", geom);
	s->line = line || box ? 0 : 0x2f5496, s->line_w = line ? 1 : 0.75f, s->tip1 = arrow ? TIP_ARROW : TIP_NONE;
	s->fill = line ? (Paint){0} : paint_solid(box ? 0xffffff : 0x9dc3e6), s->fit = box ? FIT_GROW : FIT_NONE;
	w->go = text == BODY ? line ? IN_FRONT : AROUND : IN_FRONT, w->hof = w->vof = OF_TEXT;
	if (at_table())
		w->go = IN_LINE;
	for (int i = 0; i < doc->ndrawn; i++)   /* (over the others) */
		top = doc->drawn[i]->z > top ? doc->drawn[i]->z : top;
	w->z = top < 2000000000 ? top + 1 : top;
	if (w->go != IN_LINE) {   /* (at the caret's line; at the right, where the text goes round it) */
		double x, y, h, px = 0, py = 0;
		int page;
		place_of(caret, at_end, &x, &y, &h, &page);
		const Put q = {.text = text, .p = caret.p};
		s->y = beside(&q, &px, &py, page) ? y - py : 0;
		s->x = w->go == AROUND ? lay_width(doc, text, caret.p) - s->w : 0;
	}
	Look l = *pen_look();
	if (box) {
		Set k = doc->style[ST_NORMAL].set;
		Look own = doc->style[ST_NORMAL].look;
		k.after = 0, k.line = 240, k.spacing = SP_TIMES, k.style = ST_NORMAL;
		w->text = doc_text(doc), words_begin(doc, w->text, doc_look(doc, &own), doc_set(doc, &k));
	}
	int k = doc_drawn(doc, w);
	if (!k)
		return;
	l.link = 0, l.pic = l.field = l.note = l.kept = 0, l.drawn = (uint16_t)k, l.rev = rev_now(doc, 0);
	Pos to = w->go == IN_LINE ? caret : (Pos){caret.p, 0};
	edit_begin(doc, box ? _("Text Box") : _("Shape"));
	edit_keep(doc, text, to.p, 1), para_put(para_at(to.p), to.at, OBJECT, 3, doc_look(doc, &l));
	edit_end(doc);
	drawn_choose(k);
	if (box)
		drawn_enter(k);
	moved();
}

int other_texts(int *t, int max)
{
	int n = 0;
	lay_out(doc);
	for (int k = 0; k < doc->ndrawn && n < max; k++)
		if (doc->drawn[k]->text && lay_put(doc, doc->drawn[k]->text))
			t[n++] = doc->drawn[k]->text;
	for (int k = 0; k < doc->nnote && n < max; k++)
		if (doc->note[k].there)
			t[n++] = doc->note[k].text;
	return n;
}
