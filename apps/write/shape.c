/* What's drawn in a document (text.h): its shapes, each with a text of its own if there's something written in it. */
#include "../show/art.h"

#include <stdlib.h>
#include <string.h>

static void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n)))
		abort();
	return p;
}

Drawn *drawn_new(int kind, double w, double h)
{
	Drawn *n = grown(NULL, sizeof *n);
	Shape *s = grown(NULL, sizeof *s);
	memset(n, 0, sizeof *n), memset(s, 0, sizeof *s);
	s->kind = (uint8_t)kind, s->w = w, s->h = h, s->line = AUTO_COLOR, s->line_w = 0.75f, s->wrap = 1;
	s->in[0] = s->in[2] = 7.2f, s->in[1] = s->in[3] = 3.6f;
	strcpy(s->geom, kind == SH_LINE ? "line" : "rect");
	n->s = s, n->room[0] = n->room[2] = 9;
	return n;
}

Drawn *drawn_copy(const Drawn *w)
{
	Drawn *n = grown(NULL, sizeof *n);
	Shape *s = grown(NULL, sizeof *s);
	*n = *w, *s = *w->s, n->s = s;
	if (s->npath)   /* (path_point adds to it by 64s) */
		s->path = memcpy(grown(NULL, (size_t)((s->npath + 63) / 64 * 64) * sizeof *s->path), w->s->path, (size_t)s->npath * sizeof *s->path);
	if (s->alt && !(s->alt = strdup(s->alt)))
		abort();
	return n;
}

void drawn_free(Drawn *w)
{
	if (w)
		free(w->s->path), free(w->s->alt), free(w->s), free(w);
}

int doc_text(Doc *d)
{
	d->text = grown(d->text, (size_t)(d->ntext + 1) * sizeof *d->text);
	memset(&d->text[d->ntext], 0, sizeof *d->text);
	return d->ntext++;
}

void drawn_placed(const Doc *d, Drawn *w, double x, double y, double gw, double gh)
{
	const Sheet *g = &d->page;
	const double across[] = {g->w, g->w - g->left - g->right, g->w - g->left - g->right, 0, g->left, g->right}, down[] = {g->h, g->h - g->top - g->bottom, gh, gh, g->top, g->bottom};
	if (w->hat)
		w->s->x = w->hat == AT_START ? 0 : (across[w->hof] - (w->hof == OF_LINE ? 0 : gw)) / (w->hat == AT_MIDDLE ? 2 : 1);
	if (w->vat)
		w->s->y = w->vat == AT_START ? 0 : (down[w->vof] - gh) / (w->vat == AT_MIDDLE ? 2 : 1);
	w->hat = w->vat = PLACED, w->s->x += x, w->s->y += y;
}

int drawn_with(const Doc *d, int text)
{
	for (int i = 0; text >= TEXTS && i < d->ndrawn; i++)
		if (d->drawn[i]->text == text)
			return i + 1;
	return 0;
}

void words_begin(Doc *d, int text, uint16_t look, uint16_t set)
{
	Para *p = text_push(&d->text[text]);
	p->look = look, p->set = set;
}

/* ---------- from one document into another ---------- */

static int pic_brought(Doc *to, const Doc *from, int pic)
{
	const Pic *im = pic > 0 && pic <= from->npic ? &from->pic[pic - 1] : NULL;
	return im ? doc_pic(to, im->data, im->n, im->kind, im->w, im->h) : 0;
}

uint16_t set_brought(Doc *to, const Doc *from, uint16_t set)
{
	Set s = from->set[set];
	int st = 0, list = 0;
	for (int m = 0; s.list && m < to->nlist && !list; m++)   /* (a list there is already: the same one goes on) */
		list = !memcmp(&to->list[m], &from->list[s.list - 1], sizeof(List)) ? m + 1 : 0;
	s.list = (uint16_t)(s.list && !list ? doc_list(to, &from->list[s.list - 1]) : list);
	for (int m = 0; s.style < from->nstyle && m < to->nstyle; m++)   /* (its style, by its name) */
		if (!strcmp(to->style[m].name, from->style[s.style].name))
			st = m;
	s.style = (uint16_t)st;
	return doc_set(to, &s);
}

static int drawn_brought(Doc *to, const Doc *from, int drawn)
{
	Drawn *w = drawn_copy(from->drawn[drawn - 1]);
	w->s->pic = pic_brought(to, from, w->s->pic), w->s->fill.pic = pic_brought(to, from, w->s->fill.pic);
	if (w->text) {
		int t = doc_text(to), had = 0, table = 0;
		for (int i = 0; i < from->text[w->text].n; i++) {
			const Para *p = &from->text[w->text].p[i];
			Para q = para_brought(to, from, p);
			if (p->table && p->table != had)
				had = p->table, table = doc_table(to, from->table[had - 1]);
			q.table = p->table ? table : 0;
			Para *n = text_push(&to->text[t]);
			para_free(n), *n = q;
		}
		w->text = t;
	}
	return doc_drawn(to, w);
}

uint16_t look_brought(Doc *to, const Doc *from, uint16_t look)
{
	Look l = from->look[look];
	l.link = l.link ? doc_word(to, from->word[l.link]) : 0;
	l.pic = (uint16_t)pic_brought(to, from, l.pic);
	l.drawn = (uint16_t)(l.drawn ? drawn_brought(to, from, l.drawn) : 0);
	return doc_look(to, &l);
}

Para para_brought(Doc *to, const Doc *from, const Para *p)
{
	Para q = para_copy(p);
	for (int r = 0; r < q.nrun; r++)
		q.run[r].look = look_brought(to, from, q.run[r].look);
	Look l = from->look[q.look];   /* (what's typed in it when it's empty is letters) */
	l.link = 0, l.pic = l.field = l.drawn = 0, l.pw = l.ph = 0;
	q.look = doc_look(to, &l), q.set = set_brought(to, from, q.set);
	return q;
}
