/* Pages made of the document (lay.h): its paragraphs one after another, tables a row at a time, with their notes, round their shapes. */
#include "layin.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

Layout lay;
int lay_names;                            /* (goes up when they change) */

/* the notes numbered, in the order their numbers come in the body */
static void notes_count(Doc *d)
{
	int n[2] = {0}, new = 0;
	for (int i = 0; i < d->nnote; i++)
		d->note[i].there = 0;
	for (int i = 0; i < d->text[BODY].n && d->nnote; i++)
		for (int r = 0; r < d->text[BODY].p[i].nrun; r++) {
			const Look *l = &d->look[d->text[BODY].p[i].run[r].look];
			Footnote *o = l->field == FIELD_NOTE && l->note && l->note <= d->nnote ? &d->note[l->note - 1] : NULL;
			if (!o || o->there)
				continue;
			int no = *o->own ? 0 : ++n[o->end];
			new |= no != o->no, o->no = no, o->there = 1;
		}
	lay_names += new;
}

/* ---------- notes ---------- */

/* what's at the foot of each page: how much of it the notes take, how far down the text goes; and those that wait for the next, from
 * where. A note's text is laid out once, as if on the first page: what's asked of it while a paragraph is being laid is there already */
static struct { float took, low; } *bottom;
static int nbottom, cbottom;             /* (how many pages have been begun) */
static struct { int text; float from; } *wait;
static int nwait, cwait;
static Doc *noted;                       /* (the document that's being laid out, when it has notes) */
static float held;                       /* (what the notes of a paragraph that goes round something will take, on a page) */
static int held_on;

float text_w(const Doc *d)
{
	float w = (float)(d->page.w - d->page.left - d->page.right);
	return w < 12 ? 12 : w;
}

/* how far down a note's text goes in so much room, from there on: no line of it cut, in any cell */
static float cut(const Doc *d, int text, const Places *o, float tall, float from, float room)
{
	float at = from + room;
	if (at >= tall - 0.05f)
		return tall;
	for (int again = 1; again;) {
		again = 0;
		for (int i = 0; i < o->nspot; i++) {
			const Spot *s = &o->spot[i];
			float h = ((const Laid *)d->text[text].p[s->p].laid)->line[s->line].h;
			if (s->y < at - 0.05f && s->y + h > at + 0.05f)
				at = s->y, again = 1;
		}
	}
	return at < from ? from : at;
}

static void part_add(NotePart p)
{
	if (lay.nnote == lay.cnote)
		lay.note = grown(lay.note, (size_t)(lay.cnote = lay.cnote ? lay.cnote * 2 : 32) * sizeof *lay.note);
	lay.note[lay.nnote++] = p;
}

/* as much of a note as goes from y down to foot: where it ends then (from: nothing does). all: a line of it, however little room there is */
static float note_part(Doc *d, int text, float from, int page, int foot, int first, float y, float room, int all)
{
	static Places o;
	float tall = block(d, text, text_w(d), 0, &o), to = cut(d, text, &o, tall, from, room);
	if (to <= from + 0.05f && all) {
		float next = tall;
		for (int i = 0; i < o.nspot; i++) {
			float z = o.spot[i].y + ((const Laid *)d->text[text].p[o.spot[i].p].laid)->line[o.spot[i].line].h;
			next = z > from + 0.05f && z < next ? z : next;
		}
		to = next;
	}
	if (to > from + 0.05f || to >= tall - 0.05f)   /* (one with no height at all is there too) */
		part_add((NotePart){text, page, foot, first, from, to, y});
	return to >= tall - 0.05f ? 1e9f : to;
}

static void notes_put(Doc *d, int page)   /* (those that wait, as far as they go there) */
{
	int k = 0;
	for (; k < nwait; k++) {
		float took = bottom[page].took, edge = took > 0 ? BETWEEN : RULE, low = bottom[page].low, top = top_of(page), was = wait[k].from;
		int none = took <= 0 && low <= top;   /* (a page that's begun with them: some room's left for the text) */
		float room = foot_all(page) - took - edge - (none ? top + 40 : low), to = note_part(d, wait[k].text, was, page, 1, took <= 0, took + edge, room, none);
		if (to <= was + 0.05f)
			break;
		bottom[page].took += edge + lay.note[lay.nnote - 1].to - was;
		if (to < 1e8f) {
			wait[k].from = to;
			break;
		}
	}
	memmove(wait, wait + k, (size_t)(nwait -= k) * sizeof *wait);
}

static void pages_begin(int page)
{
	for (; nbottom <= page; nbottom++) {
		if (nbottom == cbottom)
			bottom = grown(bottom, (size_t)(cbottom = cbottom ? cbottom * 2 : 32) * sizeof *bottom);
		bottom[nbottom].took = 0, bottom[nbottom].low = top_of(nbottom);
		if (nwait)
			notes_put(noted, nbottom);
	}
}

float foot_of(int page)
{
	if (!noted || page < 0)
		return foot_all(page);
	pages_begin(page);
	return foot_all(page) - bottom[page].took - (page == held_on ? held : 0);
}

static void low_at(int page, float y)    /* (the text goes that far down) */
{
	if (!noted || page < 0)
		return;
	pages_begin(page);
	bottom[page].low = y > bottom[page].low ? y : bottom[page].low;
}

/* the next footnote of a paragraph from a byte of it on, up to another: its text, 0 none */
static int note_next(const Doc *d, const Para *p, int *run, int from, int to)
{
	for (; *run < p->nrun; ++*run) {
		int a = *run ? p->run[*run - 1].end : 0;
		const Look *l = &d->look[p->run[*run].look];
		if (a >= to)
			break;
		if (a >= from && l->field == FIELD_NOTE && l->note && l->note <= d->nnote && !d->note[l->note - 1].end)
			return ++*run, d->note[l->note - 1].text;
	}
	return 0;
}

/* how much room its footnotes ask for: least: what they can do with, the rest of them on the next page */
static float notes_tall(Doc *d, const Para *p, int from, int to, float *least)
{
	float h = 0;
	int t, run = 0, n = 0;
	*least = 0;
	while (noted && (t = note_next(d, p, &run, from, to))) {
		h += block(d, t, text_w(d), 0, NULL) + (n++ ? BETWEEN : 0);
		if (n == 1) {
			const Laid *l = d->text[t].p[0].laid;
			*least = l->line[0].h + (l->nline > 1 ? l->line[1].h : 0);
		}
	}
	*least = *least < h ? *least : h;
	return h;
}

/* whether a line that tall, there, has to go to the next page for its footnotes' sake: a short one goes with its line, a long one begins under it */
static int notes_over(Doc *d, const Para *p, int from, int to, int page, float y, float h)
{
	float least, tall = notes_tall(d, p, from, to, &least);
	if (tall <= 0 || nwait)
		return 0;
	float room = foot_of(page) - y - h - (bottom[page].took > 0 ? BETWEEN : RULE);
	return tall > room + 0.05f && (tall < (foot_all(page) - top_of(page)) * 0.4f || least > room);
}

static void notes_take(Doc *d, const Para *p, int from, int to, int page, float low)   /* (they're to be there: or as soon as they can) */
{
	int t, run = 0, some = 0;
	low_at(page, low);
	while (noted && (t = note_next(d, p, &run, from, to))) {
		if (nwait == cwait)
			wait = grown(wait, (size_t)(cwait = cwait ? cwait * 2 : 16) * sizeof *wait);
		wait[nwait].text = t, wait[nwait++].from = 0, some = 1;
	}
	for (int k = page; some && nwait && k < nbottom; k++)
		notes_put(d, k);
}

/* after the text: what's left of the footnotes, then the endnotes, from y down on that page; the last page */
static int notes_end(Doc *d, int page, float y)
{
	int first = 1;
	while (nwait)
		pages_begin(nbottom);
	page = nbottom - 1 > page ? nbottom - 1 : page;
	for (int i = 0; i < d->text[BODY].n; i++)
		for (int r = 0; r < d->text[BODY].p[i].nrun; r++) {
			const Look *l = &d->look[d->text[BODY].p[i].run[r].look];
			if (l->field != FIELD_NOTE || !l->note || l->note > d->nnote || !d->note[l->note - 1].end)
				continue;
			for (float from = 0; from < 1e8f;) {
				float edge = first ? RULE : from > 0 ? 0 : BETWEEN, room = foot_of(page) - y - edge, to = note_part(d, d->note[l->note - 1].text, from, page, 0, first, y + edge, room, y <= top_of(page) + 0.5f);
				if (to > from + 0.05f) {
					const NotePart *q = &lay.note[lay.nnote - 1];
					y = q->y + q->to - q->from, first = 0, from = to;
				}
				if (from < 1e8f)
					page++, y = top_of(page);
			}
		}
	for (int i = 0; i < lay.nnote; i++)   /* (how much there is at a page's foot is known now) */
		if (lay.note[i].foot)
			lay.note[i].y += foot_all(lay.note[i].page) - bottom[lay.note[i].page].took;
	return page;
}

static void note_places(Doc *d, int text, Places *o)
{
	(void)block(d, text, text_w(d), 0, o);
	for (int k = 0; k < o->nspot + o->nbox; k++) {
		Spot *s = k < o->nspot ? &o->spot[k] : NULL;
		Box *b = s ? NULL : &o->box[k - o->nspot];
		float y = s ? s->y : b->y;
		int page = page_of_note(text);
		for (int i = 0; i < lay.nnote; i++) {
			const NotePart *q = &lay.note[i];
			if (q->text != text || y < q->from - 0.05f || y > q->to - 0.05f)
				continue;
			page = q->page, y += q->y - q->from;
			break;
		}
		page = page < 0 ? 0 : page;
		if (s)
			s->page = page, s->y = y, s->x += (float)d->page.left;
		else
			b->page = page, b->y = y, b->x += (float)d->page.left;
	}
}

int page_of_note(int text)
{
	for (int i = 0; i < lay.nnote; i++)
		if (lay.note[i].text == text)
			return lay.note[i].page;
	return -1;
}

int note_under(const Doc *d, int page, float y)
{
	(void)d;
	for (int i = 0; i < lay.nnote; i++) {
		const NotePart *q = &lay.note[i];
		if (q->page == page && y >= q->y - (q->first ? RULE / 2.0f : BETWEEN / 2.0f) && y < q->y + q->to - q->from + BETWEEN / 2.0f)
			return q->text;
	}
	return 0;
}

/* a cell's paragraphs, a to z, down from y on a page: from page to page when they may; the page they end on */
static int cell_flow(Doc *d, int a, int z, float x, float *y, int page, int flow, float under, int copy)   /* (under: a first row that's on every page takes so much) */
{
	float at = *y;
	for (int i = a; i < z; i++) {
		Para *p = &d->text[BODY].p[i];
		const Laid *l = p->laid;
		if (!copy)
			lay.body.first[i] = lay.body.nspot;
		at += i > a ? lay_gap(d, &d->text[BODY].p[i - 1], p) : (float)d->set[p->set].before / 20;
		for (int k = 0; k < l->nline; k++) {
			const Line *q = &l->line[k];
			if (flow && at > top_of(page) + 1 && (at + q->h > foot_of(page) || (!copy && notes_over(d, p, q->from, q->to, page, at, q->h))))
				page++, at = top_of(page) + under;
			spot_add(&lay.body, (Spot){i, k, page, copy, x, at});
			at += q->h;
			if (!copy)
				notes_take(d, p, q->from, q->to, page, at);
		}
	}
	*y = at + (z > a ? (float)d->set[d->text[BODY].p[z - 1].set].after / 20 : 0);
	return page;
}

/* where a joined cell's text ends: its last row goes down to there at least */
typedef struct { int page; float y; } Till;
static void till_at(Till *t, int page, float y)
{
	if (page > t->page || (page == t->page && y > t->y))
		*t = (Till){page, y};
}

/* a row, its cells' paragraphs from a (they're laid already): where it ends. till: each row's; cut: it can go on from this page to the next; under: what the first row takes, when it's on every page */
static void row_place(Doc *d, const Table *t, int table, int r, int a, int z, float need, float *y, int *page, Till *till, float under, int copy, int cut)
{
	float x0 = (float)d->page.left + table_x(t, (float)(d->page.w - d->page.left - d->page.right)), from = *y, pad = (float)t->pad / 20;
	int first = *page, flow = need > (cut ? foot_of(*page) - *y : foot_of(*page) - top_of(*page));
	Till low = {first, from + (flow ? 0 : need)};
	if (!flow)
		low_at(first, from + need);
	for (int i = a; i < z;) {
		int c = d->text[BODY].p[i].col, k = i;
		while (k < z && d->text[BODY].p[k].col == c)
			k++;
		float x = x0 + pad, cy = from;
		for (int q = 0; q < c && q < t->cols; q++)
			x += (float)t->width[q] / 20;
		const CellLook *cl = c < t->cols ? cell_of(t, r, c) : NULL;
		if (cl && cl->valign && !flow && cl->down == 1)
			cy += cell_down(d, &d->text[BODY], i, k, cl->valign, need);
		int over = !copy && cl && cl->down > 1, pg = cell_flow(d, i, k, x, &cy, first, flow || over, over ? under : 0, copy);
		if (over)
			till_at(&till[r + cl->down - 1 < t->rows ? r + cl->down - 1 : t->rows - 1], pg, cy);
		else if (flow)
			till_at(&low, pg, cy);
		i = k;
	}
	if (!copy)
		till_at(&low, till[r].page, till[r].y);
	for (int c = 0; c < t->cols; c++) {
		const CellLook *cl = cell_of(t, r, c);
		float x = x0, w = 0;
		if (cl->gone == 1)   /* (beside another, over it) */
			continue;
		for (int q = 0; q < c; q++)
			x += (float)t->width[q] / 20;
		for (int q = c; q < t->cols && q < c + cl->across; q++)
			w += (float)t->width[q] / 20;
		for (int pg = first; pg <= low.page; pg++) {
			float a0 = pg == first ? from : top_of(pg), z0 = pg == low.page ? low.y : foot_of(pg);
			box_add(&lay.body, (Box){table, r, c, pg, pg == first, pg == low.page, x, a0, w, z0 - a0});
		}
	}
	*y = low.y, *page = low.page;
}

/* a table's row, down past what's in its way (beside it there's no room, for a table) */
static float past(int page, float y, float h, float x, const Table *t)
{
	float w = 0, was = y;
	for (int c = 0; c < t->cols; c++)
		w += (float)t->width[c] / 20;
	for (int i = 0, k = 0; i < nzone && k < 1000; i++)
		if (in_way(&zone[i], page, y, h) && zone[i].x0 < x + w && zone[i].x1 > x)
			y = zone[i].y1, i = -1, k++;
	return y < foot_of(page) ? y : was;
}

static int table_place(Doc *d, int i, float *y, int *page)   /* (the paragraph after it) */
{
	Text *b = &d->text[BODY];
	int id = b->p[i].table, end = i;
	const Table *t = d->table[id - 1];
	while (end < b->n && b->p[end].table == id)
		end++;
	static int *at;
	static float *need;
	static Till *till;
	static int cat;
	if (t->rows + 1 > cat)
		at = grown(at, (size_t)(cat = t->rows * 2 + 8) * sizeof *at), need = grown(need, (size_t)cat * sizeof *need), till = grown(till, (size_t)cat * sizeof *till);
	rows_lay(d, b, t, i, end, *page, at, need);
	int heads = t->head && need[0] < (foot_of(*page) - top_of(*page)) / 3;
	for (int r = 0; r < t->rows; r++)
		till[r] = (Till){-1, 0};
	for (int r = 0; r < t->rows; r++) {
		if (nzone)
			*y = past(*page, *y, need[r], (float)d->page.left + table_x(t, (float)(d->page.w - d->page.left - d->page.right)), t);
		float notes = 0, least = 0;
		int cut = 0;
		for (int k = at[r]; k < at[r + 1]; k++) {
			float some;
			cut |= ((const Laid *)b->p[k].laid)->cut;
			if (!noted)
				continue;
			notes += notes_tall(d, &b->p[k], 0, b->p[k].n, &some);
			least = some > least ? some : least;
		}
		if (notes > 0)
			notes = (notes > (foot_all(*page) - top_of(*page)) * 0.4f ? least : notes) + RULE;
		if (*y + need[r] + notes > foot_of(*page) && *y > top_of(*page) + 1 && ((need[r] <= foot_of(*page) - top_of(*page) && !cut) || *y > foot_of(*page) - 40)) {
			++*page, *y = top_of(*page);
			if (heads && r > 0)
				row_place(d, t, id, 0, at[0], at[1], need[0], y, page, till, 0, 1, 0);
		}
		row_place(d, t, id, r, at[r], at[r + 1], need[r], y, page, till, heads && r > 0 ? need[0] : 0, 0, cut);
	}
	return end;
}

static int same_kind(const Doc *d, const Para *a, const Para *b)   /* (no room between them) */
{
	const Set *x = &d->set[a->set], *y = &d->set[b->set];
	return x->tight && y->tight && x->style == y->style && !a->table && !b->table;
}

/* ---------- shapes on their pages ---------- */

static void put_push(Put p)
{
	if (lay.nput == lay.cput)
		lay.put = grown(lay.put, (size_t)(lay.cput = lay.cput ? lay.cput * 2 : 16) * sizeof *lay.put);
	lay.put[lay.nput++] = p;
}

static float across(float a, float z, float w, int at, float by)   /* (one from a to z, or from a on) */
{
	return at == AT_START ? a : at == AT_MIDDLE ? (a + z - w) / 2 : at == AT_END ? z - w : a + by;
}

/* a paragraph's shapes that have a place of their own: where they are, and what text goes round. x, w: its column; y: its top. 1: one
   that text goes round has no room left on the page, beside or under it */
static int put_floats(Doc *d, int text, int i, int page, float x, float w, float y)
{
	const Para *p = &d->text[text].p[i];
	const Sheet *g = &d->page;
	int over = 0;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		int k = d->look[p->run[r].look].drawn;
		if (!k || k > d->ndrawn || strncmp(p->t + a, OBJECT, 3) || !floats(p, d->drawn[k - 1]))
			continue;
		const Drawn *o = d->drawn[k - 1];
		const Laid *l = p->laid;
		int n = l ? line_of(l, a, 0) : 0;
		float sw = (float)o->s->w, sh = within(d, k, page < 0 ? 0 : page).h, ly = y, lx = x + (l && (o->hof == OF_LINE) ? line_x(d, p, l, n, a) : 0), pw = (float)g->w, ph = (float)g->h;
		for (int q = 0; l && q < n && !l->round; q++)
			ly += l->line[q].h;
		const float h0[] = {0, (float)g->left, x, lx, 0, pw - (float)g->right}, h1[] = {pw, pw - (float)g->right, x + w, lx, (float)g->left, pw};
		const float v0[] = {0, (float)g->top, y, ly, 0, ph - (float)g->bottom}, v1[] = {ph, ph - (float)g->bottom, y + sh, ly + sh, (float)g->top, ph};
		float px = across(h0[o->hof], h1[o->hof], sw, o->hat, (float)o->s->x), py = across(v0[o->vof], v1[o->vof], sh, o->vat, (float)o->s->y);
		if ((o->vof == OF_TEXT || o->vof == OF_LINE) && py + sh > ph)   /* (it stays on its page) */
			py = ph - sh < 0 ? 0 : ph - sh;
		put_push((Put){k, text, i, a, page, 1, o->go == BEHIND ? 0 : 2, lay.nput, o->z, px, py, sw, sh, 0, sh});
		if (o->go != AROUND && o->go != ABOVE_BELOW)
			continue;
		over |= py < y && (o->vof == OF_TEXT || o->vof == OF_LINE) && o->s->y >= 0;
		if (nzone == czone)
			zone = grown(zone, (size_t)(czone = czone ? czone * 2 : 16) * sizeof *zone);
		double t = o->s->turn * M_PI / 180, bw = (fabs(sw * cos(t)) + fabs(sh * sin(t)) - sw) / 2, bh = (fabs(sw * sin(t)) + fabs(sh * cos(t)) - sh) / 2;   /* (a turned one: the box about it) */
		zone[nzone++] = (Zone){page < 0 ? -1 : i, page, px - o->room[0] - (float)bw, py - o->room[1] - (float)bh, px + sw + o->room[2] + (float)bw, py + sh + o->room[3] + (float)bh, o->side, o->go == ABOVE_BELOW, (uint8_t)(page < 0 ? (text - HEADER) / 2 : 0), (o->vof == OF_TEXT || o->vof == OF_LINE) && py > y - 0.5f};
	}
	return over;
}

/* where on its pages a place in a table in a cell is, y down it: in one of its parts (lay.put, from a to z) */
static const Put *part_at(int a, int z, float y)
{
	for (int i = a; i < z; i++)
		if (y < lay.put[i].to - 0.05f || i == z - 1)
			return &lay.put[i];
	return NULL;
}

/* a text laid out by itself, that's all in one place or in those parts: where its lines and cells are on its pages */
static void parts_places(Doc *d, int text, int a, int z, int page, Places *o)
{
	const Within in = within(d, drawn_with(d, text), page < 0 ? 0 : page);
	(void)block(d, text, in.w, page < 0 ? 0 : page, o);
	for (int i = 0; i < o->nspot; i++) {
		const Put *q = part_at(a, z, o->spot[i].y);
		o->spot[i].page = q->page < 0 ? page : q->page, o->spot[i].x += q->x + in.x, o->spot[i].y += q->y + in.y - q->from;
	}
	for (int i = 0; i < o->nbox; i++) {
		const Put *q = part_at(a, z, o->box[i].y + 0.1f);
		o->box[i].page = q->page < 0 ? page : q->page, o->box[i].x += q->x + in.x, o->box[i].y += q->y + in.y - q->from;
	}
}

static void put_within(Doc *d, int text, int a, int z, int only);

/* those that are in a paragraph's lines, by where the text's lines are (all of them, in a table: its paragraphs' places are known once
   it's all there); and what's in the tables among them. only: nothing but those */
static void put_inline(Doc *d, int text, int i, const Places *o, int only)
{
	const Para *p = &d->text[text].p[i];
	const Laid *l = p->laid;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		int k = d->look[p->run[r].look].drawn, cells = k && k <= d->ndrawn && cells_of(d, k);
		if (!k || k > d->ndrawn || strncmp(p->t + a, OBJECT, 3) || (only && !cells) || floats(p, d->drawn[k - 1]))
			continue;
		int from = lay.nput;
		for (int n = l->cut ? 0 : line_of(l, a, 0); n < l->nline; n++) {
			const Spot *q = &o->spot[o->first[i] + n];
			int page = q->page;
			float sw = drawn_wide(d, k), sh = l->cut ? l->line[n].h : within(d, k, page < 0 ? 0 : page).h, a0 = line_x(d, p, l, n, a), a1 = line_x(d, p, l, n, a + 3), top = l->cut ? l->line[n].skip : 0;
			put_push((Put){k, text, i, a, page, 0, 1, lay.nput, 0, q->x + (a0 < a1 ? a0 : a1), q->y + l->line[n].asc - sh, sw, sh, top, top + sh});
			if (!l->cut)
				break;
		}
		if (cells)
			put_within(d, d->drawn[k - 1]->text, from, lay.nput, 0);
	}
}

/* what's in a text that has a place of its own on the pages: a table in a cell in those parts, a shape's, a note's (a -1) */
static void put_within(Doc *d, int text, int a, int z, int only)
{
	int some = 0;
	for (int i = 0; i < d->text[text].n; i++)
		for (int r = 0; r < d->text[text].p[i].nrun; r++)
			some |= d->look[d->text[text].p[i].run[r].look].drawn;
	if (!some)
		return;
	Places o = {0};
	if (a < 0)
		note_places(d, text, &o);
	else
		parts_places(d, text, a, z, lay.put[a].page, &o);
	lay_writing++;
	for (int i = 0; i < d->text[text].n; i++)
		put_inline(d, text, i, &o, only);
	lay_writing--;
	places_free(&o);
}

static void zones_drop(int p)   /* (a paragraph's; those there from the last time are where it was then) */
{
	int k = 0;
	for (int i = 0; i < nzone; i++)
		if (zone[i].p != p)
			zone[k++] = zone[i];
	nzone = k;
}

/* a paragraph of the body, with its shapes, among those that are there: its lines, round what's in the way */
static Laid *put_para(Doc *d, int i, float w, int *page, float *y, const char *label, Laid *l)
{
	Para *p = &d->text[BODY].p[i];
	for (int again = 0; again < 2; again++) {
		int had = lay.nput, round = 0;
		float h = l->line[0].h;
		zones_drop(i);
		if (l->round)   /* (as it is with nothing in its way, to begin with) */
			free(p->laid), p->laid = NULL, l = laid(d, p, w, *page, label), h = l->line[0].h;
		if (put_floats(d, BODY, i, *page, (float)d->page.left, w, *y) && !again && *y > top_of(*page) + 0.5f) {   /* (and the paragraph goes with it) */
			lay.nput = had, ++*page, *y = top_of(*page);
			continue;
		}
		for (int k = 0; k < nzone; k++)
			round |= in_way(&zone[k], *page, *y, l->height) || (*y + l->height > foot_of(*page) && (zone[k].page > *page || zone[k].page < 0));
		if (!round)
			break;
		lay_flow = (Flow){1, *page, (float)d->page.left, *y, h};
		if (noted) {
			float least, notes = notes_tall(d, p, 0, p->n, &least), most = (foot_of(*page) - top_of(*page)) * 0.4f;
			held = notes > most ? least : notes, held += notes > 0 ? RULE : 0, held_on = *page;
		}
		l = laid(d, p, w, *page, label);
		held = 0;
		if (!l->line[0].turn || again || *y <= top_of(*page) + 0.5f)
			break;
		lay.nput = had, ++*page, *y = top_of(*page);   /* (all of it goes to the next page: and what's with it) */
	}
	return l;
}

static void put_margins(Doc *d)   /* (the header's and the footer's) */
{
	zones_drop(-1);
	for (int t = HEADER; t < TEXTS; t++) {
		if (!margin_there(d, t))
			continue;
		float w, h, y = lay_margin(d, t, &w, &h);
		Places o = {0};
		(void)block(d, t, w, 0, &o);
		for (int i = 0; i < o.nspot; i++)
			o.spot[i].page = -1, o.spot[i].x += (float)d->page.left, o.spot[i].y += y;
		for (int i = 0; i < d->text[t].n; i++) {
			const Spot *q = &o.spot[o.first[i]];
			put_floats(d, t, i, -1, q->x, ((Laid *)d->text[t].p[i].laid)->width, q->y), put_inline(d, t, i, &o, 0);
		}
		places_free(&o);
	}
}

static int lower(const void *a, const void *b)
{
	const Put *x = a, *y = b;
	return x->layer != y->layer ? x->layer - y->layer : x->z != y->z ? (x->z < y->z ? -1 : 1) : x->order - y->order;
}

static void place_all(Doc *d)
{
	Text *b = &d->text[BODY];
	float w, h, y;
	int page = 0;
	first_own = d->page.other_first, even_own = d->page.other_even;
	for (int k = 0; k < 3; k++) {
		int hd = HEADER + 2 * k, ft = FOOTER + 2 * k;
		float top = (float)d->page.top, foot = (float)(d->page.h - d->page.bottom), m = lay_margin(d, hd, &w, &h);
		top = m + h + 4 > top && (d->text[hd].n > 1 || d->text[hd].p[0].n) ? m + h + 4 : top;
		m = lay_margin(d, ft, &w, &h);
		foot = m - 4 < foot && (d->text[ft].n > 1 || d->text[ft].p[0].n) ? m - 4 : foot;
		body_of[k].top = top, body_of[k].foot = foot < top + 40 ? top + 40 : foot;
	}
	lay.body.nspot = lay.body.nbox = lay.nput = lay.nnote = 0, label_begin(), y = top_of(0);
	nbottom = nwait = 0, noted = NULL;
	for (int i = 0; i < d->nnote; i++)
		if (d->note[i].there)
			(void)block(d, d->note[i].text, text_w(d), 0, NULL), noted = d;
	if (d->ndrawn)
		put_margins(d);
	if (b->n + 1 > lay.body.cfirst)
		lay.body.first = grown(lay.body.first, (size_t)(lay.body.cfirst = b->n * 3 / 2 + 64) * sizeof *lay.body.first);
	for (int i = 0; i < b->n;) {
		Para *p = &b->p[i];
		if (p->table && p->table <= d->ntable) {
			int from = i;
			i = table_place(d, i, &y, &page);
			for (int k = from; k < i && d->ndrawn; k++) {
				const Spot *q = &lay.body.spot[lay.body.first[k]];
				int on = q->page;
				float qx = q->x, qy = q->y;
				zones_drop(k), put_floats(d, BODY, k, on, qx, ((Laid *)b->p[k].laid)->width, qy), put_inline(d, BODY, k, &lay.body, 0);
			}
			continue;
		}
		const Set *s = &d->set[p->set];
		char label[sizeof ((Laid *)0)->label];
		label_next(d, s, label, sizeof label);
		Laid *l = laid(d, p, w, page, label);
		if (s->breaks && (i > 0) && (y > top_of(page) || lay.body.nspot))
			page++, y = top_of(page);
		float before = y > top_of(page) + 0.5f || !lay.body.nspot || s->breaks ? (float)s->before / 20 : 0;
		if (i > 0 && y > top_of(page) + 0.5f && !b->p[i - 1].table) {   /* (between two: the larger of what each asks for, as Word has it) */
			float after = (float)d->set[b->p[i - 1].set].after / 20;
			before = same_kind(d, &b->p[i - 1], p) ? 0 : d->adds ? before : before > after ? before - after : 0;
		}
		/* what must stay with it: all of it, or its first two lines; and, of one kept with the next, those of the next */
		float must = before;
		for (int k = 0; k < l->nline && (k < 2 || s->whole || l->nline == 3 || s->keep); k++)
			must += l->line[k].h;
		for (int q = i, n = 0; d->set[b->p[q].set].keep && q + 1 < b->n && n < 12; q++, n++) {
			Para *nx = &b->p[q + 1];
			const Laid *o = nx->table ? NULL : laid(d, nx, w, page, nx->laid ? ((Laid *)nx->laid)->label : "");
			must += (float)(d->set[b->p[q].set].after > d->set[nx->set].before ? d->set[b->p[q].set].after : d->set[nx->set].before) / 20 + (o ? o->line[0].h + (o->nline > 1 ? o->line[1].h : 0) : 20);
		}
		if (noted && l->nline) {   /* (and their footnotes) */
			float least, notes = notes_tall(d, p, l->line[0].from, l->line[l->nline > 1 ? 1 : 0].to, &least);
			must += notes > 0 ? (notes > (foot_all(page) - top_of(page)) * 0.4f ? least : notes) + (bottom && foot_of(page) < foot_all(page) ? BETWEEN : RULE) : 0;
		}
		if (y + must > foot_of(page) + 0.05f && y > top_of(page) + 0.5f && must < foot_of(page) - top_of(page))
			page++, y = top_of(page), before = 0;
		if (l->fields && l->page != page)
			l = laid(d, p, w, page, label);
		lay.body.first[i] = lay.body.nspot;
		y += before;
		if (d->ndrawn)
			l = put_para(d, i, w, &page, &y, label, l);
		float tall = 0;
		for (int k = 0; k < l->nline && l->round; k++) {   /* (its pages turn where they did when it was laid) */
			const Line *q = &l->line[k];
			if (q->turn)
				page++, y = top_of(page);
			y += q->skip, tall = q->h > tall ? q->h : tall;
			spot_add(&lay.body, (Spot){i, k, page, 0, (float)d->page.left, y});
			notes_take(d, p, q->from, q->to, page, y + tall);
			if (!q->beside)
				y += tall, tall = 0;
		}
		for (int k = 0; k < l->nline && !l->round; k++) {
			int next = y + l->line[k].h > foot_of(page) + 0.05f && y > top_of(page) + 0.5f;
			if (!next && k == l->nline - 2 && k > 1 && y + l->line[k].h + l->line[k + 1].h > foot_of(page) + 0.05f && y > top_of(page) + 0.5f)   /* (its last line wouldn't be left alone) */
				next = 1;
			next |= noted && y > top_of(page) + 0.5f && notes_over(d, p, l->line[k].from, l->line[k].to, page, y, l->line[k].h);
			if (next)
				page++, y = top_of(page);
			spot_add(&lay.body, (Spot){i, k, page, 0, (float)d->page.left, y});
			y += l->line[k].h;
			notes_take(d, p, l->line[k].from, l->line[k].to, page, y);
		}
		if (d->ndrawn)
			put_inline(d, BODY, i, &lay.body, 0);
		if (!(i + 1 < b->n && same_kind(d, p, &b->p[i + 1])))
			y += (float)s->after / 20;
		i++;
	}
	lay.body.first[b->n] = lay.body.nspot;
	lay.pages = (noted ? notes_end(d, page, y) : page) + 1;
	noted = NULL;
	for (int i = 0; i < d->nnote && d->ndrawn; i++)   /* (the tables in cells that are in a note, or in a shape: what's there to be typed in) */
		if (d->note[i].there)
			put_within(d, d->note[i].text, -1, 0, 1);
	for (int i = 0; i < lay.nput; i++)
		if (d->drawn[lay.put[i].drawn - 1]->text && !d->drawn[lay.put[i].drawn - 1]->cells)
			put_within(d, d->drawn[lay.put[i].drawn - 1]->text, i, i + 1, 1);
}

/* all of it, again while what's in the way of the text isn't where it was the last time: a shape may be in that of what's before it */
static void placed(Doc *d)
{
	static Zone *was;
	static int cwas;
	nzone = d->ndrawn ? nzone : 0;
	for (int n = 0, more = 1; more && n < 6; n++) {
		int nwas = nzone;
		if (nwas > cwas)
			was = grown(was, (size_t)(cwas = nwas * 2) * sizeof *was);
		if (nwas)
			memcpy(was, zone, (size_t)nwas * sizeof *was);
		int k = 0;
		for (int i = 0; i < nzone; i++)
			if (!zone[i].below)
				zone[k++] = zone[i];
		nzone = k, k = 0;
		place_all(d);
		for (int i = 0; i < nzone; i++)   /* (those of paragraphs that aren't there now) */
			if (zone[i].p < d->text[BODY].n)
				zone[k++] = zone[i];
		nzone = k, more = nzone != nwas;
		for (int i = 0; i < nzone && !more; i++)
			more = zone[i].page != was[i].page || zone[i].p != was[i].p || fabsf(zone[i].x0 - was[i].x0) > 0.5f || fabsf(zone[i].x1 - was[i].x1) > 0.5f || fabsf(zone[i].y0 - was[i].y0) > 0.5f || fabsf(zone[i].y1 - was[i].y1) > 0.5f;
	}
}

void lay_out(Doc *d)
{
	if (lay.edits == d->edits)
		return;
	int was = lay.pages;
	notes_count(d);
	placed(d);
	if (lay.pages != was)   /* (what says how many there are) */
		placed(d);
	if (lay.nput > 1)
		qsort(lay.put, (size_t)lay.nput, sizeof *lay.put, lower);
	lay.edits = d->edits;
}

void lay_free(void)
{
	free(lay.body.spot), free(lay.body.box), free(lay.body.first), free(lay.put), free(lay.note);
	nzone = 0;
	memset(&lay, 0, sizeof lay);
	lay.edits = -1;
}

/* ---------- places ---------- */

const Put *lay_put(const Doc *d, int text)
{
	for (int i = 0; text >= TEXTS && i < lay.nput; i++)
		if (d->drawn[lay.put[i].drawn - 1]->text == text)
			return &lay.put[i];
	return NULL;
}

int lay_under(const Doc *d, int text)
{
	for (const Put *p; text >= TEXTS; text = p->text)
		if (!(p = lay_put(d, text)))
			return BODY;
	return text;
}

int margin_first(int text)
{
	int k = (text - HEADER) / 2;
	for (int i = 0; i < lay.pages && i < 3; i++)
		if (kind_of(i) == k)
			return i;
	return -1;
}

int put_on(const Doc *d, const Put *p, int page) { return p->page == page || (p->page < 0 && margin_text(d, p->text & 1 ? HEADER : FOOTER, page) == p->text); }

const Places *lay_at(Doc *d, int text, int page)
{
	static Places o;
	float w, h, x, y;
	if (text == BODY)
		return &lay.body;
	if (note_with(d, text)) {
		note_places(d, text, &o);
		return &o;
	}
	const Put *q = cells_of(d, drawn_with(d, text)) ? lay_put(d, text) : NULL;
	if (q) {
		int a = (int)(q - lay.put), z = a;
		while (z < lay.nput && lay.put[z].drawn == q->drawn)
			z++;
		parts_places(d, text, a, z, page, &o);
		return &o;
	}
	x = lay_left(d, text), y = lay_margin(d, text, &w, &h);
	(void)block(d, text, w, page, &o);
	for (int i = 0; i < o.nspot; i++)
		o.spot[i].page = page, o.spot[i].x += x, o.spot[i].y += y;
	for (int i = 0; i < o.nbox; i++)
		o.box[i].page = page, o.box[i].x += x, o.box[i].y += y;
	return &o;
}

float lay_left(const Doc *d, int text)
{
	const Put *p = lay_put(d, text);
	return text < TEXTS || note_with(d, text) ? (float)d->page.left : (p ? p->x : 0) + within((Doc *)d, drawn_with(d, text), 0).x;
}
