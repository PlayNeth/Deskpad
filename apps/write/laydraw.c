/* Pages drawn (lay.h): their lines, boxes, shapes and notes. */
#include "layin.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- drawn ---------- */

static RGB paled(uint32_t c, float pale)
{
	RGB k = c == AUTO_COLOR ? (RGB){0, 0, 0} : (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	if (pale > 0)
		k.r = (unsigned char)(k.r + (float)(255 - k.r) * pale), k.g = (unsigned char)(k.g + (float)(255 - k.g) * pale), k.b = (unsigned char)(k.b + (float)(255 - k.b) * pale);
	return k;
}

static uint32_t paler(uint32_t c, float pale)
{
	RGB k = paled(c, pale);
	return (uint32_t)k.r << 16 | (uint32_t)k.g << 8 | k.b;
}

extern const uint32_t *pic_pixels(Pic *p);

/* what's behind the words being drawn (a cell's fill, a paragraph's): those with no colour of their own are white on a dark one */
static uint32_t ground = AUTO_COLOR;
static int dark(uint32_t c) { return c != AUTO_COLOR && (c >> 16 & 255) * 77 + (c >> 8 & 255) * 151 + (c & 255) * 28 < 60 * 256; }
/* someone's changes, in their own colour: what they put in under a line, what they took out under one through it */
static uint32_t rev_ink(const Doc *d, uint16_t rev)
{
	static const uint32_t hue[] = {0xc00000, 0x1f5fbf, 0x2e7d32, 0x7b1fa2, 0xb35900, 0x00798c};
	return hue[d->rev[rev - 1].hue % 6];
}

static uint32_t ink(const Doc *d, const Look *l)
{
	return l->rev && l->rev <= d->nrev ? rev_ink(d, l->rev) : l->color != AUTO_COLOR ? l->color : l->link ? 0x0563c1 : dark(l->back != AUTO_COLOR ? l->back : ground) ? 0xffffff : AUTO_COLOR;
}

static int together = 1;                 /* (how many of the lines of a table in a cell are one under the other, from the one that's drawn) */
static int typing;                       /* (the text that's being typed in: a turned shape stands upright while its is) */
static void block_draw(Paper *pp, Doc *d, int text, float x, float y, float w, int page, float pale, float till);
static void part_draw(Paper *pp, Doc *d, int text, float x, float y, float w, float from, float to, int in, int page, float pale);

/* a shape, its corner at x, y, with what's written in it */
static void drawn_draw(Paper *pp, Doc *d, int drawn, float x, float y, int page, float pale)
{
	const Drawn *w = d->drawn[drawn - 1];
	Shape s = *w->s;
	const Within in = within(d, drawn, page);
	uint32_t under = ground;
	s.h = in.h;
	if (pale > 0) {
		s.fill.c = paler(s.fill.c, pale), s.line = s.line == AUTO_COLOR ? AUTO_COLOR : paler(s.line, pale);
		for (int i = 0; i < s.fill.nstop; i++)
			s.fill.stop[i].c = paler(s.fill.stop[i].c, pale);
	}
	paper_push(pp, x, y, 1, w->text && typing == w->text ? 0 : s.turn, s.w, s.h);
	if (w->kept)
		kept_draw(pp, d, d->kept[w->kept - 1], s.w, s.h);
	else
		shape_paint(pp, d, &s);
	if (s.fill.kind && s.fill.kind != PAINT_PIC && s.fill.clear < 50 && !geom_open(s.geom))
		ground = s.fill.kind == PAINT_SOLID || !s.fill.nstop ? w->s->fill.c : w->s->fill.stop[s.fill.nstop / 2].c;
	if (w->text)   /* (what doesn't go in it isn't seen, till it's typed in) */
		block_draw(pp, d, w->text, in.x, in.y, in.w, page, pale, s.fit == FIT_GROW || typing == w->text ? 1e9f : s.h);
	paper_pop(pp);
	ground = under;
}

/* the same of what isn't letters: a line under it, or one across */
static void rev_line(Paper *pp, const Doc *d, uint16_t rev, double x, double base, double w, double h, float pale)
{
	paper_fill(pp, x, rev_gone(d, rev) ? base - h / 2 - 0.75 : base + 1, w, 1.5, paled(rev_ink(d, rev), pale));
}

/* whether something in a line was put in or taken out, or the paragraph's end was, on its last */
static int rev_line_has(const Doc *d, const Para *p, const Laid *l, int line)
{
	int some = p->rev && line == l->nline - 1;
	for (int i = 0; i < l->line[line].npiece && !some; i++)
		some = d->look[l->piece[l->line[line].piece + i].look].rev;
	return some;
}

void lay_line_draw(Paper *pp, Doc *d, const Para *p, const Laid *l, int line, float x, float y, int page, float pale)
{
	const Line *n = &l->line[line];
	float base = y + n->asc;
	for (int i = 0; i < n->npiece; i++) {   /* (what's behind, first) */
		const Piece *q = &l->piece[n->piece + i];
		if (d->look[q->look].back != AUTO_COLOR && !(q->kind == P_TAB && p->t[q->from] == '\n')) {   /* (as tall as its own letters) */
			Face *f;
			double size, rise;
			look_face(&d->look[q->look], &f, &size, &rise);
			size = d->look[q->look].size / 2.0;
			paper_fill(pp, x + q->x, base - face_ascent(f, size), q->w, face_height(f, size), paled(d->look[q->look].back, pale));
		}
	}
	if (!line && *l->label) {
		Look k = d->look[p->nrun ? p->run[0].look : p->look];
		Face *f;
		double size, rise;
		k.flags &= (uint16_t)~(L_UNDER | L_STRIKE | L_SUP | L_SUB);
		look_face(&k, &f, &size, &rise);
		paper_text(pp, f, size, x + l->label_x, base, paled(ink(d, &k), pale), l->label, (int)strlen(l->label));
	}
	for (int i = 0; i < n->npiece; i++) {
		const Piece *q = &l->piece[n->piece + i];
		const Look *k = &d->look[q->look];
		const char *t = p->t + q->from;
		char up[1024];
		int len = q->to - q->from, u;
		Face *f;
		double size = 0, rise = 0;
		RGB c = paled(ink(d, k), pale);
		if (q->kind == P_TAB) {
			if (q->dots) {
				look_face(k, &f, &size, &rise);
				float dw = (float)face_width(f, size, ".", 1) * 1.6f;
				for (float at = ceilf((q->x + 2) / dw) * dw; at < q->x + q->w - dw; at += dw)
					paper_text(pp, f, size, x + at, base, c, ".", 1);
			}
		} else if (k->drawn && q->kind == P_OBJECT) {
			if (k->rev)
				rev_line(pp, d, k->rev, x + q->x, base, q->w, n->asc, pale);
			if (cells_of(d, k->drawn)) {   /* (a table in a cell: what this line is of it) */
				const Within in = within(d, k->drawn, page);
				int e = line;   /* (this line's part of it, and those with it) */
				while (l->cut && e + 1 < l->nline && e + 1 < line + together)
					e++;
				float from = l->cut ? n->skip : 0, to = l->cut ? l->line[e].skip + l->line[e].h : in.h;
				part_draw(pp, d, d->drawn[k->drawn - 1]->text, x + q->x + in.x, l->cut ? y : base - in.h, in.w, from, to, page, page, pale);
			} else if (k->drawn <= d->ndrawn && !floats(p, d->drawn[k->drawn - 1]))
				drawn_draw(pp, d, k->drawn, x + q->x, base - within(d, k->drawn, page).h, page, pale);
			continue;
		} else if (k->pic && q->kind == P_OBJECT) {
			Pic *im = &d->pic[k->pic - 1];
			const uint32_t *px = pic_pixels(im);
			if (px)
				paper_image(pp, x + q->x, base - k->ph / 20.0, k->pw / 20.0, k->ph / 20.0, px, im->w, im->h);
			else {
				double a = x + q->x, b = base - k->ph / 20.0, xy[] = {a, b, a + k->pw / 20.0, b, a + k->pw / 20.0, base, a, base};
				paper_lines(pp, xy, 4, 1, 0.75, paled(0xa0a0a0, pale));
			}
			if (k->rev)
				rev_line(pp, d, k->rev, x + q->x, base, q->w, k->ph / 20.0, pale);
			continue;
		} else {
			if (q->kind == P_OBJECT && k->field)
				len = said(d, k, page, up, sizeof up), t = up;
			look_face(k, &f, &size, &rise);
			if (is_small(k, t, len))
				size *= 0.8;
			static char caps[1024];
			if ((u = look_text(k, t, len, caps, sizeof caps)) >= 0)
				t = caps, len = u;
			paper_text(pp, f, size, x + q->x, base - rise, c, t, len);
		}
		const int put = k->rev && !rev_gone(d, k->rev), out = k->rev && !put;
		if ((k->flags & (L_UNDER | L_STRIKE) || k->link || k->rev) && !(q->kind == P_TAB && p->t[q->from] == '\n')) {
			double th = k->size / 2.0 / 16, w = q->w;
			if (i == n->npiece - 1 && q->kind == P_TEXT && !(q->level & 1))   /* (not under the spaces at its end) */
				for (int e = q->to; e > q->from && p->t[e - 1] == ' '; e--)
					w = look_width(k, p->t + q->from, e - 1 - q->from);
			th = th < 0.5 ? 0.5 : th;
			if (k->flags & L_UNDER || k->link || put)
				paper_fill(pp, x + q->x, base - rise + k->size / 2.0 * 0.1, w, th, c);
			if (k->flags & L_STRIKE || out)
				paper_fill(pp, x + q->x, base - rise - k->size / 2.0 * 0.27, w, th, c);
		}
		if (k->link && !paper_on_screen(pp))
			paper_link(pp, x + q->x, y, q->w, n->h, d->word[k->link]);
	}
}

static void behind(Paper *pp, const Set *s, float x, float y, float w, float h, int last, float pale)
{
	float a = (float)(s->rtl ? s->right : s->left) / 20, z = w - (float)(s->rtl ? s->left : s->right) / 20;
	if (s->fill != AUTO_COLOR)
		paper_fill(pp, x + a - 2, y, z - a + 4, h + 0.2, paled(s->fill, pale));
	if (s->rule != AUTO_COLOR && last)
		paper_fill(pp, x + a, y + h + 1, z - a, 0.75, paled(s->rule, pale));
}

/* the shapes with a place of their own that are with a text: those behind it, or those over it */
static void puts_draw(Paper *pp, Doc *d, int text, int page, int over, float pale)
{
	for (int i = 0; i < lay.nput; i++) {
		const Put *q = &lay.put[i];
		if (q->text == text && q->floats && (q->layer == 2) == over && put_on(d, q, page))
			drawn_draw(pp, d, q->drawn, q->x, q->y, page, pale);
	}
}

/* the tables' cells that are on a page, from x, y: what fills them; and (over: the text's drawn by then) their lines */
static void boxes_draw(Paper *pp, const Doc *d, const Places *o, int page, float x, float y, int over, float pale, int all)
{
	for (int i = 0; i < o->nbox; i++) {
		const Box *b = &o->box[i];
		if (b->page != page)
			continue;
		const Table *t = d->table[b->table - 1];
		const CellLook *c = cell_of(t, b->r, b->c);
		double x0 = x + b->x, y0 = y + b->y, x1 = x0 + b->w, y1 = y0 + b->h, w = t->line / 8.0;
		if (!over) {
			if (c->fill != AUTO_COLOR)
				paper_fill(pp, x0, y0, b->w, b->h, paled(c->fill, pale));
			continue;
		}
		RGB k = paled(t->line ? t->color : 0xc0c0c0, pale);
		int kind = LINE_SOLID;
		if (!t->line) {
			if (!paper_on_screen(pp) || !all)
				continue;
			w = 0.5, kind = LINE_DOTTED;   /* (there, but not printed) */
		}
		if (c->gone != 2)
			paper_line(pp, x0, y0, x1, y0, w, kind, k);
		int below = b->r + 1 < t->rows ? cell_of(t, b->r + 1, b->c)->gone == 2 : 0;
		if (!below || !b->last)
			paper_line(pp, x0, y1, x1, y1, w, kind, k);
		paper_line(pp, x0, y0, x0, y1, w, kind, k), paper_line(pp, x1, y0, x1, y1, w, kind, k);
	}
}

/* its lines that are on a page, from x, y; till: how far down */
static void spots_draw(Paper *pp, Doc *d, int text, const Places *o, int page, float x, float y, float pale, float till)
{
	uint32_t own = ground;
	for (int i = 0; i < o->nspot; i++) {   /* (all of them: a long row's cells go from page to page and back) */
		const Spot *s = &o->spot[i];
		if (s->page != page || y + s->y > till)
			continue;
		const Para *p = &d->text[text].p[s->p];
		const Laid *l = p->laid;
		const Set *set = &d->set[p->set];
		if (set->fill != AUTO_COLOR || set->rule != AUTO_COLOR)
			behind(pp, set, x + s->x, y + s->y, l->width, l->line[s->line].h, s->line == l->nline - 1, pale);
		const CellLook *c = p->table ? cell_of(d->table[p->table - 1], p->row, p->col) : NULL;
		if (d->nrev && text == BODY && rev_line_has(d, p, l, s->line))   /* (a bar beside it, in the margin) */
			paper_fill(pp, d->page.left > 24 ? d->page.left - 16 : 4, y + s->y, 0.75, l->line[s->line].h + 0.2, paled(0x606060, pale));
		ground = set->fill != AUTO_COLOR ? set->fill : c && c->fill != AUTO_COLOR ? c->fill : own;
		together = 1;
		while (l->cut && i + 1 < o->nspot && o->spot[i + 1].p == s->p && o->spot[i + 1].page == page && o->spot[i + 1].line == o->spot[i].line + 1)   /* (a table in a cell: all of it that's here at once) */
			together++, i++;
		lay_line_draw(pp, d, p, l, s->line, x + s->x, y + s->y, page, pale);
	}
	ground = own;
}

static int outlined = 1;                 /* (tables with no lines show where they are: not on a page that's shown as it prints) */
static void block_draw(Paper *pp, Doc *d, int text, float x, float y, float w, int page, float pale, float till)
{
	Places o = {0};
	(void)block(d, text, w, page, &o);
	lay_writing += text >= TEXTS;
	boxes_draw(pp, d, &o, 0, x, y, 0, pale, outlined);
	for (int i = 0; i < o.nspot; i++)
		o.spot[i].page = page;
	spots_draw(pp, d, text, &o, page, x, y, pale, till);
	boxes_draw(pp, d, &o, 0, x, y, 1, pale, outlined);
	lay_writing -= text >= TEXTS;
	places_free(&o);
}

/* what's from there to there of a text, down it, as it is laid out by itself (as if on the page in): at x, y */
static void part_draw(Paper *pp, Doc *d, int text, float x, float y, float w, float from, float to, int in, int page, float pale)
{
	Places o = {0};
	int n = 0;
	(void)block(d, text, w, in, &o);
	for (int k = 0; k < o.nspot; k++)
		o.spot[k].page = o.spot[k].y > from - 0.05f && o.spot[k].y < to - 0.05f ? page : -1;
	for (int k = 0; k < o.nbox; k++) {   /* (a row that goes on from one page to the next: as much of it as is here) */
		Box b = o.box[k];
		float a = b.y > from ? b.y : from, z = b.y + b.h < to ? b.y + b.h : to;
		if (z > a + 0.05f)
			b.last = b.y + b.h <= to + 0.05f, b.y = a, b.h = z - a, b.page = page, o.box[n++] = b;
	}
	o.nbox = n, y -= from;
	lay_writing++;
	boxes_draw(pp, d, &o, page, x, y, 0, pale, outlined);
	spots_draw(pp, d, text, &o, page, x, y, pale, 1e9f);
	boxes_draw(pp, d, &o, page, x, y, 1, pale, outlined);
	lay_writing--;
	places_free(&o);
}

/* a page's notes, each part under the line that parts them from the text, or the last: a longer one when they go on from the page before */
static void notes_draw(Paper *pp, Doc *d, int page, float pale)
{
	for (int i = 0; i < lay.nnote; i++) {
		const NotePart *q = &lay.note[i];
		if (q->page != page)
			continue;
		float x = (float)d->page.left, w = text_w(d);
		if (q->first)
			paper_fill(pp, x, q->y - RULE / 2.0, q->from > 0 || w < 144 ? w : 144, 0.5, paled(0x000000, pale));
		part_draw(pp, d, q->text, x, q->y, w, q->from, q->to, 0, page, pale);
	}
}

static void margin_draw(Paper *pp, Doc *d, int text, int page, int only)
{
	float w, h, y = lay_margin(d, text, &w, &h);
	float pale = only == BODY || (only > BODY && (only - HEADER) / 2 != (text - HEADER) / 2) ? 0.5f : 0;   /* (one that's typed in, and the other there is on its page, aren't) */
	puts_draw(pp, d, text, page, 0, pale);
	block_draw(pp, d, text, (float)d->page.left, y, w, page, pale, 1e9f);
	puts_draw(pp, d, text, page, 1, pale);
}

void lay_draw(Paper *pp, Doc *d, int page, int only)
{
	typing = only, outlined = only >= 0;
	only = only >= TEXTS ? lay_under(d, only) : only;
	float body = only > BODY ? 0.5f : 0;
	margin_draw(pp, d, margin_text(d, HEADER, page), page, only), margin_draw(pp, d, margin_text(d, FOOTER, page), page, only);
	puts_draw(pp, d, BODY, page, 0, body);
	boxes_draw(pp, d, &lay.body, page, 0, 0, 0, body, outlined);
	spots_draw(pp, d, BODY, &lay.body, page, 0, 0, body, 1e9f);
	boxes_draw(pp, d, &lay.body, page, 0, 0, 1, body, outlined);
	notes_draw(pp, d, page, body);
	puts_draw(pp, d, BODY, page, 1, body);
}
