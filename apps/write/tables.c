/* Tables: put in, their rows, columns and cells. Each change makes another table in the old one's place, and its paragraphs
 * again from the old one's cells. */
#include "../../common/i18n.h"
#include "write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int in_table(void) { return para_at(caret.p)->table; }
int at_table(void) { return para_at(caret.p)->table || para_at(anchor.p)->table; }

/* ---- a table in a cell ---- */

int table_fits(void)
{
	const Para *a = para_at(anchor.p), *b = para_at(caret.p);
	int deep = 0;
	for (int t = text; t >= TEXTS && drawn_with(doc, t) && doc->drawn[drawn_with(doc, t) - 1]->cells && lay_put(doc, t); t = lay_put(doc, t)->text)
		deep++;
	return (!a->table && !b->table) || (a->table == b->table && a->row == b->row && a->col == b->col && deep < 5);
}

void cells_enter(int drawn, int by, double x)
{
	const Put *q = drawn_put(drawn);
	if (!q)
		return;
	text_go(doc->drawn[drawn - 1]->text, q->page);
	int i = by < 0 ? cur()->n - 1 : 0, best = i, r = para_at(i)->row;
	double near = 1e18;
	lay_out(doc);
	const Places *o = lay_at(doc, text, q->page < 0 ? 0 : q->page);
	for (int k = i; x >= 0 && k >= 0 && k < cur()->n && para_at(k)->row == r; k += by) {
		double a = o->spot[o->first[k]].x, z = a + lay_width(doc, text, k), d = x < a ? a - x : x > z ? x - z : 0;
		if (d < near)
			near = d, best = k;
	}
	go((Pos){best, by < 0 ? para_at(best)->n : 0}, 0);
}

int cells_leave(int by)
{
	lay_out(doc);
	const Put *q = cells_now() ? lay_put(doc, text) : NULL;
	if (!q)
		return 0;
	const Put p = *q;
	text_go(p.text, p.page);
	int next = by == 2 && p.at + 3 == para_at(p.p)->n && p.p + 1 < cur()->n && para_at(p.p + 1)->table == para_at(p.p)->table && para_at(p.p + 1)->row == para_at(p.p)->row && para_at(p.p + 1)->col == para_at(p.p)->col;
	go(next ? (Pos){p.p + 1, 0} : (Pos){p.p, p.at + (by < 0 ? 0 : 3)}, 0);
	return 1;
}

void cells_part(void)
{
	if (!para_cells(doc, para_at(caret.p)))
		return;
	int before = !caret.at;
	caret = text_insert(doc, text, caret, "\n", 1, para_at(caret.p)->look);
	if (before)
		caret = (Pos){caret.p - 1, 0};
	anchor = caret, at_end = 0;
}

static void table_within(int rows, int cols)
{
	int32_t w = (int32_t)(lay_width(doc, text, caret.p) * 20);
	Set s = doc->style[ST_NORMAL].set;
	Para p = {.look = doc_look(doc, &doc->style[ST_NORMAL].look)}, put[2];
	s.before = s.after = 40, s.line = 240, s.spacing = SP_TIMES, p.set = doc_set(doc, &s);
	edit_begin(doc, _("Insert Table"));
	if (chosen())
		caret = anchor = text_delete(doc, text, first(), last());
	if (para_at(caret.p)->n && caret.at && caret.at < para_at(caret.p)->n)
		caret = text_insert(doc, text, caret, "\n", 1, para_at(caret.p)->look);
	const int inner = doc_text(doc), at = caret.p;
	Table *t = table_new(rows, cols, w < 240 * cols ? 240 * cols : w);
	p.table = doc_table(doc, t), table_free(t);
	for (int i = 0; i < rows * cols; i++) {
		p.row = i / cols, p.col = i % cols;
		Para *n = text_push(&doc->text[inner]);
		para_free(n), *n = para_copy(&p);
	}
	const Para *here = para_at(at);
	const int own = doc_text(doc), after = here->n && caret.at, empty = !here->n;   /* (where it's put together) */
	cells_put(doc, own, inner, here->row, here->col);
	put[0] = doc->text[own].p[0], doc->text[own].n = 0, put[0].table = here->table, put[1] = para_copy(here);
	const int k = para_cells(doc, &put[0]);
	para_cut(&put[1], 0, put[1].n);
	if (empty)   /* (its line, and one after it) */
		edit_swap(doc, text, at, 1, put, 2);
	else if (after)
		edit_swap(doc, text, at + 1, 0, put, 2);
	else
		edit_swap(doc, text, at, 0, put, 1), para_free(&put[1]);
	edit_end(doc);
	edit_closed(), cells_enter(k, 1, -1);
}

int cells_chosen(void)
{
	const Para *a = para_at(anchor.p), *b = para_at(caret.p);
	return a->table && a->table == b->table && (a->row != b->row || a->col != b->col);
}

void cell_range(int *r0, int *c0, int *r1, int *c1)
{
	const Para *a = para_at(anchor.p), *b = para_at(caret.p);
	if (!cells_chosen())
		a = b;
	const Table *t = doc->table[b->table - 1];
	*r0 = a->row < b->row ? a->row : b->row, *r1 = a->row < b->row ? b->row : a->row;
	*c0 = a->col < b->col ? a->col : b->col, *c1 = a->col < b->col ? b->col : a->col;
	for (int more = 1; more;) {   /* (cells joined that are partly in it: all of them) */
		more = 0;
		for (int r = 0; r < t->rows; r++)
			for (int c = 0; c < t->cols; c++) {
				const CellLook *k = cell_of(t, r, c);
				int r9 = r + k->down - 1, c9 = c + k->across - 1;
				if (k->gone || r > *r1 || r9 < *r0 || c > *c1 || c9 < *c0)
					continue;
				if (r < *r0) *r0 = r, more = 1;
				if (c < *c0) *c0 = c, more = 1;
				if (r9 > *r1 && r9 < t->rows) *r1 = r9, more = 1;
				if (c9 > *c1 && c9 < t->cols) *c1 = c9, more = 1;
			}
	}
}

Range range_now(void)
{
	Range r = {.a = first(), .b = last(), .cells = cells_chosen()};
	if (r.cells)
		cell_range(&r.r0, &r.c0, &r.r1, &r.c1);
	return r;
}
int in_range(const Range *r, const Para *p) { return !r->cells || (p->row >= r->r0 && p->row <= r->r1 && p->col >= r->c0 && p->col <= r->c1); }

static void span_of(int id, int *from, int *to)   /* (its paragraphs) */
{
	const Text *b = cur();
	int i = caret.p;
	if (b->p[i].table != id)
		for (i = 0; i < b->n && b->p[i].table != id; i++)
			;
	while (i > 0 && b->p[i - 1].table == id)
		i--;
	*from = i;
	while (i < b->n && b->p[i].table == id)
		i++;
	*to = i;
}

/* which of its cells are covered, from those that cover: put right, whatever was done to them */
static void covers(Table *t)
{
	uint8_t *by = calloc((size_t)(t->rows * t->cols), 1);
	if (!by)
		abort();
	for (int r = 0; r < t->rows; r++)
		for (int c = 0; c < t->cols; c++) {
			CellLook *k = cell_of(t, r, c);
			if (by[r * t->cols + c])
				continue;
			if (k->gone)
				k->gone = 0, k->across = k->down = 1;
			if (c + k->across > t->cols)
				k->across = (uint8_t)(t->cols - c);
			if (r + k->down > t->rows)
				k->down = (uint8_t)(t->rows - r);
			for (int q = 1; q < k->across; q++)   /* (no further than the next one that's another's) */
				if (by[r * t->cols + c + q])
					k->across = (uint8_t)q;
			for (int a = 0; a < k->down; a++)
				for (int q = 0; q < k->across; q++) {
					by[(r + a) * t->cols + c + q] = 1;
					if (a || q) {
						CellLook *o = cell_of(t, r + a, c + q);
						o->gone = q ? 1 : 2, o->across = q ? 1 : k->across, o->down = 1, o->fill = k->fill;
					}
				}
		}
	free(by);
}

/* the table n in id's place: each of its cells has what's in src's of the old one (-1: nothing) */
static void rebuild(int id, Table *n, const int *src, int all_r0, int all_c0, int all_r1, int all_c1)   /* (all_: those cells' text all into the first of them) */
{
	int from, to, m = 0;
	const Table *o = doc->table[id - 1];
	Text *b = cur();
	int row = 0, col = 0, deep = 0, cells = o->rows * o->cols;
	covers(n);
	span_of(id, &from, &to);
	Para *put = calloc((size_t)(to - from + n->rows * n->cols + 1), sizeof *put);
	int *at = malloc((size_t)(cells + 1) * sizeof *at);   /* (where each of its cells begins, in order) */
	if (!put || !at)
		abort();
	for (int k = 0, i = from; k <= cells; k++) {
		while (i < to && b->p[i].row * o->cols + b->p[i].col < k)
			i++;
		at[k] = i;
	}
	for (int r = 0; r < n->rows; r++)
		for (int c = 0; c < n->cols; c++) {
			if (cell_of(n, r, c)->gone)
				continue;
			int s = src[r * n->cols + c], had = 0, joins = s >= 0 && all_r1 >= all_r0 && s == all_r0 * o->cols + all_c0;
			for (int y = joins ? all_r0 : 0; s >= 0 && y <= (joins ? all_r1 : 0); y++)
				for (int k = joins ? y * o->cols + all_c0 : s, z = joins ? y * o->cols + all_c1 : s; k <= z; k++)
					for (int i = at[k]; i < at[k + 1]; i++) {
						const Para *p = &b->p[i];
						if (joins && !p->n && had)
							continue;
						if (i == caret.p)
							row = r, col = c, deep = had;
						put[m] = para_copy(p), put[m].row = r, put[m].col = c, m++, had++;
					}
			if (!had) {   /* (as the nearest over it or before it is) */
				const Para *like = &b->p[from];
				int y = r < o->rows ? r : o->rows - 1, x = c < o->cols ? c : o->cols - 1;
				for (int k = y * o->cols + x, i = at[k]; k >= 0; k--, i = k < 0 ? i : at[k])
					if (k % o->cols <= x && i < at[k + 1]) {
						like = &b->p[i];
						break;
					}
				Para p = {.look = like->look, .set = like->set, .table = id, .row = r, .col = c};
				if (doc->set[p.set].list || doc->set[p.set].breaks) {
					Set k = doc->set[p.set];
					k.list = 0, k.left = k.first = 0, k.breaks = 0;
					p.set = doc_set(doc, &k);
				}
				put[m++] = para_copy(&p);
			}
		}
	edit_table(doc, id, n);
	edit_swap(doc, text, from, to - from, put, m);
	free(put), free(at);
	caret = anchor = (Pos){from, 0}, at_end = 0;
	for (int i = from; i < from + m; i++)
		if (b->p[i].row == row && b->p[i].col == col) {
			caret = anchor = (Pos){i + (i + deep < from + m && b->p[i + deep].row == row && b->p[i + deep].col == col ? deep : 0), 0};
			break;
		}
	edit_closed();
}

void table_insert(int rows, int cols)
{
	if (at_table()) {
		if (table_fits())
			table_within(rows, cols);
		return;
	}
	Table *t = table_new(rows, cols, (int)((doc->page.w - doc->page.left - doc->page.right) * 20));
	int id, at = caret.p, m = 0;
	Set s = doc->style[ST_NORMAL].set;
	uint16_t k = doc_look(doc, &doc->style[ST_NORMAL].look);
	s.before = s.after = 40, s.line = 240, s.spacing = SP_TIMES;
	uint16_t set = doc_set(doc, &s);
	edit_begin(doc, _("Insert Table"));
	if (chosen())
		caret = anchor = text_delete(doc, text, first(), last());
	at = caret.p;
	if (para_at(at)->n && caret.at && caret.at < para_at(at)->n)   /* (in the middle of a paragraph: between its halves) */
		caret = text_insert(doc, text, caret, "\n", 1, para_at(at)->look), at = caret.p;
	else if (para_at(at)->n && caret.at)
		at++;
	id = doc_table(doc, t);
	table_free(t);
	Para *put = calloc((size_t)(rows * cols) + 1, sizeof *put);
	if (!put)
		abort();
	for (int i = 0; i < rows * cols; i++) {
		Para p = {.look = k, .set = set, .table = id, .row = i / cols, .col = i % cols};
		put[m++] = para_copy(&p);
	}
	if (at >= cur()->n) {   /* (a line after it, always) */
		Para p = {.look = k, .set = doc_set(doc, &doc->style[ST_NORMAL].set)};
		put[m++] = para_copy(&p);
	}
	edit_swap(doc, text, at, 0, put, m);
	edit_end(doc);
	free(put);
	go((Pos){at, 0}, 0);
}

/* rows or columns put in or taken out: the new table's cells, and where each comes from */
static void change(int rows, int at, int n, int out, const char *what)
{
	int id = in_table();
	const Table *o = doc->table[id - 1];
	int R = o->rows + (rows ? out ? -n : n : 0), C = o->cols + (rows ? 0 : out ? -n : n);
	if (R < 1 || C < 1) {
		table_delete();
		return;
	}
	if (C > 63 || R > 32000)
		return;
	Table *t = table_new(R, C, 0);
	int *src = malloc((size_t)(R * C) * sizeof *src);
	if (!src)
		abort();
	CellLook *cell = t->cell;
	int32_t *w = t->width, *h = t->height;
	*t = *o, t->cell = cell, t->width = w, t->height = h, t->rows = R, t->cols = C;
	int near = rows ? at < o->rows ? at : o->rows - 1 : at < o->cols ? at : o->cols - 1;
	for (int c = 0; c < C; c++)
		w[c] = o->width[rows ? c : out ? c < at ? c : c + n : c < at ? c : c < at + n ? near : c - n];
	if (!rows && !out) {   /* (no wider than it was) */
		long sum = 0, was = 0;
		for (int c = 0; c < o->cols; c++)
			was += o->width[c];
		for (int c = 0; c < C; c++)
			sum += w[c];
		for (int c = 0; c < C; c++)
			w[c] = (int32_t)(w[c] * was / sum);
	}
	for (int r = 0; r < R; r++) {
		int r0 = rows ? out ? r < at ? r : r + n : r < at ? r : r < at + n ? -1 : r - n : r;
		h[r] = o->height[r0 < 0 ? near : r0];
		for (int c = 0; c < C; c++) {
			int c0 = rows ? c : out ? c < at ? c : c + n : c < at ? c : c < at + n ? -1 : c - n;
			CellLook *k = cell_of(t, r, c);
			if (r0 >= 0 && c0 >= 0) {
				*k = *cell_of(o, r0, c0), src[r * C + c] = r0 * o->cols + c0;
				if (!k->gone && (rows ? r0 < at && r0 + k->down > at : c0 < at && c0 + k->across > at)) {   /* (joined across the change) */
					uint8_t *d = rows ? &k->down : &k->across;
					int in = (rows ? r0 : c0) + *d - at;   /* (how much of it is past there) */
					*d = (uint8_t)(out ? *d - (in < n ? in : n) : *d + n > 255 ? 255 : *d + n);
				}
			} else {
				const CellLook *like = cell_of(o, r0 < 0 ? near : r0, c0 < 0 ? near : c0);
				*k = (CellLook){1, 1, 0, like->valign, r0 < 0 && near == 0 && o->rows > 1 ? cell_of(o, 1, c0 < 0 ? near : c0)->fill : like->fill}, src[r * C + c] = -1;
			}
		}
	}
	edit_begin(doc, what);
	rebuild(id, t, src, 0, 0, -1, -1);
	edit_end(doc);
	free(src);
	moved();
}

void table_rows(int how)
{
	int r0, c0, r1, c1;
	if (!in_table())
		return;
	cell_range(&r0, &c0, &r1, &c1);
	change(1, how > 0 ? r1 + 1 : r0, r1 - r0 + 1, !how, how ? _("Insert Rows") : _("Delete Rows"));
}

void table_cols(int how)
{
	int r0, c0, r1, c1;
	if (!in_table())
		return;
	cell_range(&r0, &c0, &r1, &c1);
	change(0, how > 0 ? c1 + 1 : c0, c1 - c0 + 1, !how, how ? _("Insert Columns") : _("Delete Columns"));
}

void table_delete(void)
{
	int id = in_table(), from, to;
	if (!id)
		return;
	edit_begin(doc, _("Delete Table"));
	if (cells_now()) {   /* (one in a cell: out of it, and its line with it when there's another) */
		(void)cells_leave(-1);
		int i = caret.p, more = 0;
		const Para *p = para_at(i);
		for (int k = i - 1; k <= i + 1; k += 2)
			more |= k >= 0 && k < cur()->n && para_at(k)->table == p->table && para_at(k)->row == p->row && para_at(k)->col == p->col;
		if (p->n == 3 && more)
			edit_swap(doc, text, i, 1, NULL, 0);
		else
			edit_keep(doc, text, i, 1), para_cut(para_at(i), caret.at, caret.at + 3);
		edit_end(doc);
		at_end = 0, edit_closed();
		go((Pos){i < cur()->n ? i : cur()->n - 1, 0}, 0);
		return;
	}
	span_of(id, &from, &to);
	if (to >= cur()->n && from == 0) {
		Para p = {.look = doc_look(doc, &doc->style[ST_NORMAL].look), .set = doc_set(doc, &doc->style[ST_NORMAL].set)}, q = para_copy(&p);
		edit_swap(doc, text, from, to - from, &q, 1);
	} else
		edit_swap(doc, text, from, to - from, NULL, 0);
	edit_end(doc);
	at_end = 0, edit_closed();
	go((Pos){from < cur()->n ? from : cur()->n - 1, 0}, 0);
}

int table_can_merge(void) { return cells_chosen(); }

void table_merge(void)
{
	int id = in_table(), r0, c0, r1, c1;
	if (!id || !cells_chosen())
		return;
	cell_range(&r0, &c0, &r1, &c1);
	r1 = r1 - r0 > 254 ? r0 + 254 : r1;   /* (as many rows as one can go over) */
	Table *t = table_copy(doc->table[id - 1]);
	int *src = malloc((size_t)(t->rows * t->cols) * sizeof *src);
	if (!src)
		abort();
	for (int i = 0; i < t->rows * t->cols; i++)
		src[i] = i;
	CellLook *k = cell_of(t, r0, c0);
	k->gone = 0, k->across = (uint8_t)(c1 - c0 + 1), k->down = (uint8_t)(r1 - r0 + 1 > 255 ? 255 : r1 - r0 + 1);
	caret = first();
	edit_begin(doc, _("Merge Cells"));
	rebuild(id, t, src, r0, c0, r1, c1);
	edit_end(doc);
	free(src);
	moved();
}

void table_split(void)
{
	int id = in_table();
	if (!id)
		return;
	Table *t = table_copy(doc->table[id - 1]);
	int r = para_at(caret.p)->row, c = para_at(caret.p)->col;
	int *src = malloc((size_t)(t->rows * t->cols) * sizeof *src);
	if (!src)
		abort();
	for (int i = 0; i < t->rows * t->cols; i++)
		src[i] = t->cell[i].gone ? -1 : i;
	cell_of(t, r, c)->across = cell_of(t, r, c)->down = 1;
	edit_begin(doc, _("Split Cells"));
	rebuild(id, t, src, 0, 0, -1, -1);
	edit_end(doc);
	free(src);
	moved();
}

void table_look(int what, uint32_t v)
{
	int id = in_table(), r0, c0, r1, c1;
	if (!id)
		return;
	cell_range(&r0, &c0, &r1, &c1);
	Table *t = table_copy(doc->table[id - 1]);
	long sum = 0;
	for (int c = c0; c <= c1; c++)
		sum += t->width[c];
	for (int r = r0; r <= r1; r++)
		for (int c = c0; c <= c1; c++)
			if (what == T_FILL)
				cell_of(t, r, c)->fill = v;
			else if (what == T_VALIGN)
				cell_of(t, r, c)->valign = (uint8_t)v;
	if (what == T_LINE)
		t->line = (int16_t)v;
	else if (what == T_LINE_COLOR)
		t->color = v, t->line = t->line ? t->line : 4;
	else if (what == T_ALIGN)
		t->align = (uint8_t)v;
	else if (what == T_HEAD)
		t->head = !t->head;
	else if (what == T_EVEN) {   /* (those chosen; one alone: all of them) */
		int a = c0 == c1 ? 0 : c0, z = c0 == c1 ? t->cols - 1 : c1;
		for (sum = 0, c0 = a; c0 <= z; c0++)
			sum += t->width[c0];
		for (c0 = a; c0 <= z; c0++)
			t->width[c0] = (int32_t)(sum / (z - a + 1));
	}
	edit_begin(doc, _("Table"));
	edit_table(doc, id, t);
	edit_end(doc);
	refresh();
}

void table_width(int id, int col, int by, int more)
{
	if (id > doc->ntable || col >= doc->table[id - 1]->cols)   /* (undone while it was held) */
		return;
	Table *t = table_copy(doc->table[id - 1]);
	int least = 2 * t->pad + 120, next = col + 1 < t->cols;
	if (by < 0 && t->width[col] + by < least)
		by = least - t->width[col];
	if (next && by > 0 && t->width[col + 1] - by < least)
		by = t->width[col + 1] - least;
	if (next)
		t->width[col + 1] -= by;
	t->width[col] += by;
	if (more)
		edit_join(doc);
	edit_begin(doc, _("Column Width"));
	edit_table(doc, id, t);
	edit_end(doc);
	refresh();
}

int cell_step(int by)
{
	int id = in_table(), i = caret.p;
	const Para *p = para_at(i);
	int r = p->row, c = p->col;
	while (i >= 0 && i < cur()->n && para_at(i)->table == id && para_at(i)->row == r && para_at(i)->col == c)
		i += by;
	if (i < 0 || i >= cur()->n || para_at(i)->table != id) {
		if (by < 0)
			return 0;
		anchor = caret;
		table_rows(1);   /* (past the last: another row) */
		for (i = caret.p; i < cur()->n && para_at(i)->table == id && para_at(i)->row <= r; i++)
			;
		if (i < cur()->n && para_at(i)->table == id)
			go((Pos){i, 0}, 0);
		return 1;
	}
	r = para_at(i)->row, c = para_at(i)->col;
	int e = i;
	while (e + by >= 0 && e + by < cur()->n && para_at(e + by)->table == id && para_at(e + by)->row == r && para_at(e + by)->col == c)
		e += by;
	int a = i < e ? i : e, z = i < e ? e : i;
	anchor = (Pos){a, 0}, caret = (Pos){z, para_at(z)->n}, at_end = 0;   /* (what's in it chosen, as Word does) */
	edit_closed();
	moved();
	return 1;
}
