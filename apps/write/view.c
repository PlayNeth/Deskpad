/* The pages on the screen: drawn, scrolled, pointed at; and the ruler over them. */
#include "../../common/i18n.h"
#include "../../common/proof.h"
#include "write.h"
#include "util.h"

#include <X11/cursorfont.h>
#include <X11/extensions/Xrender.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { GAP = 14, EDGE = 12 };            /* (between pages, beside them) */
static int sx, sy;                       /* (how far it's scrolled, pixels) */
static UiBar vbar, hbar;
static const RGB desk = {128, 128, 128}, shade = {80, 80, 80};

static int side(void) { return view->w - UI_SCROLL_W; }
static int wide(void) { return hbar.total > hbar.vis; }
static int foot(void) { return view->h - (wide() ? UI_SCROLL_W : 0); }

double scale(void)
{
	double k = 96.0 / 72;
	if (!zoom) {
		double w = (side() - 2 * EDGE) / doc->page.w;
		return w < 0.3 ? 0.3 : w;
	}
	return k * zoom / 100;
}

static int page_h(void) { return (int)(doc->page.h * scale() + 0.5); }
static int page_w(void) { return (int)(doc->page.w * scale() + 0.5); }
static int page_x(void)
{
	int x = (side() - page_w()) / 2;
	return view->x + (x < EDGE ? EDGE : x) - sx;
}
static int page_y(int p) { return view->y + GAP + p * (page_h() + GAP) - sy; }

static void down(void) { sy = vbar.first; }
static void across(void) { sx = hbar.first, ui_damage(ruler); }
static void bars(void)
{
	int tw = page_w() + 2 * EDGE;
	hbar.first = sx, hbar.vis = side(), hbar.total = tw > side() ? tw : side(), hbar.line = 40, hbar.owner = view, hbar.moved = across;
	int th = GAP + lay.pages * (page_h() + GAP);
	vbar.first = sy, vbar.vis = foot(), vbar.total = th > foot() ? th : foot(), vbar.line = 40, vbar.owner = view, vbar.moved = down;
	ui_bar_clamp(&vbar), ui_bar_clamp(&hbar);
	sx = hbar.first, sy = vbar.first;
}

/* ---------- places ---------- */

const char *margin_name(int which)
{
	static const char *const n[] = {N_("Header"), N_("Footer"), N_("First Page Header"), N_("First Page Footer"), N_("Even Page Header"), N_("Even Page Footer")};
	return is_margin(which) ? _(n[which - HEADER]) : "";
}

static int margin_page;                  /* (the page whose header or footer is being typed in) */
void margin_on(int page)
{
	const Put *q = lay_put(doc, text);
	if (note_with(doc, text)) {   /* (a note's: where it begins) */
		margin_page = page_of_note(text) < 0 ? 0 : page_of_note(text);
		return;
	}
	if (q && q->page >= 0) {   /* (a shape's: where it is) */
		margin_page = q->page;
		return;
	}
	page = page >= lay.pages ? lay.pages - 1 : page;
	page = page < 0 ? 0 : page;
	int on = lay_under(doc, text);
	if (is_margin(on) && margin_text(doc, on & 1 ? HEADER : FOOTER, page) != on) {   /* (it isn't this one's: the nearest that has it) */
		int k = page + 1 < lay.pages && margin_text(doc, on & 1 ? HEADER : FOOTER, page + 1) == on ? page + 1 : page - 1;
		page = k >= 0 && margin_text(doc, on & 1 ? HEADER : FOOTER, k) == on ? k : margin_first(on) >= 0 ? margin_first(on) : 0;
	}
	margin_page = page;
}

/* where the lines and cells of what's being typed in are, on their pages */
static const Places *places(void)
{
	lay_out(doc);
	if (text != BODY)
		margin_on(margin_page);
	return lay_at(doc, text, margin_page);
}

static const Laid *lines_of(int p)   /* (a paragraph in its lines) */
{
	(void)places();
	return para_at(p)->laid;
}

int place_of(Pos p, int end, double *x, double *y, double *h, int *page)
{
	const Para *q = para_at(p.p);
	const Places *o = places();
	const Laid *l = q->laid;
	int n = line_of(l, p.at, end);
	const Spot *s = &o->spot[o->first[p.p] + n];
	*page = s->page, *x = s->x + line_x(doc, q, l, n, p.at), *y = s->y, *h = l->line[n].h;
	return 1;
}

int page_now(void)
{
	double x, y, h;
	int p;
	place_of(caret, at_end, &x, &y, &h, &p);
	return p;
}

/* the place in the text nearest a point of a page */
Pos pos_at(int page, double x, double y, int *end)
{
	*end = 0;
	const Places *o = places();
	page = text == BODY || note_with(doc, text) || cells_now() ? page : margin_page;   /* (a table in a cell goes on from page to page, as they do) */
	const Box *in = NULL;   /* (a cell it's in, or beside) */
	for (int i = 0; i < o->nbox; i++) {
		const Box *b = &o->box[i];
		if (b->page == page && y >= b->y && y < b->y + b->h && (!in || (x >= b->x ? b->x >= in->x : 0)))
			in = b;
	}
	const Spot *best = NULL;
	double near = 1e18;
	for (int i = 0; i < o->nspot; i++) {
		const Spot *s = &o->spot[i];
		if (s->copy || s->page != page)
			continue;
		const Para *p = para_at(s->p);
		if (in ? p->table != in->table || p->row != in->r || p->col != in->c : 0)
			continue;
		const Laid *l = p->laid;
		double top = s->y, bot = top + l->line[s->line].h, d = y < top ? top - y : y >= bot ? y - bot + 0.01 : 0;
		if (!in && p->table)   /* (beside a table's row: that's its cell's) */
			d += 2;
		if (l->round && l->line[s->line].npiece) {   /* (two on one row, on either side of something: the nearer) */
			const Piece *a = &l->piece[l->line[s->line].piece], *z = a + l->line[s->line].npiece - 1;
			double from = s->x + a->x, to = s->x + z->x + z->w;
			d += (x < from ? from - x : x > to ? x - to : 0) * 1e-4;
		}
		if (d < near)
			near = d, best = s;
	}
	if (!best)   /* (nothing on it) */
		return page <= 0 ? (Pos){0, 0} : (Pos){cur()->n - 1, para_at(cur()->n - 1)->n};
	const Para *p = para_at(best->p);
	const Laid *l = p->laid;
	int a = line_at(doc, p, l, best->line, (float)(x - best->x));
	*end = best->line < l->nline - 1 && a == l->line[best->line].to;
	return (Pos){best->p, a};
}

void line_ends(Pos p, Pos *from, Pos *to)
{
	const Laid *l = lines_of(p.p);
	const Para *q = para_at(p.p);
	int n = line_of(l, p.at, at_end), e = l->line[n].to;
	if (n < l->nline - 1 && e > l->line[n].from && (q->t[e - 1] == ' ' || q->t[e - 1] == '\n'))
		e--;
	*from = (Pos){p.p, l->line[n].from}, *to = (Pos){p.p, e};
}

/* the line of a paragraph a row up or down from n, of those beside each other the one under x (-1: it has none) */
static int row_by(const Places *o, int p, const Laid *l, int n, int by, double x)
{
	if (by) {
		while (by < 0 ? n > 0 && l->line[n - 1].beside : l->line[n].beside)
			n += by;
		n += by;
	}
	if (n < 0 || n >= l->nline)
		return -1;
	while (n > 0 && l->line[n - 1].beside)
		n--;
	while (l->line[n].beside && l->line[n + 1].npiece && x >= o->spot[o->first[p] + n + 1].x + l->piece[l->line[n + 1].piece].x)
		n++;
	return n;
}

int line_out;                            /* (there was no line there to step to) */
Pos line_step(int by, double *goal)
{
	double x, y, h;
	int page, end;
	place_of(caret, at_end, &x, &y, &h, &page);
	if (*goal < 0)
		*goal = x;
	const Places *o = places();
	const Laid *l = para_at(caret.p)->laid;
	int n = line_of(l, caret.at, at_end), p = caret.p;
	const Para *q = para_at(p);
	/* within a cell, a line in it; else the paragraph before or after, a table's row there taken from its nearest cell */
	int row = l->cut ? -1 : row_by(o, p, l, n, by, *goal);
	line_out = 0;
	if (row >= 0)
		n = row;
	else {
		int to = p + by;
		if (q->table) {
			const Para *u = to >= 0 && to < cur()->n ? para_at(to) : NULL;
			if (!u || u->table != q->table || u->row != q->row || u->col != q->col) {   /* (out of the cell: the one above or below it, or out of the table) */
				int id = q->table, r = q->row, best = -1;
				double near = 1e18;
				for (to = p; to >= 0 && to < cur()->n && para_at(to)->table == id && para_at(to)->row == r; to += by)
					;
				if (to < 0 || to >= cur()->n)
					return line_out = 1, by < 0 ? (Pos){caret.p, 0} : (Pos){caret.p, q->n};
				if (para_at(to)->table == id) {
					int r2 = para_at(to)->row;
					for (int k = to; k >= 0 && k < cur()->n && para_at(k)->table == id && para_at(k)->row == r2; k += by) {
						const Spot *s = &o->spot[o->first[k]];
						double a = s->x, z = a + lay_width(doc, text, k), d = *goal < a ? a - *goal : *goal > z ? *goal - z : 0;
						if (d < near)
							near = d, best = k;
					}
					/* (the cell's first or last paragraph, the way it came) */
					to = best;
					while (to - by >= 0 && to - by < cur()->n && para_at(to - by)->table == id && para_at(to - by)->row == r2 && para_at(to - by)->col == para_at(best)->col)
						to -= by;
				}
			}
		} else if (to >= 0 && to < cur()->n && para_at(to)->table) {   /* (into a table: the cell under or over it) */
			int id = para_at(to)->table, r = para_at(to)->row, best = to;
			double near = 1e18;
			for (int k = to; k >= 0 && k < cur()->n && para_at(k)->table == id && para_at(k)->row == r; k += by) {
				const Spot *s = &o->spot[o->first[k]];
				double a = s->x, z = a + lay_width(doc, text, k), d = *goal < a ? a - *goal : *goal > z ? *goal - z : 0;
				if (d < near - 0.01)
					near = d, best = k;
			}
			to = best;
		}
		if (to < 0 || to >= cur()->n)
			return line_out = 1, by < 0 ? (Pos){caret.p, 0} : (Pos){caret.p, q->n};
		p = to, q = para_at(p);
		l = q->laid;
		n = row_by(o, p, l, by < 0 ? l->nline - 1 : 0, 0, *goal);
	}
	int a = line_at(doc, q, l, n, (float)(*goal - o->spot[o->first[p] + n].x));
	end = n < l->nline - 1 && a == l->line[n].to;
	at_end = end;
	return (Pos){p, a};
}

void in_sight(void)
{
	double x, y, h, k = scale();
	int page;
	place_of(caret, at_end, &x, &y, &h, &page);
	bars();
	int top = GAP + page * (page_h() + GAP) + (int)(y * k), bot = top + (int)(h * k) + 1, at = (int)(x * k) + (page_x() - view->x + sx);
	if (top - 8 < sy)
		sy = top - 8;
	else if (bot + 12 > sy + foot())
		sy = bot + 12 - foot();
	if (at - 20 < sx)
		sx = at - 20 < EDGE + (int)(doc->page.left * k) && sx > 0 && at < side() ? 0 : at - 20;
	else if (at + 20 > sx + side())
		sx = at + 20 - side();
	sx = sx < 0 ? 0 : sx, sy = sy < 0 ? 0 : sy;
	bars();
}

void caret_shown_at(int *cx, int *cy, int *ch)   /* (in the window) */
{
	double x, y, h, k = scale();
	int page;
	place_of(caret, at_end, &x, &y, &h, &page);
	*cx = page_x() + (int)(x * k), *cy = view->y - sy + GAP + page * (page_h() + GAP) + (int)(y * k), *ch = (int)(h * k) + 1;
}

void view_page(int by)
{
	static double goal;
	double x, y, h, k = scale();
	int page, end;
	place_of(caret, at_end, &x, &y, &h, &page);
	goal = x;
	int to = GAP + page * (page_h() + GAP) + (int)(y * k) + by * (foot() - 40), p = (to - GAP) / (page_h() + GAP);
	if (to < 0)
		p = 0, to = GAP;
	p = p >= lay.pages ? lay.pages - 1 : p;
	sy += by * (foot() - 40), sy = sy < 0 ? 0 : sy;
	Pos n = pos_at(p, goal, (to - GAP - p * (page_h() + GAP)) / k, &end);
	at_end = end, caret = n;
}

int pic_chosen(void)
{
	Pos a = first(), b = last();
	if (a.p != b.p || b.at - a.at != 3)
		return 0;
	const Look *l = &doc->look[para_look_at(para_at(a.p), a.at)];
	return l->pic && !strncmp(para_at(a.p)->t + a.at, OBJECT, 3);
}

int past_drawn(const Para *p, int at, int back)
{
	for (;;) {
		int a = back ? at - 3 : at;
		if (a < 0 || a + 3 > p->n || strncmp(p->t + a, OBJECT, 3))
			return at;
		int k = doc->look[para_look_at(p, a)].drawn;
		const Put *q = drawn_put(k);
		if (!k || (q ? !q->floats : doc->drawn[k - 1]->go == IN_LINE))
			return at;
		at = back ? a : a + 3;
	}
}

/* ---------- drawn ---------- */

static void wash(Surface *s, int x, int y, int w, int h)   /* (what's chosen: seen through) */
{
	XRenderColor c = {0x1200, 0x3000, 0x7000, 0x5400};
	dfillrender(s->pic, PictOpOver, &c, x, y, w, h);
}

static struct { int on, size, x, y, w, h; } hold;   /* (a picture or a shape being sized or moved: how, and as it is now, pixels) */

static void handles(Surface *s, int x, int y, int w, int h)
{
	for (int i = 0; i < 9; i++) {
		if (i == 4)
			continue;
		int hx = x + i % 3 * w / 2 - 3, hy = y + i / 3 * h / 2 - 3;
		fill(s->pm, hx, hy, 7, 7, (RGB){0, 0, 0}), fill(s->pm, hx + 1, hy + 1, 5, 5, (RGB){255, 255, 255});
	}
}

static int pic_rect(int *x, int *y, int *w, int *h)   /* (the picture's, or the shape's, that's chosen or typed in) */
{
	const Put *o = drawn_put(drawn_now());
	if (o) {
		double k = scale();
		*w = (int)(o->w * k + 0.5), *h = (int)(o->h * k + 0.5);
		*x = page_x() + (int)(o->x * k), *y = page_y(o->page < 0 ? margin_page : o->page) + (int)(o->y * k);
		return 1;
	}
	if (!pic_chosen())
		return 0;
	Pos a = first();
	const Look *l = &doc->look[para_look_at(para_at(a.p), a.at)];
	double px, py, ph, k = scale();
	int page;
	int was = at_end;
	at_end = 0;
	place_of(a, 0, &px, &py, &ph, &page);
	at_end = was;
	const Laid *q = lines_of(a.p);
	double base = py + q->line[line_of(q, a.at, 0)].asc;
	*w = (int)(l->pw / 20.0 * k + 0.5), *h = (int)(l->ph / 20.0 * k + 0.5);
	*x = page_x() + (int)(px * k), *y = page_y(page) + (int)((base - l->ph / 20.0) * k);
	return 1;
}

/* the lines of one paragraph on a page, with what's chosen over them, its mistakes and its marks */
static struct { int of, n; ProofSpan at[PROOF_MAX]; } wrong;   /* (the mistakes of the paragraph whose lines are being drawn) */
static void over_line(Surface *s, const Range *g, int i, const Laid *l, int n, double x, double y, int px, int py, double k)
{
	const Para *p = para_at(i);
	const Line *q = &l->line[n];
	Pos a = g->a, b = g->b;
	int from = q->from, to = q->to;
	if (g->cells) {
		if (p->table != in_table() || !in_range(g, p))
			goto rest;
		wash(s, px + (int)(x * k), py + (int)(y * k), (int)(l->width * k), (int)(q->h * k + 1));
		goto rest;
	}
	if (chosen() && i >= a.p && i <= b.p && !pic_chosen() && !drawn_chosen()) {
		int f = i == a.p && a.at > from ? a.at : from, t = i == b.p && b.at < to ? b.at : to;
		int y0 = py + (int)(y * k), h = (int)((y + q->h) * k) - (int)(y * k);
		if (f < t || (i < b.p && n == l->nline - 1 && (i > a.p || a.at <= to))) {
			for (int c = 0; c < q->npiece; c++) {   /* (piece by piece: they may not be in order) */
				const Piece *e = &l->piece[q->piece + c];
				int g = e->from > f ? e->from : f, z = e->to < t ? e->to : t;
				if (g >= z)
					continue;
				Laid one = *l;
				Line only = *q;
				one.line = &only, only.piece = q->piece + c, only.npiece = 1, only.from = e->from, only.to = e->to;
				float xa = line_x(doc, p, &one, 0, g), xb = z == e->to ? e->level & 1 ? e->x : e->x + e->w : line_x(doc, p, &one, 0, z);
				if (xb < xa) {
					float w = xa;
					xa = xb, xb = w;
				}
				int x0 = px + (int)((x + xa) * k), x1 = px + (int)((x + xb) * k);
				wash(s, x0, y0, x1 - x0, h);
			}
			if (i < b.p && n == l->nline - 1) {   /* (its end) */
				float e = line_x(doc, p, l, n, q->to);
				wash(s, px + (int)((x + e) * k) - (l->rtl ? 5 : 0), y0, 5, h);
			}
		}
	}
rest:
	if (proof_kinds() && (text == BODY || text >= TEXTS) && p->n) {
		const ProofSpan *w = wrong.at;
		if (wrong.of != i)
			wrong.of = i, wrong.n = proof_spans(rev_letters(doc, p), p->n, proof_kinds(), wrong.at, PROOF_MAX);
		for (int c = 0; c < wrong.n; c++) {
			int f = w[c].at > from ? w[c].at : from, t = w[c].at + w[c].len < to ? w[c].at + w[c].len : to;
			if (f >= t || (i == caret.p && caret.at == w[c].at + w[c].len && !chosen()))   /* (not while it's being typed) */
				continue;
			float xa = line_x(doc, p, l, n, f), xb = line_x(doc, p, l, n, t);
			int x0 = px + (int)((x + (xa < xb ? xa : xb)) * k), x1 = px + (int)((x + (xa < xb ? xb : xa)) * k);
			proof_wave(s->pm, x0, x1, py + (int)((y + q->asc) * k) + 2, proof_colour(w[c].kind, 0));
		}
	}
	if (marks) {
		RGB g = {110, 140, 190};
		int base = py + (int)((y + q->asc) * k);
		for (int c = from; c < to; c++)
			if (p->t[c] == ' ' || p->t[c] == '\t') {
				float xa = line_x(doc, p, l, n, c), xb = c + 1 < to || n == l->nline - 1 ? line_x(doc, p, l, n, c + 1) : xa + 3;
				int m = px + (int)((x + (xa + xb) / 2) * k), a0 = px + (int)((x + (xa < xb ? xa : xb)) * k);
				if (p->t[c] == ' ')
					fill(s->pm, m, base - (int)(3 * k), 2, 2, g);
				else {
					int e = a0 + (int)(fabsf(xb - xa) * k) - 3;
					fill(s->pm, a0 + 2, base - (int)(3 * k), e - a0 - 2, 1, g);
					for (int j = 0; j < 3; j++)
						fill(s->pm, e - 1 - j, base - (int)(3 * k) - j, 1, 2 * j + 1, g);
				}
			}
		if (n == l->nline - 1) {
			BFont *f = works_font("Liberation Sans", (int)(10 * k), 0, 0);
			font_draw(f, s, px + (int)((x + line_x(doc, p, l, n, q->to)) * k) + 1, base, g, "\xc2\xb6", -1);
		}
	}
}

void view_draw(Widget *w, Surface *s)
{
	lay_out(doc);
	bars();
	const Range g = range_now();
	wrong.of = -1, margin_on(margin_page);
	double k = scale();
	int pw = page_w(), ph = page_h(), px = page_x();
	draw_clip(s, w->x, w->y, side(), foot());
	fill(s->pm, w->x, w->y, side(), foot(), desk);
	for (int p = 0; p < lay.pages; p++) {
		int py = page_y(p);
		if (py + ph + 4 < w->y || py > w->y + foot())
			continue;
		fill(s->pm, px + 3, py + ph, pw, 3, shade), fill(s->pm, px + pw, py + 3, 3, ph, shade);
		fill(s->pm, px - 1, py - 1, pw + 2, ph + 2, (RGB){0, 0, 0}), fill(s->pm, px, py, pw, ph, (RGB){255, 255, 255});
		Paper *pp = paper_screen(s, px, py, k);
		lay_draw(pp, doc, p, text);
		paper_free(pp);
		int root = lay_under(doc, text), here = is_margin(root) && margin_text(doc, root & 1 ? HEADER : FOOTER, p) == root;
		if (here) {   /* (where the header or the footer that's typed in ends) */
			float mw, mh, my = lay_margin(doc, root, &mw, &mh);
			int y0 = py + (int)((root & 1 ? my + mh + 3 : my - 3) * k);
			for (int x = px + (int)(doc->page.left * k) - 8; x < px + pw - (int)(doc->page.right * k) + 8; x += 6)
				fill(s->pm, x, y0, 3, 1, C_SELECT);
			const char *t = margin_name(root);
			int tw = font_width(ui_font(0), t, -1) + 10, tx = px + (int)(doc->page.left * k) - 8, ty = root & 1 ? y0 + 1 : y0 - 16;
			fill(s->pm, tx, ty, tw, 16, C_SELECT), font_draw(ui_font(0), s, tx + 5, ty + 12, (RGB){255, 255, 255}, t, -1);
		}
		const Places *o = places();
		for (int i = 0; i < o->nspot; i++) {
			const Spot *t = &o->spot[i];
			if (t->page == p && !t->copy && py + (int)(t->y * k) < w->y + foot() && py + (int)((t->y + 60) * k) > w->y - 400)
				over_line(s, &g, t->p, para_at(t->p)->laid, t->line, t->x, t->y, px, py, k);
		}
	}
	int x, y, pcw, pch;
	if (pic_rect(&x, &y, &pcw, &pch)) {
		if (hold.on)
			x = hold.x, y = hold.y, pcw = hold.w, pch = hold.h;
		fill(s->pm, x - 1, y - 1, pcw + 2, 1, shade), fill(s->pm, x - 1, y + pch, pcw + 2, 1, shade), fill(s->pm, x - 1, y, 1, pch, shade), fill(s->pm, x + pcw, y, 1, pch, shade);
		handles(s, x, y, pcw, pch);
	}
	if (!chosen()) {
		double cx, cy, ch;
		int page;
		place_of(caret, at_end, &cx, &cy, &ch, &page);
		const Laid *l = lines_of(caret.p);
		const Line *n = &l->line[line_of(l, caret.at, at_end)];
		Face *f;
		double size, rise;
		look_face(&doc->look[pen()], &f, &size, &rise);
		double a = face_ascent(f, size), t = cy + n->asc - rise - a, h = face_height(f, size);
		int tall = (int)(h * k + 0.5);
		int at = px + (int)(cx * k), top = page_y(page) + (int)(t * k + 0.5), wide_ = k > 2 ? 2 : 1;
		tall = tall < 6 ? 6 : tall;
		ui_caret_is(view, at, top, wide_, tall);
		if (ui_caret_shown(view))
			fill(s->pm, at, top, wide_, tall, (RGB){0, 0, 0});
	}
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + side(), w->y, foot(), vbar.first, vbar.vis, vbar.total);
	if (wide()) {
		ui_hscrollbar(s->pm, w->x, w->y + foot(), side(), hbar.first, hbar.vis, hbar.total);
		fill(s->pm, w->x + side(), w->y + foot(), UI_SCROLL_W, UI_SCROLL_W, C_FACE);
	}
}

/* ---------- pointed at ---------- */

enum { AT_NONE, AT_TEXT, AT_VBAR, AT_HBAR, AT_HANDLE, AT_COL, AT_SHAPE };
static struct { int what, x, y, mode, table, col, start, size, moved; Pos from, to; } held;   /* (mode: 1 letters, 2 words, 3 paragraphs) */

static void cursor(int which)
{
	static Cursor c[8];
	static int now = -1;
	static const unsigned shape[] = {XC_left_ptr, XC_xterm, XC_sb_h_double_arrow, XC_sb_v_double_arrow, XC_bottom_right_corner, XC_bottom_left_corner, XC_hand2, XC_fleur};
	if (which == now)
		return;
	now = which;
	if (!c[which])
		c[which] = XCreateFontCursor(ui_display(), shape[which]);
	XDefineCursor(ui_display(), win->xwin, c[which]);
}

static int page_under(int y, double *py)
{
	int p = (y - view->y + sy - GAP / 2) / (page_h() + GAP);
	p = p < 0 ? 0 : p >= lay.pages ? lay.pages - 1 : p;
	*py = (y - page_y(p)) / scale();
	return p;
}

static int column_at(int x, int y, int *table, int *col)   /* (a table's line between two columns) */
{
	double py, k = scale();
	int p = page_under(y, &py);
	double px = (x - page_x()) / k;
	const Places *o = places();
	for (int i = 0; i < o->nbox; i++) {
		const Box *b = &o->box[i];
		if (b->page == p && py >= b->y && py < b->y + b->h && fabs(px - (b->x + b->w)) * k < 3.5) {
			*table = b->table, *col = b->c + cell_of(doc->table[b->table - 1], b->r, b->c)->across - 1;
			return 1;
		}
	}
	return 0;
}

static int handle_at(int x, int y)   /* (1 to 9, 5 none; 0: not on one) */
{
	int px, py, w, h;
	if (!pic_rect(&px, &py, &w, &h))
		return 0;
	for (int i = 0; i < 9; i++)
		if (i != 4 && abs(x - (px + i % 3 * w / 2)) < 6 && abs(y - (py + i / 3 * h / 2)) < 6)
			return i + 1;
	return 0;
}

static int cells_at(int x, int y, int in)   /* (the table in a cell at a point, of those in a text, or in those that are in it; 0) */
{
	double py, k = scale(), px = (x - page_x()) / k;
	int pg = page_under(y, &py);
	for (int i = 0; i < lay.nput; i++) {
		const Put *q = &lay.put[i];
		if (q->text != in || !doc->drawn[q->drawn - 1]->cells || (q->page < 0 ? pg != margin_page && !put_on(doc, q, pg) : q->page != pg) || px < q->x || px > q->x + q->w || py < q->y || py > q->y + q->h)
			continue;
		int deeper = cells_at(x, y, doc->drawn[q->drawn - 1]->text);
		return deeper ? deeper : q->drawn;
	}
	return 0;
}

/* the shape at a point, or the table in a cell: its number + 1; in: it's where its text goes (or it's all of a shape that has none), not its
   edge */
static int drawn_at(int x, int y, int *in)
{
	double py, k = scale(), px = (x - page_x()) / k;
	int pg = page_under(y, &py), root = lay_under(doc, text);
	for (int i = lay.nput - 1; i >= 0; i--) {
		const Put *q = &lay.put[i];
		const Drawn *w = doc->drawn[q->drawn - 1];
		double near = 4 / k, X = px, Y = py;
		if (w->cells || lay_under(doc, q->text) != root || !(q->page < 0 ? put_on(doc, q, pg) || pg == margin_page : q->page == pg))
			continue;
		double turn = w->text && w->text == text ? 0 : drawn_turn(q->drawn) * M_PI / 180, cx = q->x + q->w / 2, cy = q->y + q->h / 2;   /* (a turned one: as if it weren't, and the point were) */
		X = cx + (px - cx) * cos(turn) + (py - cy) * sin(turn), Y = cy - (px - cx) * sin(turn) + (py - cy) * cos(turn);
		if (X < q->x - near || X > q->x + q->w + near || Y < q->y - near || Y > q->y + q->h + near)
			continue;
		if (drawn_is_line(q->drawn)) {   /* (near the line itself, not only in its box) */
			double ax, ay, bx, by, len, t;
			drawn_ends(q->drawn, &ax, &ay, &bx, &by);
			ax += q->x, bx += q->x, ay += q->y, by += q->y;
			len = (bx - ax) * (bx - ax) + (by - ay) * (by - ay), t = len > 0 ? ((X - ax) * (bx - ax) + (Y - ay) * (by - ay)) / len : 0;
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			if (hypot(ax + (bx - ax) * t - X, ay + (by - ay) * t - Y) > near + 1)
				continue;
			*in = 0;
			return q->drawn;
		}
		int edge = X < q->x + near || X > q->x + q->w - near || Y < q->y + near || Y > q->y + q->h - near;
		if (!edge && ((!w->text && drawn_fill_now(q->drawn) < 0 && !drawn_filled(q->drawn)) || q->layer == 0))   /* (nothing there, or the text's over it: that's what's meant) */
			continue;
		int cells = edge || !w->text ? 0 : cells_at(x, y, w->text);
		*in = !edge;
		return cells ? cells : q->drawn;
	}
	int note = root == BODY ? note_under(doc, pg, (float)py) : 0;
	*in = 1;
	return cells_at(x, y, note ? note : root);
}

static Pos under(int x, int y, int *end)
{
	double py;
	int p = page_under(y, &py);
	if (text != BODY)
		margin_on(p);
	return pos_at(p, (x - page_x()) / scale(), py, end);
}

static void drag_to(int x, int y)
{
	int end;
	Pos p = under(x, y, &end);
	if (held.mode == 1) {
		caret = p, at_end = end;
	} else {
		Pos a = p, b = p;
		if (held.mode == 2) {
			Pos ca = caret, an = anchor;
			choose_word(p);
			a = anchor, b = caret, caret = ca, anchor = an;
		} else
			a.at = 0, b.at = para_at(p.p)->n;
		if (pos_cmp(p, held.from) < 0)
			anchor = held.to, caret = a;
		else
			anchor = held.from, caret = pos_cmp(b, held.to) > 0 ? b : held.to;
		at_end = 0;
	}
	state_changed();
	ui_damage(view), ui_damage(ruler);
}

static void drag_on(void *arg)
{
	int d = held.y < view->y ? held.y - view->y : held.y > view->y + foot() ? held.y - view->y - foot() : 0;
	(void)arg;
	if (held.what != AT_TEXT || !d)
		return;
	sy += d < -60 ? -60 : d > 60 ? 60 : d, bars();
	drag_to(held.x, held.y);
	ui_timer(50, drag_on, NULL);
}

/* the link a letter at x, y has, "" when none: only on the letter itself, not in what's empty beside the line. (One to
   another place in the document, "#...", isn't followed, so it's none.) */
static const char *link_at(int x, int y)
{
	int end;
	double py, px = (x - page_x()) / scale();
	int pg = page_under(y, &py);
	Pos q = under(x, y, &end);
	const Para *p = para_at(q.p);
	for (int back = 0; back < 2; back++) {   /* (the letter after where the caret would go, then the one before) */
		int a = q.at, b = q.at;
		if (back)
			do a--; while (a > 0 && (p->t[a] & 0xc0) == 0x80);
		else
			do b++; while (b < p->n && (p->t[b] & 0xc0) == 0x80);
		if (a < 0 || b > p->n)
			continue;
		uint32_t link = doc->look[para_look_at(p, a)].link;
		const char *to = link ? doc->word[link] : "";
		double x0, y0, h0, x1, y1, h1;
		int g0, g1;
		if (*to && *to != '#' && place_of((Pos){q.p, a}, 0, &x0, &y0, &h0, &g0) && place_of((Pos){q.p, b}, 1, &x1, &y1, &h1, &g1) &&
		    g0 == pg && g1 == pg && px >= fmin(x0, x1) && px <= fmax(x0, x1) && py >= y0 && py <= y0 + h0)
			return to;
	}
	return "";
}

/* the link the caret's in, "" when none */
const char *link_here(void)
{
	const Para *p = para_at(caret.p);
	uint32_t link = p->n ? doc->look[para_look_at(p, caret.at < p->n ? caret.at : p->n - 1)].link : 0;
	return link ? doc->word[link] : "";
}

/* the address of the link pointed at, in the status bar */
static void link_tip(const char *to)
{
	static char now[512];
	if (!strncmp(now, to, sizeof now - 1))
		return;
	snprintf(now, sizeof now, "%s", to);
	char t[640];
	snprintf(t, sizeof t, _("Ctrl+click to open %s"), now);
	status_tip(*now ? t : "");
}

/* the wheel: the text up and down, with Shift sideways, with Ctrl larger and smaller */
static void view_wheel(const XButtonEvent *b)
{
	int up = b->button == Button4;
	if (b->state & ControlMask)
		set_zoom((zoom ? zoom : (int)(scale() * 75)) + (up ? 10 : -10));
	else if (b->state & ShiftMask)
		sx += up ? -60 : 60, sx = sx < 0 ? 0 : sx, bars(), ui_damage(view), ui_damage(ruler);
	else
		sy += up ? -72 : 72, sy = sy < 0 ? 0 : sy, bars(), ui_damage(view);
}

/* pressed on what isn't the text itself: the scroll bars, a chosen picture's or shape's handles, the lines between a
   table's columns. (1: it's held by it) */
static int press_edge(Widget *w, const XButtonEvent *b)
{
	int x = b->x, y = b->y, table, col;
	if (x >= w->x + side()) {
		held.what = AT_VBAR, ui_bar_press(&vbar, y - w->y, foot());
		return 1;
	}
	if (y >= w->y + foot()) {
		held.what = AT_HBAR, ui_bar_press(&hbar, x - w->x, side());
		return 1;
	}
	lay_out(doc);
	held.x = x, held.y = y, held.moved = 0;
	if ((held.size = handle_at(x, y))) {
		held.what = AT_HANDLE;
		pic_rect(&hold.x, &hold.y, &hold.w, &hold.h), hold.on = 1;
		return 1;
	}
	if (column_at(x, y, &table, &col) && !(b->state & ShiftMask)) {
		held.what = AT_COL, held.table = table, held.col = col, held.start = x;
		return 1;
	}
	return 0;
}

/* which press this is, of several in a row: 1, 2, 3, and 1 again */
static int press_times(const XButtonEvent *b)
{
	int x = b->x, y = b->y;
	static Time was;
	static int times, lx, ly;
	times = b->time - was < 400 && abs(x - lx) < 5 && abs(y - ly) < 5 ? times % 3 + 1 : 1;
	was = b->time, lx = x, ly = y;
	return times;
}

/* pressed twice on a note's number: to the note; on its own mark: back to the number. (1: it was one of them) */
static int press_note(Pos q)
{
	const Para *pa = para_at(q.p);
	for (int back = 0; back < 2; back++) {   /* (the one after the caret, then the one before) */
		int at = back ? q.at - 3 : q.at, k = note_at(doc, pa, at, FIELD_NOTE), own = note_at(doc, pa, at, FIELD_MARK);
		if (!k && !own)
			continue;
		held.what = AT_NONE;
		if (own)
			to_number(own);
		else
			text_go(doc->note[k - 1].text, -1), go((Pos){cur()->n - 1, para_at(cur()->n - 1)->n}, 0);
		return 1;
	}
	return 0;
}

/* pressed in the text: the caret there, or (twice, three times, with Shift) a word, a paragraph, all as far as it; and
   what dragging from here chooses by */
static void press_text(Pos q, int end, int x, int y, int times, int shift)
{
	const Para *pa = para_at(q.p);
	held.what = AT_TEXT, held.mode = times;
	if (shift && times == 1) {
		held.mode = 1, caret = q, at_end = end;
	} else if (times == 1) {
		caret = anchor = q, at_end = end;
		for (int back = 0; back < 2; back++) {   /* (a picture under the pointer: it's chosen) */
			int at = back ? q.at - 3 : q.at, rx, ry, rw, rh;
			if (at < 0 || at + 3 > pa->n || strncmp(pa->t + at, OBJECT, 3) || !doc->look[para_look_at(pa, at)].pic)
				continue;
			anchor = (Pos){q.p, at}, caret = (Pos){q.p, at + 3}, at_end = 0;
			if (pic_rect(&rx, &ry, &rw, &rh) && x >= rx && x < rx + rw && y >= ry && y < ry + rh) {
				held.what = AT_NONE;
				break;
			}
			caret = anchor = q, at_end = end;
		}
	} else {
		if (times == 2)
			choose_word(q);
		else
			anchor = (Pos){q.p, 0}, caret = (Pos){q.p, pa->n};
		held.from = anchor, held.to = caret, at_end = 0;
	}
	pen_set(0xffff);
	moved();
}

static void press_left(Widget *w, const XButtonEvent *b)
{
	int x = b->x, y = b->y, end;
	win->focus = view;
	if (press_edge(w, b))
		return;
	int times = press_times(b);   /* (twice in a row, three times: a word, a paragraph) */
	double py;
	int p = page_under(y, &py), in = 0, shape = drawn_at(x, y, &in);
	int own = shape && text >= TEXTS && doc->drawn[shape - 1]->text == text;
	if (shape && !own) {   /* (its edge, or one with no text: it's chosen, and can be moved; its text: that's typed in. Twice: typed in anyway) */
		if (times == 2 || (in && doc->drawn[shape - 1]->text && times == 1))
			drawn_enter(shape);
		else if (times == 1)
			drawn_choose(shape);
	} else if (shape && !in)
		drawn_choose(shape);
	if (shape && text < TEXTS) {
		held.what = times == 1 ? AT_SHAPE : AT_NONE, held.table = shape, held.start = x, held.col = y;
		(void)pic_rect(&hold.x, &hold.y, &hold.w, &hold.h);
		return;
	}
	int note = !shape && !is_margin(lay_under(doc, text)) ? note_under(doc, p, (float)py) : 0;
	if (note)   /* (into it, or from one to another) */
		text_go(note, p);
	else if (!shape && text >= TEXTS)   /* (out of it) */
		text_go(lay_under(doc, text), p);
	if (times == 2 && !note && !shape) {   /* (into the header or the footer, and back out of them) */
		int to = py < doc->page.top - 4 && lay.body.nspot ? margin_text(doc, HEADER, p) : py > doc->page.h - doc->page.bottom + 4 ? margin_text(doc, FOOTER, p) : BODY;
		if (to != text) {
			text_go(to, p);
			caret = anchor = under(x, y, &end), at_end = end;
			moved();
			return;
		}
	}
	Pos q = under(x, y, &end);
	const char *to = times == 1 && b->state & ControlMask ? link_at(x, y) : "";
	if (*to) {
		follow_link(to);
		return;
	}
	if (times == 2 && press_note(q))
		return;
	press_text(q, end, x, y, times, (b->state & ShiftMask) != 0);
}

/* the right button: what's under it chosen, when it isn't already, and its menu */
static void press_right(const XButtonEvent *b)
{
	int x = b->x, y = b->y, end;
	win->focus = view;
	int in = 0, shape = drawn_at(x, y, &in);
	if (shape && doc->drawn[shape - 1]->cells)
		drawn_enter(shape);
	else if (shape && !(in && text >= TEXTS && doc->drawn[shape - 1]->text == text)) {
		if (drawn_chosen() != shape)
			drawn_choose(shape);
		context_menu(b->x_root, b->y_root);
		return;
	}
	double py;
	int p = page_under(y, &py), note = !shape && !is_margin(lay_under(doc, text)) ? note_under(doc, p, (float)py) : 0;
	if (note)
		text_go(note, p);
	else if (!shape && text >= TEXTS)
		text_go(lay_under(doc, text), -1);
	Pos q = under(x, y, &end);
	if (!chosen() || pos_cmp(q, first()) < 0 || pos_cmp(q, last()) > 0)
		caret = anchor = q, at_end = end, pen_set(0xffff), moved();
	context_menu(b->x_root, b->y_root);
}

/* the pointer over it, nothing held: its shape, and the link it's on in the status bar */
static void point_at(const Widget *w, int x, int y)
{
	int table, col;
	int h = 0, in = x >= page_x() && x <= page_x() + page_w() && x < w->x + side() && y < w->y + foot();
	const char *to = in ? link_at(x, y) : "";
	link_tip(to);
	if (x >= w->x + side() || y >= w->y + foot())
		cursor(0);
	else if ((h = handle_at(x, y)))
		cursor(h == 1 || h == 9 ? 4 : h == 3 || h == 7 ? 5 : h == 4 || h == 6 ? 2 : 3);
	else if (column_at(x, y, &table, &col))
		cursor(2);
	else if (*to)
		cursor(6);
	else if ((h = in ? drawn_at(x, y, &table) : 0))
		cursor(table && doc->drawn[h - 1]->text ? 1 : 7);
	else
		cursor(x < page_x() || x > page_x() + page_w() ? 0 : 1);
}

/* a chosen picture's or shape's handle, dragged: the size it would have */
static void drag_handle(int x, int y, int shift)
{
	int px, py, pw, ph, i = held.size - 1, c = i % 3, r = i / 3;
	if (!pic_rect(&px, &py, &pw, &ph)) {   /* (let go of, by Escape or an undo) */
		hold.on = 0, held.what = AT_NONE;
		return;
	}
	int nw = c == 0 ? px + pw - x : c == 2 ? x - px : pw, nh = r == 0 ? py + ph - y : r == 2 ? y - py : ph;
	int least = drawn_now() && drawn_is_line(drawn_now()) ? 0 : 8;
	nw = nw < least ? least : nw, nh = nh < least ? least : nh;
	if (c != 1 && r != 1 && !drawn_now() && !shift) {   /* (a corner: as it was, larger or smaller) */
		double f = (double)nw / pw > (double)nh / ph ? (double)nw / pw : (double)nh / ph;
		nw = (int)(pw * f), nh = (int)(ph * f);
	}
	hold.w = nw, hold.h = nh, hold.x = c == 0 ? px + pw - nw : px, hold.y = r == 0 ? py + ph - nh : py, held.moved = 1;
	ui_damage(view);
}

/* a shape dragged: where it would be */
static void drag_shape(int x, int y)
{
	int px, py, pw, ph;
	if (!pic_rect(&px, &py, &pw, &ph)) {
		hold.on = 0, held.what = AT_NONE;
		return;
	}
	if (held.moved || abs(x - held.start) > 3 || abs(y - held.col) > 3)
		hold.x = px + x - held.start, hold.y = py + y - held.col, hold.w = pw, hold.h = ph, hold.on = held.moved = 1, ui_damage(view);
}

static void drag(Widget *w, const XMotionEvent *m)
{
	int x = m->x, y = m->y;
	held.x = x, held.y = y;
	if (held.what == AT_VBAR)
		ui_bar_motion(&vbar, y - w->y);
	else if (held.what == AT_HBAR)
		ui_bar_motion(&hbar, x - w->x);
	else if (held.what == AT_HANDLE)
		drag_handle(x, y, (m->state & ShiftMask) != 0);
	else if (held.what == AT_SHAPE)
		drag_shape(x, y);
	else if (held.what == AT_COL) {
		int by = (int)((x - held.start) / scale() * 20);
		if (by && abs(x - held.start) > 0) {
			table_width(held.table, held.col, by, held.moved);
			held.start = x, held.moved = 1;
		}
	} else if (held.what == AT_TEXT) {
		drag_to(x, y);
		ui_timer_cancel(drag_on, NULL);
		if (y < view->y || y > view->y + foot())
			ui_timer(50, drag_on, NULL);
	}
}

/* a handle let go of: the picture, or the shape, of that size */
static void drop_handle(void)
{
	hold.on = 0;
	const Put *q = drawn_put(drawn_now());
	double k = scale();
	if (held.moved && q)
		drawn_size(q->drawn, (hold.x - page_x()) / k, (hold.y - page_y(q->page < 0 ? margin_page : q->page)) / k, hold.w / k, hold.h / k);
	else if (held.moved && pic_chosen()) {
		Pos a = first();
		Look l = doc->look[para_look_at(para_at(a.p), a.at)];
		l.pw = (int32_t)(hold.w / scale() * 20), l.ph = (int32_t)(hold.h / scale() * 20);
		edit_begin(doc, _("Size Picture"));
		edit_keep(doc, text, a.p, 1);
		para_look(para_at(a.p), a.at, a.at + 3, doc_look(doc, &l));
		edit_end(doc);
	}
	refresh();
}

static void drop_shape(int y)
{
	hold.on = 0;
	if (held.moved && drawn_now() == held.table) {
		const Put *q = drawn_put(held.table);
		double at, k = scale();
		int p = page_under(y, &at);
		p = q && q->page < 0 ? margin_page : p;
		if (q)
			drawn_move(held.table, p, (hold.x - page_x()) / k, (hold.y - page_y(p)) / k);
	}
	refresh();
}

static void let_go(int y)
{
	int what = held.what;
	held.what = AT_NONE;
	ui_timer_cancel(drag_on, NULL);
	if (what == AT_VBAR)
		ui_bar_release(&vbar);
	else if (what == AT_HBAR)
		ui_bar_release(&hbar);
	else if (what == AT_HANDLE)
		drop_handle();
	else if (what == AT_SHAPE)
		drop_shape(y);
	else if (what == AT_TEXT && painter_on())
		painter_used();
}

int view_event(Widget *w, XEvent *e)
{
	const XButtonEvent *b = &e->xbutton;
	if (e->type == ButtonPress && (b->button == Button4 || b->button == Button5))
		view_wheel(b);
	else if (e->type == ButtonPress && b->button == Button1)
		press_left(w, b);
	else if (e->type == ButtonPress && b->button == Button3 && b->x < w->x + side() && b->y < w->y + foot())
		press_right(b);
	else if (e->type == MotionNotify && !held.what)
		point_at(w, e->xmotion.x, e->xmotion.y);
	else if (e->type == MotionNotify)
		drag(w, &e->xmotion);
	else if (e->type == ButtonRelease && held.what)
		let_go(b->y);
	else if (e->type == LeaveNotify)
		cursor(0), link_tip("");
	return 1;
}

/* ---------- the ruler ---------- */

static struct { int what, tab, moved; } rheld;   /* (1 first line, 2 left, 3 right, 4 a tab stop; the left's box takes the first line with it: 5) */
static int new_tab;                      /* (the kind a click puts down) */

static double unit(void)   /* (points a mark: centimetres where they're used) */
{
	return works_inches() ? 72 : 72 / 2.54;
}

static int rx(double pt) { return page_x() + (int)(pt * scale() + 0.5); }

static double column_x(void)   /* (where the caret's column begins, points) */
{
	const Places *o = places();
	return o->spot[o->first[caret.p]].x;
}

static void arrow(Drawable d, int x, int y, int up)   /* (an indent's mark: 9 wide) */
{
	for (int j = 0; j < 8; j++) {
		int r = up ? j : 7 - j, n = r > 4 ? 4 : r;
		fill(d, x - n - 1, y + j, 2 * n + 3, 1, (RGB){60, 60, 60});
		if (r > 0 && r < 7)
			fill(d, x - n, y + j, 2 * n + 1, 1, C_FACE);
	}
}

static void tab_mark(Drawable d, int x, int y, int kind, RGB c)
{
	fill(d, x, y, 2, 6, c), fill(d, kind == TAB_RIGHT ? x - 4 : kind == TAB_LEFT ? x : x - 3, y + 4, kind == TAB_LEFT || kind == TAB_RIGHT ? 6 : 8, 2, c);
	if (kind == TAB_DECIMAL)
		fill(d, x + 4, y, 2, 2, c);
}

void ruler_draw(Widget *w, Surface *s)
{
	Pixmap d = s->pm;
	double k = scale(), left = column_x(), wide_ = lay_width(doc, text, caret.p), right = left + wide_;
	int y = w->y + 5, h = 12, x0 = rx(0), x1 = rx(doc->page.w), a = rx(left), b = rx(right);
	fill(d, w->x, w->y, w->w, w->h, C_FACE);
	bevel(d, 3, w->y + 3, 16, 16, BEVEL_THIN_OUT), tab_mark(d, new_tab == TAB_LEFT ? 8 : new_tab == TAB_RIGHT ? 12 : 10, w->y + 8, new_tab, C_TEXT);
	draw_clip(s, 22, w->y, w->w - 22, w->h);
	fill(d, x0, y, x1 - x0, h, C_SHADOW), fill(d, a, y, b - a, h, C_WINDOW);
	double u = unit();
	BFont *f = works_font("Liberation Sans", 9, 0, 0);
	for (int i = -(int)(left / u) - 1; i * u < doc->page.w - left; i++)
		for (int q = 0; q < 4; q++) {
			int x = rx(left + i * u + q * u / 4);
			RGB c = x < a || x >= b ? C_FACE : C_TEXT;
			if (x <= x0 || x >= x1 - 2)
				continue;
			if (q)
				fill(d, x, y + (q == 2 ? 4 : 5), 1, q == 2 ? 4 : 2, c);
			else if (i) {
				char t[8];
				snprintf(t, sizeof t, "%d", abs(i) % 1000);
				if (u * k > 14 || i % 2 == 0)
					font_draw(f, s, x - font_width(f, t, -1) / 2, y + 9, c, t, -1);
			}
		}
	const Set *p = set_of(caret.p);
	for (int i = 0; i < p->ntab; i++)
		tab_mark(d, rx(left + p->tab[i].at / 20.0), y + 6, p->tab[i].kind, (RGB){0, 0, 0});
	double l = p->left / 20.0, r = p->right / 20.0, fi = p->first / 20.0;
	if (p->rtl)
		arrow(d, rx(right - l - fi), w->y + 1, 0), arrow(d, rx(right - l), w->y + 13, 1), arrow(d, rx(left + r), w->y + 13, 1);
	else
		arrow(d, rx(left + l + fi), w->y + 1, 0), arrow(d, rx(left + l), w->y + 13, 1), arrow(d, rx(right - r), w->y + 13, 1);
	draw_unclip(s);
}

typedef struct { int what; int32_t was, v; } Drag;   /* (was: where the stop that's moved is) */
static void ruled(Set *s, const void *arg)
{
	const Drag *g = arg;
	switch (g->what) {
	case 1: s->first = g->v - s->left; break;
	case 2: s->first += s->left - g->v, s->left = g->v; break;
	case 5: s->left = g->v; break;
	case 3: s->right = g->v; break;
	case 6: case 4: {   /* (a stop: at a place of its own among them; 4: out of where it was) */
		TabStop t = {g->v, (uint8_t)new_tab, 0};
		int n = 0;
		if (g->what == 4) {
			while (n < s->ntab && s->tab[n].at != g->was)
				n++;
			if (n == s->ntab)   /* (this paragraph has no such stop) */
				break;
			t = s->tab[n], t.at = g->v;
			memmove(&s->tab[n], &s->tab[n + 1], (size_t)(--s->ntab - n) * sizeof *s->tab), n = 0;
		}
		if (g->v < 0 || s->ntab == MAX_TABS)   /* (dragged off: gone) */
			break;
		while (n < s->ntab && s->tab[n].at < t.at)
			n++;
		if (n < s->ntab && s->tab[n].at == t.at) {
			s->tab[n] = t;
			break;
		}
		memmove(&s->tab[n + 1], &s->tab[n], (size_t)(s->ntab++ - n) * sizeof *s->tab);
		s->tab[n] = t;
		break;
	}
	default: break;
	}
}

int ruler_event(Widget *w, XEvent *e)
{
	const Set *p = set_of(caret.p);
	double k = scale(), left = column_x(), width = lay_width(doc, text, caret.p), right = left + width;
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = (e->type == MotionNotify ? e->xmotion.y : e->xbutton.y) - w->y;
	double at = (x - page_x()) / k;
	double step = works_inches() ? 90 : 142;   /* (a sixteenth of an inch; a quarter of a centimetre: twips) */
	int32_t v = (int32_t)(floor((p->rtl ? right - at : at - left) * 20 / step + 0.5) * step), vr = (int32_t)(floor((p->rtl ? at - left : right - at) * 20 / step + 0.5) * step), vt = (int32_t)(floor((at - left) * 20 / step + 0.5) * step);
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		win->focus = view;
		if (x < 22) {
			new_tab = (new_tab + 1) % 4;
			ui_damage(w);
			return 1;
		}
		int fx = p->rtl ? rx(right - (p->left + p->first) / 20.0) : rx(left + (p->left + p->first) / 20.0), lx = p->rtl ? rx(right - p->left / 20.0) : rx(left + p->left / 20.0), qx = p->rtl ? rx(left + p->right / 20.0) : rx(right - p->right / 20.0);
		rheld.moved = 0, rheld.what = y < 9 && abs(x - fx) < 6 ? 1 : y >= 12 && abs(x - lx) < 6 ? (e->xbutton.state & ShiftMask ? 5 : 2) : y >= 12 && abs(x - qx) < 6 ? 3 : 0;
		if (rheld.what)
			return 1;
		for (int i = 0; i < p->ntab; i++)
			if (abs(x - rx(left + p->tab[i].at / 20.0)) < 5) {
				rheld.what = 4, rheld.tab = i;
				return 1;
			}
		if (at > left && at < right && y >= 5) {
			change_set(ruled, &(Drag){6, 0, vt}, _("Tab Stop"));
			for (int i = 0; i < set_of(caret.p)->ntab; i++)
				if (set_of(caret.p)->tab[i].at == vt)
					rheld.what = 4, rheld.tab = i, rheld.moved = 1;
		}
	} else if (e->type == MotionNotify && rheld.what) {
		int off = rheld.what == 4 && (y < -12 || y > w->h + 16);
		Drag g = {rheld.what, 0, rheld.what == 3 ? vr : rheld.what == 4 ? off ? -1 : vt : v};
		const Set *q = set_of(caret.p);
		int32_t now = rheld.what == 1 ? q->left + q->first : rheld.what == 3 ? q->right : rheld.what == 4 ? rheld.tab < q->ntab ? q->tab[rheld.tab].at : -1 : q->left;
		if (g.v == now || (rheld.what != 4 && (g.v < -1440 || g.v > (int32_t)(width * 20) - 360)) || (rheld.what == 4 && !off && g.v <= 0))
			return 1;
		if (rheld.what == 4) {
			if (rheld.tab >= q->ntab)   /* (undone while it was held) */
				return rheld.what = 0, 1;
			g.was = q->tab[rheld.tab].at;
		}
		if (rheld.moved)   /* (all of the drag undone at once) */
			edit_join(doc);
		change_set(ruled, &g, rheld.what == 4 ? _("Tab Stop") : _("Indent"));
		rheld.moved = 1;
		if (rheld.what == 4) {
			if (off)
				rheld.what = 0;
			for (int i = 0; i < set_of(caret.p)->ntab; i++)
				if (set_of(caret.p)->tab[i].at == g.v)
					rheld.tab = i;
		}
	} else if (e->type == ButtonRelease)
		rheld.what = 0;
	return 1;
}

void view_reset(void)   /* (another document) */
{
	sx = sy = margin_page = 0;
	hold.on = held.what = rheld.what = 0;
}
