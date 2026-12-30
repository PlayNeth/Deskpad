/* A text laid out by itself (layin.h): what's in a cell, a shape or a note, and how tall that is. */
#include "layin.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- into pages ---------- */

static struct { int list, n[9]; } counted[64];   /* (how far each list has got) */
static int ncounted;

void label_next(const Doc *d, const Set *s, char *out, size_t n)
{
	*out = 0;
	if (!s->list || s->list > d->nlist)
		return;
	int i = 0;
	while (i < ncounted && counted[i].list != s->list)
		i++;
	if (i == ncounted) {
		if (ncounted == 64)
			i = 0;
		else
			ncounted++;
		counted[i].list = s->list;
		for (int k = 0; k < 9; k++)
			counted[i].n[k] = d->list[s->list - 1].lv[k].from - 1;
	}
	int lv = s->level > 8 ? 8 : s->level;
	for (int k = 0; k < lv; k++)   /* (one that starts deeper: as if those above it had begun) */
		if (counted[i].n[k] < d->list[s->list - 1].lv[k].from)
			counted[i].n[k] = d->list[s->list - 1].lv[k].from;
	counted[i].n[lv]++;
	for (int k = lv + 1; k < 9; k++)
		counted[i].n[k] = d->list[s->list - 1].lv[k].from - 1;
	list_label(d, s, counted[i].n, out, n);
}

/* ---------- shapes, and what's written in them ---------- */

int floats(const Para *p, const Drawn *w)
{
	return w->go != IN_LINE && !lay_writing && !(p->table && (w->go == AROUND || w->go == ABOVE_BELOW));   /* (in a cell, what it'd go round is in its line: nothing's under it) */
}

static float cell_width(const Table *t, const Para *p)   /* (within its lines) */
{
	int32_t sum = 0;
	if (p->row < t->rows)
		for (int c = p->col; c < t->cols && c < p->col + cell_of(t, p->row, p->col)->across; c++)
			sum += t->width[c];
	float w = (float)(sum - 2 * t->pad) / 20;
	return w < 12 ? 12 : w;
}

static float table_wide(const Table *t)
{
	int32_t w = 0;
	for (int c = 0; c < t->cols; c++)
		w += t->width[c];
	return (float)w / 20;
}
float table_x(const Table *t, float room) { return t->align == A_CENTER ? (room - table_wide(t)) / 2 : t->align == A_END ? room - table_wide(t) : -(float)t->pad / 20; }

/* a table's paragraphs (from, to end) laid out, each as wide as its cell: where each row's begin, and how tall each has to be */
void rows_lay(Doc *d, Text *b, const Table *t, int from, int end, int page, int *at, float *need)
{
	int k = from;
	char label[sizeof ((Laid *)0)->label];
	for (int r = 0; r < t->rows; r++) {
		float h = (float)t->height[r] / 20;
		at[r] = k;
		for (int c = -1; k < end && b->p[k].row == r;) {
			float ch = 0;
			c = b->p[k].col;
			for (int f = k; k < end && b->p[k].row == r && b->p[k].col == c; k++) {
				const Set *s = &d->set[b->p[k].set];
				label_next(d, s, label, sizeof label);
				ch += laid(d, &b->p[k], cell_width(t, &b->p[k]), page, label)->height + (k > f ? lay_gap(d, &b->p[k - 1], &b->p[k]) : (float)s->before / 20);
				if (!(k + 1 < end && b->p[k + 1].row == r && b->p[k + 1].col == c))
					ch += (float)s->after / 20;
			}
			if (c < t->cols && cell_of(t, r, c)->down == 1 && ch > h)
				h = ch;
		}
		need[r] = h < 6 ? 6 : h;
	}
	at[t->rows] = end;
	for (int r = 0; r < t->rows; r++)   /* (those over several rows: the last makes the room they lack) */
		for (int q = at[r]; q < at[r + 1]; q++) {
			int c = b->p[q].col, down = c < t->cols ? cell_of(t, r, c)->down : 1;
			if (down < 2 || (q > at[r] && b->p[q - 1].col == c))
				continue;
			float ch = 0, have = 0;
			for (int w = q; w < at[r + 1] && b->p[w].col == c; w++)
				ch += ((Laid *)b->p[w].laid)->height + (w > q ? lay_gap(d, &b->p[w - 1], &b->p[w]) : (float)d->set[b->p[w].set].before / 20) + (w + 1 < at[r + 1] && b->p[w + 1].col == c ? 0 : (float)d->set[b->p[w].set].after / 20);
			for (int w = r; w < r + down && w < t->rows; w++)
				have += need[w];
			if (ch > have)
				need[r + down - 1 < t->rows ? r + down - 1 : t->rows - 1] += ch - have;
		}
}

/* how far down a cell's paragraphs (from a to z) begin, for where it has them: h, how tall it is */
float cell_down(const Doc *d, const Text *b, int a, int z, int valign, float h)
{
	float in = (float)(d->set[b->p[a].set].before + d->set[b->p[z - 1].set].after) / 20;
	for (int q = a; valign && q < z; q++)
		in += ((Laid *)b->p[q].laid)->height + (q > a ? lay_gap(d, &b->p[q - 1], &b->p[q]) : 0);
	return !valign || in > h ? 0 : valign == 1 ? (h - in) / 2 : h - in;
}

void spot_add(Places *o, Spot s)
{
	if (o->nspot == o->cspot)
		o->spot = grown(o->spot, (size_t)(o->cspot = o->cspot ? o->cspot * 2 : 64) * sizeof *o->spot);
	o->spot[o->nspot++] = s;
}
void box_add(Places *o, Box b)
{
	if (o->nbox == o->cbox)
		o->box = grown(o->box, (size_t)(o->cbox = o->cbox ? o->cbox * 2 : 16) * sizeof *o->box);
	o->box[o->nbox++] = b;
}
void places_free(Places *o) { free(o->spot), free(o->box), free(o->first), *o = (Places){0}; }

static void lines_at(Places *o, int i, const Laid *l, float x, float y)   /* (a paragraph's, one under the other) */
{
	o->first[i] = o->nspot;
	for (int k = 0; k < l->nline; y += l->line[k++].h)
		spot_add(o, (Spot){i, k, 0, 0, x, y});
}

/* a table in one of those texts, all in one piece: the paragraph after it */
static int block_table(Doc *d, Text *b, int i, float w, int page, Places *o, float *y)
{
	int id = b->p[i].table, end = i;
	const Table *t = d->table[id - 1];
	while (end < b->n && b->p[end].table == id)
		end++;
	int *at = grown(NULL, (size_t)(t->rows + 1) * sizeof *at);
	float *need = grown(NULL, (size_t)(t->rows + 1) * sizeof *need), x0 = table_x(t, w), pad = (float)t->pad / 20;
	rows_lay(d, b, t, i, end, page, at, need);
	for (int r = 0; r < t->rows; *y += need[r++]) {
		for (int a = at[r], z; o && a < at[r + 1]; a = z) {
			int c = b->p[a].col;
			const CellLook *k = c < t->cols ? cell_of(t, r, c) : NULL;
			float x = x0 + pad, h = 0;
			for (z = a; z < at[r + 1] && b->p[z].col == c; z++)
				;
			for (int q = 0; q < c && q < t->cols; q++)
				x += (float)t->width[q] / 20;
			for (int q = r; q < t->rows && q < r + (k ? k->down : 1); q++)
				h += need[q];
			float cy = *y + cell_down(d, b, a, z, k ? k->valign : 0, h) + (float)d->set[b->p[a].set].before / 20;
			for (int q = a; q < z; q++) {
				const Laid *l = b->p[q].laid;
				cy += q > a ? lay_gap(d, &b->p[q - 1], &b->p[q]) : 0;
				lines_at(o, q, l, x, cy), cy += l->height;
			}
		}
		float x = x0;
		for (int c = 0; o && c < t->cols; x += (float)t->width[c++] / 20) {
			float cw = 0;
			if (cell_of(t, r, c)->gone == 1)
				continue;
			for (int q = c; q < t->cols && q < c + cell_of(t, r, c)->across; q++)
				cw += (float)t->width[q] / 20;
			box_add(o, (Box){id, r, c, 0, 1, 1, x, *y, cw, need[r]});
		}
	}
	free(at), free(need);
	return end;
}

/* a text that isn't the page's own (a shape's, a header's), laid out by itself, so wide: how tall it is; and, in o, where everything is
   from its corner. (writing: what's drawn in a shape's text is in its lines) */
float block(Doc *d, int text, float w, int page, Places *o)
{
	Text *t = &d->text[text];
	char label[sizeof ((Laid *)0)->label];
	float y = 0;
	int own = 0;
	struct { int list, n[9]; } was[64];   /* (each block's own: one may be in another) */
	int nwas = ncounted;
	for (int i = 0; i < t->n; i++)
		own |= d->set[t->p[i].set].list;
	if (own)   /* (its lists are counted by themselves) */
		memcpy(was, counted, sizeof was), ncounted = 0;
	if (o) {
		o->nspot = o->nbox = 0;
		if (t->n + 1 > o->cfirst)
			o->first = grown(o->first, (size_t)(o->cfirst = t->n + 1) * sizeof *o->first);
	}
	lay_writing += text >= TEXTS;
	for (int i = 0; i < t->n;) {
		Para *p = &t->p[i];
		if (p->table && p->table <= d->ntable) {
			y += i && !t->p[i - 1].table ? (float)d->set[t->p[i - 1].set].after / 20 : 0;
			i = block_table(d, t, i, w, page, o, &y);
			continue;
		}
		label_next(d, &d->set[p->set], label, sizeof label);
		const Laid *l = laid(d, p, w, page, label);
		y += !i ? 0 : t->p[i - 1].table ? (float)d->set[p->set].before / 20 : lay_gap(d, &t->p[i - 1], p);
		if (o)
			lines_at(o, i, l, 0, y);
		y += l->height, i++;
	}
	lay_writing -= text >= TEXTS;
	if (own)
		memcpy(counted, was, sizeof was), ncounted = nwas;
	return y;
}

Within within(Doc *d, int drawn, int page)
{
	const Drawn *w = d->drawn[drawn - 1];
	const Shape *s = w->s;
	const Table *t = cells_of(d, drawn);
	Within o = {.h = (float)s->h};
	double q[4];
	if (t) {   /* (as big as it is, its edge where the cell's text begins) */
		o.w = table_wide(t), o.x = -table_x(t, o.w), o.h = o.tall = block(d, w->text, o.w, page, NULL);
		return o;
	}
	if (!w->text)
		return o;
	geom_text(s, q);
	float room = (float)(q[2]) - s->in[0] - s->in[2];
	o.x = (float)q[0] + s->in[0], o.w = room < 12 ? 12 : room;
	if (!s->wrap) {   /* (as wide as its longest line) */
		const Text *t = &d->text[w->text];
		float most = 12;
		(void)block(d, w->text, 20000, page, NULL);
		for (int i = 0; i < t->n; i++) {
			const Laid *l = t->p[i].laid;
			const Set *k = &d->set[t->p[i].set];
			for (int n = 0; n < l->nline; n++)
				most = l->line[n].w + (float)(k->left + (k->first > 0 ? k->first : 0)) / 20 > most ? l->line[n].w + (float)(k->left + (k->first > 0 ? k->first : 0)) / 20 : most;
		}
		int side = t->n ? d->set[t->p[0].set].align : A_START;
		most += 1, o.x += side == A_CENTER ? (o.w - most) / 2 : side == A_END ? o.w - most : 0, o.w = most;
	}
	o.tall = block(d, w->text, o.w, page, NULL);
	float edges = s->in[1] + s->in[3], in = (float)q[3];
	if (s->fit == FIT_GROW)
		o.h = o.tall + edges + (float)s->h - in, o.h = o.h < 8 ? 8 : o.h, in = o.tall + edges;
	o.y = (float)q[1] + s->in[1] + (s->valign ? (in - edges - o.tall) / (s->valign == 1 ? 2 : 1) : 0);
	return o;
}

float drawn_tall(Doc *d, int drawn) { return within(d, drawn, 0).h; }

float drawn_wide(const Doc *d, int drawn)
{
	const Table *t = cells_of(d, drawn);
	return t ? table_wide(t) : (float)d->drawn[drawn - 1]->s->w;
}

/* ---------- a table in a cell, from page to page ---------- */

typedef struct { float a, z; } Reach;
static int higher(const void *a, const void *b) { float x = ((const Reach *)a)->a, y = ((const Reach *)b)->a; return x < y ? -1 : x > y; }

/* how far down a text can be cut with no line of it in two: where its rows end, or between two lines. at: malloc'd, from 0 to all of it; how many parts */
static int parts(const Doc *d, int text, const Places *o, float tall, float **at)
{
	Reach *r = grown(NULL, (size_t)(o->nspot + o->nbox + 1) * sizeof *r);
	float low = 0, *p = grown(NULL, (size_t)(o->nspot + 2) * sizeof *p);
	int n = 0;
	for (int i = 0; i < o->nspot; i++) {
		const Spot *s = &o->spot[i];
		r[i] = (Reach){s->y, s->y + ((const Laid *)d->text[text].p[s->p].laid)->line[s->line].h};
	}
	for (int i = 0; i < o->nbox; i++)
		r[o->nspot + i] = (Reach){o->box[i].y, 0};
	qsort(r, (size_t)o->nspot, sizeof *r, higher), qsort(r + o->nspot, (size_t)o->nbox, sizeof *r, higher);
	p[0] = 0;
	for (int i = 0, k = 0; i < o->nspot; i++) {
		if (i && r[i].a > low - 0.05f && r[i].a > p[n] + 0.05f && low > p[n] + 0.05f) {
			float cut = r[i].a;
			while (k < o->nbox && r[o->nspot + k].a < low - 0.05f)
				k++;
			if (k < o->nbox && r[o->nspot + k].a < cut)   /* (a row begins between them) */
				cut = r[o->nspot + k].a;
			p[++n] = cut;
		}
		low = r[i].z > low ? r[i].z : low;
	}
	p[++n] = tall;
	free(r), *at = p;
	return n;
}

/* a paragraph that's a table in a cell: a line for each part of it */
static Laid *laid_cut(const Doc *d, const Para *p, Laid *l, float width, int n, const float *at)
{
	int k = para_cells(d, p);
	const Table *t = cells_of(d, k);
	float w = table_wide(t);
	Laid *o = grown(NULL, sizeof *o + (size_t)n * (sizeof(Line) + sizeof(Piece)) + 16);
	*o = *l, o->cut = 1, o->nline = o->npiece = n, o->height = at[n], *o->label = 0;
	o->line = (Line *)(o + 1), o->piece = (Piece *)(o->line + n);
	for (int i = 0; i < n; i++) {
		o->line[i] = (Line){.from = 0, .to = 3, .piece = i, .npiece = 1, .asc = at[i + 1] - at[i], .h = at[i + 1] - at[i], .w = w, .skip = at[i]};
		o->piece[i] = (Piece){.from = 0, .to = 3, .x = t->align == A_CENTER ? (width - w) / 2 : t->align == A_END ? width - w : 0, .w = w, .look = p->run[0].look, .kind = P_OBJECT};
	}
	free(l);
	return o;
}

/* how big the shapes in a paragraph's lines are; sum: something that changes when they do */
static Sized *sizes(Doc *d, const Para *p, int page, int *n, float *sum)
{
	Sized *o = NULL;
	*n = 0, *sum = 0;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		int k = d->look[p->run[r].look].drawn;
		if (!k || k > d->ndrawn || strncmp(p->t + a, OBJECT, 3) || floats(p, d->drawn[k - 1]))
			continue;
		o = grown(o, (size_t)(*n + 1) * sizeof *o);
		o[*n] = (Sized){k, drawn_wide(d, k), within(d, k, page).h};
		*sum += o[*n].w * 7 + o[(*n)].h, ++*n;
	}
	return o;
}

Laid *laid(Doc *d, Para *p, float width, int page, const char *label)
{
	Laid *l = p->laid;
	Sized *z = NULL;
	int n = 0, cells = d->ndrawn ? para_cells(d, p) : 0, ncut = 0;
	float sum = 0, *cut = NULL;
	if (l && !l->drawn && !l->round && !lay_flow.on && fabsf(l->width - width) < 0.01f && !strcmp(l->label, label) && (!l->fields || (l->page == page && l->pages == lay.pages && l->names == lay_names)))
		return l;
	if (d->ndrawn) {
		Flow f = lay_flow;
		lay_flow.on = 0, z = sizes(d, p, page, &n, &sum);
		if (cells) {
			Places o = {0};
			int t = d->drawn[cells - 1]->text;
			ncut = parts(d, t, &o, block(d, t, drawn_wide(d, cells), page, &o), &cut);
			for (int i = 0; i < ncut; i++)   /* (where they are is what it's like too) */
				sum += cut[i] * (float)(i + 1);
			places_free(&o);
		}
		lay_flow = f;
	}
	if (l && l->drawn && !l->round && !lay_flow.on && fabsf(l->sizes - sum) < 0.01f && fabsf(l->width - width) < 0.01f && !strcmp(l->label, label) && (!l->fields || (l->page == page && l->pages == lay.pages && l->names == lay_names))) {
		free(z), free(cut);
		return l;
	}
	sized = z, nsized = n;
	l = para_lay(d, p, width, page, label);   /* (the label may be the old one's) */
	if (cells && !l->round)
		l = laid_cut(d, p, l, width, ncut, cut);
	free(cut);
	l->drawn = n > 0, l->sizes = sum;
	sized = NULL, nsized = 0;
	free(z), free(p->laid);
	return p->laid = l;
}

Laid *lay_alone(Doc *d, Para *p, float width, int page, const char *label) { return laid(d, p, width, page, label); }
void label_begin(void) { ncounted = 0; }

float lay_width(const Doc *d, int text, int i)
{
	const Para *p = &d->text[text].p[i];
	float w = (float)(d->page.w - d->page.left - d->page.right);
	if (p->table && p->table <= d->ntable)
		return cell_width(d->table[p->table - 1], p);
	if (text >= TEXTS && !note_with(d, text))
		return drawn_with(d, text) ? within((Doc *)d, drawn_with(d, text), 0).w : 12;
	return w < 12 ? 12 : w;
}

/* the room between two paragraphs */
float lay_gap(const Doc *d, const Para *a, const Para *b)
{
	const Set *x = &d->set[a->set], *y = &d->set[b->set];
	return x->tight && y->tight && x->style == y->style ? 0 : (float)(d->adds ? x->after + y->before : x->after > y->before ? x->after : y->before) / 20;
}

float lay_margin(const Doc *d, int text, float *width, float *height)
{
	float h;
	if (text >= TEXTS && !note_with(d, text)) {
		const Put *q = lay_put(d, text);
		Within in = {0};
		if (drawn_with(d, text))
			in = within((Doc *)d, drawn_with(d, text), q && q->page > 0 ? q->page : 0);
		*width = in.w, *height = in.tall;
		return (q ? q->y : 0) + in.y;
	}
	*width = (float)(d->page.w - d->page.left - d->page.right);
	*height = h = block((Doc *)d, text, *width, 0, NULL);
	return text & 1 ? (float)d->page.head : (float)(d->page.h - d->page.foot) - h;
}
