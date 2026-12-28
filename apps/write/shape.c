/* What has a text of its own in a document (text.h): its shapes, when there's something written in them, and its notes. */
#include "../show/art.h"
#include "util.h"
#include "kept.h"

#include <stdlib.h>
#include <string.h>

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

/* ---------- a table in a cell ---------- */

int doc_cells(Doc *d, int text)
{
	Drawn *w = drawn_new(SH_SHAPE, 12, 12);
	Shape *s = w->s;
	memset(s->in, 0, sizeof s->in), s->fit = FIT_GROW;
	w->text = text, w->cells = 1;
	return doc_drawn(d, w);
}

const Table *cells_of(const Doc *d, int drawn)
{
	const Drawn *w = drawn > 0 && drawn <= d->ndrawn ? d->drawn[drawn - 1] : NULL;
	const Text *t = w && w->cells ? &d->text[w->text] : NULL;
	return t && t->n && t->p[0].table && t->p[0].table <= d->ntable ? d->table[t->p[0].table - 1] : NULL;
}

int para_cells(const Doc *d, const Para *p)
{
	int k = p->n == 3 && !strncmp(p->t, OBJECT, 3) ? d->look[p->run[0].look].drawn : 0;
	return cells_of(d, k) ? k : 0;
}

int cells_from(const Doc *d, const Para *p, int at)
{
	for (int r = 0, a = 0; r < p->nrun && d->ndrawn; a = p->run[r++].end)
		if (a >= at && cells_of(d, d->look[p->run[r].look].drawn) && !strncmp(p->t + a, OBJECT, 3))
			return a;
	return -1;
}

void cells_put(Doc *d, int text, int inner, int row, int col)
{
	Text *b = &d->text[text], *t = &d->text[inner];
	int flat = !t->n || !t->p[0].table, k;
	for (int i = 0; i < t->n && !flat; i++) {
		flat |= t->p[i].table != t->p[0].table;
		for (int r = 0; r < t->p[i].nrun; r++)   /* (a footnote's number is one of the body's own: so's its text) */
			flat |= d->look[t->p[i].run[r].look].field == FIELD_NOTE;
	}
	if (!flat && (k = doc_cells(d, inner))) {
		Look l = d->style[ST_NORMAL].look;
		Set s = d->style[ST_NORMAL].set;
		s.left = s.right = s.first = s.before = s.after = 0, s.line = 240, s.spacing = SP_TIMES, s.align = A_START, s.list = 0, s.breaks = 0;
		l.link = 0, l.pic = l.field = l.note = l.kept = 0;
		Para *p = text_push(b);
		p->row = row, p->col = col, p->look = doc_look(d, &l), p->set = doc_set(d, &s), l.drawn = (uint16_t)k;
		para_add(p, OBJECT, 3, doc_look(d, &l));
		return;
	}
	d->lost |= t->n && t->p[0].table ? LOST_TABLES : 0;
	for (int i = 0; i < t->n; i++) {
		Para *p = text_add(b, t->p[i]);
		p->table = 0, p->row = row, p->col = col;
	}
	t->n = 0;
}

int cells_out(Doc *d, int all)
{
	Text *b = &d->text[BODY], was = *b;
	int some = 0;
	for (int i = 0; i < b->n; i++)
		some |= (all || !b->p[i].table) && cells_from(d, &b->p[i], 0) >= 0;
	if (!some)
		return 0;
	*b = (Text){0};
	for (int i = 0; i < was.n; i++) {
		Para *p = &was.p[i];
		int a = 0;
		for (int k = p->table && !all ? -1 : cells_from(d, p, 0); k >= 0; k = cells_from(d, p, a)) {
			if (k > a) {
				Para *q = text_add(b, para_copy(p));
				para_cut(q, k, q->n), para_cut(q, 0, a);
			}
			const Text *t = &d->text[d->drawn[d->look[para_look_at(p, k)].drawn - 1]->text];
			for (int m = 0; m < t->n; m++) {
				Para *q = text_add(b, para_copy(&t->p[m]));
				if (p->table)
					q->table = p->table, q->row = p->row, q->col = p->col;
			}
			a = k + 3;
		}
		if (!a || a < p->n)
			para_cut(text_add(b, para_copy(p)), 0, a);
		para_free(p);
	}
	free(was.p);
	return 1;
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

/* ---------- notes ---------- */

int doc_note(Doc *d, int end, const char *own)
{
	if (d->nnote == 65534)
		return 0;
	d->note = grown(d->note, (size_t)(d->nnote + 1) * sizeof *d->note);
	Footnote *n = &d->note[d->nnote];
	memset(n, 0, sizeof *n);
	n->end = end, n->text = doc_text(d);
	size_t k = strnlen(own ? own : "", sizeof n->own - 1);
	while (own && k && ((unsigned char)own[k] & 0xc0) == 0x80)   /* (no character cut) */
		k--;
	memcpy(n->own, own ? own : "", k);
	return ++d->nnote;
}

void note_marked(Doc *d, int note)
{
	const Footnote *o = &d->note[note - 1];
	Para *p = d->text[o->text].n ? d->text[o->text].p : NULL;
	int k = (int)strlen(o->own);
	if (!k || !p || p->n < k || strncmp(p->t, o->own, (size_t)k))
		return;
	Look l = d->look[p->run[0].look];
	l.field = FIELD_MARK, l.note = (uint16_t)note, l.pic = l.drawn = l.kept = 0, l.link = 0;
	para_cut(p, 0, k), para_put(p, 0, OBJECT, 3, doc_look(d, &l));
}

int note_with(const Doc *d, int text)
{
	for (int i = 0; text >= TEXTS && i < d->nnote; i++)
		if (d->note[i].text == text)
			return i + 1;
	return 0;
}

int note_at(const Doc *d, const Para *p, int at, int what)
{
	if (at < 0 || at + 3 > p->n || strncmp(p->t + at, OBJECT, 3))
		return 0;
	const Look *l = &d->look[para_look_at(p, at)];
	return l->field == what && l->note <= d->nnote ? l->note : 0;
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

/* one of its texts, as another of this one's */
static int text_brought(Doc *to, const Doc *from, int text)
{
	int t = doc_text(to), had = 0, table = 0;
	for (int i = 0; i < from->text[text].n; i++) {
		const Para *p = &from->text[text].p[i];
		Para q = para_brought(to, from, p);
		if (p->table && p->table != had)
			had = p->table, table = doc_table(to, from->table[had - 1]);
		q.table = p->table ? table : 0;
		(void)text_add(&to->text[t], q);
	}
	return t;
}

static int kept_brought(Doc *to, const Doc *from, int kept)
{
	if (!kept)
		return 0;
	Kept *k = from->kept[kept - 1];
	k->ref++;
	return kept_put(to, k);
}

static int drawn_brought(Doc *to, const Doc *from, int drawn)
{
	Drawn *w = drawn_copy(from->drawn[drawn - 1]);
	w->s->pic = pic_brought(to, from, w->s->pic), w->s->fill.pic = pic_brought(to, from, w->s->fill.pic);
	w->kept = kept_brought(to, from, w->kept);
	if (w->text)
		w->text = text_brought(to, from, w->text);
	return doc_drawn(to, w);
}

static int note_brought(Doc *to, const Doc *from, int note)
{
	const Footnote o = from->note[note - 1];
	int n = doc_note(to, o.end, o.own);
	if (!n)
		return 0;
	int t = text_brought(to, from, o.text);
	Text *b = &to->text[to->note[n - 1].text], was = *b;
	*b = to->text[t], to->text[t] = was;
	for (int i = 0; i < b->n; i++)   /* (its own mark says it's this one's) */
		for (int r = 0; r < b->p[i].nrun; r++) {
			Look l = to->look[b->p[i].run[r].look];
			if (l.field == FIELD_MARK)
				l.note = (uint16_t)n, b->p[i].run[r].look = doc_look(to, &l);
		}
	return n;
}

uint16_t look_brought(Doc *to, const Doc *from, uint16_t look)
{
	Look l = from->look[look];
	l.link = l.link ? doc_word(to, from->word[l.link]) : 0;
	l.pic = (uint16_t)pic_brought(to, from, l.pic);
	if (l.kept && !(l.kept = (uint16_t)kept_brought(to, from, l.kept)) && l.field == FIELD_SUM)
		l.field = FIELD_NONE;
	l.drawn = (uint16_t)(l.drawn ? drawn_brought(to, from, l.drawn) : 0);
	l.note = (uint16_t)(l.field == FIELD_NOTE && l.note ? note_brought(to, from, l.note) : 0);
	if (l.field == FIELD_NOTE && !l.note)
		l.field = FIELD_NONE;
	l.rev = rev_brought(to, from, l.rev);
	return doc_look(to, &l);
}

Para para_brought(Doc *to, const Doc *from, const Para *p)
{
	Para q = para_copy(p);
	for (int r = 0; r < q.nrun; r++)
		q.run[r].look = look_brought(to, from, q.run[r].look);
	Look l = from->look[q.look];   /* (what's typed in it when it's empty is letters) */
	l.link = 0, l.pic = l.field = l.drawn = l.note = l.kept = 0, l.pw = l.ph = 0, l.rev = 0;
	q.look = doc_look(to, &l), q.set = set_brought(to, from, q.set), q.rev = rev_brought(to, from, q.rev);
	return q;
}

void para_unnoted(const Doc *d, Para *p, int all)
{
	for (int i = 0; i + 3 <= p->n; i++)
		if (!strncmp(p->t + i, OBJECT, 3) && d->look[para_look_at(p, i)].field >= (all ? FIELD_NOTE : FIELD_MARK))
			para_cut(p, i, i + 3), i--;
}
