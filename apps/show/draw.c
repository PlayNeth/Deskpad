/* A slide drawn (deck.h): what's behind it, its shapes, and the text in them; on the screen or in a PDF. */
#include "../../common/i18n.h"
#include "art.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------- text ---------- */

static void lines_push(TextLay *t, TextLine l)
{
	if (t->n == t->cap && !(t->l = realloc(t->l, (size_t)(t->cap = t->cap ? t->cap * 2 : 32) * sizeof *t->l)))
		abort();
	t->l[t->n++] = l;
}

/* paragraphs a to z in a column: how tall they are */
static double column(Deck *d, const Shape *s, int a, int z, double x, double y, double w, int page, TextLay *t)
{
	double from = y;
	label_begin();
	for (int i = a; i < z; i++) {
		Para *p = &s->text.p[i];
		char label[32];
		label_next(d->pool, &d->pool->set[p->set], label, sizeof label);
		const Laid *l = lay_alone(d->pool, p, (float)w, page, p->n ? label : "");
		y += i > a ? lay_gap(d->pool, &s->text.p[i - 1], p) : 0;
		for (int k = 0; k < l->nline; k++) {
			if (t)
				lines_push(t, (TextLine){i, k, (float)x, (float)y});
			y += l->line[k].h;
		}
	}
	return y - from;
}

static int side_of(const Set *s)   /* (which edge: at the left A_START) */
{
	return !s->rtl ? s->align : s->align == A_END ? A_START : s->align == A_CENTER ? A_CENTER : A_END;
}

static int shut(const Deck *d, const Shape *s)   /* (all its paragraphs' side, for text that isn't wrapped) */
{
	return s->text.n ? side_of(&d->pool->set[s->text.p[0].set]) : A_START;
}

static int fitted(const Shape *s, double w, double room)   /* (nothing's changed since: each paragraph has its lines still) */
{
	if (s->fits.k <= 0 || s->fits.n != s->text.n || fabs(s->fits.w - w) > 0.01 || fabs(s->fits.room - room) > 0.01)
		return 0;
	for (int i = 0; i < s->text.n; i++) {
		const Laid *l = s->text.p[i].laid;
		if (!l || fabs(l->width - w / s->fits.k) > 0.02)
			return 0;
	}
	return 1;
}

void text_lay(Deck *d, const Shape *s, int page, TextLay *t)
{
	double r[4];
	t->n = 0, t->k = 1, t->h = 0;
	if (s->table) {
		double *row = malloc((size_t)s->table->rows * sizeof *row), q[4];
		if (!row)
			abort();
		table_heights(d, s, page, row);
		for (int i = 0; i < s->text.n;) {
			int k = i, r0 = s->text.p[i].row, c = s->text.p[i].col;
			while (k < s->text.n && s->text.p[k].row == r0 && s->text.p[k].col == c)
				k++;
			if (r0 < s->table->rows && c < s->table->cols) {
				cell_rect(s, row, r0, c, q);
				double pad = s->table->pad / 20.0, w = fmax(q[2] - 2 * pad, 6), h = column(d, s, i, k, 0, 0, w, page, NULL), y = q[1] + 3.6;
				int v = cell_of(s->table, r0, c)->valign;
				y += v ? (q[3] - 7.2 - h) / (v == 1 ? 2 : 1) : 0;
				column(d, s, i, k, q[0] + pad, y, w, page, t);
			}
			i = k;
		}
		free(row);
		t->x = t->y = 0, t->w = s->w, t->h = s->h;
		return;
	}
	geom_text(s, r);
	double w = fmax(r[2] - s->in[0] - s->in[2], 6), room = r[3] - s->in[1] - s->in[3], h, x = r[0] + s->in[0];
	if (!s->wrap) {   /* (as wide as its longest line) */
		double most = 6;
		for (int i = 0; i < s->text.n; i++) {
			const Laid *l = lay_alone(d->pool, &s->text.p[i], 20000, page, "");
			const Set *st = &d->pool->set[s->text.p[i].set];
			for (int k = 0; k < l->nline; k++)
				most = fmax(most, l->line[k].w + (float)(st->left + (st->first > 0 ? st->first : 0)) / 20);
		}
		most += 1;
		int a = shut(d, s);
		x += a == A_CENTER ? (w - most) / 2 : a == A_END ? w - most : 0;
		w = most;
	}
	if (s->fit == FIT_SHRINK && fitted(s, w, room))   /* (as it was found last time: finding it lays it all out again and again) */
		t->k = s->fits.k;
	else {
		h = column(d, s, 0, s->text.n, 0, 0, w, page, NULL);
		if (s->fit == FIT_SHRINK && h > room + 1 && room > 4)   /* (smaller, a step at a time, till it goes in) */
			while (t->k > 0.26 && h * t->k > room + 1)
				t->k -= 0.04, h = column(d, s, 0, s->text.n, 0, 0, w / t->k, page, NULL);
	}
	h = column(d, s, 0, s->text.n, 0, 0, w / t->k, page, t);
	if (s->fit == FIT_SHRINK)   /* (kept with it, as its paragraphs' lines are) */
		((Shape *)s)->fits.w = (float)w, ((Shape *)s)->fits.room = (float)room, ((Shape *)s)->fits.k = (float)t->k, ((Shape *)s)->fits.n = s->text.n;
	t->x = x, t->y = r[1] + s->in[1] + (s->valign ? (room - h * t->k) / (s->valign == 1 ? 2 : 1) : 0);
	t->w = w / t->k, t->h = h;
}

double table_heights(Deck *d, const Shape *s, int page, double *row)
{
	const Table *t = s->table;
	double sum = 0;
	for (int r = 0; r < t->rows; r++)
		row[r] = fmax(t->height[r] / 20.0, 8);
	for (int i = 0; i < s->text.n;) {
		int k = i, r = s->text.p[i].row, c = s->text.p[i].col;
		while (k < s->text.n && s->text.p[k].row == r && s->text.p[k].col == c)
			k++;
		if (r < t->rows && c < t->cols) {
			const CellLook *l = cell_of(t, r, c);
			double w = 0, h, had = 0;
			for (int q = c; q < c + l->across && q < t->cols; q++)
				w += t->width[q];
			h = column(d, s, i, k, 0, 0, fmax(w / 20 - 2 * t->pad / 20.0, 6), page, NULL) + 7.2;
			int last = r + l->down > t->rows ? t->rows - 1 : r + (l->down ? l->down : 1) - 1;
			for (int q = r; q <= last; q++)
				had += row[q];
			if (h > had)
				row[last] += h - had;
		}
		i = k;
	}
	for (int r = 0; r < t->rows; r++)
		sum += row[r];
	return sum;
}

void cell_rect(const Shape *s, const double *row, int r, int c, double q[4])
{
	const Table *t = s->table;
	const CellLook *l = cell_of(t, r, c);
	memset(q, 0, 4 * sizeof *q);
	for (int i = 0; i < c; i++)
		q[0] += t->width[i] / 20.0;
	for (int i = 0; i < r; i++)
		q[1] += row[i];
	for (int i = c; i < c + (l->across ? l->across : 1) && i < t->cols; i++)
		q[2] += t->width[i] / 20.0;
	for (int i = r; i < r + (l->down ? l->down : 1) && i < t->rows; i++)
		q[3] += row[i];
}

void shape_settle(Deck *d, Shape *s)
{
	if (s->table) {
		double *row = malloc((size_t)s->table->rows * sizeof *row), w = 0;
		if (!row)
			abort();
		s->h = table_heights(d, s, 0, row);
		for (int c = 0; c < s->table->cols; c++)
			w += s->table->width[c] / 20.0;
		s->w = w;
		free(row);
		return;
	}
	if (s->fit != FIT_GROW || s->kind != SH_SHAPE)
		return;
	static TextLay t;
	double r[4];
	text_lay(d, s, 0, &t), geom_text(s, r);
	double need = t.h + s->in[1] + s->in[3] + (s->h - r[3]);
	if (!s->wrap) {
		double w = t.w + s->in[0] + s->in[2] + (s->w - r[2]);
		int a = shut(d, s);
		s->x += a == A_CENTER ? (s->w - w) / 2 : a == A_END ? s->w - w : 0, s->w = w;
	}
	s->h = fmax(need, 8);
}

static void prompt(Paper *p, Deck *d, const Shape *s)   /* (what an empty one's for) */
{
	static const char *const say[] = {"", N_("Click to add a title"), N_("Click to add a subtitle"), N_("Click to add text")};
	const double q[] = {0, 0, s->w, 0, s->w, s->h, 0, s->h};
	RGB c = {140, 140, 140};
	if (s->hold > HOLD_BODY || !s->hold)
		return;
	for (int i = 0; i < 4; i++)
		paper_line(p, q[2 * i], q[2 * i + 1], q[2 * ((i + 1) % 4)], q[2 * ((i + 1) % 4) + 1], 0.75, LINE_DASHED, c);
	const Look *l = &d->pool->look[s->text.p[0].look];
	const Set *st = &d->pool->set[s->text.p[0].set];
	Face *f = face_of(l->font, l->flags & L_BOLD, l->flags & L_ITALIC);
	const char *t = _(say[s->hold]);
	double size = l->size / 2.0, w = face_width(f, size, t, -1 + (int)strlen(t) + 1), room = s->w - s->in[0] - s->in[2], h = face_height(f, size);
	if (w > room)
		size *= room / w, w = room, h = face_height(f, size);
	int side = side_of(st);
	double x = side == A_CENTER ? (s->w - w) / 2 : side == A_END ? s->w - s->in[2] - w : s->in[0] + (st->list ? st->left / 20.0 : 0);
	double y = s->valign == 1 ? (s->h - h) / 2 : s->valign ? s->h - s->in[3] - h : s->in[1];
	paper_text(p, f, size, x, y + face_ascent(f, size), c, t, (int)strlen(t));
}

static void table_draw(Paper *p, Deck *d, const Shape *s, int page)
{
	const Table *t = s->table;
	double *row = malloc((size_t)t->rows * sizeof *row), q[4];
	if (!row)
		abort();
	table_heights(d, s, page, row);
	for (int pass = 0; pass < 2; pass++)
		for (int r = 0; r < t->rows; r++)
			for (int c = 0; c < t->cols; c++) {
				const CellLook *l = cell_of(t, r, c);
				if (l->gone)
					continue;
				cell_rect(s, row, r, c, q);
				if (!pass && l->fill != AUTO_COLOR)
					paper_fill(p, q[0], q[1], q[2], q[3], rgb_of(l->fill));
				if (pass && t->line) {
					double w = t->line / 8.0, x1 = q[0] + q[2], y1 = q[1] + q[3];
					RGB k = rgb_of(t->color);
					paper_line(p, q[0], q[1], x1, q[1], w, LINE_SOLID, k), paper_line(p, q[0], y1, x1, y1, w, LINE_SOLID, k), paper_line(p, q[0], q[1], q[0], y1, w, LINE_SOLID, k), paper_line(p, x1, q[1], x1, y1, w, LINE_SOLID, k);
				}
			}
	free(row);
}

void shape_draw(Paper *p, Deck *d, const Shape *s, int page, int how)
{
	static TextLay t;
	paper_push(p, s->x, s->y, 1, s->turn, s->w, s->h);
	if (s->kind == SH_TABLE && s->table)
		table_draw(p, d, s, page);
	else if (s->chart)
		plot_draw(p, &s->chart->plot, 0, 0, s->w, s->h, 1);
	else
		shape_paint(p, d->pool, s);
	if (s->text.n && shape_blank(s) && !s->table) {
		if (how & DRAW_EDIT)
			prompt(p, d, s);
	} else if (s->text.n) {
		text_lay(d, s, page, &t);
		paper_push(p, t.x, t.y, t.k, 0, 0, 0);
		for (int i = 0; i < t.n; i++) {
			Para *q = &s->text.p[t.l[i].p];
			lay_line_draw(p, d->pool, q, q->laid, t.l[i].line, t.l[i].x, t.l[i].y, page, 0);
		}
		paper_pop(p);
	}
	paper_pop(p);
	if (s->link && !paper_on_screen(p))
		paper_link(p, s->x, s->y, s->w, s->h, d->pool->word[s->link]);
}

void slide_draw(Paper *p, Deck *d, const Slide *s, int page, int how)
{
	const Design *g = s->design < d->ndesign ? &d->design[s->design] : NULL;
	lay.pages = d->n;
	Paint white = paint_solid(0xffffff);
	paint_rect(p, d->pool, s->back.kind ? &s->back : g && g->back.kind ? &g->back : &white, 0, 0, d->w, d->h);
	for (int i = 0; g && i < g->n && !s->plain; i++)
		shape_draw(p, d, &g->s[i], page, 0);
	for (int i = 0; i < s->n; i++)
		shape_draw(p, d, &s->s[i], page, how);
}
