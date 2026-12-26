/* The pages: laid out down the window, their pictures asked of the worker a piece at a time, and what the pointer does on them. */
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "../../common/util.h"
#include "folio.h"

#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <wctype.h>

int here, turn, mode, spread, fit_ = FIT_WIDE, full_on, note_on, note_page, tool, tool_stays;
double zoom = 100, pen_width = 2, text_size = 12;
uint32_t mark_color = 0xffe14a, pen_color = 0x1040d0, text_color;

enum { GAP = 10, EDGE = 12, PIECE = 1200 };
static int epoch;                        /* (goes up when the pages aren't those there were) */
static int npages, *px_, *py_, sx, sy, tw, th;   /* (each page's corner, as if nothing were scrolled; all of it) */
static UiBar vbar, hbar;
static const RGB desk = {128, 128, 128}, shade = {80, 80, 80}, black = {0, 0, 0};

/* ---------- where they are ---------- */

double page_w(int i) { double w, h; src->size(i, &w, &h); return w; }
double page_h(int i) { double w, h; src->size(i, &w, &h); return h; }
static void seen_size(int i, double *w, double *h)
{
	src->size(i, w, h);
	if (turn & 1) {
		double t = *w;
		*w = *h, *h = t;
	}
}

static int wide(void) { return view->w - (full_on ? 0 : UI_SCROLL_W); }
static int tall(void) { return view->h - (full_on || tw <= wide() ? 0 : UI_SCROLL_W); }

double view_scale(void) { return zoom / 75; }
static int PW(int i) { double w, h; seen_size(i, &w, &h); return (int)(w * view_scale() + 0.5); }
static int PH(int i) { double w, h; seen_size(i, &w, &h); return (int)(h * view_scale() + 0.5); }

static void fitted(void)
{
	double w = 1, h = 1, a, b, wide_ = 0;
	int n = here / (spread ? 2 : 1) * (spread ? 2 : 1), edge = full_on ? 0 : EDGE;
	for (int i = n; i < npages && i < n + (spread ? 2 : 1); i++)
		seen_size(i, &a, &b), wide_ += a, h = b > h ? b : h;
	for (int i = 0; fit_ == FIT_WIDE && i < npages; i += spread ? 2 : 1) {   /* (the widest there is, so going from page to page doesn't change it) */
		seen_size(i, &a, &b);
		double r = a;
		if (spread && i + 1 < npages)
			seen_size(i + 1, &a, &b), r += a;
		wide_ = r > wide_ ? r : wide_;
	}
	w = wide_ > w ? wide_ : w;
	double kw = (wide() - 2 * edge - (spread ? GAP : 0)) / w, kh = (view->h - 2 * edge) / h, k = fit_ == FIT_WIDE ? kw : kw < kh ? kw : kh;
	zoom = fmin(fmax(k * 75, 5), 1600);
}

static void arrange(void)
{
	int cols = spread ? 2 : 1, y = full_on ? 0 : EDGE, most = 0;
	px_ = grown(px_, (size_t)(npages + 1) * sizeof *px_), py_ = grown(py_, (size_t)(npages + 1) * sizeof *py_);
	if (fit_ != FIT_NONE_)
		fitted();
	for (int i = 0; i < npages; i += cols) {
		int w = PW(i) + (cols > 1 && i + 1 < npages ? GAP + PW(i + 1) : 0);
		most = w > most ? w : most;
	}
	tw = most + 2 * (full_on ? 0 : EDGE);
	int room = tw > wide() ? tw : wide();
	for (int i = 0; i < npages; i += cols) {
		int two = cols > 1 && i + 1 < npages, w = PW(i) + (two ? GAP + PW(i + 1) : 0), h = PH(i);
		if (two && PH(i + 1) > h)
			h = PH(i + 1);
		int above = full_on && h < view->h ? (view->h - h) / 2 : 0;   /* (on the whole screen, each in its middle) */
		y += above;
		px_[i] = (room - w) / 2, py_[i] = y + (h - PH(i)) / 2;
		if (two)
			px_[i + 1] = px_[i] + PW(i) + GAP, py_[i + 1] = y + (h - PH(i + 1)) / 2;
		y += h + above + (full_on && above ? 0 : GAP);
	}
	th = y - (full_on ? 0 : GAP) + (full_on ? 0 : EDGE);
}

static void where(void);
static void down(void) { sy = vbar.first, where(); }
static void across(void) { sx = hbar.first; }
static void clamp(void)
{
	vbar.first = sy, vbar.vis = tall(), vbar.total = th > tall() ? th : tall(), vbar.line = 48, vbar.owner = view, vbar.moved = down;
	hbar.first = sx, hbar.vis = wide(), hbar.total = tw > wide() ? tw : wide(), hbar.line = 48, hbar.owner = view, hbar.moved = across;
	ui_bar_clamp(&vbar), ui_bar_clamp(&hbar);
	sy = vbar.first, sx = hbar.first;
}
static void middle(void) { if (fit_ != FIT_NONE_ && tw > wide()) sx = (tw - wide()) / 2; }   /* (a wide page elsewhere doesn't push this one aside) */

static int X(int i) { return view->x + px_[i] - sx; }
static int Y(int i) { return view->y + py_[i] - sy; }

static int page_near(int y)   /* (the last that starts above there) */
{
	int a = 0, z = npages - 1;
	while (a < z) {
		int m = (a + z + 1) / 2;
		if (py_[m] <= y)
			a = m;
		else
			z = m - 1;
	}
	return spread ? a / 2 * 2 : a;
}

static void where(void)   /* (the page one's at) */
{
	if (!npages)
		return;
	int was = here, m = page_near(sy + tall() / 3);
	if (sy >= th - tall() - 2 && th > tall())
		m = spread ? (npages - 1) / 2 * 2 : npages - 1;
	if (!(spread && here == m + 1))
		here = m;
	if (here != was)
		side_follow(), refresh();
}

static void turned_to(int i, double x, double y, double *a, double *b)   /* (a place on a page, as the view's turned) */
{
	double w = page_w(i), h = page_h(i);
	switch (turn) {
	case 1: *a = h - y, *b = x; break;
	case 2: *a = w - x, *b = h - y; break;
	case 3: *a = y, *b = w - x; break;
	default: *a = x, *b = y;
	}
}
void to_view(int i, double x, double y, double *vx, double *vy)
{
	double a, b;
	turned_to(i, x, y, &a, &b);
	*vx = X(i) + a * view_scale(), *vy = Y(i) + b * view_scale();
}
static void area_view(int i, Area a, int *x, int *y, int *w, int *h)
{
	double x0, y0, x1, y1;
	to_view(i, a.x, a.y, &x0, &y0), to_view(i, a.x + a.w, a.y + a.h, &x1, &y1);
	*x = (int)floor(fmin(x0, x1)), *y = (int)floor(fmin(y0, y1)), *w = (int)ceil(fabs(x1 - x0)), *h = (int)ceil(fabs(y1 - y0));
}
static void within(int i, double vx, double vy, double *x, double *y)
{
	double a = (vx - X(i)) / view_scale(), b = (vy - Y(i)) / view_scale(), w = page_w(i), h = page_h(i);
	switch (turn) {
	case 1: *x = b, *y = h - a; break;
	case 2: *x = w - a, *y = h - b; break;
	case 3: *x = w - b, *y = a; break;
	default: *x = a, *y = b;
	}
}
int from_view(double vx, double vy, double *x, double *y)
{
	if (!npages)
		return -1;
	int m = page_near((int)vy - view->y + sy);
	for (int i = m > 1 ? m - 2 : 0; i < npages && i < m + 3; i++)
		if (vx >= X(i) && vx < X(i) + PW(i) && vy >= Y(i) && vy < Y(i) + PH(i)) {
			within(i, vx, vy, x, y);
			return i;
		}
	return -1;
}
static int nearest(double vx, double vy)
{
	double x, y, best = 1e18;
	int i = from_view(vx, vy, &x, &y), r = 0;
	if (i >= 0 || !npages)
		return i;
	int m = page_near((int)vy - view->y + sy);
	for (i = m > 1 ? m - 2 : 0; i < npages && i < m + 3; i++) {
		double dx = vx < X(i) ? X(i) - vx : vx > X(i) + PW(i) ? vx - X(i) - PW(i) : 0, dy = vy < Y(i) ? Y(i) - vy : vy > Y(i) + PH(i) ? vy - Y(i) - PH(i) : 0;
		if (dx + dy < best)
			best = dx + dy, r = i;
	}
	return r;
}

/* ---------- their pictures, kept a while ---------- */

typedef struct { int page, gen, W, tx, ty, mode, turn, w, h, asked, tag; long used; Pixmap pm; Picture pic; } Tile;
static Tile *tile;
static int ntile, *gens;
static long clock_;
static size_t held;
#define HELD_MOST ((size_t)36 << 20)     /* (pixels) */

static void tile_gone(int i)
{
	if (tile[i].pm)
		XRenderFreePicture(ui_display(), tile[i].pic), XFreePixmap(ui_display(), tile[i].pm), held -= (size_t)tile[i].w * (size_t)tile[i].h;
	tile[i] = tile[--ntile];
}

static void tiles_forget(void)
{
	while (ntile)
		tile_gone(ntile - 1);
}

static void not_asked(int tag)
{
	work_drop(JOB_RENDER, tag);
	for (int i = ntile - 1; i >= 0; i--)
		if (tile[i].asked && tile[i].tag == tag)
			tile_gone(i);
}

static Tile *tile_of(int page, int W, int tx, int ty)
{
	for (int i = 0; i < ntile; i++)
		if (tile[i].page == page && tile[i].W == W && tile[i].tx == tx && tile[i].ty == ty && tile[i].gen == gens[page] && tile[i].mode == mode && tile[i].turn == turn)
			return &tile[i];
	return NULL;
}

static Tile *tile_new(int page, int W, int tx, int ty, int w, int h)
{
	while (held + (size_t)w * (size_t)h > HELD_MOST || ntile > 400) {   /* (the one that's been longest out of sight) */
		int old = -1;
		for (int i = 0; i < ntile; i++)
			if (tile[i].pm && tile[i].used < clock_ && (old < 0 || tile[i].used < tile[old].used))
				old = i;
		if (old < 0)
			break;
		tile_gone(old);
	}
	if (!(ntile & 63))
		tile = grown(tile, (size_t)(ntile + 64) * sizeof *tile);
	Tile *t = &tile[ntile++];
	*t = (Tile){.page = page, .gen = gens[page], .W = W, .tx = tx, .ty = ty, .mode = mode, .turn = turn, .w = w, .h = h, .used = clock_};
	return t;
}

static void tile_pixmap(Tile *t)
{
	Display *d = ui_display();
	int s = DefaultScreen(d);
	t->pm = XCreatePixmap(d, RootWindow(d, s), (unsigned)t->w, (unsigned)t->h, (unsigned)DefaultDepth(d, s));
	t->pic = XRenderCreatePicture(d, t->pm, XRenderFindVisualFormat(d, DefaultVisual(d, s)), 0, NULL);
	held += (size_t)t->w * (size_t)t->h, t->asked = 0;
}

static void tile_filled(Tile *t, uint32_t *px)
{
	Display *d = ui_display();
	int s = DefaultScreen(d);
	tile_pixmap(t);
	XImage *im = XCreateImage(d, DefaultVisual(d, s), (unsigned)DefaultDepth(d, s), ZPixmap, 0, (char *)px, (unsigned)t->w, (unsigned)t->h, 32, 0);
	if (im) {
		GC g = XCreateGC(d, t->pm, 0, NULL);
		XPutImage(d, t->pm, g, im, 0, 0, 0, 0, (unsigned)t->w, (unsigned)t->h);
		XFreeGC(d, g);
		im->data = NULL, XDestroyImage(im);
	}
}

static void tile_drawn(Surface *out, Tile *t, double k)   /* (a book's: here, as Write draws a page; k: the screen's pixels, a point) */
{
	Surface s;
	Display *d = ui_display();
	memset(&s, 0, sizeof s);
	tile_pixmap(t);
	surface_ensure(&s, dlw(t->w), dlw(t->h));
	draw_clip_suspend(&s);
	fill(s.pm, 0, 0, dlw(t->w), dlw(t->h), (RGB){255, 255, 255});
	Paper *p = paper_screen(&s, -t->tx * PIECE * 100.0 / draw_pct, -t->ty * PIECE * 100.0 / draw_pct, k * 100 / draw_pct);
	src->draw(p, t->page);
	paper_free(p), draw_clip_resume(out);
	XSync(d, False);
	GC g = XCreateGC(d, t->pm, 0, NULL);
	if (mode == LIGHT)
		XCopyArea(d, s.pm, t->pm, g, 0, 0, (unsigned)t->w, (unsigned)t->h, 0, 0);
	else {
		XImage *im = XGetImage(d, s.pm, 0, 0, (unsigned)t->w, (unsigned)t->h, AllPlanes, ZPixmap);
		if (im) {
			for (int y = 0; y < t->h; y++)
				tinted((uint32_t *)(void *)(im->data + y * im->bytes_per_line), (size_t)t->w, mode);
			XPutImage(d, t->pm, g, im, 0, 0, 0, 0, (unsigned)t->w, (unsigned)t->h);
			XDestroyImage(im);
		}
	}
	XFreeGC(d, g);
	surface_free(&s);
}

static RGB paper_color(void) { return mode == DARK ? (RGB){0x1c, 0x1c, 0x1e} : mode == SEPIA ? (RGB){0xfb, 0xf1, 0xdc} : (RGB){255, 255, 255}; }

static int asks(void)
{
	int n = 0;
	for (int i = 0; i < ntile; i++)
		n += tile[i].asked && tile[i].tag == TAG_VIEW;
	return n;
}

/* a page's picture at x, y, wide by high (the window's pixels): 1 when all that shows of it is there */
static int page_put(Surface *s, int i, int x, int y, int w, int h, int cx, int cy, int cw, int ch, int tag)
{
	double pw, ph;
	seen_size(i, &pw, &ph);
	int W = (int)((double)w * draw_pct / 100 + 0.5), H = (int)((double)h * draw_pct / 100 + 0.5), ok = 1,   /* (alike wherever it is, so its pieces are found again) */
		 big = (size_t)W * (size_t)H > (size_t)3 << 20;
	int nx = big ? (W + PIECE - 1) / PIECE : 1, ny = big ? (H + PIECE - 1) / PIECE : 1;
	double k = W / pw;
	int ox = dpX(x), oy = dpY(y), stood = 0;
	for (int ty = 0; ty < ny; ty++)
		for (int tx = 0; tx < nx; tx++) {
			int a = tx * PIECE, b = ty * PIECE, p = big && W - a > PIECE ? PIECE : W - a, q = big && H - b > PIECE ? PIECE : H - b;
			if (p < 1 || q < 1 || dpx(x) + a + p < dpx(cx) || dpx(x) + a > dpx(cx + cw) || dpx(y) + b + q < dpx(cy) || dpx(y) + b > dpx(cy + ch))
				continue;
			Tile *t = tile_of(i, W, tx, ty);
			if (!t && src->draw)
				tile_drawn(s, t = tile_new(i, W, tx, ty, p, q), k);
			if (t && t->pm) {
				t->used = clock_;
				XRenderComposite(ui_display(), PictOpSrc, t->pic, None, s->pic, 0, 0, 0, 0, ox + a, oy + b, (unsigned)t->w, (unsigned)t->h);
				continue;
			}
			ok = 0;
			if (!stood) {   /* (what there is of it at another size, till then) */
				Tile *r = NULL;
				for (int j = 0; j < ntile; j++)
					if (tile[j].page == i && tile[j].pm && !tile[j].tx && !tile[j].ty && tile[j].turn == turn && tile[j].mode == mode && (size_t)tile[j].W * (size_t)(tile[j].W * ph / pw) <= (size_t)3 << 20 && (!r || tile[j].gen > r->gen || (tile[j].gen == r->gen && tile[j].W > r->W)))
						r = &tile[j];
				if (r) {
					double z = (double)r->W / W;
					XTransform m = {{{XDoubleToFixed(z), 0, 0}, {0, XDoubleToFixed(z), 0}, {0, 0, XDoubleToFixed(1)}}}, one = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
					XRenderSetPictureTransform(ui_display(), r->pic, &m), XRenderSetPictureFilter(ui_display(), r->pic, FilterBilinear, NULL, 0);
					XRenderComposite(ui_display(), PictOpSrc, r->pic, None, s->pic, 0, 0, 0, 0, ox, oy, (unsigned)W, (unsigned)H);
					XRenderSetPictureTransform(ui_display(), r->pic, &one), XRenderSetPictureFilter(ui_display(), r->pic, FilterNearest, NULL, 0);
				}
				stood = 1;
			}
			if (t) {
				t->used = clock_;
				continue;
			}
			if (tag == TAG_VIEW && asks() > 14)
				not_asked(TAG_VIEW);
			t = tile_new(i, W, tx, ty, p, q);
			t->asked = 1, t->tag = tag;
			work_ask((Work){.what = JOB_RENDER, .page = i, .rank = tag == TAG_VIEW ? 1 : tag == TAG_THUMB ? 2 : 3, .tag = tag, .scale = k, .x = a, .y = b, .w = p, .h = q, .mode = mode, .turn = turn, .fw = turn & 1 ? H : W, .fh = turn & 1 ? W : H, .stamp = epoch * 4096 + gens[i]});
		}
	return ok;
}

void view_thumb(Surface *s, int i, int x, int y, int w, int h)
{
	fill(s->pm, x, y, w, h, paper_color());
	(void)page_put(s, i, x, y, w, h, x, y, w, h, TAG_THUMB);
}

/* ---------- a page's words, links, notes and boxes ---------- */

typedef struct { int page, gen, asked; long used; PageText *t; } Words;
static Words words[48];

static void words_forget(int page)
{
	for (int i = 0; i < LEN(words); i++)
		if (page < 0 || words[i].page == page)
			pagetext_free(words[i].t), memset(&words[i], 0, sizeof words[i]), words[i].page = -1;
}

PageText *text_of(int page)
{
	int old = 0;
	if (!src || !src->text || page < 0 || page >= npages)
		return NULL;
	for (int i = 0; i < LEN(words); i++) {
		if (words[i].page == page && (words[i].t || words[i].asked)) {
			words[i].used = ++clock_;
			return words[i].t;
		}
		old = words[i].used < words[old].used ? i : old;
	}
	pagetext_free(words[old].t);
	words[old] = (Words){.page = page, .used = ++clock_};
	if (src->draw)
		words[old].t = src->text(page);
	else
		words[old].asked = 1, work_ask((Work){.what = JOB_TEXT, .page = page, .rank = 0, .tag = TAG_TEXT, .stamp = epoch});
	return words[old].t;
}
static PageText *text_now(int page)   /* (waited for: a copy of many pages has them all) */
{
	PageText *t = text_of(page);
	for (int i = 0; !t && i < LEN(words); i++)
		if (words[i].page == page && words[i].asked) {
			work_hold(1), t = words[i].t = src->text(page), work_hold(0);
			words[i].asked = 0;
		}
	return t;
}

typedef struct { int known; Link *link; int nlink; Note *note; int nnote; Field *field; int nfield; } On;
static On *on_;
static void on_forget(int i)
{
	On *o = &on_[i];
	links_free(o->link, o->nlink), notes_free(o->note, o->nnote), fields_free(o->field, o->nfield);
	memset(o, 0, sizeof *o);
}
static On *on(int i)
{
	static On none;
	if (i < 0 || i >= npages || !on_)
		return &none;
	On *o = &on_[i];
	if (!o->known) {
		o->known = 1;
		if (pdf)
			o->link = links_on(pdf, i, &o->nlink), o->note = notes_on(pdf, i, &o->nnote), o->field = fields_on(pdf, i, &o->nfield);
		else if (src->kind == SRC_BOOK)
			o->link = book_links(i, &o->nlink);
	}
	return o;
}

const Note *note_now(void)
{
	On *o = on(note_page);
	for (int i = 0; note_on && i < o->nnote; i++)
		if (o->note[i].num == note_on)
			return &o->note[i];
	return NULL;
}

/* ---------- opened, closed, changed ---------- */

static struct { int page; double y; } trail[64];
static int ntrail, trail_at;
static struct { int page, a; } from_, to_;   /* (what's chosen: two places, each before a letter) */
static int some;
static uint32_t *stamp; static int stamp_w, stamp_h;

static void all_forgotten(void)
{
	tiles_forget(), words_forget(-1);
	for (int i = 0; i < npages && on_; i++)
		on_forget(i);
}

static void counted(void)
{
	npages = src ? src->pages() : 0;
	on_ = grown(on_, (size_t)(npages + 1) * sizeof *on_), memset(on_, 0, (size_t)(npages + 1) * sizeof *on_);
	gens = grown(gens, (size_t)(npages + 1) * sizeof *gens);
	for (int i = 0; i <= npages; i++)
		gens[i] = 0;
}

static void drag_let_go(void);
void view_closed(void)
{
	all_forgotten();
	drag_let_go();
	epoch++, npages = 0, some = 0, note_on = 0, ntrail = trail_at = 0, here = 0, tw = th = sx = sy = 0;
	free(stamp), stamp = NULL;
}

void view_opened(int page, double y)
{
	view_closed();
	counted();
	here = page < 0 ? 0 : page >= npages ? npages - 1 : page, turn = 0;
	arrange();
	if (npages)
		middle(), sy = py_[here] + (int)(y * view_scale()) - (y > 0 || full_on ? 0 : EDGE);
	clamp(), where();
}

void view_place(int *page, double *y)
{
	*page = 0, *y = 0;
	if (!npages)
		return;
	int i = page_near(sy);
	*page = i, *y = (sy - py_[i]) / view_scale();
	*y = *y < 0 ? 0 : *y;
}

void view_layout(void)
{
	int p = 0, keep = here;
	double y = 0;
	if (!src || !view)
		return;
	double had = view_scale();
	if (npages && px_)   /* (what's at its middle stays there) */
		p = page_near(sy + tall() / 2), y = sy + tall() / 2.0 - py_[p];
	arrange(), middle();
	if (npages) {
		if (full_on || fit_ == FIT_WHOLE)
			sy = py_[keep] - (full_on && PH(keep) < view->h ? (view->h - PH(keep)) / 2 : full_on ? 0 : EDGE);
		else
			sy = py_[p] + (int)(y * view_scale() / had) - tall() / 2;
	}
	clamp(), where(), refresh();
	ui_damage(view);
}

void view_let_go(void) { note_on = 0, some = 0; }

void view_page_changed(int page)
{
	if (page < 0 || page >= npages)
		return;
	gens[page] = (gens[page] + 1) % 4096, on_forget(page), words_forget(page);
	if (note_on && note_page == page && !note_now())
		note_on = 0;
}

void view_all_changed(void)   /* (pages come, gone, turned) */
{
	int keep = here, p, had = npages;
	double y;
	view_place(&p, &y);
	epoch++, all_forgotten();
	counted();
	drag_let_go(), ntrail = trail_at = 0;   /* (its page numbers are those of before) */
	some = 0, note_on = 0;
	here = keep >= npages ? npages - 1 : keep, here = here < 0 ? 0 : here;
	keep = here;
	arrange();
	if (npages)
		sy = npages == had ? py_[p] + (int)(y * view_scale()) : py_[keep] - EDGE;
	clamp(), here = keep;
	where();
	ui_damage(view);
}

static void trail_note(void)
{
	int p;
	double y;
	view_place(&p, &y);
	if (trail_at && trail[trail_at - 1].page == p && fabs(trail[trail_at - 1].y - y) < 20)
		return;
	if (trail_at == LEN(trail))
		memmove(trail, trail + 1, sizeof trail - sizeof *trail), trail_at--;
	trail[trail_at].page = p, trail[trail_at].y = y, ntrail = ++trail_at;
}
static void put_at(int page, double y)
{
	double a, b;
	int was = here;
	if (page < 0 || page >= npages)
		return;
	if (fit_ == FIT_WHOLE)
		here = page, arrange(), middle();
	turned_to(page, 0, y, &a, &b);
	sy = py_[page] + (int)((turn ? 0 : b) * view_scale()) - (y > 0 ? 8 : full_on ? (PH(page) < view->h ? (view->h - PH(page)) / 2 : 0) : EDGE);
	clamp();
	here = page, where();
	if (here != page && !(spread && here == page / 2 * 2) && py_[page] < sy + tall())   /* (near the end, where it can't come to the top) */
		here = page;
	if (was != here)
		side_follow();
	refresh(), ui_damage(view);
}
void view_go(int page, double y)
{
	if (page < 0 || page >= npages)
		return;
	trail_note(), put_at(page, y);
}
int view_can_back(int on_too) { return on_too ? trail_at < ntrail : trail_at > 0; }
void view_back(int forth)
{
	int p;
	double y;
	if (!view_can_back(forth))
		return;
	view_place(&p, &y);
	int i = forth ? trail_at : trail_at - 1, to = trail[i].page;
	double ty = trail[i].y;
	trail[i].page = p, trail[i].y = y, trail_at += forth ? 1 : -1;
	put_at(to, ty);
}

void view_step(int by)
{
	int to = here + by * (spread ? 2 : 1);
	to = to < 0 ? 0 : to >= npages ? npages - 1 : to;
	put_at(to, 0);
}

static void zoomed(double pct, int fit, int mx, int my)   /* (what's at mx, my stays there) */
{
	if (!npages)
		return;
	int i = nearest(mx, my), keep = here;
	double x, y, vx, vy;
	within(i, mx, my, &x, &y);
	zoom = fmin(fmax(pct, 5), 1600), fit_ = fit;
	not_asked(TAG_VIEW);
	arrange();
	if (fit)
		sy = py_[keep] - EDGE, sx = 0, middle(), clamp();
	else {
		to_view(i, x, y, &vx, &vy);
		sx += (int)(vx - mx), sy += (int)(vy - my), clamp();
	}
	where(), refresh(), ui_damage(view);
}
void view_zoom(double pct, int fit) { zoomed(pct, fit, view->x + wide() / 2, view->y + tall() / 2); }

void view_worked(Work *w)
{
	if (w->what == JOB_TEXT) {
		for (int i = 0; i < LEN(words); i++)
			if (words[i].page == w->page && words[i].asked && w->stamp == epoch)
				words[i].t = w->text, w->text = NULL, words[i].asked = 0;
		ui_damage(view);
		return;
	}
	if (w->page >= npages || w->stamp / 4096 != epoch)
		return;
	for (int i = 0; i < ntile; i++) {
		Tile *t = &tile[i];
		if (!t->asked || t->page != w->page || t->gen != w->stamp % 4096 || t->tx * PIECE != w->x || t->ty * PIECE != w->y || t->w != w->w || t->h != w->h || t->mode != w->mode || t->turn != w->turn || t->tag != w->tag)
			continue;
		if (w->px)   /* (when it couldn't be made it stays asked for: not again and again) */
			tile_filled(t, w->px);
		break;
	}
	if (w->tag == TAG_THUMB)
		ui_damage(panel);
	else if (w->tag == TAG_VIEW)
		ui_damage(view);
}

/* ---------- words chosen ---------- */

static int before(int p, int a, int q, int b) { return p < q || (p == q && a < b); }
static void ends(int *p, int *a, int *q, int *b)
{
	int k = before(to_.page, to_.a, from_.page, from_.a);
	*p = k ? to_.page : from_.page, *a = k ? to_.a : from_.a, *q = k ? from_.page : to_.page, *b = k ? from_.a : to_.a;
}
int words_chosen(void) { return some && (from_.page != to_.page || from_.a != to_.a); }

static int spaceish(const PageText *t, int i) { unsigned char c = (unsigned char)t->t[t->g[i].from]; return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }

static int letter_at(const PageText *t, double x, double y, int *on_it)   /* (the place between letters that's nearest) */
{
	double best = 1e18;
	int r = 0;
	*on_it = 0;
	for (int i = 0; i < t->n; i++) {
		const Letter *g = &t->g[i];
		if (t->t[g->from] == '\n' || (g->w <= 0 && i))
			continue;
		double dy = y < g->y ? g->y - y : y > g->y + g->h ? y - g->y - g->h : 0, dx = x < g->x ? g->x - x : x > g->x + g->w ? x - g->x - g->w : 0, d = dy * 4 + dx;
		if (d < best)
			best = d, r = x > g->x + g->w / 2 ? i + 1 : i;
		if (!dx && !dy)
			*on_it = 1;
	}
	return r;
}

int areas_of(const PageText *t, int a, int b, Area **out)
{
	Area *l = NULL;
	int n = 0;
	for (int i = a < 0 ? 0 : a; i < b && i < t->n; i++) {
		const Letter *g = &t->g[i];
		if (t->t[g->from] == '\n' || g->w <= 0 || (spaceish(t, i) && (!n || i + 1 >= b)))
			continue;
		if (n) {   /* (the same line: about as high, and close by) */
			Area *q = &l[n - 1];
			double mid = g->y + g->h / 2;
			if (mid > q->y && mid < q->y + q->h && g->x > q->x - g->h * 0.5 && g->x < q->x + q->w + g->h * 2.5 && g->x + g->w > q->x + q->w - g->h) {
				double r = fmax(q->x + q->w, g->x + g->w), f = fmax(q->y + q->h, g->y + g->h);
				q->x = fmin(q->x, g->x), q->y = fmin(q->y, g->y), q->w = r - q->x, q->h = f - q->y;
				continue;
			}
			if (spaceish(t, i))
				continue;
		}
		if (!(n & 15))
			l = grown(l, (size_t)(n + 16) * sizeof *l);
		l[n++] = (Area){g->x, g->y, g->w, g->h};
	}
	*out = l;
	return n;
}

char *words_taken(void)
{
	int p, a, q, b;
	size_t n = 0;
	char *s = strdup("");
	if (!words_chosen())
		return s;
	ends(&p, &a, &q, &b);
	for (int i = p; i <= q; i++) {
		PageText *t = text_now(i);
		if (!t)
			continue;
		int x = i == p ? a : 0, z = i == q ? b : t->n;
		x = x > t->n ? t->n : x, z = z > t->n ? t->n : z;
		if (z <= x)
			continue;
		size_t f = (size_t)t->g[x].from, e = z < t->n ? (size_t)t->g[z].from : strlen(t->t);
		s = grown(s, n + e - f + 2), memcpy(s + n, t->t + f, e - f), n += e - f;
		if (i < q && n && s[n - 1] != '\n')
			s[n++] = '\n';
		s[n] = 0;
	}
	return s;
}
void words_copy(void)
{
	char *s = words_taken();
	if (*s)
		clip_set_text(s);
	free(s);
}
void words_all(void)
{
	if (!npages)
		return;
	PageText *t = text_of(here);
	from_.page = to_.page = here, from_.a = 0, to_.a = t ? t->n : 1 << 28, some = 1;
	ui_damage(view);
}
void words_show(int page, int a, int b)
{
	PageText *t = text_of(page);
	from_.page = to_.page = page, from_.a = a, to_.a = b, some = 1, note_on = 0;
	if (page < 0 || page >= npages)
		return;
	double y = t && a < t->n ? t->g[a].y : 0, x = t && a < t->n ? t->g[a].x : 0, vx, vy;
	to_view(page, x, y, &vx, &vy);
	if (vy < view->y + 20 || vy > view->y + tall() - 60 || vx < view->x || vx > view->x + wide() - 40) {
		trail_note();
		sy += (int)(vy - view->y) - tall() / 3, sx += vx < view->x || vx > view->x + wide() - 40 ? (int)(vx - view->x) - wide() / 3 : 0;
		clamp();
	}
	where(), refresh(), ui_damage(view);
}

void mark_words(int kind)
{
	int p, a, q, b;
	if (!may_change() || !words_chosen())
		return;
	ends(&p, &a, &q, &b);
	for (int i = p; i <= q; i++) {
		PageText *t = text_now(i);
		Area *l = NULL;
		if (!t)
			continue;
		int n = areas_of(t, i == p ? a : 0, i == q ? b : t->n, &l);
		if (n && note_mark(pdf, i, kind, l, n, kind == N_HIGHLIGHT ? mark_color : kind == N_STRIKE ? 0xd01818 : 0x189030, ""))
			changed(i);
		free(l);
	}
	some = 0;
	ui_damage(view);
}

void note_pick(int page, int num)
{
	note_page = page, note_on = num, some = 0;
	const Note *n = note_now();
	if (n) {
		double vx, vy;
		to_view(page, n->at.x, n->at.y, &vx, &vy);
		if (vy < view->y + 10 || vy > view->y + tall() - 30)
			view_go(page, fmax(n->at.y - 60, 0));
	}
	refresh(), ui_damage(view);
}

/* ---------- drawn ---------- */

static struct {
	int how, page, mx, my, sx, sy, grip, moved, n, cap, times;
	double x, y, x1, y1, *xy;
	Area at;
} drag;
enum { D_NONE, D_WORDS, D_PAN, D_INK, D_BAND, D_NOTE, D_SIZE, D_VBAR, D_HBAR, D_TYPED };
static void drag_let_go(void) { ui_bar_release(&vbar), ui_bar_release(&hbar), drag.how = D_NONE, drag.moved = 0; }

static void over(Surface *s, int x, int y, int w, int h, uint32_t c, int alpha)
{
	XRenderColor q = {(unsigned short)((c >> 16 & 255) * alpha * 257 / 255), (unsigned short)((c >> 8 & 255) * alpha * 257 / 255), (unsigned short)((c & 255) * alpha * 257 / 255), (unsigned short)(alpha * 257)};
	dfillrender(s->pic, PictOpOver, &q, x, y, w, h);
}

static void frame(Surface *s, int x, int y, int w, int h, RGB c)
{
	fill(s->pm, x, y, w, 1, c), fill(s->pm, x, y + h - 1, w, 1, c), fill(s->pm, x, y, 1, h, c), fill(s->pm, x + w - 1, y, 1, h, c);
}

static int can_size(const Note *n) { return n->kind == N_TEXT || n->kind == N_STAMP; }

static void page_over(Surface *s, int i)   /* (what's on a page that isn't part of its picture) */
{
	int x, y, w, h;
	On *o = on(i);
	for (int k = 0; may_change() && k < o->nfield; k++) {
		const Field *f = &o->field[k];
		if (f->fixed || f->kind == F_BUTTON || f->kind == F_SIGN)
			continue;
		area_view(i, f->at, &x, &y, &w, &h), over(s, x, y, w, h, 0x4a90e8, 44);
	}
	int p = 0, a = 0, q = -1, b = 0;
	if (words_chosen())
		ends(&p, &a, &q, &b);
	if (finding || nfound) {
		PageText *t = text_of(i);
		int (*l)[2], n = t ? find_on(i, t, &l) : 0;
		for (int k = 0; k < n; k++) {
			Area *at;
			int m = areas_of(t, l[k][0], l[k][1], &at), now = p == i && q == i && a == l[k][0] && b == l[k][1];
			for (int j = 0; j < m; j++)
				area_view(i, at[j], &x, &y, &w, &h), over(s, x, y, w, h, now ? 0xff7a00 : 0xffd000, now ? 150 : 96);
			free(at), q = now ? -1 : q;
		}
		if (n)
			free(l);
	}
	if (q >= 0) {
		PageText *t = i >= p && i <= q ? text_of(i) : NULL;
		if (t) {
			Area *l;
			int n = areas_of(t, i == p ? a : 0, i == q ? b : t->n, &l);
			for (int k = 0; k < n; k++)
				area_view(i, l[k], &x, &y, &w, &h), over(s, x, y, w, h, (uint32_t)C_SELECT.r << 16 | (uint32_t)C_SELECT.g << 8 | C_SELECT.b, 90);
			free(l);
		}
	}
	const Note *n = note_on && note_page == i ? note_now() : NULL;
	if (n && !typed_on()) {
		Area a = (drag.how == D_NOTE || drag.how == D_SIZE) && drag.moved ? drag.at : n->at;
		area_view(i, a, &x, &y, &w, &h);
		x -= 2, y -= 2, w += 4, h += 4;
		XSetForeground(ui_display(), draw_gc(), pixel(C_SELECT));
		XSetLineAttributes(ui_display(), draw_gc(), 1, LineOnOffDash, CapButt, JoinMiter);
		drect(s->pm, draw_gc(), x, y, w - 1, h - 1);
		XSetLineAttributes(ui_display(), draw_gc(), 1, LineSolid, CapButt, JoinMiter);
		for (int k = 0; can_size(n) && k < 8; k++) {
			static const int gx[] = {0, 1, 2, 2, 2, 1, 0, 0}, gy[] = {0, 0, 0, 1, 2, 2, 2, 1};
			int hx = x + gx[k] * (w - 1) / 2 - 3, hy = y + gy[k] * (h - 1) / 2 - 3;
			fill(s->pm, hx, hy, 7, 7, black), fill(s->pm, hx + 1, hy + 1, 5, 5, (RGB){255, 255, 255});
		}
	}
	if (drag.page != i)
		return;
	if (drag.how == D_BAND && drag.moved) {
		Area a = {fmin(drag.x, drag.x1), fmin(drag.y, drag.y1), fabs(drag.x1 - drag.x), fabs(drag.y1 - drag.y)};
		area_view(i, a, &x, &y, &w, &h);
		if (tool == T_HIGHLIGHT)
			over(s, x, y, w, h, mark_color, 110);
		frame(s, x, y, w > 1 ? w : 1, h > 1 ? h : 1, C_SELECT);
	}
	if (drag.how == D_INK && drag.n) {
		double k = view_scale(), *q = grown(NULL, (size_t)drag.n * 2 * sizeof *q);
		for (int j = 0; j < drag.n; j++)
			to_view(i, drag.xy[2 * j], drag.xy[2 * j + 1], &q[2 * j], &q[2 * j + 1]);
		Paper *p = paper_screen(s, 0, 0, 1);
		if (drag.n > 1)
			paper_lines(p, q, drag.n, 0, fmax(pen_width * k, 1), (RGB){(unsigned char)(pen_color >> 16), (unsigned char)(pen_color >> 8), (unsigned char)pen_color});
		paper_free(p), free(q);
	}
}

void view_draw(Widget *w, Surface *s)
{
	clock_++;
	if (!src || !npages) {
		fill(s->pm, w->x, w->y, w->w, w->h, full_on ? black : desk);
		return;
	}
	draw_clip(s, w->x, w->y, wide(), tall());
	fill(s->pm, w->x, w->y, wide(), tall(), full_on ? black : desk);
	int all = 1, last = 0;
	for (int i = page_near(sy); i < npages; i++) {
		int x = X(i), y = Y(i), pw = PW(i), ph = PH(i);
		if (y > w->y + tall())
			break;
		if (y + ph < w->y)
			continue;
		if (!full_on)
			fill(s->pm, x + 3, y + ph, pw, 3, shade), fill(s->pm, x + pw, y + 3, 3, ph, shade), fill(s->pm, x - 1, y - 1, pw + 2, ph + 2, black);
		draw_clip(s, x > w->x ? x : w->x, y > w->y ? y : w->y, (x + pw < w->x + wide() ? x + pw : w->x + wide()) - (x > w->x ? x : w->x), (y + ph < w->y + tall() ? y + ph : w->y + tall()) - (y > w->y ? y : w->y));
		fill(s->pm, x, y, pw, ph, paper_color());
		all &= page_put(s, i, x, y, pw, ph, w->x, w->y, wide(), tall(), TAG_VIEW);
		page_over(s, i);
		draw_unclip(s);
		last = i;
	}
	if (typed_on())
		typed_draw(s);
	draw_unclip(s);
	if (!full_on) {
		int hb = tw > wide();
		clamp();
		ui_scrollbar(s->pm, w->x + w->w - UI_SCROLL_W, w->y, tall(), vbar.first, vbar.vis, vbar.total);
		if (hb)
			ui_hscrollbar(s->pm, w->x, w->y + w->h - UI_SCROLL_W, wide(), hbar.first, hbar.vis, hbar.total), fill(s->pm, w->x + w->w - UI_SCROLL_W, w->y + w->h - UI_SCROLL_W, UI_SCROLL_W, UI_SCROLL_W, C_FACE);
	}
	/* the next, and the one before: ready by the time they're wanted */
	if (all && !src->draw)
		for (int k = 0; k < 2; k++) {
			int i = k ? page_near(sy) - 1 : last + 1;
			double pw, ph;
			if (i < 0 || i >= npages)
				continue;
			seen_size(i, &pw, &ph);
			int W = (int)((double)PW(i) * draw_pct / 100 + 0.5), H = (int)((double)PH(i) * draw_pct / 100 + 0.5);
			if ((size_t)W * (size_t)H > (size_t)3 << 20 || tile_of(i, W, 0, 0))
				continue;
			Tile *t = tile_new(i, W, 0, 0, W, H);
			t->asked = 1, t->tag = TAG_VIEW;
			work_ask((Work){.what = JOB_RENDER, .page = i, .rank = 3, .tag = TAG_VIEW, .scale = W / pw, .w = W, .h = H, .mode = mode, .turn = turn, .fw = turn & 1 ? H : W, .fh = turn & 1 ? W : H, .stamp = epoch * 4096 + gens[i]});
		}
}

/* ---------- the pointer ---------- */

static void cursor(int which)
{
	static int is = -1;
	static Cursor c[12];
	static const unsigned shape[] = {XC_left_ptr, XC_xterm, XC_hand2, XC_fleur, XC_crosshair, XC_pencil, XC_top_left_corner, XC_top_side, XC_top_right_corner, XC_right_side, XC_plus, XC_watch};
	if (which == is)
		return;
	is = which;
	if (!c[which])
		c[which] = XCreateFontCursor(ui_display(), shape[which]);
	if (which)
		XDefineCursor(ui_display(), win->xwin, c[which]);
	else
		XUndefineCursor(ui_display(), win->xwin);
}

static const Link *link_at(int page, double x, double y)
{
	On *o = on(page);
	for (int i = 0; i < o->nlink; i++)
		if (x >= o->link[i].at.x && y >= o->link[i].at.y && x < o->link[i].at.x + o->link[i].at.w && y < o->link[i].at.y + o->link[i].at.h)
			return &o->link[i];
	return NULL;
}
static const Field *field_at(int page, double x, double y)
{
	On *o = on(page);
	for (int i = o->nfield - 1; may_change() && i >= 0; i--) {
		const Field *f = &o->field[i];
		if (!f->fixed && f->kind != F_BUTTON && f->kind != F_SIGN && x >= f->at.x && y >= f->at.y && x < f->at.x + f->at.w && y < f->at.y + f->at.h)
			return f;
	}
	return NULL;
}
static const Note *note_at(int page, double x, double y)
{
	On *o = on(page);
	for (int i = o->nnote - 1; i >= 0; i--) {
		const Note *n = &o->note[i];
		if (n->nparts) {
			for (int k = 0; k < n->nparts; k++)
				if (x >= n->part[k].x && y >= n->part[k].y && x < n->part[k].x + n->part[k].w && y < n->part[k].y + n->part[k].h)
					return n;
		} else if (x >= n->at.x && y >= n->at.y && x < n->at.x + n->at.w && y < n->at.y + n->at.h)
			return n;
	}
	return NULL;
}
static int grip_at(int mx, int my)
{
	const Note *n = note_on ? note_now() : NULL;
	int x, y, w, h;
	if (!n || !can_size(n) || !may_change() || turn)
		return -1;
	area_view(note_page, n->at, &x, &y, &w, &h), x -= 2, y -= 2, w += 4, h += 4;
	static const int gx[] = {0, 1, 2, 2, 2, 1, 0, 0}, gy[] = {0, 0, 0, 1, 2, 2, 2, 1};
	for (int k = 0; k < 8; k++)
		if (abs(mx - x - gx[k] * w / 2) <= 5 && abs(my - y - gy[k] * h / 2) <= 5)
			return k;
	return -1;
}

static void hovered(int mx, int my)
{
	double x, y;
	int page = from_view(mx, my, &x, &y), g;
	if (mx >= view->x + wide() || my >= view->y + tall() || page < 0) {
		cursor(tool == T_HAND && mx < view->x + wide() && my < view->y + tall() ? 3 : 0);
		return;
	}
	if (tool == T_PEN)
		cursor(5);
	else if (tool == T_TEXT || tool == T_NOTE || tool == T_STAMP)
		cursor(4);
	else if (typed_on() && typed_page() == page && x >= typed_at().x && y >= typed_at().y && x < typed_at().x + typed_at().w && y < typed_at().y + typed_at().h)
		cursor(1);
	else if ((g = grip_at(mx, my)) >= 0)
		cursor(6 + g % 4);
	else if (field_at(page, x, y))
		cursor(field_at(page, x, y)->kind == F_TEXT ? 1 : 2);
	else if (link_at(page, x, y) && tool <= T_HAND)
		cursor(2);
	else if (tool == T_HAND)
		cursor(3);
	else if (note_at(page, x, y) && tool == T_SELECT)
		cursor(0);
	else {
		PageText *t = text_of(page);
		int it = 0;
		if (t && t->n)
			(void)letter_at(t, x, y, &it);
		cursor(it || (t && t->n && tool >= T_HIGHLIGHT && tool <= T_STRIKE) ? 1 : tool == T_HIGHLIGHT ? 4 : 0);
	}
	const Link *k = link_at(page, x, y);
	static char told[300];
	char now[300] = "";
	if (k && k->uri)
		setf(now, sizeof now, "%s", k->uri);
	if (strcmp(now, told)) {
		setf(told, sizeof told, "%s", now);
		status_say(told);
	}
}

void tool_set(int t)
{
	if (typed_on())
		typed_end(1);
	tool = t, tool_stays = 0;
	if (t != T_STAMP)
		free(stamp), stamp = NULL;
	if (t != T_SELECT)
		note_on = 0;
	refresh(), ui_damage(view);
}
static void tool_used(void) { if (!tool_stays && tool > T_STRIKE && tool != T_PEN) tool_set(T_SELECT); }

void stamp_arm(uint32_t *px, int w, int h)
{
	free(stamp);
	stamp = NULL;
	tool_set(T_STAMP);
	stamp = px, stamp_w = w, stamp_h = h;
}

static void words_to(int mx, int my)
{
	int p = nearest(mx, my), it;
	double x, y;
	if (p < 0)
		return;
	within(p, mx, my, &x, &y);
	PageText *t = text_of(p);
	to_.page = p, to_.a = t ? letter_at(t, x, y, &it) : 0;
	if (t && drag.times == 2) {   /* (whole words) */
		int back = before(to_.page, to_.a, from_.page, from_.a);
		while (!back && to_.a < t->n && !spaceish(t, to_.a)) to_.a++;
		while (back && to_.a > 0 && !spaceish(t, to_.a - 1)) to_.a--;
	}
}

static void pulled(void *arg)   /* (past the edge, words being chosen: it scrolls after them) */
{
	int x, y, rx, ry;
	unsigned m;
	Window r, c;
	(void)arg;
	if (drag.how != D_WORDS)
		return;
	XQueryPointer(ui_display(), win->xwin, &r, &c, &rx, &ry, &x, &y, &m);
	x = dlx(x), y = dlx(y);
	int by = y < view->y ? y - view->y : y > view->y + tall() ? y - view->y - tall() : 0;
	if (by)
		sy += by / 2, clamp(), where(), words_to(x, y), ui_damage(view);
	ui_timer(40, pulled, NULL);
}

static void word_at(PageText *t, int a, int line)
{
	int b;
	if (!t->n)
		return;
	a = a >= t->n ? t->n - 1 : a;
	if (a > 0 && spaceish(t, a))
		a--;
	b = a;
	if (line) {
		double mid = t->g[a].y + t->g[a].h / 2;
#define SAME(i) (t->t[t->g[i].from] != '\n' && mid > t->g[i].y && mid < t->g[i].y + t->g[i].h)
		while (a > 0 && SAME(a - 1)) a--;
		while (b < t->n && SAME(b)) b++;
#undef SAME
	} else {
		while (a > 0 && !spaceish(t, a - 1)) a--;
		while (b < t->n && !spaceish(t, b)) b++;
	}
	from_.a = a, to_.a = b;
}

enum { M_COPY_ = 1, M_HL, M_UL, M_ST, M_FIND_, M_EDIT_, M_DEL, M_COLOR_, M_ALL, M_LINKC };
static double menu_x, menu_y;
static char menu_uri[1000];
static void recolored(int c) { if (c >= 0 && note_now()) { if (note_color(pdf, note_page, note_on, (uint32_t)c)) changed(note_page); } }
static void note_edit(void);
static void menu_chose(UiWindow *u, int id)
{
	(void)u;
	const Note *n = note_now();
	switch (id) {
	case M_COPY_: words_copy(); break;
	case M_HL: mark_words(N_HIGHLIGHT); break;
	case M_UL: mark_words(N_UNDERLINE); break;
	case M_ST: mark_words(N_STRIKE); break;
	case M_EDIT_: note_edit(); break;
	case M_DEL: if (n && note_delete(pdf, note_page, note_on)) note_on = 0, taken_out(), changed(note_page); break;
	case M_COLOR_: if (n) palette_open(win, (int)menu_x, (int)menu_y, _("Automatic"), (int)n->color, recolored); break;
	case M_ALL: words_all(); break;
	case M_LINKC: clip_set_text(menu_uri); break;
	case M_FIND_: {
		char *s = words_taken();
		s[strcspn(s, "\n")] = 0;
		if (*s)
			find_start(s, 0, 0, 1);
		free(s);
		break;
	}
	default: break;
	}
}

static void menu(int mx, int my)
{
	typed_end(1);
	double x, y;
	int page = from_view(mx, my, &x, &y), rx, ry, n = 0;
	UiMenuItem m[12];
	const Note *o = page >= 0 ? note_at(page, x, y) : NULL;
	const Link *k = page >= 0 ? link_at(page, x, y) : NULL;
	ui_root_point(win, mx, my, &rx, &ry);
	menu_x = mx, menu_y = my;
	if (o && !words_chosen()) {
		note_pick(page, o->num), o = note_now();
		m[n++] = (UiMenuItem){.label = o->kind == N_TEXT ? _("Edit Text...") : _("Comment..."), .id = M_EDIT_, .bold = 1, .disabled = !may_change() && !*o->text};
		m[n++] = (UiMenuItem){.label = _("Color..."), .id = M_COLOR_, .disabled = !may_change() || o->kind >= N_STAMP};
		m[n++] = (UiMenuItem){.separator = 1};
		m[n++] = (UiMenuItem){.label = _("Delete\tDel"), .id = M_DEL, .disabled = !may_change()};
	} else {
		int w = words_chosen(), c = may_change();
		m[n++] = (UiMenuItem){.label = _("Copy\tCtrl+C"), .id = M_COPY_, .disabled = !w};
		m[n++] = (UiMenuItem){.label = _("Select Page\tCtrl+A"), .id = M_ALL, .disabled = !src->text};
		if (k && k->uri)
			setf(menu_uri, sizeof menu_uri, "%s", k->uri), m[n++] = (UiMenuItem){.label = _("Copy Address"), .id = M_LINKC};
		if (w) {
			m[n++] = (UiMenuItem){.label = _("Find These Words"), .id = M_FIND_};
			if (pdf) {
				m[n++] = (UiMenuItem){.separator = 1};
				m[n++] = (UiMenuItem){.label = _("Highlight"), .id = M_HL, .disabled = !c};
				m[n++] = (UiMenuItem){.label = _("Underline"), .id = M_UL, .disabled = !c};
				m[n++] = (UiMenuItem){.label = _("Strikethrough"), .id = M_ST, .disabled = !c};
			}
		}
	}
	ui_menu(win, m, n, rx, ry, menu_chose);
}

static int edited_num, edited_page;
static void text_typed(const char *t, Area at)
{
	if (tool == T_TEXT && !tool_stays)
		tool = T_SELECT;
	if (!t)
		return;
	if (edited_num) {
		if (!*t)
			taken_out();
		if (!*t ? note_delete(pdf, edited_page, edited_num) : note_words(pdf, edited_num, t))
			changed(edited_page);
	} else if (*t) {
		int n = note_text(pdf, edited_page, at, t, text_size, text_color);
		if (n)
			changed(edited_page), note_page = edited_page, note_on = n;
	}
	ui_damage(view);
}
static void note_edit(void)
{
	typed_end(1);
	const Note *n = note_now();
	if (!n)
		return;
	if (n->kind == N_TEXT && may_change()) {
		if (turn)
			turn = 0, view_layout();
		edited_num = n->num, edited_page = n->page;
		typed_begin(n->page, n->at, n->text, n->size > 0 ? n->size : 12, n->color, (TypedAs){.lines = 1, .grows = 1}, text_typed);
	} else
		note_box(n->page, n->num, n->at.x, n->at.y);
}

static void note_done(int page, int n) { if (n) changed(page), note_page = page, note_on = tool_stays ? 0 : n; }

static void pressed(XButtonEvent *e)
{
	static Time last;
	static int lx, ly, times;
	int mx = e->x, my = e->y, more = (e->state & ShiftMask) != 0;
	double x, y;
	times = e->time - last < 400 && abs(mx - lx) < 4 && abs(my - ly) < 4 ? times % 3 + 1 : 1, last = e->time, lx = mx, ly = my;
	int page = from_view(mx, my, &x, &y), g;
	drag.how = D_NONE, drag.moved = 0, drag.mx = mx, drag.my = my, drag.sx = sx, drag.sy = sy, drag.page = page, drag.x = drag.x1 = x, drag.y = drag.y1 = y, drag.times = times;
	if (typed_on()) {
		Area a = typed_at();
		if (page == typed_page() && x >= a.x - 2 && y >= a.y - 2 && x < a.x + a.w + 2 && y < a.y + a.h + 2) {
			typed_press(x, y, more, times), drag.how = D_TYPED, ui_damage(view);
			return;
		}
		int was = tool;
		typed_end(1);
		if (was == T_TEXT && !tool_stays)
			return;
		page = from_view(mx, my, &x, &y);
	}
	if (tool == T_HAND || (page < 0 && tool != T_SELECT)) {
		drag.how = D_PAN;
		return;
	}
	if (tool == T_PEN && page >= 0) {
		drag.how = D_INK, drag.n = 0;
		if (!drag.cap)
			drag.xy = grown(drag.xy, (size_t)((drag.cap = 256) * 2) * sizeof *drag.xy);
		drag.xy[0] = x, drag.xy[1] = y, drag.n = 1;
		return;
	}
	if (tool == T_NOTE) {
		tool_used();
		note_box(page, 0, x, y);
		return;
	}
	if (tool == T_TEXT) {
		drag.how = D_BAND;
		return;
	}
	if (tool == T_STAMP && stamp) {
		drag.how = D_BAND;
		return;
	}
	const Field *f = page >= 0 && tool == T_SELECT ? field_at(page, x, y) : NULL;
	if (f) {
		int rx, ry;
		ui_root_point(win, mx, my, &rx, &ry);
		note_on = 0, some = 0, field_clicked(page, f, rx, ry);
		return;
	}
	if ((g = tool == T_SELECT ? grip_at(mx, my) : -1) >= 0) {
		drag.how = D_SIZE, drag.grip = g, drag.page = note_page, drag.at = note_now()->at;
		within(note_page, mx, my, &drag.x, &drag.y);
		return;
	}
	const Note *n = page >= 0 && tool == T_SELECT ? note_at(page, x, y) : NULL;
	if (n && times == 1 && !more) {
		some = 0, note_page = page, note_on = n->num;
		if (may_change() && n->kind >= N_INK && !turn)
			drag.how = D_NOTE, drag.at = n->at;
		else if (n->nparts)
			drag.how = D_WORDS, from_.page = -1;   /* (words under a mark can be chosen still) */
		refresh(), ui_damage(view);
		if (drag.how == D_WORDS) {
			PageText *t = text_of(page);
			int it;
			from_.page = to_.page = page, from_.a = to_.a = t ? letter_at(t, x, y, &it) : 0, some = 1;
			ui_timer(40, pulled, NULL);
		}
		return;
	}
	if (n && times == 2) {
		note_edit();
		return;
	}
	note_on = 0;
	PageText *t = page >= 0 ? text_of(page) : NULL;
	if (tool == T_HIGHLIGHT && page >= 0 && t && !t->n) {   /* (a picture of a page: an area) */
		drag.how = D_BAND;
		return;
	}
	int p = page >= 0 ? page : nearest(mx, my), it = 0;
	if (p < 0)
		return;
	within(p, mx, my, &x, &y), t = text_of(p);
	int a = t ? letter_at(t, x, y, &it) : 0;
	if (more && some)
		to_.page = p, to_.a = a;
	else
		from_.page = to_.page = p, from_.a = to_.a = a, some = 1;
	if (t && times > 1)
		word_at(t, a, times == 3);
	drag.how = D_WORDS;
	ui_timer(40, pulled, NULL);
	refresh(), ui_damage(view);
}

static void moved(int mx, int my, unsigned st)
{
	double x, y;
	if (abs(mx - drag.mx) + abs(my - drag.my) > 3)
		drag.moved = 1;
	switch (drag.how) {
	case D_PAN: sx = drag.sx + drag.mx - mx, sy = drag.sy + drag.my - my, clamp(), where(); break;
	case D_WORDS:
		if (drag.moved && (drag.times == 1 || drag.times == 2))
			words_to(mx, my);
		break;
	case D_TYPED: if (!typed_on()) break; within(typed_page(), mx, my, &x, &y), typed_press(x, y, 1, 1); break;
	case D_INK:
		within(drag.page, mx, my, &x, &y);
		if (hypot(x - drag.xy[2 * drag.n - 2], y - drag.xy[2 * drag.n - 1]) * view_scale() < 1.5)
			return;
		if (drag.n == drag.cap)
			drag.xy = grown(drag.xy, (size_t)((drag.cap *= 2) * 2) * sizeof *drag.xy);
		drag.xy[2 * drag.n] = x, drag.xy[2 * drag.n++ + 1] = y;
		break;
	case D_BAND:
		within(drag.page, mx, my, &x, &y);
		drag.x1 = fmin(fmax(x, 0), page_w(drag.page)), drag.y1 = fmin(fmax(y, 0), page_h(drag.page));
		break;
	case D_NOTE: {
		const Note *n = note_now();
		if (!n || !drag.moved)
			return;
		within(drag.page, mx, my, &x, &y);
		drag.at = n->at, drag.at.x += x - drag.x, drag.at.y += y - drag.y;
		drag.at.x = fmin(fmax(drag.at.x, 0), fmax(page_w(drag.page) - drag.at.w, 0)), drag.at.y = fmin(fmax(drag.at.y, 0), fmax(page_h(drag.page) - drag.at.h, 0));
		break;
	}
	case D_SIZE: {
		const Note *n = note_now();
		if (!n || !drag.moved)
			return;
		within(drag.page, mx, my, &x, &y);
		int g = drag.grip, l = g == 0 || g >= 6, r = g >= 2 && g <= 4, t = g <= 2, b = g >= 4 && g <= 6;
		double dx = x - drag.x, dy = y - drag.y;
		Area a = n->at;
		a.w = fmax(a.w + (r ? dx : l ? -dx : 0), 10), a.h = fmax(a.h + (b ? dy : t ? -dy : 0), 8);
		if (n->kind == N_STAMP && !(g & 1) && !(st & ShiftMask)) {   /* (by a corner: in proportion) */
			double k = fmax(a.w / n->at.w, a.h / n->at.h);
			a.w = n->at.w * k, a.h = n->at.h * k;
		}
		if (l) a.x = n->at.x + n->at.w - a.w;
		if (t) a.y = n->at.y + n->at.h - a.h;
		drag.at = a;
		break;
	}
	default: return;
	}
	ui_damage(view);
}

static void band_done(void)
{
	Area a = {fmin(drag.x, drag.x1), fmin(drag.y, drag.y1), fabs(drag.x1 - drag.x), fabs(drag.y1 - drag.y)};
	double pw = page_w(drag.page), ph = page_h(drag.page);
	if (tool == T_HIGHLIGHT) {
		if (a.w > 2 && a.h > 2)
			note_done(drag.page, note_mark(pdf, drag.page, N_HIGHLIGHT, &a, 1, mark_color, ""));
	} else if (tool == T_TEXT) {
		if (a.w < 20)
			a = (Area){drag.x, drag.y - text_size * 0.7, fmin(220, fmax(pw - drag.x - 10, 40)), text_size * 1.3};
		if (turn)
			turn = 0, view_layout();
		edited_num = 0, edited_page = drag.page;
		typed_begin(drag.page, a, "", text_size, text_color, (TypedAs){.lines = 1, .grows = 1}, text_typed);
	} else if (tool == T_STAMP && stamp) {
		double r = (double)stamp_w / stamp_h;
		if (a.w < 6 && a.h < 6) {
			double w = fmin(stamp_w * 0.75, pw * 0.35);
			a = (Area){drag.x - w / 2, drag.y - w / r / 2, w, w / r};
		} else if (a.w / r > a.h)
			a.h = a.w / r;
		else
			a.w = a.h * r;
		a.x = fmin(fmax(a.x, 0), fmax(pw - a.w, 0)), a.y = fmin(fmax(a.y, 0), fmax(ph - a.h, 0));
		int page = drag.page, n = note_picture(pdf, page, a, stamp, stamp_w, stamp_h);
		tool_used(), note_done(page, n);
	}
}

static void released(XButtonEvent *e)
{
	int how = drag.how;
	drag.how = D_NONE;
	switch (how) {
	case D_PAN: case D_WORDS: {
		double x, y;
		int p = from_view(e->x, e->y, &x, &y);
		const Link *k = !drag.moved && p >= 0 && tool <= T_HAND && drag.times == 1 ? link_at(p, x, y) : NULL;
		if (k && k->uri)
			go_uri(k->uri);
		else if (k)
			view_go(k->page, k->y);
		else if (how == D_WORDS && tool >= T_HIGHLIGHT && tool <= T_STRIKE)
			mark_words(tool == T_HIGHLIGHT ? N_HIGHLIGHT : tool == T_UNDERLINE ? N_UNDERLINE : N_STRIKE);
		else if (how == D_WORDS && words_chosen() && note_on)
			note_on = 0;
		break;
	}
	case D_INK: {
		double *q[] = {drag.xy};
		if (drag.n && note_ink(pdf, drag.page, q, &drag.n, 1, pen_width, pen_color, 0))
			changed(drag.page);
		break;
	}
	case D_BAND: band_done(); break;
	case D_NOTE: case D_SIZE:
		if (drag.moved && note_on && note_move(pdf, note_page, note_on, drag.at))
			changed(note_page);
		break;
	default: break;
	}
	refresh(), ui_damage(view);
}

int view_event(Widget *w, XEvent *e)
{
	if (!npages)
		return e->type == ButtonPress;
	if (e->type == MotionNotify) {
		int mx = e->xmotion.x, my = e->xmotion.y;
		if (drag.how == D_VBAR)
			ui_bar_motion(&vbar, my - w->y);
		else if (drag.how == D_HBAR)
			ui_bar_motion(&hbar, mx - w->x);
		else if (drag.how)
			moved(mx, my, e->xmotion.state);
		else
			hovered(mx, my);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (drag.how == D_VBAR || drag.how == D_HBAR)
			ui_bar_release(drag.how == D_VBAR ? &vbar : &hbar), drag.how = D_NONE;
		else if (drag.how)
			released(&e->xbutton);
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	XButtonEvent *b = &e->xbutton;
	if (drag.how && b->button != Button1 && b->button != Button4 && b->button != Button5)   /* (no menu, no other place, with something held) */
		return 1;
	switch (b->button) {
	case Button4: case Button5: {
		int by = b->button == Button4 ? -1 : 1;
		if (b->state & ControlMask)
			zoomed(zoom * (by < 0 ? 1.15 : 1 / 1.15), FIT_NONE_, b->x, b->y);
		else if (full_on && fit_ == FIT_WHOLE)
			view_step(by);
		else if (b->state & ShiftMask)
			sx += by * 72, clamp(), ui_damage(w);
		else
			sy += by * 72, clamp(), where(), ui_damage(w);
		return 1;
	}
	case 6: case 7: sx += b->button == 6 ? -72 : 72, clamp(), ui_damage(w); return 1;
	case 8: case 9: view_back(b->button == 9); return 1;
	case Button3: menu(b->x, b->y); return 1;
	case Button1: break;
	default: return 1;
	}
	if (!full_on && b->x >= w->x + wide()) {
		if (b->y < w->y + tall())
			clamp(), drag.how = D_VBAR, ui_bar_press(&vbar, b->y - w->y, tall());
		return 1;
	}
	if (!full_on && b->y >= w->y + tall()) {
		clamp(), drag.how = D_HBAR, ui_bar_press(&hbar, b->x - w->x, wide());
		return 1;
	}
	pressed(b);
	return 1;
}

int view_key(Widget *w, KeySym k, const char *c, int n, unsigned st)
{
	int page = tall() - 40;
	(void)w;
	if (typed_on()) {
		typed_key(k, c, n, st), refresh(), ui_damage(view);
		return 1;
	}
	if (st & (ControlMask | Mod1Mask) || !npages)
		return 0;
	int one = full_on && fit_ == FIT_WHOLE;
	switch (k) {
	case XK_Down: case XK_KP_Down: if (one) view_step(1); else sy += 48; break;
	case XK_Up: case XK_KP_Up: if (one) view_step(-1); else sy -= 48; break;
	case XK_Right: case XK_KP_Right: if (tw > wide()) sx += 48; else view_step(1); break;
	case XK_Left: case XK_KP_Left: if (tw > wide()) sx -= 48; else view_step(-1); break;
	case XK_space: if (one) view_step(st & ShiftMask ? -1 : 1); else sy += st & ShiftMask ? -page : page; break;
	case XK_Next: case XK_KP_Next: if (one || fit_ == FIT_WHOLE) view_step(1); else sy += page; break;
	case XK_Prior: case XK_KP_Prior: if (one || fit_ == FIT_WHOLE) view_step(-1); else sy -= page; break;
	case XK_Home: case XK_KP_Home: trail_note(), put_at(0, 0); return 1;
	case XK_End: case XK_KP_End: trail_note(), put_at(npages - 1, 0), sy = th, clamp(), where(), ui_damage(view); return 1;
	case XK_Escape:
		if (tool != T_SELECT && tool != T_HAND)
			tool_set(T_SELECT);
		else if (note_on || words_chosen())
			note_on = 0, some = 0, refresh(), ui_damage(view);
		else
			return 0;
		return 1;
	case XK_Delete: case XK_KP_Delete: case XK_BackSpace:
		if (note_on && may_change())
			menu_chose(win, M_DEL);
		else if (k == XK_BackSpace)
			view_back(0);
		return 1;
	case XK_Return: case XK_KP_Enter: if (note_on) note_edit(); return 1;
	case XK_Tab: field_go(here, 0, 1); return 1;
	default: return 0;
	}
	clamp(), where(), ui_damage(view);
	return 1;
}
