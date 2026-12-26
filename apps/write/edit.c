/* Typing, moving about, cutting and pasting. */
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "write.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

static uint16_t pen_now = 0xffff;        /* (chosen for what's typed next; 0xffff: as what's before it) */
static Pos typed_to = {-1, 0};           /* (where typing left off: it goes on as one step) */
static double goal = -1;                 /* (the column Up and Down keep to) */

void refresh(void)
{
	state_changed();
	ui_damage(view), ui_damage(ruler), ui_damage(status);
}

void moved(void)
{
	goal = -1;
	ui_caret_restart();
	lay_out(doc);
	in_sight();
	rev_tip();
	refresh();
}

uint16_t pen(void)
{
	if (pen_now != 0xffff)
		return pen_now;
	Pos a = first();
	const Para *p = para_at(a.p);
	int at = chosen() || !a.at ? a.at : on_char(p->t, p->n, a.at, 1);
	uint16_t k = para_look_at(p, at);   /* (an empty paragraph's own: that of the last thing that was in it, a picture or a note's number perhaps) */
	const Look *l = &doc->look[k];
	if (l->pic || l->field || l->drawn || (l->link && (a.at == p->n || para_look_at(p, a.at) != k || !a.at))) {   /* (typed beside a picture, or after a link: not part of it) */
		Look o = *l;
		o.pic = o.field = o.drawn = 0, o.pw = o.ph = 0, o.link = 0;
		if (o.note)   /* (nor raised, as its number is) */
			o.note = 0, o.flags &= (uint16_t)~L_SUP;
		o.rev = 0;
		return doc_look(doc, &o);
	}
	return look_rev(doc, k, 0);   /* (nor is it what they put in, or took out) */
}

const Look *pen_look(void)
{
	const uint16_t k = pen();   /* (first: it may make one, and move them all) */
	return &doc->look[k];
}

void pen_set(uint16_t l) { pen_now = l; }

void go(Pos p, int extend)
{
	caret = p;
	if (!extend)
		anchor = p;
	pen_now = 0xffff, typed_to.p = -1;
	moved();
}

void text_go(int which, int page)
{
	if (which == text)
		return;
	page = page < 0 ? page_now() : page;
	text = which, caret = anchor = (Pos){0, 0}, at_end = 0;
	margin_on(page);
	pen_now = 0xffff, typed_to.p = -1;
	doc->edits++;   /* (how tall it is shows where the body begins) */
	moved();
}

void to_number(int note)
{
	const Text *t = &doc->text[BODY];
	for (int i = 0; i < t->n; i++)
		for (int r = 0; r < t->p[i].nrun; r++) {
			const Look *l = &doc->look[t->p[i].run[r].look];
			if (l->field != FIELD_NOTE || l->note != note)
				continue;
			text_go(BODY, -1);
			go((Pos){i, para_at(i)->run[r].end}, 0);
			return;
		}
}

/* what's chosen out; in cells of a table, each emptied and none taken away */
static void take_out(void)
{
	Pos a = first(), b = last();
	if (cells_chosen()) {
		int r0, c0, r1, c1, id = in_table();
		cell_range(&r0, &c0, &r1, &c1);
		for (int i = cur()->n - 1; i >= 0; i--) {
			const Para *p = para_at(i);
			if (p->table != id || p->row < r0 || p->row > r1 || p->col < c0 || p->col > c1)
				continue;
			int one = i > 0 && para_at(i - 1)->table == id && para_at(i - 1)->row == p->row && para_at(i - 1)->col == p->col;
			if (doc->tracking)
				(void)text_delete(doc, text, (Pos){i, 0}, (Pos){i, p->n});
			else if (one)
				edit_swap(doc, text, i, 1, NULL, 0);
			else if (p->n)
				edit_keep(doc, text, i, 1), para_cut(para_at(i), 0, para_at(i)->n);
		}
		for (int i = 0; i < cur()->n; i++)
			if (para_at(i)->table == id && para_at(i)->row == r0 && para_at(i)->col == c0) {
				caret = anchor = (Pos){i, 0};
				break;
			}
		return;
	}
	caret = anchor = text_delete(doc, text, a, b);
}

void cut_chosen(const char *what)
{
	if (!chosen())
		return;
	uint16_t k = pen();
	edit_begin(doc, what);
	take_out();
	edit_end(doc);
	pen_now = k, at_end = 0, typed_to.p = -1;
	moved();
}

/* a line's beginning that asks for a list: "- ", "* ", "1. ", "a) " */
static int list_asked(const Para *p)
{
	const Set *s = &doc->set[p->set];
	const char *t = p->t;
	if (s->list || doc->style[s->style].outline || caret.at > 4 || caret.at < 1)
		return 0;
	if (caret.at == 1 && (*t == '-' || *t == '*'))
		return list_begin(N_BULLET, 1), 1;
	if (caret.at == 3 && !strncmp(t, "\xe2\x80\xa2", 3))
		return list_begin(N_BULLET, 1), 1;
	int n = 0, v = 0;
	while (n < caret.at && isdigit((unsigned char)t[n]))
		v = v * 10 + t[n++] - '0';
	if (n && n == caret.at - 1 && (t[n] == '.' || t[n] == ')') && v == 1)
		return list_begin(N_DECIMAL, v), 1;
	if (caret.at == 2 && t[0] == 'a' && t[1] == ')')
		return list_begin(N_LOWER, 1), 1;
	return 0;
}

void type_text(const char *s, int n)
{
	if (drawn_chosen()) {   /* (a shape: into it, after what's there) */
		int k = drawn_chosen();
		if (drawn_is_line(k))
			return;
		drawn_enter(k);
		if (text >= TEXTS)
			caret = anchor = (Pos){cur()->n - 1, para_at(cur()->n - 1)->n};
	}
	uint16_t k = pen();
	if (n == 1 && *s == ' ' && !chosen() && text == BODY && list_asked(para_at(caret.p))) {
		moved();
		return;
	}
	int begins = isspace((unsigned char)*s) && caret.at > 0 && !isspace((unsigned char)para_at(caret.p)->t[caret.at - 1]);   /* (each word is a step) */
	if (!pos_cmp(typed_to, caret) && !chosen() && !begins)
		edit_join(doc);
	edit_begin(doc, _("Typing"));
	if (chosen())
		take_out();
	cells_part();
	caret = anchor = text_insert(doc, text, caret, s, n, k);
	edit_end(doc);
	typed_to = caret, at_end = 0, pen_now = 0xffff;
	if (caret.at && para_look_at(para_at(caret.p), caret.at - 1) != k)
		pen_now = k;
	moved();
}

static void enter(void)
{
	if (drawn_chosen()) {
		drawn_enter(drawn_chosen());
		return;
	}
	Para *p = para_at(caret.p);
	Set s = doc->set[p->set];
	uint16_t k = pen();
	if (!chosen() && s.list && !p->n) {   /* (twice in a list: out a level, or out of it) */
		if (s.level)
			indent(-1);
		else
			list_toggle(-1);
		return;
	}
	edit_begin(doc, _("New Paragraph"));
	if (chosen())
		take_out();
	int end = caret.at == para_at(caret.p)->n;
	caret = anchor = text_insert(doc, text, caret, "\n", 1, k);
	if (end && (doc->style[s.style].outline || s.style == ST_TITLE || s.style == ST_SUBTITLE)) {   /* (after a heading: ordinary text) */
		Set n = doc->style[ST_NORMAL].set;
		n.style = ST_NORMAL;
		p = para_at(caret.p);
		p->set = doc_set(doc, &n), p->look = k = doc_look(doc, &doc->style[ST_NORMAL].look);
	}
	edit_end(doc);
	at_end = 0, typed_to.p = -1, pen_now = k;
	moved();
	pen_now = k;
}

/* a line begun within the paragraph */
static void soft_line(void)
{
	uint16_t k = pen();
	edit_begin(doc, _("Typing"));
	if (chosen())
		take_out();
	edit_keep(doc, text, caret.p, 1);
	para_put(para_at(caret.p), caret.at, "\n", 1, look_rev(doc, k, rev_now(doc, 0)));
	caret.at++, anchor = caret, at_end = 0;
	edit_end(doc);
	moved();
}

static int alnum(const char *t, int n, int at)
{
	int l;
	uint32_t c = utf8_get(t + at, n - at, &l);
	return iswalnum((wint_t)c) || c == '_' || c == '\'' || c == 0x2019 || (c >= 0x300 && c < 0x370);
}

Pos word_from(Pos p, int back)
{
	const Para *q = para_at(p.p);
	if (back) {
		if (!p.at)
			return p.p ? (Pos){p.p - 1, para_at(p.p - 1)->n} : p;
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
		return p.p + 1 < cur()->n ? (Pos){p.p + 1, 0} : p;
	int at = p.at, kind = alnum(q->t, q->n, at);
	while (at < q->n && !isspace((unsigned char)q->t[at]) && alnum(q->t, q->n, at) == kind)
		at = on_char(q->t, q->n, at, 0);
	while (at < q->n && isspace((unsigned char)q->t[at]))
		at++;
	return (Pos){p.p, at};
}

void choose_word(Pos p)
{
	const Para *q = para_at(p.p);
	int a = p.at, b = p.at;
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

static int same_cell(int a, int b)
{
	const Para *x = para_at(a), *y = para_at(b);
	return x->table == y->table && (!x->table || (x->row == y->row && x->col == y->col));
}

static void rub_out(int back, int word)
{
	const Para *p = para_at(caret.p);
	if (chosen()) {
		cut_chosen(_("Delete"));
		return;
	}
	int by = past_drawn(p, caret.at, back);   /* (a shape that's only with this paragraph isn't a letter of it) */
	if (by != caret.at)
		caret.at = by, anchor = caret;
	if (back && !caret.at) {
		const Set *s = set_of(caret.p);
		if (s->list) {
			list_toggle(-1);
			return;
		}
		if (s->breaks || s->first || s->left) {
			Set n = *s;
			if (n.breaks)
				n.breaks = 0;
			else
				n.first = n.left = 0;
			edit_begin(doc, _("Indent"));
			edit_keep(doc, text, caret.p, 1);
			para_at(caret.p)->set = doc_set(doc, &n);
			edit_end(doc);
			moved();
			return;
		}
		if (!caret.p)
			return;
		if (!same_cell(caret.p, caret.p - 1)) {   /* (after a table, on an empty line: the line goes) */
			if (!p->table && !p->n && caret.p + 1 < cur()->n && !para_at(caret.p + 1)->table) {
				edit_begin(doc, _("Delete"));
				edit_swap(doc, text, caret.p, 1, NULL, 0);
				edit_end(doc);
				go((Pos){caret.p - 1, para_at(caret.p - 1)->n}, 0);
			} else
				go((Pos){caret.p - 1, para_at(caret.p - 1)->n}, 0);
			return;
		}
	}
	Pos to = word ? word_from(caret, back) : back ? caret.at ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 1)} : (Pos){caret.p - 1, para_at(caret.p - 1)->n}
	       : caret.at < p->n ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 0)} : (Pos){caret.p + 1, 0};
	if (to.p >= cur()->n || !pos_cmp(to, caret) || !same_cell(to.p, caret.p))
		return;
	uint16_t k = pen();
	static Pos was;
	static int which;
	if (!pos_cmp(was, caret) && which == back + 1)   /* (one after another: undone together) */
		edit_join(doc);
	edit_begin(doc, _("Delete"));
	const Pos past = text_delete(doc, text, back ? to : caret, back ? caret : to);
	caret = anchor = back ? to : past;
	edit_end(doc);
	was = caret, which = back + 1;
	at_end = 0, typed_to.p = -1;
	if (!para_at(caret.p)->n || !caret.at)
		pen_now = k;
	moved();
}

int typed(Widget *w, KeySym k, const char *s, int n, unsigned st)
{
	(void)w;
	int ctrl = (st & ControlMask) != 0, sh = (st & ShiftMask) != 0, pad = k >= XK_KP_Space && k <= XK_KP_9 && n > 0 && (unsigned char)*s >= 32;
	const Para *p = para_at(caret.p);
	Pos a, b;
	double g = goal;
	if (st & Mod1Mask)
		return 0;
	if (!pad)
		switch (k) {
		case XK_Left: case XK_KP_Left: case XK_Right: case XK_KP_Right: {
			int back = (k == XK_Left || k == XK_KP_Left) != (set_of(caret.p)->rtl != 0);
			if (chosen() && !sh && !ctrl)
				a = back ? first() : last();
			else if (ctrl)
				a = word_from(caret, back);
			else if (back)
				a = caret.at ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 1)} : caret.p ? (Pos){caret.p - 1, para_at(caret.p - 1)->n} : caret;
			else
				a = caret.at < p->n ? (Pos){caret.p, on_char(p->t, p->n, caret.at, 0)} : caret.p + 1 < cur()->n ? (Pos){caret.p + 1, 0} : caret;
			at_end = 0;
			if (!sh && !ctrl && !chosen()) {
				int k = a.p == caret.p && a.at != caret.at ? doc->look[para_look_at(para_at(a.p), back ? a.at : caret.at)].drawn : 0;
				if (k && cells_of(doc, k)) {   /* (into a table that's there) */
					cells_enter(k, back ? -1 : 1, -1);
					return 1;
				}
				if (!pos_cmp(a, caret) && cells_leave(back ? -1 : 2))   /* (and out of the one we're in) */
					return 1;
				a.at = past_drawn(para_at(a.p), a.at, back);
			}
			go(a, sh);
			return 1;
		}
		case XK_Up: case XK_KP_Up: case XK_Down: case XK_KP_Down: {
			int by = k == XK_Up || k == XK_KP_Up ? -1 : 1;
			if (ctrl) {
				at_end = 0;
				go(by < 0 ? (Pos){caret.at || !caret.p ? caret.p : caret.p - 1, 0} : caret.p + 1 < cur()->n ? (Pos){caret.p + 1, 0} : (Pos){caret.p, p->n}, sh);
				return 1;
			}
			a = line_step(by, &g);
			if (!sh && line_out && cells_leave(by))   /* (out of a table in a cell) */
				a = line_step(by, &g);
			int k = sh || a.p == caret.p ? 0 : para_cells(doc, para_at(a.p));
			k ? cells_enter(k, by, g) : go(a, sh);
			goal = g;
			return 1;
		}
		case XK_Home: case XK_KP_Home: case XK_End: case XK_KP_End: {
			int home = k == XK_Home || k == XK_KP_Home;
			if (ctrl)
				a = home ? (Pos){0, 0} : (Pos){cur()->n - 1, para_at(cur()->n - 1)->n}, at_end = 0;
			else {
				line_ends(caret, &a, &b);
				a = home ? a : b, at_end = !home;
			}
			go(a, sh);
			return 1;
		}
		case XK_Prior: case XK_KP_Prior: case XK_Next: case XK_KP_Next: {
			Pos was = anchor;
			if (ctrl)
				return 0;
			view_page(k == XK_Prior || k == XK_KP_Prior ? -1 : 1);
			a = caret, anchor = was;
			go(a, sh);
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
				insert_break();
			else if (sh)
				soft_line();
			else
				enter();
			return 1;
		case XK_Tab: case XK_ISO_Left_Tab: {
			int back = sh || k == XK_ISO_Left_Tab;
			if (p->table && !ctrl) {
				(void)cell_step(back ? -1 : 1);
				return 1;
			}
			if ((set_of(caret.p)->list && !caret.at) || (chosen() && first().p != last().p))
				indent(back ? -1 : 1);
			else if (!back)
				type_text("\t", 1);
			return 1;
		}
		case XK_Insert: case XK_KP_Insert:
			if (sh)
				paste(0);
			else if (ctrl)
				copy(0);
			return 1;
		case XK_Escape:
			if (painter_on())
				painter(-1);
			else if (chosen())
				go(caret, 0);
			else if (note_with(doc, text))
				to_number(note_with(doc, text));
			else if (cells_now())
				(void)cells_leave(2);
			else if (text >= TEXTS)
				drawn_choose(drawn_with(doc, text));
			else if (text != BODY)
				text_go(BODY, -1);
			return 1;
		default: break;
		}
	if (ctrl && (k == XK_space || k == XK_minus)) {
		if (k == XK_space && !sh)
			change_look((Change){.what = CH_PLAIN}, _("Plain Text"));
		else
			type_text(k == XK_space ? "\xc2\xa0" : "\xe2\x80\x91", k == XK_space ? 2 : 3);
		return 1;
	}
	if (ctrl || n <= 0 || (unsigned char)*s < 32 || *s == 127)
		return 0;
	type_text(s, n);
	return 1;
}

/* ---------- the clipboard ---------- */

static char *mine;                       /* (what we put there: while it's still that, the copy is a better one) */
static Doc *kept;

char *chosen_text(size_t *len)
{
	Pos a = first(), b = last();
	Buf o = {0};
	buf_add(&o, "", 0);
	const Range g = range_now();
	int cells = g.cells, was = -1;
	for (int i = a.p; i <= b.p; i++) {
		const Para *p = para_at(i);
		if (!in_range(&g, p))
			continue;
		if (was >= 0 && !(rev_gone(doc, para_at(was)->rev) && was == i - 1)) {
			const Para *q = para_at(was);
			buf_add(&o, q->table && p->table == q->table && p->row == q->row && p->col != q->col ? "\t" : "\n", 1);
		}
		int f = !cells && i == a.p ? a.at : 0, e = !cells && i == b.p ? b.at : p->n;
		for (int k = f; k < e; k++)
			if (rev_gone(doc, doc->look[para_look_at(p, k)].rev))
				;
			else if (!strncmp(p->t + k, OBJECT, 3)) {
				int t = doc->look[para_look_at(p, k)].drawn;
				if (cells_of(doc, t))   /* (a table in a cell: its text) */
					plain_out(doc, &doc->text[doc->drawn[t - 1]->text], &o);
				k += 2;
			} else
				buf_add(&o, p->t + k, 1);
		was = i;
	}
	*len = o.n;
	return o.p;
}

/* a table that only some of was chosen: each cell that isn't there, an empty one */
static void cells_filled(Doc *n)
{
	Text *b = &n->text[BODY], was = *b;
	const Para blank = {.look = doc_look(n, &n->style[ST_NORMAL].look), .set = doc_set(n, &n->style[ST_NORMAL].set)};
	*b = (Text){0};
	for (int i = 0; i < was.n;) {
		const int id = was.p[i].table;
		const Table *t = id ? n->table[id - 1] : NULL;
		for (int c = 0; t && c < t->rows * t->cols; c++) {
			const int from = i;
			for (; i < was.n && was.p[i].table == id && was.p[i].row * t->cols + was.p[i].col == c; i++) {
				Para *to = text_push(b);
				para_free(to), *to = was.p[i];
			}
			if (i == from && !t->cell[c].gone) {
				Para *to = text_push(b);
				para_free(to), *to = para_copy(&blank), to->table = id, to->row = c / t->cols, to->col = c % t->cols;
			}
		}
		if (!t) {
			Para *to = text_push(b);
			para_free(to), *to = was.p[i++];
		}
	}
	free(was.p);
}

/* what's chosen as a document of its own: with the same styles, looks and pictures, so nothing's lost between two places in one */
static Doc *chosen_doc(void)
{
	Pos a = first(), b = last();
	Doc *n = doc_new();
	int cells = cells_chosen(), r0, c0, r1, c1, map = 0, last_table = 0;
	text_clear(&n->text[BODY]);
	n->style = realloc(n->style, (size_t)doc->nstyle * sizeof *n->style);
	if (!n->style)
		abort();
	memcpy(n->style, doc->style, (size_t)doc->nstyle * sizeof *n->style), n->nstyle = doc->nstyle;
	for (int i = 0; i < doc->nlist; i++)
		(void)doc_list(n, &doc->list[i]);
	n->page = doc->page, n->adds = doc->adds;
	if (cells)
		cell_range(&r0, &c0, &r1, &c1);
	for (int i = a.p; i <= b.p; i++) {
		const Para *p = para_at(i);
		if (cells && (p->row < r0 || p->row > r1 || p->col < c0 || p->col > c1))
			continue;
		Para q = para_copy(p);
		if (!cells && i == b.p)
			para_cut(&q, b.at, q.n);
		if (!cells && i == a.p)
			para_cut(&q, 0, a.at);
		for (int r = 0; r < q.nrun; r++)
			q.run[r].look = look_brought(n, doc, q.run[r].look);
		const uint16_t plain = look_rev(doc, q.look, 0);   /* (which may move them all) */
		q.look = doc_look(n, &doc->look[plain]), q.set = doc_set(n, &doc->set[q.set]), q.rev = i < b.p ? rev_brought(n, doc, q.rev) : 0;
		/* a table: all of it, or the cells chosen as one; a part of one cell is only text */
		if (q.table && (cells || para_at(a.p)->table != q.table || para_at(b.p)->table != q.table)) {
			if (last_table != q.table) {
				const Table *o = doc->table[q.table - 1];
				last_table = q.table;
				if (cells) {
					Table *c = table_new(r1 - r0 + 1, c1 - c0 + 1, 0);
					for (int k = 0; k < c->cols; k++)
						c->width[k] = o->width[c0 + k];
					for (int k = 0; k < c->rows * c->cols; k++) {
						c->cell[k] = *cell_of(o, r0 + k / c->cols, c0 + k % c->cols);
						if (k / c->cols + c->cell[k].down > c->rows)
							c->cell[k].down = (uint8_t)(c->rows - k / c->cols);
					}
					c->line = o->line, c->color = o->color, c->pad = o->pad;
					map = doc_table(n, c), table_free(c);
				} else
					map = doc_table(n, o);
			}
			q.table = map;
			if (cells)
				q.row -= r0, q.col -= c0;
		} else
			q.table = 0, q.row = q.col = 0;
		Para *to = text_push(&n->text[BODY]);   /* (found anew: a shape's text may have moved them) */
		para_free(to), *to = q;
	}
	cells_filled(n), rev_all(n, 1), doc_forget(n);   /* (elsewhere it's as it would be: none of what was taken out goes along) */
	(void)cells_out(n, 0);
	return n;
}

void copy(int cut)
{
	size_t n, rn;
	if (!chosen())
		return;
	char *s = chosen_text(&n);
	doc_free(kept), free(mine);
	kept = chosen_doc(), mine = s;
	char *r = rtf_make(kept, 0, kept->text[BODY].n, &rn);
	clip_set_rich(s, r, rn);
	free(r);
	if (cut)
		cut_chosen(_("Cut"));
	refresh();
}

static void recorded(Para *p, uint16_t rev)   /* (all that's in it: put in) */
{
	for (int r = 0; r < p->nrun && rev; r++)
		p->run[r].look = look_rev(doc, p->run[r].look, rev);
}

/* another document's text in, where the caret is: its looks and pictures brought with it */
void insert_doc(Doc *from)
{
	const Text *t = &from->text[BODY];
	int n = t->n;
	const Para *here;
	if (n > 1 && !t->p[n - 1].n && !t->p[n - 1].table && t->p[n - 2].table)   /* (the line a file needs after a table) */
		n--;
	edit_begin(doc, _("Paste"));
	if (chosen())
		take_out();
	int in = para_at(caret.p)->table, table = 0, map = 0, mark = 0;
	uint16_t k = pen();
	Para *add = calloc((size_t)n + 2, sizeof *add);
	if (!add)
		abort();
	int all = 0;
	const uint16_t rev = rev_now(doc, 0), ends = para_at(caret.p)->rev;
	for (int i = 0; i < n; i++) {
		if (in && t->p[i].table) {   /* (a table in a table: in the cell we're in) */
			const int inner = doc_text(doc), own = doc_text(doc);
			for (table = t->p[i].table, map = doc_table(doc, from->table[table - 1]); i < n && t->p[i].table == table; i++) {
				Para q = para_copy(&t->p[i]), of = q;
				para_unnoted(from, &of, 1), q = para_brought(doc, from, &of), para_free(&of), q.table = map;
				Para *to = text_push(&doc->text[inner]);
				para_free(to), *to = q;
			}
			cells_put(doc, own, inner, 0, 0), i--, table = 0;
			add[all] = doc->text[own].p[0], add[all].table = in, doc->text[own].n = 0;
			recorded(&add[all++], rev);
			continue;
		}
		Para q = para_copy(&t->p[i]), of;
		para_unnoted(from, &q, text != BODY);
		of = q, q = para_brought(doc, from, &of), para_free(&of);
		if (q.table) {
			if (q.table != table)
				table = q.table, map = doc_table(doc, from->table[table - 1]);
			q.table = map;
		} else
			q.row = q.col = 0;
		recorded(&q, rev), add[all++] = q;
	}
	n = all, here = para_at(caret.p);
	int join0 = !add[0].table, join1 = !add[n - 1].table && n > 1;
	/* the paragraph it goes into is cut in two round it: its first half takes the first one's text, its second goes after the last's */
	Para a = para_copy(here), b = para_copy(here);
	para_cut(&a, caret.at, a.n), para_cut(&b, 0, caret.at);
	Set second = doc->set[b.set];
	second.breaks = 0, b.set = doc_set(doc, &second);
	int m = 0;
	Para *put = calloc((size_t)n + 3, sizeof *put);
	if (!put)
		abort();
	if (join0) {
		int whole = n > 1 && !a.n;   /* (into an empty one: it's set as what comes is) */
		uint16_t set = a.set;
		for (int r = 0, f = 0; r < add[0].nrun; f = add[0].run[r++].end)
			para_add(&a, add[0].t + f, add[0].run[r].end - f, add[0].run[r].look);
		a.set = whole ? add[0].set : set;
		para_free(&add[0]);
		put[m++] = a;
	} else if (a.n || (!para_cells(doc, &add[0]) && (caret.p == 0 || in)))
		put[m++] = a;
	else
		para_free(&a);
	for (int i = join0; i < n - join1; i++)
		add[i].table = add[i].table ? add[i].table : in, add[i].row = add[i].table == in && in ? here->row : add[i].row, add[i].col = add[i].table == in && in ? here->col : add[i].col, put[m++] = add[i];
	Pos to;
	if (n == 1 && join0) {
		to = (Pos){caret.p, put[0].n};
		for (int r = 0, f = 0; r < b.nrun; f = b.run[r++].end)
			para_add(&put[0], b.t + f, b.run[r].end - f, b.run[r].look);
		para_free(&b);
	} else {
		mark = 0;
		if (join1) {
			Para z = add[n - 1];
			z.table = b.table, z.row = b.row, z.col = b.col;
			mark = z.n;
			if (b.n) {
				for (int r = 0, f = 0; r < b.nrun; f = b.run[r++].end)
					para_add(&z, b.t + f, b.run[r].end - f, b.run[r].look);
				z.set = b.set;
			}
			para_free(&b);
			put[m++] = z;
		} else
			put[m++] = b;
		to = (Pos){caret.p + m - 1, mark};
	}
	for (int i = 0; i < m; i++)   /* (the last's end is the one there was) */
		put[i].rev = i == m - 1 ? ends : put[i].table == in ? rev : 0;
	edit_swap(doc, text, caret.p, 1, put, m);
	edit_end(doc);
	free(put), free(add);
	caret = anchor = to, at_end = 0, typed_to.p = -1, pen_now = 0xffff;
	if (!para_at(caret.p)->n)
		pen_now = k;
	moved();
}

static int plainly;
static void as_text(const char *s, size_t n)
{
	Buf o = {0};
	if (!s || !n)
		return;
	for (size_t i = 0; i < n; i++)   /* (one kind of line end; what isn't text left out) */
		if (s[i] == '\r')
			buf_add(&o, s[i + 1] == '\n' && i + 1 < n ? "" : "\n", s[i + 1] == '\n' && i + 1 < n ? 0 : 1);
		else if ((unsigned char)s[i] >= 32 || s[i] == '\n' || s[i] == '\t')
			buf_add(&o, s + i, 1);
	uint16_t k = pen();
	edit_begin(doc, _("Paste"));
	if (chosen())
		take_out();
	if (o.n)
		caret = anchor = text_insert(doc, text, caret, o.p, (int)o.n, k);
	edit_end(doc);
	free(o.p);
	at_end = 0, typed_to.p = -1;
	moved();
}

static void got_png(const char *d, size_t n)
{
	if (d && n)
		insert_picture(d, n);
}

static void got_rtf(const char *d, size_t n)
{
	if (!d || n < 6 || memcmp(d, "{\\rtf", 5)) {
		if (clip_paste_text(as_text) != 0)
			(void)clip_paste_png(got_png);
		return;
	}
	Doc *f = doc_new();
	if (rtf_load(f, d, n) == 0)
		insert_doc(f);
	doc_free(f);
}

static void got_text(const char *s, size_t n)
{
	if (!plainly && mine && kept && s && n == strlen(mine) && !memcmp(s, mine, n))
		insert_doc(kept);
	else if (!s || !n) {
		if (!plainly)
			(void)clip_paste_png(got_png);
	} else if (plainly || clip_paste_rtf(got_rtf) != 0)
		as_text(s, n);
}

void paste(int plain)
{
	plainly = plain;
	if (clip_paste_text(got_text) != 0 && !plain)
		(void)clip_paste_png(got_png);
}

void undo(int redo, int times)
{
	int t = text, some = 0, page = page_now();
	Pos at = caret;
	while (times-- > 0 && doc_undo(doc, redo, &t, &at))
		some = 1;
	if (!some)
		return;
	lay_out(doc);
	if (t >= TEXTS && !lay_put(doc, t) && page_of_note(t) < 0)   /* (its shape, or its number, isn't there any more) */
		t = BODY, at = (Pos){0, 0};
	if (is_margin(t) && margin_first(t) < 0)   /* (nor is there a page with that header) */
		t = BODY, at = (Pos){0, 0};
	text_go(t, page);
	at.p = at.p >= cur()->n ? cur()->n - 1 : at.p;
	const Para *p = para_at(at.p);
	at.at = at.p == caret.p && caret.at <= p->n ? caret.at : p->n;
	while (at.at > 0 && at.at < p->n && ((unsigned char)p->t[at.at] & 0xc0) == 0x80)
		at.at--;
	at_end = 0;
	go(at, 0);
}

void edit_closed(void)
{
	pen_now = 0xffff, typed_to.p = -1, goal = -1;
}
