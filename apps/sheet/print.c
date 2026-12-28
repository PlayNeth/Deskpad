/* The sheet on paper: which cells go on which page, and how they're drawn there; Page Setup. */
#include "../../common/i18n.h"
#include "../works/print.h"
#include "sheet.h"
#include "util.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define PT 0.75   /* (a pixel of the screen's at 100%, in points) */
typedef struct { int i; double at, size; } Vis;
static int *cb, *rb, ncb, nrb;       /* (where each page's columns begin, and its rows; the last: the end) */
static int cbcap, rbcap;
static double k;                     /* (the scale) */
static Rect area;
static double headw, repw, reph;     /* (the row numbers' width; the rows and columns on every page) */
static int made, laid = -1;          /* (which sheet it was laid out for) */

static double cw(int c) { return col_width(c) * PT * k; }
static double rh(int r) { return row_height(r) * PT * k; }
static double heady(void) { return cur()->page.heads ? 14 * k : 0; }

static double wide(const Page *p) { return (p->across ? p->h : p->w) - p->left - p->right; }
static double tall(const Page *p) { return (p->across ? p->w : p->h) - p->top - p->bottom; }

static void mark(int **v, int *n, int *cap, int at)
{
	if (*n == *cap && !(*v = realloc(*v, (size_t)(*cap = *cap ? *cap * 2 : 64) * sizeof **v)))
		abort();
	(*v)[(*n)++] = at;
}

/* the pages at a scale: how many across and down (1 at least) */
static void broken(double scale)
{
	const Tab *t = cur();
	const Page *p = &t->page;
	k = scale;
	ncb = nrb = 0;
	headw = 0, repw = reph = 0;
	if (p->heads) {
		char b[16];
		snprintf(b, sizeof b, "%d", area.r1 + 1);
		headw = (double)strlen(b) * 6 * k + 8 * k;
	}
	for (int c = p->c0; c >= 0 && c <= p->c1; c++)
		repw += cw(c);
	for (int r = p->r0; r >= 0 && r <= p->r1; r++)
		reph += rh(r);
	double W = wide(p) - headw, H = tall(p) - heady(), x = 0, y = 0;
	repw = repw > W * 0.75 ? 0 : repw, reph = reph > H * 0.75 ? 0 : reph;
	for (int c = area.c0; c <= area.c1; c++) {
		double w = cw(c), rep = p->c0 >= 0 && repw > 0 && (ncb ? cb[ncb - 1] : area.c0) > p->c1 ? repw : 0;
		if (!ncb || x + w > W - rep + 0.01) {
			if (ncb && x <= 0)
				;
			else
				mark(&cb, &ncb, &cbcap, c), x = 0;
		}
		x += w;
	}
	mark(&cb, &ncb, &cbcap, area.c1 + 1);
	for (int r = area.r0; r <= area.r1; r++) {
		double h = rh(r), rep = p->r0 >= 0 && reph > 0 && (nrb ? rb[nrb - 1] : area.r0) > p->r1 ? reph : 0;
		if (!nrb || (y > 0 && y + h > H - rep + 0.01))
			mark(&rb, &nrb, &rbcap, r), y = 0;
		y += h;
	}
	mark(&rb, &nrb, &rbcap, area.r1 + 1);
	ncb--, nrb--;
}

/* a text that runs on past the last column: as far as it goes is printed too */
static int run_on(int last)
{
	const Tab *t = cur();
	double over = 0;
	int c = last;
	for (int r = area.r0; r <= area.r1 && last >= 0; r++) {
		if (!block_at(book, r, gcol(last))) {
			r |= 255;
			continue;
		}
		Cell q = book_get(book, gcol(last), r);
		const Style *s = &book->style[q.st];
		if (q.v.t != T_STR || s->flags & S_WRAP || (s->h != H_AUTO && s->h != H_LEFT) || row_hidden(t, r))
			continue;
		Face *f = face_of(*s->font ? s->font : book->font, s->flags & S_BOLD, s->flags & S_ITALIC);
		double w = face_width(f, (s->size ? s->size : book->size) / 2.0, book->str[q.v.s], (int)(book->slen[q.v.s] > 500 ? 500 : book->slen[q.v.s])) + 6 - col_width(last) * PT;
		over = w > over ? w : over;
	}
	while (over > 0 && c < COLS - 1 && c < last + 40)
		over -= col_width(++c) * PT;
	return c;
}

static int layout(void)
{
	const Tab *t = cur();
	const Page *p = &t->page;
	int was = zoom;
	zoom = 100;
	area = p->area;
	if (area.r1 < area.r0) {
		area = (Rect){0, 0, t->maxrow, t->maxcol};
		for (int i = 0; i < t->nchart; i++) {   /* (as far as they reach) */
			const Chart *c = &t->chart[i];
			int r = c->r, q = c->c, h = c->y + c->h, w = c->x + c->w;
			while (h > row_height(r) && r < ROWS - 1) h -= row_height(r++);
			while (w > col_width(q) && q < COLS - 1) w -= col_width(q++);
			area.r1 = r > area.r1 ? r : area.r1, area.c1 = q > area.c1 ? q : area.c1;
		}
		for (int i = 0; i < t->nmerge; i++)
			area.r1 = t->merge[i].r1 > area.r1 ? t->merge[i].r1 : area.r1, area.c1 = t->merge[i].c1 > area.c1 ? t->merge[i].c1 : area.c1;
		if (area.r1 >= 0 && area.c1 >= 0)
			area.c1 = area.c1 == t->maxcol ? run_on(area.c1) : area.c1;
	}
	laid = book->active;
	if (area.r1 < area.r0 || area.c1 < area.c0) {
		zoom = was, made = 0;
		return 0;
	}
	if (p->wide || p->tall) {   /* (as large as goes on so many) */
		int lo = 10, hi = 100;
		while (lo < hi) {
			int m = (lo + hi + 1) / 2;
			broken(m / 100.0);
			if ((!p->wide || ncb <= p->wide) && (!p->tall || nrb <= p->tall))
				lo = m;
			else
				hi = m - 1;
		}
		broken(lo / 100.0);
	} else
		broken(p->scale / 100.0);
	zoom = was;
	return made = ncb * nrb;
}

static void page_size(int i, double *w, double *h)
{
	const Page *p = &cur()->page;
	(void)i;
	*w = p->across ? p->h : p->w, *h = p->across ? p->w : p->h;
}

/* ---------- a page ---------- */

static Vis pc[2048], pr[4096];
static int npc, npr;
static double cells_x, cells_y, cells_w, cells_h;
static void text_line(Paper *p, Face *f, double size, double x, double y, double w, int al, RGB c, unsigned flags, const char *s, int n)
{
	double tw = face_width(f, size, s, n), at = al == H_RIGHT ? x + w - tw : al == H_CENTER ? x + (w - tw) / 2 : x;
	paper_text(p, f, size, at, y, c, s, n);
	if (flags & S_UNDER)
		paper_fill(p, at, y + size * 0.09, tw, size * 0.06, c);
	if (flags & S_STRIKE)
		paper_fill(p, at, y - size * 0.28, tw, size * 0.06, c);
}

static int bare(int r, int c)
{
	const Block *b = block_at(book, r, gcol(c));
	Rect m = merged(r, c);
	return (!b || !b->t[r & 255]) && m.r1 == m.r0 && m.c1 == m.c0;
}

static void cell_text(Paper *p, int r, int col, const Cell *q, double x, double y, double w, double h, double lx, double rx)
{
	char b[1024];
	Style own = *style_at(r, col), *st = &own;
	Face *f = face_of(*st->font ? st->font : book->font, st->flags & S_BOLD, st->flags & S_ITALIC);
	double size = (st->size ? st->size : book->size) / 2.0 * k, pad = 2.25 * k, room = w - 2 * pad, tw;
	const char *t = b;
	uint32_t fc;
	int n = fmt_value(book, q->v, book->fmt[st->fmt], b, sizeof b, &fc), al = st->h, wrap = st->flags & S_WRAP && q->v.t == T_STR;
	if (q->v.t == T_STR && !*book->fmt[st->fmt])
		t = book->str[q->v.s], n = (int)book->slen[q->v.s];
	if (!n || room <= 0)
		return;
	if (al == H_AUTO || al == H_JUSTIFY)
		al = q->v.t == T_NUM ? H_RIGHT : q->v.t == T_STR ? H_LEFT : H_CENTER;
	const CondLook *cl = cur()->ncond ? cond_look(book, gcol(col), r) : NULL;
	if (cl && cl->hide)
		return;
	if (cl && cl->icons && cl->icon >= 0 && al == H_LEFT) {   /* (beside its icon) */
		double in = cond_icon(h, k) + 1.5 * k;
		x += in, w -= in, room -= in, lx = fmax(lx, x);
		if (room <= 0)
			return;
	}
	RGB c = fc ? rgb(fc) : st->flags & S_COLOR ? rgb(st->color) : (RGB){0, 0, 0};
	int many = wrap || memchr(t, '\n', (size_t)n) != NULL;
	tw = many ? room : face_width(f, size, t, n);
	if (q->v.t == T_NUM && tw > room) {
		if (tw <= room * 1.12)   /* (it fitted on the screen, whose letters aren't so wide: a little smaller) */
			size *= room / tw;
		else {
			int fits = 0;
			for (int d = 10; !*book->fmt[st->fmt] && d > 1 && !fits; d--)
				n = fmt_general(q->v.d, b, sizeof b, loc_dec(), d), fits = face_width(f, size, b, n) <= room;
			if (!fits) {
				double one = face_width(f, size, "#", 1);
				for (n = 0; n < 200 && (n + 1) * one <= w; n++)
					b[n] = '#';
				b[n] = 0;
			}
		}
	}
	double lh = face_height(f, size), total;
	int nl = 0, at[512][2];
	for (int i = 0; i < n && nl < 512;) {   /* (its lines) */
		const char *e = memchr(t + i, '\n', (size_t)(n - i));
		int end = e ? (int)(e - t) : n;
		do {
			int l = wrap ? face_fit(f, size, t + i, end - i, room) : end - i;
			l = l <= 0 ? end - i : l;
			at[nl][0] = i, at[nl++][1] = l;
			i += l;
			while (i < end && t[i] == ' ')
				i++;
		} while (i < end && nl < 512);
		i = end + 1;
	}
	total = nl * lh;
	double ty = st->v == V_TOP ? y + 0.75 * k : st->v == V_MIDDLE ? y + (h - total) / 2 : y + h - 1.1 * k - total;
	ty = total > h && nl > 1 ? y + 0.75 * k : ty;
	double cx = x, cz = x + w;
	if (!many && tw > room && q->v.t == T_STR) {
		double over = tw - room, left = al == H_RIGHT ? over : al == H_CENTER ? over / 2 : 0, right = al == H_LEFT ? over : al == H_CENTER ? over / 2 : 0;
		cx = fmax(x - left - pad, lx), cz = fmin(x + w + right + pad, rx);
	}
	cx = fmax(cx, cells_x), cz = fmin(cz, cells_x + cells_w);
	double cy = fmax(y, cells_y), cb_ = fmin(y + h, cells_y + cells_h);
	if (cz <= cx || cb_ <= cy)
		return;
	paper_clip(p, cx, cy, cz - cx, cb_ - cy);
	for (int i = 0; i < nl && ty + i * lh < cb_; i++)
		text_line(p, f, size, x + pad, ty + i * lh + face_ascent(f, size), room, al, c, st->flags, t + at[i][0], at[i][1]);
	paper_unclip(p);
}

static void marks(Paper *p, int r, int c, double x, double y, double w, double h)   /* (what its conditional formats put under its text) */
{
	const CondLook *l = cond_look(book, gcol(c), r);
	double cx = fmax(x, cells_x), cz = fmin(x + w, cells_x + cells_w), cy = fmax(y, cells_y), cb = fmin(y + h, cells_y + cells_h);
	if (!l || (!l->bar && !l->icons) || cz <= cx || cb <= cy)
		return;
	paper_clip(p, cx, cy, cz - cx, cb - cy);
	cond_draw(p, l, style_at(r, c)->h, x, y, w, h, k);
	paper_unclip(p);
}

static void edge(Paper *p, double x0, double y0, double x1, double y1, int kind, RGB c)
{
	double w = (kind == L_MEDIUM ? 1.5 : kind == L_THICK ? 2.25 : 0.6) * k;
	if (kind == L_DOUBLE) {
		double d = 0.9 * k, dx = x0 == x1 ? d : 0, dy = x0 == x1 ? 0 : d;
		paper_line(p, x0 - dx, y0 - dy, x1 - dx, y1 - dy, w, LINE_SOLID, c), paper_line(p, x0 + dx, y0 + dy, x1 + dx, y1 + dy, w, LINE_SOLID, c);
	} else
		paper_line(p, x0, y0, x1, y1, w, kind == L_DASHED ? LINE_DASHED : kind == L_DOTTED ? LINE_DOTTED : LINE_SOLID, c);
}

static void borders(Paper *p, const Style *s, double x, double y, double w, double h)
{
	if (s->border[B_LEFT]) edge(p, x, y, x, y + h, s->border[B_LEFT], rgb(s->bcolor[B_LEFT]));
	if (s->border[B_TOP]) edge(p, x, y, x + w, y, s->border[B_TOP], rgb(s->bcolor[B_TOP]));
	if (s->border[B_RIGHT]) edge(p, x + w, y, x + w, y + h, s->border[B_RIGHT], rgb(s->bcolor[B_RIGHT]));
	if (s->border[B_BOTTOM]) edge(p, x, y + h, x + w, y + h, s->border[B_BOTTOM], rgb(s->bcolor[B_BOTTOM]));
}

static void joined(Paper *p, const Rect *m)   /* (merged cells, with what's of them on this page) */
{
	double x = 0, y = 0, w = 0, h = 0, x0 = -1e9, y0 = -1e9, vx = 0, vy = 0, vw = 0, vh = 0;
	int some = 0;
	for (int i = 0; i < npc; i++)
		if (pc[i].i >= m->c0 && pc[i].i <= m->c1) {
			if (x0 < -1e8) {
				double before = 0;
				for (int c = m->c0; c < pc[i].i; c++)
					before += cw(c);
				x0 = pc[i].at - before, vx = pc[i].at, some |= 1;
			}
			vw = pc[i].at + pc[i].size - vx;
		}
	for (int i = 0; i < npr; i++)
		if (pr[i].i >= m->r0 && pr[i].i <= m->r1) {
			if (y0 < -1e8) {
				double before = 0;
				for (int r = m->r0; r < pr[i].i; r++)
					before += rh(r);
				y0 = pr[i].at - before, vy = pr[i].at, some |= 2;
			}
			vh = pr[i].at + pr[i].size - vy;
		}
	if (some != 3)
		return;
	for (int c = m->c0; c <= m->c1; c++)
		w += cw(c);
	for (int r = m->r0; r <= m->r1; r++)
		h += rh(r);
	x = x0, y = y0;
	Cell q = book_get(book, gcol(m->c0), m->r0);
	const Style *s = style_at(m->r0, m->c0);
	if (style_grad(book, s))
		shade_paper(p, style_grad(book, s), x, y, w, h, vx, vy, vw, vh);
	else
		paper_fill(p, vx, vy, vw, vh, s->flags & S_FILL ? rgb(s->fill) : (RGB){255, 255, 255});
	if (cur()->page.grid) {
		const double b[] = {vx, vy, vx + vw, vy, vx + vw, vy + vh, vx, vy + vh};
		paper_lines(p, b, 4, 1, 0.4 * k, (RGB){150, 150, 150});
	}
	double was[4] = {cells_x, cells_y, cells_w, cells_h};
	cells_x = vx, cells_y = vy, cells_w = vw, cells_h = vh;
	marks(p, m->r0, m->c0, x, y, w, h);
	if (q.v.t)
		cell_text(p, m->r0, m->c0, &q, x, y, w, h, x, x + w);
	cells_x = was[0], cells_y = was[1], cells_w = was[2], cells_h = was[3];
}

/* a head's text, or a foot's: its codes made what they say */
static void head_text(char *out, size_t n, const char *t, int page, int pages, int *bold, double *size)
{
	size_t l = 0;
	time_t now = time(NULL);
	char b[300];
	*bold = 0;
	for (; *t && l < n - 1; t++) {
		if (*t != '&' || !t[1]) {
			out[l++] = *t;
			continue;
		}
		*b = 0;
		switch (toupper((unsigned char)*++t)) {
		case 'P': snprintf(b, sizeof b, "%d", page + 1); break;
		case 'N': snprintf(b, sizeof b, "%d", pages); break;
		case 'D': strftime(b, sizeof b, "%x", localtime(&now)); break;
		case 'T': strftime(b, sizeof b, "%H:%M", localtime(&now)); break;
		case 'A': snprintf(b, sizeof b, "%.200s", cur()->name); break;
		case 'F': snprintf(b, sizeof b, "%.250s", *path ? path_name(path) : _("Untitled")); break;
		case '&': snprintf(b, sizeof b, "&"); break;
		case 'B': *bold = 1; break;
		case '"':
			*bold |= strcasestr(t, "bold") && strchr(t + 1, '"') && strcasestr(t, "bold") < strchr(t + 1, '"');
			while (t[1] && *++t != '"')
				;
			break;
		case 'K': for (int i = 0; i < 6 && isxdigit((unsigned char)t[1]); i++) t++; break;
		default:
			if (isdigit((unsigned char)*t)) {
				*size = atoi(t);
				while (isdigit((unsigned char)t[1]))
					t++;
			}
		}
		size_t w = strlen(b);
		w = l + w < n ? w : n - 1 - l;
		memcpy(out + l, b, w), l += w;
	}
	out[l] = 0;
}

static void heads(Paper *p, int page)
{
	const Page *g = &cur()->page;
	double W, H;
	page_size(page, &W, &H);
	for (int i = 0; i < 6; i++) {
		char t[1200];
		int bold;
		double size = 10;
		if (!g->text[i])
			continue;
		head_text(t, sizeof t, g->text[i], page, made, &bold, &size);
		size = size < 4 ? 4 : size > 72 ? 72 : size;
		Face *f = face_of("", bold, 0);
		double lh = face_line(f, size);
		int nl = 1, j = 0;
		for (char *q = t; *q; q++)
			nl += *q == '\n';
		double y = i < 3 ? g->head : H - g->foot - nl * lh;
		for (char *q = t, *e; q; q = e, j++) {
			e = strchr(q, '\n');
			int n = e ? (int)(e++ - q) : (int)strlen(q);
			double tw = face_width(f, size, q, n);
			paper_text(p, f, size, i % 3 == 0 ? g->left : i % 3 == 1 ? (g->left + W - g->right - tw) / 2 : W - g->right - tw, y + j * lh + face_ascent(f, size), (RGB){0, 0, 0}, q, n);
		}
	}
}

static void chart_on_page(Paper *p, const Chart *c)   /* (what's of it on this page) */
{
	double x = pc[0].at, y = pr[0].at;
	if (!npc || !npr)
		return;
	int i = 0, j = 0;
	while (i < npc && pc[i].i < c->c) i++;
	while (j < npr && pr[j].i < c->r) j++;
	i < npc && pc[i].i == c->c ? (x = pc[i].at) : 0, j < npr && pr[j].i == c->r ? (y = pr[j].at) : 0;
	if (i >= npc || j >= npr)
		return;
	if (pc[i].i != c->c) {   /* (it began on a page before) */
		x = pc[i].at;
		for (int q = c->c; q < pc[i].i; q++)
			x -= cw(q);
	}
	if (pr[j].i != c->r) {
		y = pr[j].at;
		for (int q = c->r; q < pr[j].i; q++)
			y -= rh(q);
	}
	x += c->x * PT * k, y += c->y * PT * k;
	double w = c->w * PT * k, h = c->h * PT * k;
	if (x >= cells_x + cells_w || y >= cells_y + cells_h || x + w <= cells_x || y + h <= cells_y)
		return;
	paper_clip(p, cells_x, cells_y, cells_w, cells_h);
	chart_draw(p, c, x, y, w, h, k);
	paper_unclip(p);
}

static void page_draw(Paper *p, int page)
{
	const Tab *t = cur();
	const Page *g = &t->page;
	int was = zoom;
	if (laid != book->active)
		layout();
	if (page >= made)
		return;
	zoom = 100;
	int pcn = g->over ? page % ncb : page / nrb, prn = g->over ? page / ncb : page % nrb;
	double x = g->left + headw, y = g->top + heady(), W = 0, H = 0;
	npc = npr = 0;
	for (int pass = 0; pass < 2; pass++) {
		int a = pass ? cb[pcn] : g->c0, z = pass ? cb[pcn + 1] - 1 : g->c1;
		if (!pass && (g->c0 < 0 || repw <= 0 || cb[pcn] <= g->c1))
			continue;
		for (int c = a; c <= z && npc < 2048; c++)
			if (cw(c) > 0)
				pc[npc++] = (Vis){c, x + W, cw(c)}, W += cw(c);
	}
	for (int pass = 0; pass < 2; pass++) {
		int a = pass ? rb[prn] : g->r0, z = pass ? rb[prn + 1] - 1 : g->r1;
		if (!pass && (g->r0 < 0 || reph <= 0 || rb[prn] <= g->r1))
			continue;
		for (int r = a; r <= z && npr < 4096; r++)
			if (rh(r) > 0)
				pr[npr++] = (Vis){r, y + H, rh(r)}, H += rh(r);
	}
	double dx = g->midh ? (wide(g) - headw - W) / 2 : 0, dy = g->midv ? (tall(g) - heady() - H) / 2 : 0;
	for (int i = 0; i < npc; i++) pc[i].at += dx;
	for (int i = 0; i < npr; i++) pr[i].at += dy;
	x += dx, y += dy;
	cells_x = x, cells_y = y, cells_w = W, cells_h = H;
	for (int i = 0; i < npr; i++)
		for (int j = 0; j < npc;) {   /* (those alike side by side as one) */
			Style own = *style_at(pr[i].i, pc[j].i), *s = &own;
			int e = j + 1;
			const Grad *g = style_grad(book, s);
			while (e < npc && !g && s->flags & S_FILL && style_at(pr[i].i, pc[e].i)->flags & S_FILL && style_at(pr[i].i, pc[e].i)->fill == s->fill && !style_grad(book, style_at(pr[i].i, pc[e].i)))
				e++;
			if (g) {
				Rect m = merged(pr[i].i, pc[j].i);
				if (m.r1 == m.r0 && m.c1 == m.c0)
					shade_paper(p, g, pc[j].at, pr[i].at, pc[j].size, pr[i].size, pc[j].at, pr[i].at, pc[j].size, pr[i].size);
			} else if (s->flags & S_FILL)
				paper_fill(p, pc[j].at, pr[i].at, pc[e - 1].at + pc[e - 1].size - pc[j].at, pr[i].size, rgb(s->fill));
			j = e;
		}
	if (g->grid) {
		const RGB c = {150, 150, 150};
		for (int i = 0; i <= npr; i++)
			paper_line(p, x, i < npr ? pr[i].at : y + H, x + W, i < npr ? pr[i].at : y + H, 0.4 * k, LINE_SOLID, c);
		for (int i = 0; i <= npc; i++)
			paper_line(p, i < npc ? pc[i].at : x + W, y, i < npc ? pc[i].at : x + W, y + H, 0.4 * k, LINE_SOLID, c);
	}
	for (int i = 0; i < npr && t->ncond; i++)
		for (int j = 0; j < npc; j++) {
			Rect m = merged(pr[i].i, pc[j].i);
			if (m.r1 == m.r0 && m.c1 == m.c0)
				marks(p, pr[i].i, pc[j].i, pc[j].at, pr[i].at, pc[j].size, pr[i].size);
		}
	for (int i = 0; i < npr; i++) {
		int r = pr[i].i;
		for (int c = pc[0].i - 1, n = 0; npc && c >= 0 && n < 30 && bare(r, pc[0].i); c--, n++)   /* (one that began on the page before, and runs in) */
			if (!bare(r, c)) {
				Cell q = book_get(book, gcol(c), r);
				Rect m = merged(r, c);
				double at = pc[0].at, rx = x + W;
				for (int z = c; z < pc[0].i; z++)
					at -= cw(z);
				for (int z = 1; z < npc; z++)
					if (!bare(r, pc[z].i)) {
						rx = pc[z].at;
						break;
					}
				if (q.v.t == T_STR && m.c0 == m.c1)
					cell_text(p, r, c, &q, at, pr[i].at, cw(c), pr[i].size, at, rx);
				break;
			}
		for (int j = 0; j < npc; j++) {
			Cell q = book_get(book, gcol(pc[j].i), r);
			Rect m = merged(r, pc[j].i);
			double lx = pc[j].at, rx = pc[j].at + pc[j].size;
			if (!q.v.t || m.r1 > m.r0 || m.c1 > m.c0)
				continue;
			if (q.v.t == T_STR) {
				for (int z = j + 1; z < npc && bare(r, pc[z].i); z++)
					rx = pc[z].at + pc[z].size;
				for (int z = j - 1; z >= 0 && bare(r, pc[z].i); z--)
					lx = pc[z].at;
			}
			cell_text(p, r, pc[j].i, &q, pc[j].at, pr[i].at, pc[j].size, pr[i].size, lx, rx);
		}
	}
	for (int i = 0; i < t->nmerge; i++)
		joined(p, &t->merge[i]);
	for (int i = 0; i < npr; i++)
		for (int j = 0; j < npc; j++) {
			int r = pr[i].i, c = pc[j].i;
			Style s = *style_at(r, c);
			if (!(s.border[0] | s.border[1] | s.border[2] | s.border[3]))
				continue;
			Rect m = merged(r, c);
			if (m.r1 > m.r0 || m.c1 > m.c0) {
				s = *style_at(m.r0, m.c0);
				if (c != m.c0) s.border[B_LEFT] = 0;
				if (c != m.c1) s.border[B_RIGHT] = 0;
				if (r != m.r0) s.border[B_TOP] = 0;
				if (r != m.r1) s.border[B_BOTTOM] = 0;
			}
			borders(p, &s, pc[j].at, pr[i].at, pc[j].size, pr[i].size);
		}
	if (g->heads) {
		Face *f = face_of("", 0, 0);
		double size = 8.5 * k, asc = face_ascent(f, size), fh = face_height(f, size), hy = heady();
		const RGB line = {120, 120, 120}, back = {232, 232, 232};
		char b[16];
		paper_fill(p, x - headw, y - hy, W + headw, hy, back), paper_fill(p, x - headw, y, headw, H, back);
		for (int j = 0; j < npc; j++) {
			int n = cell_name(b, sizeof b, 0, pc[j].i) - 1;
			paper_text(p, f, size, pc[j].at + (pc[j].size - face_width(f, size, b, n)) / 2, y - hy + (hy - fh) / 2 + asc, (RGB){0, 0, 0}, b, n);
			paper_line(p, pc[j].at, y - hy, pc[j].at, y, 0.4 * k, LINE_SOLID, line);
		}
		for (int i = 0; i < npr; i++) {
			int n = snprintf(b, sizeof b, "%d", pr[i].i + 1);
			paper_text(p, f, size, x - headw + (headw - face_width(f, size, b, n)) / 2, pr[i].at + (pr[i].size - fh) / 2 + asc, (RGB){0, 0, 0}, b, n);
			paper_line(p, x - headw, pr[i].at, x, pr[i].at, 0.4 * k, LINE_SOLID, line);
		}
		const double r[] = {x - headw, y - hy, x + W, y - hy, x + W, y + H, x - headw, y + H};
		paper_lines(p, r, 4, 1, 0.4 * k, line);
		paper_line(p, x, y - hy, x, y + H, 0.4 * k, LINE_SOLID, line), paper_line(p, x - headw, y, x + W, y, 0.4 * k, LINE_SOLID, line);
	}
	for (int i = 0; i < t->nchart; i++)
		chart_on_page(p, &t->chart[i]);
	heads(p, page);
	zoom = was;
}

static int here(void)   /* (the page the cell's on) */
{
	const Tab *t = cur();
	int c = 0, r = 0;
	if (!layout())
		return 0;
	while (c + 1 < ncb && t->c >= cb[c + 1]) c++;
	while (r + 1 < nrb && t->r >= rb[r + 1]) r++;
	return t->page.over ? r * ncb + c : c * nrb + r;
}

/* ---------- Page Setup ---------- */

static UiSheet *set;
static int set_slot;                 /* (whose sheet's) */
static Widget *scale_r, *fit_r, *scale_e, *wide_e, *tall_e, *grid_c, *heads_c, *midh_c, *midv_c, *down_r, *over_r, *area_e, *rows_e, *cols_e, *text_e[6];

static void changed(Widget *w) { (void)w, ui_sheet_changed(set); }
static void fit_typed(Widget *w)
{
	int fit = w != scale_e;
	if (fit_r->value != fit)
		fit_r->value = fit, scale_r->value = !fit, ui_redraw(set->win);
	changed(w);
}

/* a place typed in: "A1:D20", "1:2", "A:A"; 0: it isn't one (or, empty, there's none) */
static int place_typed(const char *t, Rect *q)
{
	int slot;
	return place_parse(book, t, gcol(0), D_LOCAL, &slot, q);
}

static void set_apply(UiWindow *w)
{
	(void)w;
	Tab *tab = book->tab[set_slot];
	if (!tab)
		return;
	Page n = tab->page;
	PageShape s;
	Rect a = {0, 0, -1, -1}, r = {-1, 0, -1, 0}, c = {0, -1, 0, -1};
	if (!shape_read(&s))
		return;
	const Widget *const e[] = {area_e, rows_e, cols_e};
	Rect *const to[] = {&a, &r, &c};
	for (int i = 0; i < 3; i++)
		if (*e[i]->text && !place_typed(e[i]->text, to[i])) {
			char t[300];
			snprintf(t, sizeof t, _("\"%.100s\" isn't a place in the sheet. Write cells as A1:D20, rows as 1:2 and columns as A:B."), e[i]->text);
			ui_message(_("Page Setup"), t);
			return;
		}
	edit_begin(book, _("Page Setup"));
	edit_page(book, set_slot);
	Page *p = &tab->page;
	n.w = s.w, n.h = s.h, n.left = s.left, n.right = s.right, n.top = s.top, n.bottom = s.bottom, n.head = s.head, n.foot = s.foot, n.across = s.across;
	n.scale = atoi(scale_e->text), n.scale = n.scale < 10 ? 10 : n.scale > 400 ? 400 : n.scale;
	n.wide = fit_r->value ? atoi(wide_e->text) : 0, n.tall = fit_r->value ? atoi(tall_e->text) : 0;
	n.wide = n.wide < 0 ? 0 : n.wide > 999 ? 999 : n.wide, n.tall = n.tall < 0 ? 0 : n.tall > 999 ? 999 : n.tall;
	n.grid = grid_c->value, n.heads = heads_c->value, n.midh = midh_c->value, n.midv = midv_c->value, n.over = over_r->value;
	n.area = a, n.r0 = r.r0, n.r1 = r.r1, n.c0 = c.c0, n.c1 = c.c1;
	memcpy(n.text, p->text, sizeof n.text);
	*p = n;
	for (int i = 0; i < 6; i++)
		page_text(p, i, text_e[i]->text, strlen(text_e[i]->text));
	edit_end(book);
	refresh();
	print_preview_again();
}

static void set_gone(UiWindow *w) { (void)w, set = NULL; }

static void place_shows(char *t, size_t n, Rect q, int rows)   /* (rows 1: rows; 2: columns; 0: cells) */
{
	char a[16], z[16];
	cell_name(a, sizeof a, q.r0, q.c0), cell_name(z, sizeof z, q.r1, q.c1);
	if (rows == 1)
		snprintf(t, n, "%d:%d", q.r0 + 1, q.r1 + 1);
	else if (rows == 2)
		a[strcspn(a, "0123456789")] = 0, z[strcspn(z, "0123456789")] = 0, snprintf(t, n, "%s:%s", a, z);
	else
		snprintf(t, n, "%s:%s", a, z);
}

static void area_chosen(Widget *w)
{
	(void)w;
	char t[40];
	Rect q = chosen();
	place_shows(t, sizeof t, q, 0);
	ui_set_text(area_e, q.r1 == ROWS - 1 || q.c1 == COLS - 1 ? "" : t);
	changed(area_e), ui_redraw(set->win);
}

void page_setup(void)
{
	if (!edit_commit())
		return;
	if (set) {
		XRaiseWindow(ui_display(), set->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Page"), _("Header and Footer"), _("Sheet")};
	const Page *p = &cur()->page;
	set_slot = book->active;
	if (!(set = ui_sheet(_("Page Setup"), tabs, 3, 430, 400, set_apply)))
		return;
	set->win->on_destroy = set_gone;
	ui_window_icon_named(set->win, "document-print");
	int x, y, w, h;
	char t[80];
	UiWindow *u = set->win;
	ui_sheet_page_rect(set, &x, &y, &w, &h);
	shape_page(set, 0, &(PageShape){p->w, p->h, p->left, p->right, p->top, p->bottom, p->head, p->foot, p->across}, 1);
#define ON(n, q) ui_on_page((q), set->tabs, n)
	int sy = y + 210;
	ON(0, ui_add(u, UI_GROUP, x, sy, w, 76, _("Size of what's printed")));
	int lw = ui_text_w(_("Scale:"), 0) + 24;
	ON(0, scale_r = ui_add(u, UI_RADIO, x + 12, sy + 19, lw, 18, _("Scale:")));
	snprintf(t, sizeof t, "%d", p->scale);
	ON(0, scale_e = ui_add(u, UI_EDIT, x + 16 + lw, sy + 18, 40, 21, t));
	ON(0, ui_add(u, UI_LABEL, x + 60 + lw, sy + 21, 20, 16, "%"));
	lw = ui_text_w(_("Fit on"), 0) + 24;
	ON(0, fit_r = ui_add(u, UI_RADIO, x + 12, sy + 45, lw, 18, _("Fit on")));
	*t = 0;
	if (p->wide || !p->tall)
		snprintf(t, sizeof t, "%d", p->wide ? p->wide : 1);
	int cx = x + 14 + lw;
	ON(0, wide_e = ui_add(u, UI_EDIT, cx, sy + 44, 34, 21, t));
	const char *a = _("page(s) across and"), *b = _("down (empty: as many as it takes)");
	ON(0, ui_add(u, UI_LABEL, cx + 40, sy + 47, ui_text_w(a, 0) + 2, 16, a));
	cx += 46 + ui_text_w(a, 0);
	*t = 0;
	if (p->tall)
		snprintf(t, sizeof t, "%d", p->tall);
	ON(0, tall_e = ui_add(u, UI_EDIT, cx, sy + 44, 34, 21, t));
	Widget *bl = ui_add(u, UI_LABEL, cx + 40, sy + 40, x + w - cx - 44, 30, b);
	ON(0, bl);
	scale_r->group = fit_r->group = 5, fit_r->value = p->wide || p->tall, scale_r->value = !fit_r->value;
	scale_e->on_change = wide_e->on_change = tall_e->on_change = fit_typed, scale_r->on_change = fit_r->on_change = changed;

	const char *const part[] = {_("Header"), _("Footer")}, *const side[] = {_("Left:"), _("Center:"), _("Right:")};
	lw = 0;
	for (int i = 0; i < 3; i++)
		lw = ui_text_w(side[i], 0) > lw ? ui_text_w(side[i], 0) : lw;
	for (int f = 0; f < 2; f++) {
		int gy = y + f * 112;
		ON(1, ui_add(u, UI_GROUP, x, gy, w, 104, part[f]));
		for (int i = 0; i < 3; i++) {
			ON(1, ui_add(u, UI_LABEL, x + 12, gy + 23 + i * 26, lw + 4, 16, side[i]));
			ON(1, text_e[f * 3 + i] = ui_add(u, UI_EDIT, x + 24 + lw, gy + 20 + i * 26, w - lw - 36, 21, p->text[f * 3 + i] ? p->text[f * 3 + i] : ""));
			text_e[f * 3 + i]->on_change = changed;
		}
	}
	const char *codes = _("&P is the page's number, &N how many there are, &D the date, &T the time, &F the file's name and &A the sheet's.");
	ON(1, ui_add(u, UI_LABEL, x, y + 228, w, ui_label_h(codes, w), codes));

	const char *const l[] = {_("Print only:"), _("Rows on every page:"), _("Columns on every page:")};
	lw = 0;
	for (int i = 0; i < 3; i++)
		lw = ui_text_w(l[i], 0) > lw ? ui_text_w(l[i], 0) : lw;
	lw += 10;
	Widget **const e[] = {&area_e, &rows_e, &cols_e};
	for (int i = 0; i < 3; i++) {
		*t = 0;
		if (i == 0 && p->area.r1 >= p->area.r0)
			place_shows(t, sizeof t, p->area, 0);
		else if (i == 1 && p->r0 >= 0)
			place_shows(t, sizeof t, (Rect){p->r0, 0, p->r1, 0}, 1);
		else if (i == 2 && p->c0 >= 0)
			place_shows(t, sizeof t, (Rect){0, p->c0, 0, p->c1}, 2);
		ON(2, ui_add(u, UI_LABEL, x, y + 7 + i * 28, lw, 16, l[i]));
		ON(2, *e[i] = ui_add(u, UI_EDIT, x + lw, y + 4 + i * 28, 110, 21, t));
		(*e[i])->on_change = changed;
	}
	area_e->hint = _("everything"), rows_e->hint = "1:1", cols_e->hint = "A:A";
	const char *cl = _("What's chosen");
	Widget *q = ui_add(u, UI_BUTTON, x + lw + 118, y + 3, ui_text_w(cl, 0) + 20, 23, cl);
	ON(2, q);
	q->on_change = area_chosen;
	const struct { Widget **w; const char *t; int v; } c[] = {{&grid_c, _("Gridlines"), p->grid}, {&heads_c, _("Row numbers and column letters"), p->heads}, {&midh_c, _("In the middle of the page across"), p->midh},
		{&midv_c, _("In the middle of the page down"), p->midv}};
	for (int i = 0; i < 4; i++) {
		ON(2, *c[i].w = ui_add(u, UI_CHECK, x, y + 98 + i * 22, w, 18, c[i].t));
		(*c[i].w)->value = c[i].v, (*c[i].w)->on_change = changed;
	}
	ON(2, ui_add(u, UI_GROUP, x, y + 196, w, 66, _("Order of the pages")));
	ON(2, down_r = ui_add(u, UI_RADIO, x + 12, y + 214, w - 24, 18, _("Down, then across")));
	ON(2, over_r = ui_add(u, UI_RADIO, x + 12, y + 236, w - 24, 18, _("Across, then down")));
	down_r->group = over_r->group = 6, down_r->value = !p->over, over_r->value = p->over, down_r->on_change = over_r->on_change = changed;
#undef ON
	ui_show(u);
}

void page_setup_closed(void)
{
	if (set)
		ui_close(set->win);
}

const Prints *sheet_prints(void)
{
	static char title[300];
	static const Prints j = {title, "Deskpad Sheet", layout, page_size, page_draw, here, page_setup, NULL};
	snprintf(title, sizeof title, "%.250s", *path ? path_name(path) : _("Untitled"));
	return &j;
}
