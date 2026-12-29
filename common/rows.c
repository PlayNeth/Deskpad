/* A list whose rows are its owner's (rows.h), as Windows 2000's Add/Remove Programs had: on white, the chosen one blue. The owner
 * says how many rows there are, how tall each is and draws them; this scrolls, chooses and passes clicks on. */
#include "rows.h"
#include "icons.h"
#include "input.h"
#include "ui_internal.h"

#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct Rows {
	Widget *wd;
	const RowsKind *k;
	UiBar bar, hbar;   /* (up and down, in pixels; sideways, in pixels) */
	int sel, pressed_row, on_bar, pressed_button;
	int widest, widest_n;   /* (the widest row's content, for the rows there were when it was measured; -1: again) */
	Time last_click;
	int last_row;
	const char *empty;
};

/* each row's top, in the content (unscrolled): the total height */
static int layout(Rows *r, int *tops, int n)
{
	int y = 0;
	for (int i = 0; i < n; i++) {
		if (tops)
			tops[i] = y;
		y += r->k->height(i, i == r->sel);
	}
	return y;
}

static int row_at(Rows *r, int cy)
{
	int n = r->k->count(), y = 0;
	for (int i = 0; i < n; i++) {
		int h = r->k->height(i, i == r->sel);
		if (cy >= y && cy < y + h)
			return i;
		y += h;
	}
	return -1;
}

/* the widest row (measured once for its rows: again when they change) */
static int widest(Rows *r, int n)
{
	if (!r->k->width)
		return 0;
	if (r->widest < 0 || r->widest_n != n) {
		r->widest = 0, r->widest_n = n;
		for (int i = 0; i < n; i++) {
			int w = r->k->width(i);
			r->widest = w > r->widest ? w : r->widest;
		}
	}
	return r->widest;
}

/* the inside, past the scroll bars it needs (each one's room may make the other needed) */
typedef struct {
	int ix, iy, iw, ih, vbar, hbar, total_h, content_w;
} Geo;

static void geometry(Rows *r, int n, int total_h, Geo *g)
{
	Widget *wd = r->wd;
	g->ix = wd->x + 2, g->iy = wd->y + 2, g->total_h = total_h, g->content_w = widest(r, n);
	g->vbar = g->hbar = 0;
	for (int pass = 0; pass < 2; pass++) {
		g->iw = wd->w - 4 - (g->vbar ? UI_SCROLL_W : 0);
		g->ih = wd->h - 4 - (g->hbar ? UI_SCROLL_W : 0);
		g->vbar = total_h > g->ih;
		g->hbar = g->content_w > g->iw;
	}
	g->iw = wd->w - 4 - (g->vbar ? UI_SCROLL_W : 0);
	g->ih = wd->h - 4 - (g->hbar ? UI_SCROLL_W : 0);
	r->bar.vis = g->ih, r->bar.total = total_h, r->bar.line = 24, r->bar.owner = wd;
	r->hbar.vis = g->iw, r->hbar.total = g->hbar ? g->content_w : g->iw, r->hbar.line = 24, r->hbar.owner = wd;
	ui_bar_clamp(&r->bar);
	ui_bar_clamp(&r->hbar);
}

static void draw(Widget *wd, Surface *s)
{
	Rows *r = wd->data;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int ix = wd->x + 2, iy = wd->y + 2, iw = wd->w - 4, ih = wd->h - 4, n = r->k->count();
	if (!n) {
		BFont *f = ui_font(0);
		const char *t = r->empty ? r->empty : r->k->empty;
		if (t && *t) {
			int tw = font_width(f, t, -1);
			if (tw <= iw - 20)
				font_draw(f, s, ix + (iw - tw) / 2, iy + 30, C_GRAYTEXT, t, -1);
			else
				font_draw_fit(f, s, ix + 10, iy + 30, iw - 20, C_GRAYTEXT, t);
		}
		return;
	}
	int *tops = malloc((size_t)n * sizeof *tops);
	if (!tops)
		return;
	Geo g;
	geometry(r, n, layout(r, tops, n), &g);
	iw = g.iw, ih = g.ih;
	/* (scrolled sideways: the rows drawn as wide as the widest, from further left) */
	int rx = ix - (g.hbar ? r->hbar.first : 0), rw = g.hbar ? g.content_w : iw;
	for (int i = 0; i < n; i++) {
		int y = iy + tops[i] - r->bar.first, h = r->k->height(i, i == r->sel);
		if (y + h <= iy || y >= iy + ih)
			continue;
		int top = y > iy ? y : iy, end = y + h < iy + ih ? y + h : iy + ih;
		draw_clip(s, ix, top, iw, end - top);   /* (each no further than its own height) */
		if (i == r->sel)
			fill(s->pm, rx, y, rw, h, C_SELECT);
		r->k->draw(s, i, i == r->sel, rx, y, rw, h);
		draw_unclip(s);
	}
	free(tops);
	if (g.vbar)
		ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, iy, ih, r->bar.first, r->bar.vis, r->bar.total);
	if (g.hbar)
		ui_hscrollbar(s->pm, ix, wd->y + wd->h - 2 - UI_SCROLL_W, iw, r->hbar.first, r->hbar.vis, r->hbar.total);
	if (g.vbar && g.hbar)   /* (the corner between them) */
		fill(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, wd->y + wd->h - 2 - UI_SCROLL_W, UI_SCROLL_W, UI_SCROLL_W, C_FACE);
}

static void keep_in_view(Rows *r)
{
	int n = r->k->count();
	if (r->sel < 0 || r->sel >= n)
		return;
	int *tops = malloc((size_t)n * sizeof *tops);
	if (!tops)
		return;
	int total_h = layout(r, tops, n);
	Geo g;
	geometry(r, n, total_h, &g);
	int h = r->k->height(r->sel, 1), vis = g.ih;
	if (tops[r->sel] < r->bar.first)
		r->bar.first = tops[r->sel];
	else if (tops[r->sel] + h > r->bar.first + vis)
		r->bar.first = tops[r->sel] + h - vis;
	ui_bar_clamp(&r->bar);
	free(tops);
}

static int can_choose(Rows *r, int i)
{
	return !r->k->selectable || r->k->selectable(i);
}

static void choose(Rows *r, int i)
{
	int n = r->k->count();
	if (i < 0 || i >= n || !can_choose(r, i) || i == r->sel)
		return;
	r->sel = i;
	keep_in_view(r);
	if (r->k->changed)
		r->k->changed(i);
	ui_damage(r->wd);
}

/* the next row that can be chosen, from i going dir */
static int next_row(Rows *r, int i, int dir)
{
	int n = r->k->count();
	for (i += dir; i >= 0 && i < n; i += dir)
		if (can_choose(r, i))
			return i;
	return -1;
}

static int event(Widget *wd, XEvent *e)
{
	Rows *r = wd->data;
	int iy = wd->y + 2, ix = wd->x + 2, n = r->k->count();
	if (e->type == MotionNotify) {   /* (on_bar: 1 the one up the side, 2 the one along the bottom) */
		if (r->on_bar == 1)
			ui_bar_motion(&r->bar, e->xmotion.y - iy);
		else if (r->on_bar == 2)
			ui_bar_motion(&r->hbar, e->xmotion.x - ix);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (r->on_bar)
			ui_bar_release(r->on_bar == 1 ? &r->bar : &r->hbar);
		r->on_bar = 0;
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	Geo g;
	geometry(r, n, layout(r, NULL, n), &g);
	int b = (int)e->xbutton.button;
	/* (the wheel tilted, a touchpad's sideways swipe, or Shift and the wheel: sideways) */
	int side = b == 6 || b == 7 || ((b == Button4 || b == Button5) && (e->xbutton.state & ShiftMask));
	if (side) {
		if (g.hbar) {
			r->hbar.first += b == 6 || b == Button4 ? -48 : 48;
			ui_bar_clamp(&r->hbar);
			ui_damage(wd);
		}
		return 1;
	}
	if (b == Button4 || b == Button5) {
		r->bar.first += b == Button4 ? -48 : 48;
		ui_bar_clamp(&r->bar);
		ui_damage(wd);
		return 1;
	}
	if (g.vbar && e->xbutton.x >= wd->x + wd->w - 2 - UI_SCROLL_W) {
		if (b == Button1 && e->xbutton.y < iy + g.ih) {
			r->on_bar = 1;
			ui_bar_press(&r->bar, e->xbutton.y - iy, g.ih);
		}
		return 1;
	}
	if (g.hbar && e->xbutton.y >= wd->y + wd->h - 2 - UI_SCROLL_W) {
		if (b == Button1) {
			r->on_bar = 2;
			ui_bar_press(&r->hbar, e->xbutton.x - ix, g.iw);
		}
		return 1;
	}
	if (b != Button1 && (b != Button3 || !r->k->context))
		return 1;
	int cy = e->xbutton.y - iy + r->bar.first, i = row_at(r, cy);
	if (b == Button3) {
		choose(r, i);
		r->k->context(i >= 0 && can_choose(r, i) ? i : -1, e->xbutton.x_root, e->xbutton.y_root);
		return 1;
	}
	if (i < 0)
		return 1;
	if (i == r->sel) {   /* (on the chosen one: its button, its link; or a double click) */
		int n = r->k->count(), *tops = malloc((size_t)n * sizeof *tops);
		if (tops) {
			layout(r, tops, n);
			int sx = g.hbar ? r->hbar.first : 0;   /* (in the row's own coordinates: scrolled sideways too) */
			int handled = r->k->click && r->k->click(i, e->xbutton.x - ix + sx, cy - tops[i],
			                                         g.hbar ? g.content_w : g.iw, r->k->height(i, 1));
			free(tops);
			if (handled)
				return 1;
		}
		int twice = r->last_row == i && e->xbutton.time - r->last_click < (Time)input_double_click();
		r->last_row = i, r->last_click = e->xbutton.time;
		if (twice && r->k->activate)
			r->k->activate(i);   /* (it may close the window, and this goes with it) */
		return 1;
	}
	r->last_row = i, r->last_click = e->xbutton.time;
	choose(r, i);
	return 1;
}

/* the menu key: the chosen row's menu, at its middle (or the list's, none being chosen) */
static void menu_key(Rows *r)
{
	Widget *wd = r->wd;
	int n = r->k->count(), y = 2 - r->bar.first, x, at = wd->h / 2;
	for (int i = 0; i <= r->sel && i < n; i++) {
		int h = r->k->height(i, i == r->sel);
		at = i == r->sel ? y + h / 2 : at;
		y += h;
	}
	at = at < 2 ? 2 : at > wd->h - 2 ? wd->h - 2 : at;
	ui_root_off(wd, wd->w / 2, at, &x, &y);
	r->k->context(r->sel < n ? r->sel : -1, x, y);
}

static const char *row_name(const void *r, int i)
{
	const RowsKind *k = ((const Rows *)r)->k;
	return !k->selectable || k->selectable(i) ? k->name(i) : "";
}

static int on_text(Widget *wd, KeySym sym, const char *chars, int n, unsigned state)
{
	Rows *r = wd->data;
	int c = r->k->count(), to = -1;
	if ((sym == XK_Menu || (sym == XK_F10 && (state & ShiftMask))) && r->k->context) {
		menu_key(r);
		return 1;
	}
	switch (sym) {
	case XK_Up: to = r->sel < 0 ? next_row(r, -1, 1) : next_row(r, r->sel, -1); break;
	case XK_Down: to = next_row(r, r->sel, 1); break;
	case XK_Home: to = next_row(r, -1, 1); break;
	case XK_End: to = next_row(r, c, -1); break;
	case XK_Page_Up:
		to = r->sel;
		for (int k = 0; k < 8; k++)
			to = next_row(r, to, -1) >= 0 ? next_row(r, to, -1) : to;
		break;
	case XK_Page_Down:
		to = r->sel;
		for (int k = 0; k < 8; k++)
			to = next_row(r, to, 1) >= 0 ? next_row(r, to, 1) : to;
		break;
	case XK_Return:
	case XK_KP_Enter:
		if (r->sel >= 0 && r->k->activate)
			r->k->activate(r->sel);
		return 1;
	default:
		if (!r->k->name || (state & (ControlMask | Mod1Mask)))
			return 0;
		struct timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		to = ui_type_find(r, c, row_name, chars, n, (Time)(t.tv_sec * 1000 + t.tv_nsec / 1000000), r->sel);
		if (to < 0)
			return 0;
	}
	if (to >= 0)
		choose(r, to);
	return 1;
}

static void gone(Widget *wd)   /* (closed by a key with an arrow held down, it'd go on scrolling what's gone) */
{
	Rows *r = wd->data;
	ui_bar_release(&r->bar), ui_bar_release(&r->hbar);
	free(r);
}

Rows *rows_add(UiWindow *uw, int x, int y, int w, int h, const RowsKind *k)
{
	Rows *r = calloc(1, sizeof *r);
	if (!r)
		return NULL;
	r->k = k, r->sel = -1, r->last_row = -1, r->widest = -1;
	r->wd = ui_add(uw, UI_CUSTOM, x, y, w, h, "");
	r->wd->data = r;
	r->wd->draw = draw;
	r->wd->event = event;
	r->wd->on_text = on_text;
	r->wd->on_free = gone;
	return r;
}

Widget *rows_widget(Rows *r)
{
	return r->wd;
}

int rows_selected(Rows *r)
{
	return r->sel < r->k->count() ? r->sel : -1;
}

void rows_select(Rows *r, int i)
{
	r->sel = -1;
	choose(r, i);
}

void rows_mark(Rows *r, int i)
{
	r->sel = i;
	keep_in_view(r);
	ui_damage(r->wd);
}

void rows_moved(Rows *r, int i)
{
	r->sel = i;
	ui_damage(r->wd);
}

void rows_reset(Rows *r)
{
	r->sel = -1;
	r->bar.first = r->hbar.first = 0;
	r->widest = -1;   /* (new rows: measured again) */
	ui_damage(r->wd);
}

void rows_set_empty(Rows *r, const char *text)
{
	r->empty = text;
}

void rows_button(Surface *s, int x, int y, int w, int h, const char *label, int pressed, int disabled)
{
	fill(s->pm, x, y, w, h, C_FACE);
	bevel(s->pm, x, y, w, h, pressed ? BEVEL_PRESSED : BEVEL_RAISED);
	BFont *f = ui_font(0);
	int tw = font_width(f, label, -1), tx = x + (w - tw) / 2 + pressed,
	    ty = y + (h - font_height(f)) / 2 + font_ascent(f) + pressed;
	if (disabled)
		font_draw(f, s, tx + 1, ty + 1, C_HILIGHT, label, -1);
	font_draw(f, s, tx, ty, disabled ? C_GRAYTEXT : C_TEXT, label, -1);
}

void rows_icon(Surface *s, const char *name, int x, int y, int size)
{
	Picture p = name && *name ? icons_lookup(name, size) : 0;
	if (!p)
		p = icons_lookup("package-x-generic", size);
	if (!p)
		p = icons_lookup("application-x-executable", size);
	if (p)
		icons_draw(s, p, x, y, size);
}
