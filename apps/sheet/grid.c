/* The cells: drawn, scrolled, pointed at and chosen; the headings round them and the sheets' tabs beneath. */
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HY = USUAL_H, TAB_H = 22, NAV = 68 };
enum { AT_NONE, AT_CELL, AT_COLS, AT_ROWS, AT_CORNER, AT_COL_EDGE, AT_ROW_EDGE, AT_HANDLE, AT_VBAR, AT_HBAR, AT_NAV, AT_TAB, AT_NEW_TAB, AT_SPLIT, AT_FILTER };
static const RGB LINEC = {208, 206, 200}, NAVY = {10, 36, 106}, LIT = {182, 200, 230}, PICKED = {190, 208, 238}, WHITE = {255, 255, 255};

typedef struct { int i, at, size; } Vis;
static Vis vc[600], vr[600];
static int nvc, nvr, hx = 40, whole_c, whole_r;   /* (whole: how many of those that scroll are all in sight) */
static UiBar vbar, hbar;
static int split = 55, tab_first;
static struct { int what, r, c, at, start, x, y, moved, was, slot; long id; } held;
static Rect fill_to;
static int filling, auto_dx, auto_dy;

static int px(int v) { return (v * zoom + 50) / 100; }
static int pts(int half) { int p = (half * 2 * zoom + 150) / 300; return p < 4 ? 4 : p; }   /* (half points, in pixels) */

static BFont *font_of(const Style *s)
{
	return works_font(*s->font ? s->font : book->font, pts(s->size ? s->size : book->size), (s->flags & S_BOLD) != 0, (s->flags & S_ITALIC) != 0);
}

const Style *own_style(int r, int c) { return &book->style[book_get(book, gcol(c), r).st]; }
const Style *style_at(int r, int c)
{
	static Style s[8];
	static int i;
	return look_at(book, gcol(c), r, book_get(book, gcol(c), r).st, &s[i++ & 7]);
}

int col_width(int c)
{
	const Tab *t = cur();
	int w = col_own(t, c) ? col_own(t, c) : t->defw ? t->defw : USUAL_W;
	return col_hidden(t, c) ? 0 : px(w) < 2 ? 2 : px(w);
}

/* the lines a text takes in that width, each given to cb (len bytes from t) */
static int lines(BFont *f, const char *t, size_t n, int w, int wrap, void (*cb)(const char *s, int len, int i, void *arg), void *arg)
{
	int k = 0;
	const char *end = t + n;
	do {
		const char *nl = memchr(t, '\n', (size_t)(end - t)), *e = nl ? nl : end;
		do {
			int l = wrap && w > 4 ? font_line(f, t, (int)(e - t), w) : (int)(e - t);
			if (l <= 0)
				l = (int)(e - t);
			if (cb)
				cb(t, l, k, arg);
			k++, t += l;
			while (t < e && *t == ' ')
				t++;
		} while (t < e);
		t = nl ? nl + 1 : end;
		if (nl && t == end) {   /* (it ends in one: an empty line after it) */
			k++;
			break;
		}
	} while (t < end);
	return k;
}

int row_height(int r)
{
	const Tab *t = cur();
	if (row_hidden(t, r))
		return 0;
	if (r < t->nrh && t->rh[r])
		return px(t->rh[r]) < 2 ? 2 : px(t->rh[r]);
	int h = px(t->defh ? t->defh : HY);
	for (int c = 0; c < t->ncol; c++) {   /* (taller for larger letters, and what's on several lines) */
		const Block *b = block_at(book, r, gcol(c));
		int i = r & 255;
		if (!b || !b->t[i] || !b->st || !b->st[i])
			continue;
		const Style *s = &book->style[b->st[i]];
		if (!s->size && !(s->flags & S_WRAP) && !*s->font)
			continue;
		BFont *f = font_of(s);
		int n = 1;
		if (s->flags & S_WRAP && b->t[i] == T_STR) {
			Rect m = merged(r, c);
			if (m.r1 == m.r0 && m.c1 == m.c0)
				n = lines(f, book->str[b->s[i]], book->slen[b->s[i]], col_width(c) - 7, 1, NULL, NULL);
		}
		int want = n * font_height(f) + 4;
		h = want > h ? want : h;
	}
	return h > 800 ? 800 : h;
}

Rect merged(int r, int c)
{
	const Tab *t = cur();
	for (int i = 0; i < t->nmerge; i++)
		if (r >= t->merge[i].r0 && r <= t->merge[i].r1 && c >= t->merge[i].c0 && c <= t->merge[i].c1)
			return t->merge[i];
	return (Rect){r, c, r, c};
}

static Rect widened(Rect q)   /* (no cell half in it) */
{
	const Tab *t = cur();
	for (int again = 1; again;) {
		again = 0;
		for (int i = 0; i < t->nmerge; i++) {
			const Rect *m = &t->merge[i];
			if (m->r1 < q.r0 || m->r0 > q.r1 || m->c1 < q.c0 || m->c0 > q.c1)
				continue;
			Rect g = {m->r0 < q.r0 ? m->r0 : q.r0, m->c0 < q.c0 ? m->c0 : q.c0, m->r1 > q.r1 ? m->r1 : q.r1, m->c1 > q.c1 ? m->c1 : q.c1};
			if (memcmp(&g, &q, sizeof g) && !(q.r1 == ROWS - 1 && q.r0 == 0) && !(q.c1 == COLS - 1 && q.c0 == 0))
				q = g, again = 1;
		}
	}
	return q;
}

Rect chosen(void)
{
	const Tab *t = cur();
	return widened((Rect){t->r < t->ar ? t->r : t->ar, t->c < t->ac ? t->c : t->ac, t->r > t->ar ? t->r : t->ar, t->c > t->ac ? t->c : t->ac});
}

static int foot(void) { return grid->h - TAB_H; }   /* (the cells', in the widget) */
static int side(void) { return grid->w - UI_SCROLL_W; }

/* which columns and rows are in sight, and where */
static void lay_out(void)
{
	Tab *t = cur();
	int last = t->top + 60 + foot() / 8, d = 1;
	for (int v = last; v >= 10; v /= 10)
		d++;
	hx = d * 7 + 14 < 40 ? 40 : d * 7 + 14;
	nvc = nvr = whole_c = whole_r = 0;
	if (t->left < t->fcol)
		t->left = t->fcol;
	if (t->top < t->frow)
		t->top = t->frow;
	int x = hx, y = HY;
	for (int c = 0; c < COLS && x < side() && nvc < 599; c == t->fcol - 1 ? c = t->left : c++) {
		if (!c && !t->fcol)
			c = t->left;
		int w = col_width(c);
		if (w)
			vc[nvc++] = (Vis){c, x, w};
		x += w;
		whole_c += c >= t->left && x <= side();
	}
	for (int r = 0; r < ROWS && y < foot() && nvr < 599; r == t->frow - 1 ? r = t->top : r++) {
		if (!r && !t->frow)
			r = t->top;
		int h = row_height(r);
		if (h)
			vr[nvr++] = (Vis){r, y, h};
		y += h;
		whole_r += h && r >= t->top && y <= foot();
	}
	whole_c = whole_c < 1 ? 1 : whole_c, whole_r = whole_r < 1 ? 1 : whole_r;
	int rows = t->maxrow + 1, cols = t->maxcol + 1;
	rows = rows > t->r + 1 ? rows : t->r + 1, cols = cols > t->c + 1 ? cols : t->c + 1;
	rows = rows > t->top + whole_r ? rows : t->top + whole_r, cols = cols > t->left + whole_c ? cols : t->left + whole_c;
	int first = vbar.held ? vbar.total : 0, firstc = hbar.held ? hbar.total : 0;   /* (steady under a thumb being dragged) */
	rows += whole_r, cols += whole_c;
	vbar.first = t->top - t->frow, vbar.vis = whole_r, vbar.total = first ? first : (rows > ROWS ? ROWS : rows) - t->frow, vbar.line = 1;
	hbar.first = t->left - t->fcol, hbar.vis = whole_c, hbar.total = firstc ? firstc : (cols > COLS ? COLS : cols) - t->fcol, hbar.line = 1;
}

static const Vis *vis_c(int c)
{
	for (int i = 0; i < nvc; i++)
		if (vc[i].i == c)
			return &vc[i];
	return NULL;
}
static const Vis *vis_r(int r)
{
	for (int i = 0; i < nvr; i++)
		if (vr[i].i == r)
			return &vr[i];
	return NULL;
}

/* the part of some cells that's in sight, in the widget; edges: 1 left, 2 top, 4 right, 8 bottom, those that are its own */
static int seen(Rect q, int *x, int *y, int *w, int *h)
{
	int a = -1, b = -1, c = -1, d = -1;
	for (int i = 0; i < nvc; i++)
		if (vc[i].i >= q.c0 && vc[i].i <= q.c1)
			a = a < 0 ? i : a, b = i;
	for (int i = 0; i < nvr; i++)
		if (vr[i].i >= q.r0 && vr[i].i <= q.r1)
			c = c < 0 ? i : c, d = i;
	if (a < 0 || c < 0)
		return 0;
	*x = vc[a].at, *w = vc[b].at + vc[b].size - *x, *y = vr[c].at, *h = vr[d].at + vr[d].size - *y;
	/* (one that's hidden isn't out of sight: the next one seen says whether it ends here) */
	int left = vc[a].i == q.c0 || (a && vc[a - 1].i < q.c0), top = vr[c].i == q.r0 || (c && vr[c - 1].i < q.r0);
	int right = vc[b].i == q.c1 || (b + 1 < nvc && vc[b + 1].i > q.c1), foot_ = vr[d].i == q.r1 || (d + 1 < nvr && vr[d + 1].i > q.r1);
	return 16 | left | top << 1 | right << 2 | foot_ << 3;
}

void cell_rect(Rect q, int *x, int *y, int *w, int *h)
{
	*x = *y = -1000, *w = *h = 1;
	if (seen(q, x, y, w, h))
		*x += grid->x, *y += grid->y;
}

static int first_at(const Vis *v, int n, int from, int none)   /* (where those that scroll begin) */
{
	for (int i = 0; i < n; i++)
		if (v[i].i >= from)
			return v[i].at;
	return none;
}

int cell_corner(int r, int c, int far, int *x, int *y)
{
	const Tab *t = cur();
	const Vis *v = vis_c(c), *u = vis_r(r);
	int d = 0;
	if (v)
		*x = v->at;
	else if (c >= t->left)
		return 0;
	else {
		for (int i = c; i < t->left; i++)
			if ((d += col_width(i)) > far)
				return 0;
		*x = first_at(vc, nvc, t->left, side()) - d;
	}
	if (u)
		*y = u->at;
	else if (r >= t->top)
		return 0;
	else {
		d = 0;
		for (int i = r; i < t->top; i++)
			if ((d += row_height(i)) > far)
				return 0;
		*y = first_at(vr, nvr, t->top, foot()) - d;
	}
	*x += grid->x, *y += grid->y;
	return 1;
}

void cell_under(int x, int y, int *r, int *c, int *dx, int *dy)
{
	const Tab *t = cur();
	x -= grid->x, y -= grid->y;
	int fx = first_at(vc, nvc, t->left, hx), fy = first_at(vr, nvr, t->top, HY), i;
	for (i = nvc - 1; i > 0 && vc[i].at > x; i--)
		;
	*c = nvc ? vc[i].i : 0, *dx = nvc ? x - vc[i].at : 0;
	if (x < fx && !t->fcol)   /* (out of sight to the left: back from there) */
		for (*c = t->left, *dx = x - fx; *dx < 0 && *c > 0;)
			*dx += col_width(--*c);
	for (i = nvr - 1; i > 0 && vr[i].at > y; i--)
		;
	*r = nvr ? vr[i].i : 0, *dy = nvr ? y - vr[i].at : 0;
	if (y < fy && !t->frow)
		for (*r = t->top, *dy = y - fy; *dy < 0 && *r > 0;)
			*dy += row_height(--*r);
	*dx = *dx < 0 ? 0 : *dx * 100 / zoom, *dy = *dy < 0 ? 0 : *dy * 100 / zoom;
}

void cells_area(int r, int c, int *x, int *y, int *w, int *h)
{
	const Tab *t = cur();
	int x0 = c >= t->fcol && t->fcol ? first_at(vc, nvc, t->left, side()) : hx, y0 = r >= t->frow && t->frow ? first_at(vr, nvr, t->top, foot()) : HY;
	*x = grid->x + x0, *y = grid->y + y0, *w = side() - x0, *h = foot() - y0;
}

/* ---------- drawing ---------- */

static void frame(Drawable d, int x, int y, int w, int h, int e, int thick, RGB c)
{
	if (e & 1) fill(d, x - 1, y - 1, thick, h + 1, c);
	if (e & 2) fill(d, x - 1, y - 1, w + 1, thick, c);
	if (e & 4) fill(d, x + w - thick, y - 1, thick, h + 1, c);
	if (e & 8) fill(d, x - 1, y + h - thick, w + 1, thick, c);
}

typedef struct { Surface *s; BFont *f; int x, y, w, al; RGB c; unsigned flags; } Lines;
static void one_line(const char *t, int len, int i, void *arg)
{
	const Lines *l = arg;
	int tw = font_width(l->f, t, len), x = l->al == H_RIGHT ? l->x + l->w - tw : l->al == H_CENTER ? l->x + (l->w - tw) / 2 : l->x, y = l->y + i * font_height(l->f) + font_ascent(l->f);
	font_draw(l->f, l->s, x, y, l->c, t, len);
	if (l->flags & S_UNDER)
		fill(l->s->pm, x, y + 1 + font_height(l->f) / 16, tw, 1 + font_height(l->f) / 24, l->c);
	if (l->flags & S_STRIKE)
		fill(l->s->pm, x, y - font_ascent(l->f) / 3, tw, 1 + font_height(l->f) / 24, l->c);
}

static RGB tinted(RGB c)   /* (chosen: its own colour, bluer) */
{
	return (RGB){(unsigned char)(c.r * PICKED.r / 255), (unsigned char)(c.g * PICKED.g / 255), (unsigned char)(c.b * PICKED.b / 255)};
}

/* a cell's colour, x, y, w, h of it (all of it's from bx, by, bw x bh: more, where it's joined ones partly out of sight) */
static void ground(Surface *s, const Style *st, int bx, int by, int bw, int bh, int x, int y, int w, int h, int lit)
{
	const Grad *g = style_grad(book, st);
	RGB bg = st->flags & S_FILL ? rgb(st->fill) : C_WINDOW;
	if (g)
		shade_draw(s, g, bx, by, bw, bh, x, y, w, h, lit ? PICKED : WHITE);
	else
		fill(s->pm, x, y, w, h, lit ? tinted(bg) : bg);
}

static int empty_at(int r, int c)
{
	const Block *b = block_at(book, r, gcol(c));
	return !b || !b->t[r & 255];
}

/* what a cell shows, in x..w: running over its empty neighbours (as far as lx and rx) when it's a text that needs to */
static void cell_text(Surface *s, int r, int c, const Cell *k, int x, int y, int w, int h, int lx, int rx, int clip_x, int clip_w)
{
	char b[1024];
	Style own = *style_at(r, c), *st = &own;
	BFont *f = font_of(st);
	const char *t = b;
	uint32_t fc;
	int n = fmt_value(book, k->v, book->fmt[st->fmt], b, sizeof b, &fc), al = st->h, wrap = st->flags & S_WRAP && k->v.t == T_STR, tw;
	if (k->v.t == T_STR && !*book->fmt[st->fmt])
		t = book->str[k->v.s], n = (int)book->slen[k->v.s];
	if (!n)
		return;
	if (al == H_AUTO || al == H_JUSTIFY)
		al = k->v.t == T_NUM ? H_RIGHT : k->v.t == T_STR ? H_LEFT : H_CENTER;
	const CondLook *cl = cur()->ncond ? cond_look(book, gcol(c), r) : NULL;
	int in = cl && cl->icons && cl->icon >= 0 && al == H_LEFT ? (int)cond_icon(h, zoom / 75.0) + 2 : 0;   /* (its icon's room) */
	if (cl && cl->hide)
		return;
	RGB ink = fc ? rgb(fc) : st->flags & S_COLOR ? rgb(st->color) : C_TEXT;
	int nl = 1, room = w - 7 - in;
	if (wrap || memchr(t, '\n', (size_t)n)) {
		nl = lines(f, t, (size_t)n, room, wrap, NULL, NULL);
		tw = room;
	} else
		tw = font_width(f, t, n);
	if (k->v.t == T_NUM && tw > room) {   /* (fewer figures, when it's only as it comes; else it's too narrow for it) */
		int fits = 0;
		for (int d = 10; !*book->fmt[st->fmt] && d > 1 && !fits; d--)
			n = fmt_general(k->v.d, b, sizeof b, loc_dec(), d), fits = (tw = font_width(f, b, n)) <= room;
		if (!fits) {
			int one = font_width(f, "#", 1);
			for (n = 0; n < 200 && (n + 1) * one <= w - 2; n++)
				b[n] = '#';
			b[n] = 0, tw = n * one;
		}
	}
	int hh = font_height(f) * nl, ty = st->v == V_TOP ? y + 1 : st->v == V_MIDDLE ? y + (h - 1 - hh) / 2 : y + h - 2 - hh;
	if (hh > h - 2)
		ty = st->v == V_BOTTOM && nl == 1 ? y + h - 2 - hh : y + 1;
	Lines l = {s, f, x + 3 + in, ty, room, al, ink, st->flags};
	int cx = x, cw = w - 1;
	if (tw > room && k->v.t == T_STR && !wrap) {   /* (over the empty ones beside it) */
		int over = tw - room, left = al == H_RIGHT ? over : al == H_CENTER ? over / 2 + 1 : 0, right = al == H_LEFT ? over : al == H_CENTER ? over / 2 + 1 : 0;
		int x0 = x - left > lx ? x - left : lx, x1 = x + w + right < rx ? x + w + right : rx;
		for (int i = 0; i < nvc; i++) {   /* (no lines through it) */
			int e = grid->x + vc[i].at + vc[i].size - 1;
			if (e >= x0 && e < x1 - 1 && !(e == x + w - 1 && x1 <= x + w)) {
				const Style *o = style_at(r, vc[i].i);
				if (!style_grad(book, o))
					fill(s->pm, e, y, 1, h - 1, o->flags & S_FILL ? rgb(o->fill) : C_WINDOW);
			}
		}
		cx = x0, cw = x1 - x0 - 1;
	}
	int c0 = cx > clip_x ? cx : clip_x, c1 = cx + cw < clip_x + clip_w ? cx + cw : clip_x + clip_w;
	if (c1 <= c0)
		return;
	draw_clip(s, c0, y, c1 - c0, h - 1);
	lines(f, t, (size_t)n, room, wrap, one_line, &l);
	draw_unclip(s);
}

void rule(Drawable d, int x, int y, int len, int upright, int kind, RGB c)
{
	int w = kind == L_MEDIUM ? 2 : kind == L_THICK ? 3 : 1, at = -(w / 2);
	if (kind == L_DOUBLE) {
		rule(d, x - (upright ? 1 : 0), y - (upright ? 0 : 1), len, upright, L_THIN, c), rule(d, x + (upright ? 1 : 0), y + (upright ? 0 : 1), len, upright, L_THIN, c);
		return;
	}
	int on = kind == L_DASHED ? 4 : kind == L_DOTTED ? 1 : len, gap = kind == L_DASHED ? 2 : 1;
	for (int i = 0; i < len; i += on + gap) {
		int n = i + on > len ? len - i : on;
		upright ? fill(d, x + at, y + i, w, n, c) : fill(d, x + i, y + at, n, w, c);
	}
}

static void borders(Drawable d, const Style *s, int x, int y, int w, int h)
{
	if (s->border[B_LEFT]) rule(d, x - 1, y - 1, h + 1, 1, s->border[B_LEFT], rgb(s->bcolor[B_LEFT]));
	if (s->border[B_TOP]) rule(d, x - 1, y - 1, w + 1, 0, s->border[B_TOP], rgb(s->bcolor[B_TOP]));
	if (s->border[B_RIGHT]) rule(d, x + w - 1, y - 1, h + 1, 1, s->border[B_RIGHT], rgb(s->bcolor[B_RIGHT]));
	if (s->border[B_BOTTOM]) rule(d, x - 1, y + h - 1, w + 1, 0, s->border[B_BOTTOM], rgb(s->bcolor[B_BOTTOM]));
}

/* a filter's arrow, at the right of each of its headings: blue when its column leaves something out */
static int arrow_at(int r, int c, int *x, int *y, int *n)
{
	const Tab *t = cur();
	const Vis *v = vis_c(c), *h = vis_r(r);
	if (!t->filtered || r != t->filter.r0 || c < t->filter.c0 || c > t->filter.c1 || !v || !h || v->size < 24 || (ed.mode && ed.r == r && ed.c == c))
		return 0;
	*n = h->size - 2 > 16 ? 16 : h->size - 2;
	*x = v->at + v->size - 1 - *n, *y = h->at + h->size - 1 - *n;
	return 1;
}

static void draw_arrows(Surface *s)
{
	Tab *t = cur();
	int x, y, n;
	for (int j = 0; j < nvc && t->filtered; j++)
		if (arrow_at(t->filter.r0, vc[j].i, &x, &y, &n)) {
			x += grid->x, y += grid->y;
			RGB c = filter_col(t, vc[j].i - t->filter.c0, 0) ? (RGB){0, 60, 220} : C_TEXT;
			fill(s->pm, x, y, n, n, C_FACE), bevel(s->pm, x, y, n, n, BEVEL_RAISED);
			for (int k = 0; k < 4; k++)
				fill(s->pm, x + (n - 7) / 2 + k, y + (n - 4) / 2 + k, 7 - 2 * k, 1, c);
		}
}

/* the bar and the icon its conditional formats give a cell, under its text */
static void cell_marks(Surface *s, int r, int c, int x, int y, int w, int h)
{
	const CondLook *l = cond_look(book, gcol(c), r);
	if (!l || (!l->bar && !l->icons))
		return;
	Paper *p = paper_screen(s, 0, 0, 1);
	cond_draw(p, l, style_at(r, c)->h, x, y, w, h, zoom / 75.0);
	paper_free(p);
}

/* nothing drawn over the headings and the bars */
static void clip_cells(Surface *s)
{
	draw_clip(s, grid->x + hx, grid->y + HY, side() - hx, foot() - HY);
}

/* the cells' colours and the lines between them */
static void draw_ground(Surface *s, Rect q)
{
	Drawable d = s->pm;
	const Tab *t = cur();
	int gx = grid->x, gy = grid->y;
	for (int i = 0; i < nvr; i++)
		for (int j = 0; j < nvc; j++) {
			int x = gx + vc[j].at, y = gy + vr[i].at, w = vc[j].size, h = vr[i].size, r = vr[i].i, c = vc[j].i;
			const Style *st = style_at(r, c);
			int in = r >= q.r0 && r <= q.r1 && c >= q.c0 && c <= q.c1 && !(r == t->r && c == t->c);
			if (in || st->flags & S_FILL)
				ground(s, st, x, y, w, h, x, y, w, h, in);
			if (!t->nogrid && !(st->flags & S_FILL))
				fill(d, x + w - 1, y, 1, h, LINEC), fill(d, x, y + h - 1, w, 1, LINEC);
		}
}

/* what the conditional formats draw (hide: not in the one being typed in) */
static void draw_marks(Surface *s, int hide)
{
	clip_cells(s);
	for (int i = 0; i < nvr; i++)
		for (int j = 0; j < nvc; j++)
			if (!(hide && ed.r == vr[i].i && ed.c == vc[j].i))
				cell_marks(s, vr[i].i, vc[j].i, grid->x + vc[j].at, grid->y + vr[i].at, vc[j].size, vr[i].size);
	draw_unclip(s);
}

/* a text that begins out of sight to the left of row r, and runs in */
static void draw_run_in(Surface *s, int r, int y, int h)
{
	const Tab *t = cur();
	int gx = grid->x;
	for (int c = t->left - 1, n = 0; c >= t->fcol && n < 40 && nvc && empty_at(r, t->left); c--, n++)
		if (!empty_at(r, c)) {
			Cell k = book_get(book, gcol(c), r);
			int x = hx + gx, w = col_width(c);
			for (int z = c; z < t->left; z++)
				x -= col_width(z);
			for (int z = 0; z < t->fcol; z++)
				x += col_width(z);
			int from = gx + hx, rx = gx + side();
			for (int z = 0; z < t->fcol; z++)
				from += col_width(z);
			for (int j = 0; j < nvc; j++)
				if (vc[j].i >= t->left && !empty_at(r, vc[j].i)) {
					rx = gx + vc[j].at;
					break;
				}
			Rect m = merged(r, c);
			if (k.v.t == T_STR && m.c0 == m.c1 && m.r0 == m.r1)
				cell_text(s, r, c, &k, x, y, w, h, x, rx, from, gx + side() - from);
			break;
		}
}

/* a row's texts, each over the empty cells beside it */
static void draw_row(Surface *s, int r, int y, int h, int hide)
{
	int gx = grid->x, cw = side() - hx;
	for (int j = 0; j < nvc; j++) {
		int c = vc[j].i, x = gx + vc[j].at;
		Cell k = book_get(book, gcol(c), r);
		if (!k.v.t || (hide && ed.r == r && ed.c == c))
			continue;
		Rect m = merged(r, c);
		if (m.r1 > m.r0 || m.c1 > m.c0)
			continue;
		int lx = x, rx = x + vc[j].size;
		if (k.v.t == T_STR) {
			for (int z = j + 1; z < nvc && empty_at(r, vc[z].i) && merged(r, vc[z].i).c1 == vc[z].i; z++)
				rx = gx + vc[z].at + vc[z].size;
			for (int z = j - 1; z >= 0 && empty_at(r, vc[z].i) && merged(r, vc[z].i).c1 == vc[z].i; z--)
				lx = gx + vc[z].at;
		}
		cell_text(s, r, c, &k, x, y, vc[j].size, h, lx, rx, gx + hx, cw);
	}
}

static void draw_texts(Surface *s, int hide)
{
	const Tab *t = cur();
	for (int i = 0; i < nvr; i++) {
		int r = vr[i].i, y = grid->y + vr[i].at, h = vr[i].size, has = 0;
		for (int c = 0; c < t->ncol && !has; c++)
			has = (r >> 8) < t->col[c].nb && t->col[c].b[r >> 8];
		if (!has)
			continue;
		draw_run_in(s, r, y, h);
		draw_row(s, r, y, h, hide);
	}
}

/* a value that's out of date (a formula we don't know, or what reads it): its corner */
static void old_mark(Drawable d, int x, int y, int w, int h)
{
	for (int i = 0; i < 6 && i < h - 1; i++)
		fill(d, x, y + i, 6 - i < w - 1 ? 6 - i : w - 1, 1, (RGB){208, 110, 0});
}

static void draw_old(Surface *s)
{
	if (!book->some_old)
		return;
	clip_cells(s);
	for (int i = 0; i < nvr; i++)
		for (int j = 0; j < nvc; j++)
			if (book_old(book, gcol(vc[j].i), vr[i].i))
				old_mark(s->pm, grid->x + vc[j].at, grid->y + vr[i].at, vc[j].size, vr[i].size);
	draw_unclip(s);
}

/* how high the rows from a to z are together, or how wide the columns (one that's joined out of thousands: those past all there is are
   as the last) */
static int length(int rows, int a, int z)
{
	const Tab *t = cur();
	int far = !rows ? COLS : t->maxrow > t->nrh ? t->maxrow : t->nrh, d = 0;
	far = rows && t->nhid > far ? t->nhid : far, far = far > a + 20000 ? a + 20000 : far;
	for (; a <= z && a <= far; a++)
		d += rows ? row_height(a) : col_width(a);
	return a <= z ? d + (z - a + 1) * (rows ? row_height(z) : 0) : d;
}

/* a joined cell, over what it covers */
static void draw_joined(Surface *s, const Rect *m, Rect q, int hide)
{
	Drawable d = s->pm;
	const Tab *t = cur();
	int gx = grid->x, gy = grid->y;
	int x, y, w, h, x0, y0;
	int e = seen(*m, &x, &y, &w, &h), bx, by, bw, bh;
	if (!e)
		return;
	x += gx, y += gy;
	Cell k = book_get(book, gcol(m->c0), m->r0);
	const Style *st = style_at(m->r0, m->c0);
	int in = m->r0 >= q.r0 && m->r1 <= q.r1 && m->c0 >= q.c0 && m->c1 <= q.c1 && !(m->r0 == t->r && m->c0 == t->c);
	bx = x, by = y, bw = w, bh = h;
	if ((e & 15) != 15 && style_grad(book, st)) {   /* (its colours go over all of it, in sight or not) */
		int c = 0, r = 0;
		while (gx + vc[c].at != x)
			c++;
		while (gy + vr[r].at != y)
			r++;
		bx -= length(0, m->c0, vc[c].i - 1), by -= length(1, m->r0, vr[r].i - 1), bw = length(0, m->c0, m->c1), bh = length(1, m->r0, m->r1);
	}
	ground(s, st, bx, by, bw, bh, x, y, w, h, in);
	if (!t->nogrid)
		fill(d, x + w - 1, y, 1, h, LINEC), fill(d, x, y + h - 1, w, 1, LINEC);
	if (!k.v.t || (hide && ed.r == m->r0 && ed.c == m->c0))
		return;
	x0 = x, y0 = y;   /* (its own size, though part of it be out of sight) */
	int fw = 0, fh = 0;
	for (int c = m->c0; c <= m->c1 && c < m->c0 + 400; c++) {
		const Vis *v = vis_c(c);
		if (v && gx + v->at == x)
			x0 = x - fw;
		fw += col_width(c);
	}
	for (int r = m->r0; r <= m->r1 && r < m->r0 + 400; r++) {
		const Vis *v = vis_r(r);
		if (v && gy + v->at == y)
			y0 = y - fh;
		fh += row_height(r);
	}
	if (t->ncond)
		cell_marks(s, m->r0, m->c0, x0, y0, fw, fh);
	draw_unclip(s);
	cell_text(s, m->r0, m->c0, &k, x0, y0, fw, fh, x0, x0 + fw, x, w);
	clip_cells(s);
}

static void draw_borders(Drawable d)
{
	int gx = grid->x, gy = grid->y;
	for (int i = 0; i < nvr; i++)
		for (int j = 0; j < nvc; j++) {
			const Style *st = style_at(vr[i].i, vc[j].i);
			if (st->border[0] | st->border[1] | st->border[2] | st->border[3]) {
				Rect m = merged(vr[i].i, vc[j].i);
				Style o = *st;
				if (m.r1 > m.r0 || m.c1 > m.c0) {   /* (round the whole of it) */
					o = *style_at(m.r0, m.c0);
					if (vc[j].i != m.c0) o.border[B_LEFT] = 0;
					if (vc[j].i != m.c1) o.border[B_RIGHT] = 0;
					if (vr[i].i != m.r0) o.border[B_TOP] = 0;
					if (vr[i].i != m.r1) o.border[B_BOTTOM] = 0;
				}
				borders(d, &o, gx + vc[j].at, gy + vr[i].at, vc[j].size, vr[i].size);
			}
		}
}

/* the line after the rows and the columns that stay (Freeze Panes) */
static void draw_frozen(Drawable d)
{
	const Tab *t = cur();
	int gx = grid->x, gy = grid->y, cw = side() - hx, ch = foot() - HY;
	if (t->frow)
		for (int i = 0; i < nvr; i++)
			if (vr[i].i == t->frow - 1)
				fill(d, gx + hx, gy + vr[i].at + vr[i].size - 1, cw, 1, C_DKSHADOW);
	if (t->fcol)
		for (int j = 0; j < nvc; j++)
			if (vc[j].i == t->fcol - 1)
				fill(d, gx + vc[j].at + vc[j].size - 1, gy + HY, 1, ch, C_DKSHADOW);
}

/* what's chosen, what's being filled, what was copied, and what the formula being typed is about */
static void draw_chosen(Drawable d, Rect q)
{
	int gx = grid->x, gy = grid->y, x, y, w, h, e;
	if (!ed.mode && (e = seen(q, &x, &y, &w, &h))) {
		x += gx, y += gy;
		frame(d, x, y, w, h, e, 2, NAVY);
		if ((e & 12) == 12 && q.r1 < ROWS - 1 && q.c1 < COLS - 1)
			fill(d, x + w - 5, y + h - 5, 6, 6, C_WINDOW), fill(d, x + w - 4, y + h - 4, 5, 5, NAVY);
	}
	if (filling && (e = seen(fill_to, &x, &y, &w, &h)))
		frame(d, x + gx, y + gy, w, h, e, 1, C_SHADOW), frame(d, x + gx + 1, y + gy + 1, w - 2, h - 2, e, 1, C_SHADOW);
	Rect a;
	int slot;
	ants(&a, &slot);
	if (slot == book->active && (e = seen(a, &x, &y, &w, &h))) {   /* (copied: a dashed line round it) */
		x += gx, y += gy;
		if (e & 1) rule(d, x, y, h, 1, L_DASHED, NAVY);
		if (e & 2) rule(d, x, y, w, 0, L_DASHED, NAVY);
		if (e & 4) rule(d, x + w - 2, y, h, 1, L_DASHED, NAVY);
		if (e & 8) rule(d, x, y + h - 2, w, 0, L_DASHED, NAVY);
	}
	if (ed.mode) {
		Ref ref[16];
		int n = edit_refs(ref, 16);
		for (int i = 0; i < n; i++)
			if (ref[i].slot == book->active && (e = seen(ref[i].q, &x, &y, &w, &h)))
				frame(d, x + gx, y + gy, w, h, e, 2, ref[i].c);
	}
}

/* the cell being typed in */
static void draw_typed(Surface *s)
{
	Drawable d = s->pm;
	int gx = grid->x, gy = grid->y, x, y, w, h;
	Rect m = merged(ed.r, ed.c);
	if (seen(m, &x, &y, &w, &h)) {
		const Style *st = style_at(ed.r, ed.c);
		BFont *f = font_of(st);
		int need = 12, nl = 1;
		for (int i = 0, from = 0; i <= ed.n; i++)
			if (i == ed.n || ed.t[i] == '\n') {
				int tw = font_width(f, ed.t + from, i - from) + 12;
				need = tw > need ? tw : need, nl += i < ed.n, from = i + 1;
			}
		for (int j = 0; j < nvc && w < need; j++)   /* (over the next ones, whole, as it's typed) */
			if (vc[j].at >= x + w)
				w = vc[j].at + vc[j].size - x;
		w = x + w > side() ? side() - x : w;
		int eh = nl * font_height(f) + 5;
		eh = eh > h ? eh : h;
		ground(s, st, x + gx - 1, y + gy - 1, w + 1, eh + 1, x + gx - 1, y + gy - 1, w + 1, eh + 1, 0);
		frame(d, x + gx, y + gy, w, eh, 15, 2, NAVY);
		draw_unclip(s);
		edit_draw_text(s, f, x + gx + 3, y + gy + (nl > 1 ? 1 : (eh - 1 - font_height(f)) / 2), w - 7, eh - 2, !ed.bar, need > w);
		clip_cells(s);
		edit_draw_pop(s, x + gx, y + gy + eh + 2);
	} else
		edit_draw_pop(s, gx + hx + 4, gy + HY + 4);
	if (ed.mode && ed.bar)
		edit_caret_in_bar();
}

static void draw_cells(Surface *s)
{
	Pixmap d = s->pm;
	Tab *t = cur();
	Rect q = chosen();
	int hide = ed.mode && ed.slot == book->active;
	fill(d, grid->x + hx, grid->y + HY, side() - hx, foot() - HY, C_WINDOW);
	draw_ground(s, q);
	if (t->ncond)
		draw_marks(s, hide);
	draw_texts(s, hide);
	clip_cells(s);
	for (int i = 0; i < t->nmerge; i++)
		draw_joined(s, &t->merge[i], q, hide);
	draw_borders(d);
	draw_old(s);
	draw_frozen(d);
	draw_arrows(s);
	draw_chosen(d, q);
	if (hide)
		draw_typed(s);
	draw_unclip(s);
}

static void draw_heads(Surface *s)
{
	Pixmap d = s->pm;
	int gx = grid->x, gy = grid->y;
	Rect q = chosen();
	char b[16];
	fill(d, gx, gy, side(), HY, C_FACE), fill(d, gx, gy, hx, foot(), C_FACE);
	if (ed.mode && ed.slot == book->active)
		q = (Rect){ed.r, ed.c, ed.r, ed.c};
	draw_clip(s, gx + hx, gy, side() - hx, HY);
	for (int j = 0; j < nvc; j++) {
		int on = vc[j].i >= q.c0 && vc[j].i <= q.c1, x = gx + vc[j].at, w = vc[j].size;
		BFont *f = ui_font(on);
		fill(d, x, gy, w, HY, on ? LIT : C_FACE), bevel(d, x, gy, w, HY, BEVEL_THIN_OUT);
		int n = cell_name(b, sizeof b, 0, vc[j].i) - 1, tw = font_width(f, b, n);
		if (tw < w)
			font_draw(f, s, x + (w - tw) / 2, gy + (HY - font_height(f)) / 2 + font_ascent(f), C_TEXT, b, n);
	}
	draw_unclip(s);
	draw_clip(s, gx, gy + HY, hx, foot() - HY);
	for (int i = 0; i < nvr; i++) {
		int on = vr[i].i >= q.r0 && vr[i].i <= q.r1, y = gy + vr[i].at, h = vr[i].size;
		BFont *f = ui_font(on);
		fill(d, gx, y, hx, h, on ? LIT : C_FACE), bevel(d, gx, y, hx, h, BEVEL_THIN_OUT);
		int n = snprintf(b, sizeof b, "%d", vr[i].i + 1), ty = h > HY + 6 ? y + h - 3 - font_height(f) : y + (h - font_height(f)) / 2;
		int found = cur()->filtered && cur()->nfc && vr[i].i > cur()->filter.r0 && vr[i].i <= cur()->filter.r1;
		if (h > 8)
			font_draw(f, s, gx + (hx - font_width(f, b, n)) / 2, ty + font_ascent(f), found ? (RGB){0, 60, 220} : C_TEXT, b, n);
	}
	draw_unclip(s);
	bevel(d, gx, gy, hx, HY, BEVEL_THIN_OUT);
	for (int i = 0; i < 8; i++)   /* (the corner: all of it) */
		fill(d, gx + hx - 5 - i, gy + HY - 12 + i, i + 1, 1, C_SHADOW);
}

static int tab_w(int slot)
{
	return font_width(ui_font(slot == book->active), book->tab[slot]->name, -1) + 22;
}
static int split_x(void) { return grid->w * split / 100; }

static void draw_tabs(Surface *s)
{
	Pixmap d = s->pm;
	int x0 = grid->x, y = grid->y + foot(), w = grid->w, sx = split_x(), x = x0 + NAV + 2;
	fill(d, x0, y, w, TAB_H, C_FACE);
	for (int i = 0; i < 4; i++) {
		int bx = x0 + 2 + i * 16, right = i > 1, off = right ? 0 : !tab_first;
		bevel(d, bx, y + 2, 16, 17, held.what == AT_NAV && held.at == i ? BEVEL_PRESSED : BEVEL_RAISED);
		RGB c = off ? C_GRAYTEXT : C_TEXT;
		for (int k = 0; k < 4; k++)
			fill(d, right ? bx + 6 + k : bx + 9 - k, y + 7 + k, 1, 7 - 2 * k, c);
		if (i == 0) fill(d, bx + 4, y + 7, 1, 7, c);
		if (i == 3) fill(d, bx + 11, y + 7, 1, 7, c);
	}
	fill(d, x0, y, w, 1, C_SHADOW);
	draw_clip(s, x0 + NAV + 2, y, sx - NAV - 12, TAB_H);
	for (int i = tab_first; i <= book->ntab; i++) {
		int plus = i == book->ntab, slot = plus ? -1 : book->order[i], on = slot == book->active;
		if (!plus && book->tab[slot]->hidden)
			continue;
		const char *n = plus ? "+" : book->tab[slot]->name;
		BFont *f = ui_font(on);
		int tw = plus ? 20 : tab_w(slot);
		fill(d, x, y + !on, tw, 18, on ? C_WINDOW : C_FACE);
		fill(d, x, y + 1, 1, 17, C_HILIGHT), fill(d, x + tw - 1, y + 1, 1, 18, C_DKSHADOW), fill(d, x, y + 18, tw, 1, C_DKSHADOW);
		font_draw(f, s, x + (tw - font_width(f, n, -1)) / 2, y + 13, C_TEXT, n, -1);
		if (!plus && book->tab[slot]->color)
			fill(d, x + 4, y + 15, tw - 8, 2, rgb(book->tab[slot]->color));
		x += tw;
	}
	draw_unclip(s);
	fill(d, x0 + sx - 9, y + 2, 7, 16, C_FACE), bevel(d, x0 + sx - 9, y + 2, 7, 16, BEVEL_RAISED);
	ui_hscrollbar(d, x0 + sx, y + 2, side() - sx, hbar.first, hbar.vis, hbar.total);
	ui_scrollbar(d, x0 + side(), grid->y, foot(), vbar.first, vbar.vis, vbar.total);
}

void grid_draw(Widget *w, Surface *s)
{
	(void)w;
	Tab *t = cur();
	if (vbar.held && vbar.first != t->top - t->frow)
		t->top = vbar.first + t->frow;
	if (hbar.held && hbar.first != t->left - t->fcol)
		t->left = hbar.first + t->fcol;
	lay_out();
	draw_cells(s), charts_draw(s), draw_heads(s), draw_tabs(s);
}

/* ---------- going about ---------- */

void in_sight(int r, int c)
{
	Tab *t = cur();
	lay_out();
	if (c >= t->fcol) {
		if (c < t->left)
			t->left = c;
		else {
			int room = side() - hx, w = 0, first = c + 1;
			for (int k = 0; k < t->fcol; k++)
				room -= col_width(k);
			while (first > t->fcol && w + col_width(first - 1) <= room)
				w += col_width(--first);
			first = first > c ? c : first;   /* (wider than the window: its beginning) */
			t->left = t->left < first ? first : t->left;
		}
	}
	if (r >= t->frow) {
		if (r < t->top)
			t->top = r;
		else {
			int room = foot() - HY, h = 0, first = r + 1;
			for (int k = 0; k < t->frow; k++)
				room -= row_height(k);
			while (first > t->frow && h + row_height(first - 1) <= room)
				h += row_height(--first);
			first = first > r ? r : first;
			t->top = t->top < first ? first : t->top;
		}
	}
}

void refresh(void)
{
	state_changed();
	ui_damage(grid), ui_damage(fbar);
}

void choose(int r, int c, int extend)
{
	Tab *t = cur();
	r = r < 0 ? 0 : r >= ROWS ? ROWS - 1 : r, c = c < 0 ? 0 : c >= COLS ? COLS - 1 : c;
	if (!extend) {
		Rect m = merged(r, c);
		t->r = m.r0, t->c = m.c0;
	}
	t->ar = r, t->ac = c;
	in_sight(r, c);
	refresh();
}

void choose_rect(Rect q)
{
	Tab *t = cur();
	t->r = q.r0, t->c = q.c0, t->ar = q.r1, t->ac = q.c1;
	in_sight(q.r1 == ROWS - 1 ? q.r0 : q.r1, q.c1 == COLS - 1 ? q.c0 : q.c1), in_sight(q.r0, q.c0);
	refresh();
}

void sheet_go(int slot)
{
	chart_on = -1;
	book->active = slot;
	int at = 0;
	for (int i = 0; i < book->ntab; i++)
		if (book->order[i] == slot)
			at = i;
	if (at < tab_first)
		tab_first = at;
	for (;;) {   /* (its tab all in sight) */
		int x = NAV + 2;
		for (int i = tab_first; i <= at; i++)
			x += book->tab[book->order[i]]->hidden ? 0 : tab_w(book->order[i]);
		if (x <= split_x() - 12 || tab_first >= at)
			break;
		tab_first++;
	}
	refresh();
}

/* from a cell one on, or (jump) to the end of what's filled that way, or to where something begins */
void step(int dr, int dc, int jump, int extend, int *rr, int *cc)
{
	const Tab *t = cur();
	int r = extend ? t->ar : t->r, c = extend ? t->ac : t->c;
	Rect m = merged(r, c);
	if (!extend || m.r1 > m.r0 || m.c1 > m.c0)
		r = dr > 0 ? m.r1 : dr < 0 ? m.r0 : r, c = dc > 0 ? m.c1 : dc < 0 ? m.c0 : c;
	if (!jump) {
		do
			c += dc;
		while (dc && c > 0 && c < COLS - 1 && !col_width(c));
		int was = r;
		do
			r += dr;
		while (dr && r > 0 && r < ROWS - 1 && row_hidden(t, r));
		if (r >= 0 && row_hidden(t, r))
			r = was;
	} else {
		int endr = dr > 0 ? t->maxrow : 0, endc = dc > 0 ? t->maxcol : 0;
		int filled = !empty_at(r, c), next = r + dr >= 0 && r + dr < ROWS && c + dc >= 0 && c + dc < COLS && !empty_at(r + dr, c + dc);
		if (filled && next)
			while (r + dr >= 0 && r + dr < ROWS && c + dc >= 0 && c + dc < COLS && !empty_at(r + dr, c + dc))
				r += dr, c += dc;
		else {
			do
				r += dr, c += dc;
			while ((dr ? dr > 0 ? r <= endr : r > 0 : dc > 0 ? c <= endc : c > 0) && empty_at(r < 0 ? 0 : r, c < 0 ? 0 : c));
			if (dr > 0 && r > endr) r = ROWS - 1;
			if (dc > 0 && c > endc) c = COLS - 1;
		}
	}
	*rr = r < 0 ? 0 : r >= ROWS ? ROWS - 1 : r, *cc = c < 0 ? 0 : c >= COLS ? COLS - 1 : c;
}

int fit_cell(int r, int c)
{
	Cell k = book_get(book, gcol(c), r);
	Rect m = k.v.t ? merged(r, c) : (Rect){0};
	int w = 0, was = zoom;
	char b[1024];
	if (!k.v.t || m.c1 > m.c0)
		return 0;
	zoom = 100;
	const Style *st = style_at(r, c);
	int n = fmt_value(book, k.v, book->fmt[st->fmt], b, sizeof b, NULL);
	for (char *p = b, *e; p && *p; p = e ? e + 1 : NULL) {
		e = memchr(p, '\n', (size_t)(b + n - p));
		int tw = font_width(font_of(st), p, e ? (int)(e - p) : (int)(b + n - p));
		w = tw > w ? tw : w;
	}
	zoom = was;
	return w ? w + 9 : 0;
}

int fit_column(int c)
{
	int w = 0;
	for (int r = 0; r <= cur()->maxrow; r++)
		if (!block_at(book, r, gcol(c)))
			r |= 255;
		else {
			int k = fit_cell(r, c);
			w = k > w ? k : w;
		}
	return w;
}

/* ---------- the pointer ---------- */

static int nearest(const Vis *v, int n, int at)
{
	for (int i = 0; i < n; i++)
		if (at < v[i].at + v[i].size)
			return v[i].i;
	return n ? v[n - 1].i : 0;
}

static int where(int x, int y, int *r, int *c, int *at)
{
	x -= grid->x, y -= grid->y;
	*r = nearest(vr, nvr, y), *c = nearest(vc, nvc, x), *at = 0;
	if (y >= foot()) {
		int tx = NAV + 2, sx = split_x();
		if (x >= side() || y > foot() + 19) return AT_NONE;
		if (x >= sx) return AT_HBAR;
		if (x >= sx - 9) return AT_SPLIT;
		if (x < NAV - 2) return *at = x < 2 ? 0 : (x - 2) / 16, *at = *at > 3 ? 3 : *at, AT_NAV;
		for (int i = tab_first; i < book->ntab; i++) {
			if (book->tab[book->order[i]]->hidden)
				continue;
			int w = tab_w(book->order[i]);
			if (x >= tx && x < tx + w)
				return *at = book->order[i], AT_TAB;
			tx += w;
		}
		return x >= tx && x < tx + 20 ? AT_NEW_TAB : AT_NONE;
	}
	if (x >= side()) return AT_VBAR;
	if (x < hx && y < HY) return AT_CORNER;
	if (y < HY) {
		for (int i = 0; i < nvc; i++)
			if (abs(x - (vc[i].at + vc[i].size)) <= 3)
				return *at = vc[i].i, AT_COL_EDGE;
		return AT_COLS;
	}
	if (x < hx) {
		for (int i = 0; i < nvr; i++)
			if (abs(y - (vr[i].at + vr[i].size)) <= 2)
				return *at = vr[i].i, AT_ROW_EDGE;
		return AT_ROWS;
	}
	int qx, qy, w, h, e;
	if (arrow_at(*r, *c, &qx, &qy, &w) && x >= qx && y >= qy && !(ed.mode && edit_points()))
		return *at = *c, AT_FILTER;
	Rect q = chosen();
	if (!ed.mode && q.r1 < ROWS - 1 && q.c1 < COLS - 1 && (e = seen(q, &qx, &qy, &w, &h)) && (e & 12) == 12 && abs(x - (qx + w - 2)) <= 4 && abs(y - (qy + h - 2)) <= 4)
		return AT_HANDLE;
	return AT_CELL;
}

static void drag_to(int x, int y)
{
	Tab *t = cur();
	int r = nearest(vr, nvr, y - grid->y), c = nearest(vc, nvc, x - grid->x);
	if (held.what == AT_CELL) {
		if (ed.mode)
			edit_point(r, c, 1);
		else if (r != t->ar || c != t->ac)
			t->ar = r, t->ac = c, refresh();
	} else if (held.what == AT_COLS)
		t->ac = c, t->ar = ROWS - 1, refresh();
	else if (held.what == AT_ROWS)
		t->ar = r, t->ac = COLS - 1, refresh();
	else if (held.what == AT_HANDLE) {   /* (the way it's gone further) */
		Rect q = chosen();
		int dy = r > q.r1 ? r - q.r1 : r < q.r0 ? q.r0 - r : 0, dx = c > q.c1 ? c - q.c1 : c < q.c0 ? q.c0 - c : 0;
		fill_to = q;
		if (dy >= dx)
			fill_to.r0 = r < q.r0 ? r : q.r0, fill_to.r1 = r > q.r1 ? r : q.r1;
		else
			fill_to.c0 = c < q.c0 ? c : q.c0, fill_to.c1 = c > q.c1 ? c : q.c1;
		filling = 1;
		ui_damage(grid);
	}
}

static void scroll_on(void *arg)   /* (dragged past an edge: it goes on) */
{
	(void)arg;
	if (held.what < AT_CELL || held.what > AT_HANDLE || (!auto_dx && !auto_dy))
		return;
	Tab *t = cur();
	t->top += auto_dy, t->left += auto_dx;
	t->top = t->top < t->frow ? t->frow : t->top >= ROWS ? ROWS - 1 : t->top, t->left = t->left < t->fcol ? t->fcol : t->left >= COLS ? COLS - 1 : t->left;
	lay_out();
	drag_to(held.x, held.y);
	ui_damage(grid);
	ui_timer(60, scroll_on, NULL);
}

static void set_cursor(int what)
{
	static Cursor made[4];
	static int was = -1;
	int k = what == AT_COL_EDGE || what == AT_SPLIT ? 1 : what == AT_ROW_EDGE ? 2 : what == AT_HANDLE ? 3 : 0;
	if (k == was)
		return;
	was = k;
	if (k && !made[k])
		made[k] = XCreateFontCursor(ui_display(), k == 1 ? 108 : k == 2 ? 116 : 34);   /* (sb_h_double_arrow, sb_v..., crosshair) */
	if (k)
		XDefineCursor(ui_display(), win->xwin, made[k]);
	else
		XUndefineCursor(ui_display(), win->xwin);
}

static void size_all(int cols, int at, int size)   /* (all those chosen with it, when it's one of them) */
{
	Rect q = chosen();
	int a = at, b = at;
	if (cols ? q.r0 == 0 && q.r1 == ROWS - 1 && at >= q.c0 && at <= q.c1 : q.c0 == 0 && q.c1 == COLS - 1 && at >= q.r0 && at <= q.r1)
		a = cols ? q.c0 : q.r0, b = cols ? q.c1 : q.r1;
	b = b - a > 20000 ? a + 20000 : b;
	edit_begin(book, cols ? _("Column Width") : _("Row Height"));
	for (int i = a; i <= b; i++) {
		if (cols) {
			int w = size < 0 ? fit_column(i) : size;
			if (size >= 0 || w)
				edit_width(book, book->active, i, w > 1500 ? 1500 : w);
		} else
			edit_height(book, book->active, i, size < 0 ? 0 : size > 800 ? 800 : size);
	}
	edit_end(book);
	refresh();
}

static int fill_down_far(Rect q)   /* (as far as what's beside it goes) */
{
	int r = q.r1;
	for (int s = 0; s < 2 && r == q.r1; s++) {
		int c = s ? q.c1 + 1 : q.c0 - 1;
		if (c >= 0 && c < COLS && !empty_at(q.r1, c))
			while (r + 1 < ROWS && !empty_at(r + 1, c))
				r++;
	}
	return r;
}

static int wheel(const XButtonEvent *b)
{
	Tab *t = cur();
	if (b->button > 7)   /* (Back and Forward) */
		return 1;
	int side_ = b->button > 5 || b->state & ShiftMask, d = b->button == Button4 || b->button == 6 ? -1 : 1;
	if (b->state & ControlMask) {
		set_zoom(zoom - d * 10);
		return 1;
	}
	int *at = side_ ? &t->left : &t->top, lo = side_ ? t->fcol : t->frow, hi = side_ ? COLS - 1 : ROWS - 1;
	for (int n = side_ ? 1 : 3; n > 0 && *at + d >= lo && *at + d <= hi; n--)   /* (those not shown don't count) */
		do
			*at += d;
		while (*at > lo && *at < hi && (side_ ? !col_width(*at) : row_hidden(t, *at)));
	*at = *at < lo ? lo : *at > hi ? hi : *at;
	ui_damage(grid);
	return 1;
}

static void let_go(void)   /* (the sheet it was held on isn't in sight now: as if it hadn't been) */
{
	Tab *t = held.id == book->id ? book->tab[held.slot] : NULL;
	int cols = held.what == AT_COL_EDGE;
	if (t && held.moved && (cols || held.what == AT_ROW_EDGE) && held.at < (cols ? t->ncw : t->nrh))
		(cols ? t->cw : t->rh)[held.at] = (uint16_t)held.was;
	held.what = AT_NONE, filling = 0;
	ui_timer_cancel(scroll_on, NULL);
}

/* the right button: what's under it chosen, when it isn't already, and its menu */
static void press_right(Tab *t, const XButtonEvent *b, int what, int r, int c, int at)
{
	Rect q = chosen();
	if (what == AT_TAB) {
		tab_menu(at, b->x_root, b->y_root);
		return;
	}
	what = what == AT_FILTER ? AT_CELL : what;
	if ((what < AT_CELL || what > AT_ROW_EDGE) && what != AT_HANDLE)
		return;
	if (!edit_commit())
		return;
	int heads = what == AT_COLS || what == AT_COL_EDGE ? 1 : what == AT_ROWS || what == AT_ROW_EDGE ? 2 : 0;
	if (heads == 1 && !(q.r0 == 0 && q.r1 == ROWS - 1 && c >= q.c0 && c <= q.c1))
		t->r = 0, t->c = c, t->ar = ROWS - 1, t->ac = c, refresh();
	else if (heads == 2 && !(q.c0 == 0 && q.c1 == COLS - 1 && r >= q.r0 && r <= q.r1))
		t->r = r, t->c = 0, t->ar = r, t->ac = COLS - 1, refresh();
	else if (!heads && what == AT_CELL && !(r >= q.r0 && r <= q.r1 && c >= q.c0 && c <= q.c1))
		choose(r, c, 0);
	context_menu(heads, b->x_root, b->y_root);
}

/* pressed on a sheet's tab, or on the one that adds a sheet */
static void press_tab(int what, int at, int twice, int pointing)
{
	if (!pointing && !edit_commit())
		return;
	if (what == AT_NEW_TAB) {
		if (!ed.mode)
			tab_add();
	} else if (twice)
		tab_rename(at);
	else
		sheet_go(at);
}

/* pressed on what's held whatever is being typed: the scroll bars, the tabs' arrows, a column's or a row's edge.
   (1: it was one of them) */
static int press_edge(Widget *w, const XButtonEvent *b, int what, int at, int twice)
{
	switch (what) {
	case AT_VBAR: ui_bar_press(&vbar, b->y - w->y, foot()); return 1;
	case AT_HBAR: ui_bar_press(&hbar, b->x - w->x - split_x(), side() - split_x()); return 1;
	case AT_NAV: {
		int n = tab_first, end = book->ntab - 1;
		n = at == 0 ? 0 : at == 1 ? n - 1 : at == 2 ? n + 1 : end;
		tab_first = n < 0 ? 0 : n > end ? end : n;
		ui_damage(w);
		return 1;
	}
	case AT_COL_EDGE: case AT_ROW_EDGE:
		if (twice) {
			held.what = AT_NONE;
			size_all(what == AT_COL_EDGE, at, -1);
		} else
			held.start = what == AT_COL_EDGE ? col_width(at) : row_height(at);
		return 1;
	default: break;
	}
	return 0;
}

/* pressed in the text being typed: the caret there */
static void press_edit(const XButtonEvent *b, int r, int c)
{
	int x, y, cw, ch;
	cell_rect(merged(r, c), &x, &y, &cw, &ch);
	ed.caret = ed.anch = edit_index_at(font_of(style_at(r, c)), b->x - x - 3, b->y - y), ed.mode = ED_EDIT;
	held.what = AT_NONE;
	refresh();
}

/* the fill handle: pressed twice, filled as far as what's beside it goes */
static void press_handle(int twice)
{
	if (twice) {
		Rect q = chosen(), to = q;
		held.what = AT_NONE, filling = 0;
		to.r1 = fill_down_far(q);
		if (to.r1 > q.r1)
			cmd_fill(q, to);
	}
}

/* on a heading, or on the corner they meet in: whole columns, whole rows, all of it */
static void press_heads(Tab *t, int what, int r, int c, int shift)
{
	int more = shift && what != AT_CORNER;
	if (!more)
		t->r = what == AT_ROWS ? r : 0, t->c = what == AT_COLS ? c : 0;
	t->ar = what == AT_ROWS ? r : ROWS - 1, t->ac = what == AT_COLS ? c : COLS - 1;
	refresh();
}

static void press(Widget *w, Tab *t, const XButtonEvent *b)
{
	static Time last;
	static int lx, ly;
	int r, c, at;
	int what = where(b->x, b->y, &r, &c, &at), twice = b->button == Button1 && b->time - last < 400 && abs(b->x - lx) < 4 && abs(b->y - ly) < 4;
	last = twice ? 0 : b->time, lx = b->x, ly = b->y;
	if (b->button == Button3)
		press_right(t, b, what, r, c, at);
	if (b->button != Button1)
		return;
	int pointing = ed.mode && edit_points();
	if (what == AT_TAB || what == AT_NEW_TAB) {
		press_tab(what, at, twice, pointing);
		return;
	}
	if (what == AT_FILTER) {
		filter_open(at);
		return;
	}
	held.what = what, held.r = r, held.c = c, held.at = at, held.x = b->x, held.y = b->y, held.moved = 0, held.slot = book->active, held.id = book->id;
	if (press_edge(w, b, what, at, twice))
		return;
	if (pointing && (what == AT_CELL || what == AT_COLS || what == AT_ROWS)) {
		edit_point(what == AT_COLS ? -1 : r, what == AT_ROWS ? -1 : c, (b->state & ShiftMask) != 0);
		return;
	}
	if (ed.mode && what == AT_CELL && ed.slot == book->active && r == ed.r && c == ed.c && !ed.bar) {   /* (in the text itself) */
		press_edit(b, r, c);
		return;
	}
	if (!edit_commit()) {
		held.what = AT_NONE;
		return;
	}
	if (what == AT_HANDLE)
		press_handle(twice);
	else if (what == AT_CELL) {
		if (twice)
			edit_open(0), held.what = AT_NONE;
		else
			choose(r, c, (b->state & ShiftMask) != 0);
	} else if (what == AT_COLS || what == AT_ROWS || what == AT_CORNER)
		press_heads(t, what, r, c, (b->state & ShiftMask) != 0);
}

/* a column's edge, or a row's, dragged: as wide as it's now (as it's dragged; kept as one step when it's let go) */
static void drag_edge(const Widget *w, Tab *t, int x, int y)
{
	int cols = held.what == AT_COL_EDGE;
	const Vis *v = cols ? vis_c(held.at) : vis_r(held.at);
	int size = (cols ? x - w->x : y - w->y) - (v ? v->at : 0);
	uint16_t **p = cols ? &t->cw : &t->rh;
	int *n = cols ? &t->ncw : &t->nrh;
	if (held.at >= *n) {   /* (room for it) */
		int to = held.at + 1;
		if (!(*p = realloc(*p, (size_t)to * 2)))
			abort();
		memset(*p + *n, 0, (size_t)(to - *n) * 2), *n = to;
	}
	if (!held.moved)
		held.moved = 1, held.was = (*p)[held.at];
	size = (size < 3 ? 3 : size) * 100 / zoom;
	(*p)[held.at] = (uint16_t)(held.start = size < 2 ? 2 : size);
}

static void drag(Widget *w, Tab *t, int x, int y)
{
	held.x = x, held.y = y;
	if (held.what == AT_VBAR) ui_bar_motion(&vbar, y - w->y);
	else if (held.what == AT_HBAR) ui_bar_motion(&hbar, x - w->x - split_x());
	else if (held.what == AT_SPLIT) {
		int p = (x - w->x) * 100 / w->w;
		split = p < 20 ? 20 : p > 85 ? 85 : p;
		ui_damage(w);
	} else if (held.what == AT_COL_EDGE || held.what == AT_ROW_EDGE) {
		drag_edge(w, t, x, y);
		ui_damage(w);
	} else if (held.what >= AT_CELL && held.what <= AT_HANDLE) {
		auto_dx = held.what == AT_ROWS ? 0 : x > w->x + side() ? 1 : x < w->x + hx ? -1 : 0, auto_dy = held.what == AT_COLS ? 0 : y > w->y + foot() ? 1 : y < w->y + HY ? -1 : 0;
		drag_to(x, y);
		ui_timer_cancel(scroll_on, NULL);
		if (auto_dx || auto_dy)
			ui_timer(60, scroll_on, NULL);
	}
}

static void release(Widget *w, Tab *t)
{
	int what = held.what;
	held.what = AT_NONE;
	ui_timer_cancel(scroll_on, NULL);
	if (what == AT_VBAR || what == AT_HBAR) {
		t->top = vbar.first + t->frow, t->left = hbar.first + t->fcol;
		ui_bar_release(what == AT_VBAR ? &vbar : &hbar);
	} else if ((what == AT_COL_EDGE || what == AT_ROW_EDGE) && held.moved) {
		int cols = what == AT_COL_EDGE;
		if (held.at < (cols ? t->ncw : t->nrh))
			(cols ? t->cw : t->rh)[held.at] = (uint16_t)held.was;   /* (one step, from what it was) */
		size_all(cols, held.at, held.start);
	} else if (what == AT_HANDLE && filling) {
		Rect q = chosen(), to = fill_to;
		filling = 0;
		if (memcmp(&q, &to, sizeof q))
			cmd_fill(q, to);
	} else if (what == AT_CELL && painter_on())
		painter_used();
	filling = 0;
	ui_damage(w);
}

int grid_event(Widget *w, XEvent *e)
{
	Tab *t = cur();
	if (held.what && held.what != AT_VBAR && held.what != AT_HBAR && (held.slot != book->active || held.id != book->id))
		let_go();
	if (e->type == ButtonPress && e->xbutton.button >= Button4)
		return wheel(&e->xbutton);
	if (!held.what && charts_event(e))
		return 1;
	if (e->type == ButtonPress)
		press(w, t, &e->xbutton);
	else if (e->type == MotionNotify && !held.what) {
		int r, c, at;
		set_cursor(where(e->xmotion.x, e->xmotion.y, &r, &c, &at));
	} else if (e->type == MotionNotify)
		drag(w, t, e->xmotion.x, e->xmotion.y);
	else if (e->type == ButtonRelease && held.what)
		release(w, t);
	else if (e->type == LeaveNotify)
		set_cursor(AT_NONE);
	return 1;
}

void grid_start(void)
{
	vbar.owner = hbar.owner = grid;
}
