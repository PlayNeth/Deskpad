/* Text in a shape, a table's cell, or the notes: typed, chosen, moved about in. */
#include "../../common/i18n.h"
#include "show.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

static uint16_t pen_now = 0xffff;
static double goal = -1;
static Pos typed_to = {-1, 0};

const Text *words(void) { return in_text == IN_NOTES ? &slide()->notes : in_text >= 0 ? &shape_at(in_text)->text : NULL; }
Text *words_own(void) { Slide *s = own(); return in_text == IN_NOTES ? &s->notes : &s->s[in_text].text; }

void words_lay(TextLay *t)
{
	if (in_text >= 0) {
		text_lay(deck, shape_at(in_text), deck->at, t);
		return;
	}
	/* the notes: a column as wide as their pane, in points */
	const Text *x = &slide()->notes;
	double y = 0, w = (notes->w - 24 - UI_SCROLL_W) * 0.75;
	t->n = 0, t->k = 1, t->x = 6, t->y = 3, t->w = w = w < 40 ? 40 : w;
	for (int i = 0; i < x->n; i++) {
		const Laid *l = lay_alone(deck->pool, &x->p[i], (float)w, deck->at, "");
		for (int k = 0; k < l->nline; k++) {
			if (t->n == t->cap && !(t->l = realloc(t->l, (size_t)(t->cap = t->cap ? t->cap * 2 : 32) * sizeof *t->l)))
				abort();
			t->l[t->n++] = (TextLine){i, k, 0, (float)y}, y += l->line[k].h;
		}
	}
	t->h = y;
}

/* ---------- the text itself changed ---------- */

static void para_in(Text *t, int i, Para p)
{
	Para *e = text_push(t);
	para_free(e);
	memmove(&t->p[i + 1], &t->p[i], (size_t)(t->n - 1 - i) * sizeof *t->p);
	t->p[i] = p;
}

static void para_gone(Text *t, int i)
{
	para_free(&t->p[i]);
	memmove(&t->p[i], &t->p[i + 1], (size_t)(--t->n - i) * sizeof *t->p);
}

Pos text_in(Text *t, Pos at, const char *s, int n, uint16_t look)
{
	while (n > 0) {
		const char *e = memchr(s, '\n', (size_t)n);
		int k = e ? (int)(e - s) : n;
		para_put(&t->p[at.p], at.at, s, k, look), at.at += k;
		if (!e)
			break;
		Para b = para_copy(&t->p[at.p]);
		int len = t->p[at.p].n;
		para_cut(&b, 0, at.at), para_cut(&t->p[at.p], at.at, len);
		if (!b.n)
			b.look = look;
		if (!t->p[at.p].n)
			t->p[at.p].look = look;
		para_in(t, at.p + 1, b);
		at = (Pos){at.p + 1, 0}, s += k + 1, n -= k + 1;
	}
	return at;
}

static int same_cell(const Text *t, int a, int b) { return t->p[a].row == t->p[b].row && t->p[a].col == t->p[b].col; }

Pos text_out(Text *t, Pos a, Pos b)
{
	if (a.p == b.p) {
		para_cut(&t->p[a.p], a.at, b.at);
		return a;
	}
	if (!same_cell(t, a.p, b.p)) {   /* (over a table's cells: each emptied, none taken away) */
		for (int i = b.p; i >= a.p; i--) {
			int one = i > a.p && same_cell(t, i, i - 1);
			if (one)
				para_gone(t, i);
			else
				para_cut(&t->p[i], 0, t->p[i].n);
		}
		return (Pos){a.p, 0};
	}
	Para *p = &t->p[a.p], *q = &t->p[b.p];
	para_cut(p, a.at, p->n), para_cut(q, 0, b.at);
	for (int r = 0, f = 0; r < q->nrun; f = q->run[r++].end)
		para_add(p, q->t + f, q->run[r].end - f, q->run[r].look);
	for (int i = b.p; i > a.p; i--)
		para_gone(t, i);
	return a;
}

/* ---------- where things are ---------- */

static const Laid *laid_of(int p) { return words()->p[p].laid; }

int words_place(Pos p, int end, double *x, double *y, double *h, double *asc)
{
	static TextLay t;
	words_lay(&t);
	const Para *q = &words()->p[p.p];
	const Laid *l = q->laid;
	if (!l)
		return 0;
	int n = line_of(l, p.at, end);
	for (int i = 0; i < t.n; i++)
		if (t.l[i].p == p.p && t.l[i].line == n) {
			*x = t.l[i].x + line_x(deck->pool, q, l, n, p.at), *y = t.l[i].y, *h = l->line[n].h, *asc = l->line[n].asc;
			return 1;
		}
	return 0;
}

Pos words_at(double x, double y, int *end)
{
	static TextLay t;
	words_lay(&t);
	const Text *w = words();
	int best = -1;
	double near = 1e18, *row = NULL;
	if (in_text >= 0 && shape_at(in_text)->table) {
		if (!(row = malloc((size_t)shape_at(in_text)->table->rows * sizeof *row)))
			abort();
		table_heights(deck, shape_at(in_text), deck->at, row);
	}
	for (int i = 0; i < t.n; i++) {
		const Laid *l = laid_of(t.l[i].p);
		double top = t.l[i].y, bot = top + l->line[t.l[i].line].h, d = y < top ? top - y : y >= bot ? y - bot + 0.01 : 0;
		double a = t.l[i].x, z = a + l->width, e = x < a ? a - x : x > z ? x - z : 0;
		if (row) {   /* (the cell it's in, before the line that's nearest) */
			double r[4];
			cell_rect(shape_at(in_text), row, w->p[t.l[i].p].row, w->p[t.l[i].p].col, r);
			e = x < r[0] || x >= r[0] + r[2] || y < r[1] || y >= r[1] + r[3] ? e + 100000 : 0;
		}
		if (d + e * 3 < near)
			near = d + e * 3, best = i;
	}
	free(row);
	*end = 0;
	if (best < 0)
		return (Pos){0, 0};
	const TextLine *b = &t.l[best];
	const Laid *l = laid_of(b->p);
	int a = line_at(deck->pool, &w->p[b->p], l, b->line, (float)(x - b->x));
	*end = b->line < l->nline - 1 && a == l->line[b->line].to;
	return (Pos){b->p, a};
}

static int alnum(const char *t, int n, int at)
{
	int l;
	uint32_t c = utf8_get(t + at, n - at, &l);
	return iswalnum((wint_t)c) || c == '_' || c == '\'' || c == 0x2019 || (c >= 0x300 && c < 0x370);
}

void words_choose(Pos p, int para)
{
	const Para *q = &words()->p[p.p];
	int a = p.at, b = p.at;
	if (para) {
		anchor = (Pos){p.p, 0}, caret = (Pos){p.p, q->n};
		return;
	}
	if (a == q->n && a)
		a = b = on_char(q->t, q->n, a, 1);
	if (q->n) {
		int kind = alnum(q->t, q->n, a), sp = isspace((unsigned char)q->t[a]) != 0;
		while (a > 0) {
			int c = on_char(q->t, q->n, a, 1);
			if (alnum(q->t, q->n, c) != kind || (isspace((unsigned char)q->t[c]) != 0) != sp)
				break;
			a = c;
		}
		while (b < q->n && alnum(q->t, q->n, b) == kind && (isspace((unsigned char)q->t[b]) != 0) == sp)
			b = on_char(q->t, q->n, b, 0);
	}
	anchor = (Pos){p.p, a}, caret = (Pos){p.p, b};
}

static Pos word_from(Pos p, int back)
{
	const Text *t = words();
	const Para *q = &t->p[p.p];
	if (back) {
		if (!p.at)
			return p.p ? (Pos){p.p - 1, t->p[p.p - 1].n} : p;
		int at = on_char(q->t, q->n, p.at, 1);
		while (at > 0 && isspace((unsigned char)q->t[at]))
			at = on_char(q->t, q->n, at, 1);
		int kind = alnum(q->t, q->n, at);
		while (at > 0) {
			int b = on_char(q->t, q->n, at, 1);
			if (isspace((unsigned char)q->t[b]) || alnum(q->t, q->n, b) != kind)
				break;
			at = b;
		}
		return (Pos){p.p, at};
	}
	if (p.at >= q->n)
		return p.p + 1 < t->n ? (Pos){p.p + 1, 0} : p;
	int at = p.at, kind = alnum(q->t, q->n, at);
	while (at < q->n && !isspace((unsigned char)q->t[at]) && alnum(q->t, q->n, at) == kind)
		at = on_char(q->t, q->n, at, 0);
	while (at < q->n && isspace((unsigned char)q->t[at]))
		at++;
	return (Pos){p.p, at};
}

/* what's chosen washed over, and the caret; drawn where the text is (its own points) */
void words_over(Paper *pp, const TextLay *t, const Text *w, int caret_too)
{
	Pos a = first(), b = last();
	if (marked()) {
		paper_alpha(pp, 0.33);
		for (int i = 0; i < t->n; i++) {
			const TextLine *q = &t->l[i];
			const Para *p = &w->p[q->p];
			const Laid *l = p->laid;
			const Line *n = &l->line[q->line];
			if (q->p < a.p || q->p > b.p)
				continue;
			int f = q->p == a.p && a.at > n->from ? a.at : n->from, e = q->p == b.p && b.at < n->to ? b.at : n->to;
			for (int c = 0; c < n->npiece && f < e; c++) {
				const Piece *k = &l->piece[n->piece + c];
				int g = k->from > f ? k->from : f, z = k->to < e ? k->to : e;
				if (g >= z)
					continue;
				Laid one = *l;
				Line only = *n;
				one.line = &only, only.piece = n->piece + c, only.npiece = 1, only.from = k->from, only.to = k->to;
				float xa = line_x(deck->pool, p, &one, 0, g), xb = z == k->to ? k->level & 1 ? k->x : k->x + k->w : line_x(deck->pool, p, &one, 0, z);
				paper_fill(pp, q->x + fminf(xa, xb), q->y, fabsf(xb - xa), n->h, (RGB){0x2a, 0x6a, 0xe0});
			}
			if (q->p < b.p && q->line == l->nline - 1 && (q->p > a.p || a.at <= n->to))   /* (its end) */
				paper_fill(pp, q->x + line_x(deck->pool, p, l, q->line, n->to), q->y, 4, n->h, (RGB){0x2a, 0x6a, 0xe0});
		}
		paper_alpha(pp, 1);
		return;
	}
	double x, y, h, asc;
	if (!caret_too || !words_place(caret, at_end, &x, &y, &h, &asc))
		return;
	Face *f;
	double size, rise;
	uint16_t now = pen();   /* (first: it may put one there) */
	const Look *l = &deck->pool->look[now];
	look_face(l, &f, &size, &rise);
	double up = face_ascent(f, size), tall = face_height(f, size), k = paper_scale(pp);
	uint32_t c = l->color == AUTO_COLOR ? 0 : l->color;
	paper_fill(pp, x, y + asc - rise - up, (k * size > 40 ? 2 : 1) / k, tall, (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c});
}

/* ---------- typing ---------- */

uint16_t pen(void)
{
	if (pen_now != 0xffff)
		return pen_now;
	Pos a = first();
	const Para *p = &words()->p[a.p];
	if (!p->n)
		return p->look;
	int at = marked() || !a.at ? a.at : on_char(p->t, p->n, a.at, 1);
	uint16_t k = para_look_at(p, at);
	const Look *l = &deck->pool->look[k];
	if (l->field || (l->link && (a.at == p->n || para_look_at(p, a.at) != k || !a.at))) {
		Look o = *l;
		o.field = 0, o.link = 0;
		return doc_look(deck->pool, &o);
	}
	return k;
}

void pen_set(uint16_t k) { pen_now = k; }

void words_changed(void)
{
	if (in_text >= 0) {
		Shape *s = &deck->slide[deck->at]->s[in_text];
		if ((s->fit == FIT_GROW || s->table) && deck->slide[deck->at]->ref == 1)
			shape_settle(deck, s);
	}
	goal = -1;
	ui_caret_restart();
	refresh();
}

void words_go(Pos p, int extend)
{
	caret = p;
	if (!extend)
		anchor = p;
	pen_now = 0xffff, typed_to.p = -1, goal = -1;
	ui_caret_restart();
	refresh();
}

void words_cut(const char *what)
{
	if (!marked())
		return;
	uint16_t k = pen();
	deck_begin(deck, what);
	Pos a = first(), b = last();
	caret = anchor = text_out(words_own(), a, b);
	deck_end(deck);
	pen_now = k, at_end = 0, typed_to.p = -1;
	words_changed();
}

void words_type(const char *s, int n)
{
	uint16_t k = pen();
	int begins = isspace((unsigned char)*s) && caret.at > 0 && !isspace((unsigned char)words()->p[caret.p].t[caret.at - 1]);
	deck_join(deck, 7000 + deck->at * 64 + in_text);   /* (each word is a step) */
	if (pos_cmp(typed_to, caret) || marked() || begins)
		deck->was = 0;
	deck_begin(deck, _("Typing"));
	Text *t = words_own();
	if (marked()) {
		Pos a = first(), b = last();
		caret = anchor = text_out(t, a, b);
	}
	caret = anchor = text_in(t, caret, s, n, k);
	deck_end(deck);
	typed_to = caret, at_end = 0;
	pen_now = caret.at && para_look_at(&words()->p[caret.p], caret.at - 1) != k ? k : 0xffff;
	words_changed();
}

static void enter(void)
{
	const Para *p = &words()->p[caret.p];
	Set s = deck->pool->set[p->set];
	if (!marked() && s.list && !p->n) {   /* (twice in a list: out a level, then out of it) */
		if (s.level)
			indent(-1);
		else
			list_toggle(-1);
		return;
	}
	uint16_t k = pen();
	deck_begin(deck, _("New Paragraph"));
	Text *t = words_own();
	if (marked()) {
		Pos a = first(), b = last();
		caret = text_out(t, a, b);
	}
	caret = anchor = text_in(t, caret, "\n", 1, k);
	deck_end(deck);
	typed_to.p = -1, at_end = 0, pen_now = k;
	words_changed();
	pen_now = k;
}

static void rub_out(int back, int word)
{
	const Text *t = words();
	const Para *p = &t->p[caret.p];
	if (marked()) {
		words_cut(_("Delete"));
		return;
	}
	if (back && !caret.at && deck->pool->set[p->set].list) {
		list_toggle(-1);
		return;
	}
	Pos to = word ? word_from(caret, back) : back ? caret.at ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 1)} : caret.p ? (Pos){caret.p - 1, t->p[caret.p - 1].n} : caret
	       : caret.at < p->n ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 0)} : caret.p + 1 < t->n ? (Pos){caret.p + 1, 0} : caret;
	if (!pos_cmp(to, caret) || !same_cell(t, to.p, caret.p))
		return;
	uint16_t k = pen();
	static Pos was;
	int key = 9000 + deck->at * 64 + in_text + (back ? 100000 : 200000);
	deck_join(deck, key);
	if (pos_cmp(was, caret))
		deck->was = 0;
	deck_begin(deck, _("Delete"));
	caret = anchor = text_out(words_own(), back ? to : caret, back ? caret : to);
	deck_end(deck);
	was = caret, at_end = 0, typed_to.p = -1;
	pen_now = !words()->p[caret.p].n || !caret.at ? k : 0xffff;
	words_changed();
}

int cell_go(int by)   /* (Tab in a table: the next cell; past the last, a row more) */
{
	const Text *t = words();
	int i = caret.p;
	while (i >= 0 && i < t->n && same_cell(t, i, caret.p))
		i += by;
	if (i < 0)
		return 1;
	if (i >= t->n) {
		table_rows(1);
		t = words();
		for (i = t->n - 1; i > 0 && t->p[i - 1].row == t->p[t->n - 1].row; i--)
			;
	}
	while (by < 0 && i > 0 && same_cell(t, i, i - 1))
		i--;
	int e = i;
	while (e + 1 < t->n && same_cell(t, e + 1, i))
		e++;
	anchor = (Pos){i, 0}, caret = (Pos){e, t->p[e].n}, pen_now = 0xffff, at_end = 0;
	refresh();
	return 1;
}

static void line_ends(Pos p, Pos *a, Pos *z)
{
	const Para *q = &words()->p[p.p];
	const Laid *l = q->laid;
	int n = line_of(l, p.at, at_end), e = l->line[n].to;
	if (n < l->nline - 1 && e > l->line[n].from && (q->t[e - 1] == ' ' || q->t[e - 1] == '\n'))
		e--;
	*a = (Pos){p.p, l->line[n].from}, *z = (Pos){p.p, e};
}

static void line_go(int by, int extend)
{
	double x, y, h, asc, g = goal;
	int end;
	if (!words_place(caret, at_end, &x, &y, &h, &asc))
		return;
	g = g < 0 ? x : g;
	const Text *t = words();
	Pos p = words_at(g, by < 0 ? y - 2 : y + h + 2, &end);
	/* (across the room between two paragraphs: the next line that way, whatever's nearest) */
	double x2, y2;
	if (words_place(p, end, &x2, &y2, &h, &asc) && fabs(y2 - y) < 0.01) {
		int i = caret.p + by;
		if (i < 0 || i >= t->n)
			p = by < 0 ? (Pos){caret.p, 0} : (Pos){caret.p, t->p[caret.p].n}, end = 0;
		else {
			const Laid *l = t->p[i].laid;
			int n = by < 0 ? l->nline - 1 : 0;
			int a = line_at(deck->pool, &t->p[i], l, n, (float)g);
			p = (Pos){i, a}, end = n < l->nline - 1 && a == l->line[n].to;
		}
	}
	at_end = end;
	words_go(p, extend);
	at_end = end, goal = g;
}

int words_key(KeySym k, const char *s, int n, unsigned st)
{
	int ctrl = (st & ControlMask) != 0, sh = (st & ShiftMask) != 0, pad = k >= XK_KP_Space && k <= XK_KP_9 && n > 0 && (unsigned char)*s >= 32;
	const Text *t = words();
	const Para *p = &t->p[caret.p];
	Pos a, b;
	static TextLay lay_;
	if (st & Mod1Mask)
		return 0;
	words_lay(&lay_);   /* (so that every paragraph has its lines) */
	if (!pad)
		switch (k) {
		case XK_Left: case XK_KP_Left: case XK_Right: case XK_KP_Right: {
			int back = (k == XK_Left || k == XK_KP_Left) != (deck->pool->set[p->set].rtl != 0);
			if (marked() && !sh && !ctrl)
				a = back ? first() : last();
			else if (ctrl)
				a = word_from(caret, back);
			else if (back)
				a = caret.at ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 1)} : caret.p ? (Pos){caret.p - 1, t->p[caret.p - 1].n} : caret;
			else
				a = caret.at < p->n ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 0)} : caret.p + 1 < t->n ? (Pos){caret.p + 1, 0} : caret;
			at_end = 0;
			words_go(a, sh);
			return 1;
		}
		case XK_Up: case XK_KP_Up: case XK_Down: case XK_KP_Down: line_go(k == XK_Up || k == XK_KP_Up ? -1 : 1, sh); return 1;
		case XK_Home: case XK_KP_Home: case XK_End: case XK_KP_End: {
			int home = k == XK_Home || k == XK_KP_Home;
			if (ctrl)
				a = home ? (Pos){0, 0} : (Pos){t->n - 1, t->p[t->n - 1].n}, at_end = 0;
			else
				line_ends(caret, &a, &b), a = home ? a : b, at_end = !home;
			int e = at_end;
			words_go(a, sh);
			at_end = e;
			return 1;
		}
		case XK_BackSpace: rub_out(1, ctrl); return 1;
		case XK_Delete: case XK_KP_Delete:
			if (sh)
				copy(1);
			else
				rub_out(0, ctrl);
			return 1;
		case XK_Return: case XK_KP_Enter:
			if (ctrl)
				return 0;
			if (sh) {   /* (a line begun within the paragraph) */
				uint16_t l = pen();
				deck_begin(deck, _("Typing"));
				Text *w = words_own();
				if (marked()) {
					a = first(), b = last();
					caret = text_out(w, a, b);
				}
				para_put(&w->p[caret.p], caret.at, "\n", 1, l), caret.at++, anchor = caret;
				deck_end(deck);
				at_end = 0;
				words_changed();
			} else
				enter();
			return 1;
		case XK_Tab: case XK_ISO_Left_Tab: {
			int back = sh || k == XK_ISO_Left_Tab;
			if (in_text >= 0 && shape_at(in_text)->table)
				return cell_go(back ? -1 : 1);
			if ((deck->pool->set[p->set].list && !caret.at) || (deck->pool->set[p->set].list && marked() && first().p != last().p) || (back && deck->pool->set[p->set].list))
				indent(back ? -1 : 1);
			else if (!back)
				words_type("\t", 1);
			return 1;
		}
		case XK_Insert: case XK_KP_Insert:
			if (sh)
				paste(0);
			else if (ctrl)
				copy(0);
			return 1;
		default: break;
		}
	if (ctrl || n <= 0 || (unsigned char)*s < 32 || *s == 127)
		return 0;
	words_type(s, n);
	return 1;
}

/* ---------- taken and put in ---------- */

char *words_taken(size_t *len)
{
	Pos a = first(), b = last();
	const Text *t = words();
	Buf o = {0};
	buf_add(&o, "", 0);
	for (int i = a.p; i <= b.p; i++) {
		const Para *p = &t->p[i];
		if (i > a.p)
			buf_add(&o, p->table && p->row == t->p[i - 1].row && p->col != t->p[i - 1].col ? "\t" : "\n", 1);
		for (int k = i == a.p ? a.at : 0, e = i == b.p ? b.at : p->n; k < e; k++)
			if (!strncmp(p->t + k, OBJECT, 3))
				k += 2;
			else
				buf_add(&o, p->t + k, 1);
	}
	*len = o.n;
	return o.p;
}

Text words_copy(void)
{
	Pos a = first(), b = last();
	const Text *t = words();
	Text o = {0};
	for (int i = a.p; i <= b.p; i++) {
		Para *p = text_push(&o);
		para_free(p), *p = para_copy(&t->p[i]);
		if (i == b.p)
			para_cut(p, b.at, p->n);
		if (i == a.p)
			para_cut(p, 0, a.at);
		p->table = 0, p->row = p->col = 0;
	}
	return o;
}

void words_put(const Text *from, Doc *pool)
{
	deck_begin(deck, _("Paste"));
	Text *t = words_own();
	if (marked()) {
		Pos a = first(), b = last();
		caret = text_out(t, a, b);
	}
	int fresh = !t->p[caret.p].n && from->n > 1;
	for (int i = 0; i < from->n; i++) {
		const Para *p = &from->p[i];
		if (i)
			caret = text_in(t, caret, "\n", 1, pen());
		if ((i || fresh) && pool == deck->pool) {
			t->p[caret.p].set = p->set;
			if (!t->p[caret.p].n)
				t->p[caret.p].look = p->look;
		}
		for (int r = 0, f = 0; r < p->nrun; f = p->run[r++].end) {
			Look l = pool->look[p->run[r].look];
			if (pool != deck->pool)
				l.link = l.link ? doc_word(deck->pool, pool->word[l.link]) : 0, l.pic = 0;
			for (int x = f; x < p->run[r].end;) {   /* (a line begun within a paragraph stays within it) */
				const char *e = memchr(p->t + x, '\n', (size_t)(p->run[r].end - x));
				int k = e ? (int)(e - p->t) + 1 : p->run[r].end;
				para_put(&t->p[caret.p], caret.at, p->t + x, k - x, doc_look(deck->pool, &l)), caret.at += k - x, x = k;
			}
		}
	}
	anchor = caret, at_end = 0, pen_now = 0xffff, typed_to.p = -1;
	deck_end(deck);
	words_changed();
}
