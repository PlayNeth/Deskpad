/* Popup menus in the Windows 2000 style: the Start menu and the submenus that cascade from it.
 * Every open level is its own window; the first one holds the pointer and keyboard grabs, so all
 * pointer events arrive there and are matched against the levels by root position. */
#include "deskpad.h"
#include "effects.h"

#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define START_ITEM_H 24  /* Start menu rows */
#define ITEM_H 20        /* submenu rows */
#define SEP_H 8
#define BANNER_W 21
#define ICON_PAD 26      /* room for a 16px icon before the text */
#define ARROW_W 18       /* room for the submenu arrow after it */
#define MAX_COL_W 260    /* longer names end in "..." */
#define MAX_LEVELS 6
#define OPEN_DELAY 300   /* ms the pointer rests on an item before its submenu opens (as in Windows) */

typedef struct {
	Window win;
	Surface buf;
	const MenuItem *items;
	int n, hover;
	int on_close;        /* (the pointer's on the lit row's X) */
	int x, y, w, h;
	int banner, item_h, col_w;
	int *ix, *iy;        /* each item's place, menu-relative (columns when it's taller than the screen) */
	int parent;          /* the item in the level before that opened this one */
	Fx fx;               /* (its fade, or unrolling, and its shadow: Display Properties > Effects) */
} Level;

static Level lv[MAX_LEVELS];
static int nlv;
static void (*closed)(void);
static void (*context)(const MenuItem *it, int x, int y);   /* right-click on an item */
static struct { long at; int level, item; } pending = {-1, 0, 0};
/* the Start menu's search: what's typed, and the menu as it was to go back to */
static int (*search)(const char *query, const MenuItem **out);
static char query[128];
static const MenuItem *start_items;
static int start_n, start_x, start_y, start_w, start_h;

static void set_hover(int k, int i);

void menu_set_search(int (*f)(const char *query, const MenuItem **out))
{
	search = f;
}

static long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

void menu_set_context(void (*f)(const MenuItem *it, int x, int y))
{
	context = f;
}

int menu_is_open(void)
{
	return nlv > 0;
}

static int row_h(const Level *l, int i)
{
	return l->items[i].separator ? SEP_H : l->item_h;
}

static int item_at(const Level *l, int x, int y)
{
	for (int i = 0; i < l->n; i++)
		if (x >= l->ix[i] && x < l->ix[i] + l->col_w && y >= l->iy[i] && y < l->iy[i] + row_h(l, i))
			return i;
	return -1;
}

static int selectable(const MenuItem *it)
{
	return !it->separator && !it->disabled && !it->field;
}

/* on row i's X (x: within the menu) */
static int on_close_at(const Level *l, int i, int x)
{
	return i >= 0 && l->items[i].close && selectable(&l->items[i]) && x >= l->ix[i] + l->col_w - ARROW_W;
}

/* the deepest level under a root position, or -1 */
static int level_at(int x, int y)
{
	for (int k = nlv - 1; k >= 0; k--)
		if (x >= lv[k].x && x < lv[k].x + lv[k].w && y >= lv[k].y && y < lv[k].y + lv[k].h)
			return k;
	return -1;
}

/* small stand-in icons, 16x16 */
static void icon_folder(Drawable d, int x, int y)
{
	const RGB yellow = {255, 222, 99}, dark = {160, 120, 30};
	fill(d, x + 1, y + 3, 6, 2, yellow);
	fill(d, x + 1, y + 4, 14, 10, yellow);
	line(d, x + 1, y + 13, x + 14, y + 13, dark);
	line(d, x + 14, y + 4, x + 14, y + 13, dark);
	line(d, x + 2, y + 5, x + 13, y + 5, C_HILIGHT);
}

static void icon_app(Drawable d, int x, int y)
{
	fill(d, x + 1, y + 2, 14, 12, C_WINDOW);
	bevel(d, x + 1, y + 2, 14, 12, BEVEL_THIN_OUT);
	line(d, x + 1, y + 13, x + 14, y + 13, C_DKSHADOW);
	line(d, x + 14, y + 2, x + 14, y + 13, C_DKSHADOW);
	fill(d, x + 2, y + 3, 12, 3, C_ACTIVE1);
}

/* the item's theme icon when it has one, else the stand-in for its kind */
void menu_draw_icon(const MenuItem *it, Drawable d, Surface *s, int x, int y)
{
	Picture p = it->icon_pic ? it->icon_pic : it->icon_name ? icons_lookup(it->icon_name, 16) : 0;
	if (p)
		icons_draw(s, p, x, y, 16);
	else if (it->icon == MENU_ICON_FOLDER)
		icon_folder(d, x, y);
	else if (it->icon == MENU_ICON_APP)
		icon_app(d, x, y);
}

/* one row, into the level's buffer (its background first: it may have been lit before) */
static void draw_item(Level *l, int i)
{
	Pixmap pm = l->buf.pm;
	const MenuItem *it = &l->items[i];
	int x = l->ix[i], y = l->iy[i];
	if (it->separator) {
		line(pm, x + 1, y + 3, x + l->col_w - 2, y + 3, C_SHADOW);
		line(pm, x + 1, y + 4, x + l->col_w - 2, y + 4, C_HILIGHT);
		return;
	}
	if (it->field) {   /* the search box: sunken, white, what's typed and the caret after it */
		fill(pm, x, y, l->col_w, l->item_h, C_FACE);
		int bx = x + 4, by = y + 2, bw = l->col_w - 8, bh = l->item_h - 4;
		fill(pm, bx, by, bw, bh, C_WINDOW);
		bevel(pm, bx, by, bw, bh, BEVEL_SUNKEN);
		menu_draw_icon(it, pm, &l->buf, bx + 3, by + (bh - 16) / 2);
		int baseline = by + (bh - font_height(font)) / 2 + font_ascent(font), tx = bx + 22;
		const char *t = it->label;
		int tw = font_width(font, t, -1), room = bw - 22 - 6;
		while (*t && tw > room) {   /* (a long one: its end shown) */
			t++;
			while ((*t & 0xc0) == 0x80)
				t++;
			tw = font_width(font, t, -1);
		}
		font_draw(font, &l->buf, tx, baseline, C_TEXT, t, -1);
		fill(pm, tx + tw + 1, by + 3, 1, bh - 6, C_TEXT);
		return;
	}
	int hot = i == l->hover && !it->disabled;
	fill(pm, x, y, l->col_w, l->item_h, hot ? C_SELECT : C_FACE);
	menu_draw_icon(it, pm, &l->buf, x + 4, y + (l->item_h - 16) / 2);
	RGB tc = hot ? C_SELTEXT : it->disabled ? C_GRAYTEXT : C_TEXT;
	if (it->checked) {   /* Windows' check mark: 7x7, three pixels thick */
		int cx = x + 8, cy = y + l->item_h / 2 - 3;
		for (int k = 0; k < 7; k++) {
			int dy = k < 3 ? k + 2 : 6 - k;   /* (down to the bottom, then up) */
			line(pm, cx + k, cy + dy, cx + k, cy + dy + 2, tc);
		}
	}
	BFont *f = it->bold ? font_bold : font;
	int baseline = y + (l->item_h - font_height(f)) / 2 + font_ascent(f);
	int kw = it->keys ? font_width(font, it->keys, -1) : 0;
	int tx = x + ICON_PAD, tw = l->col_w - ICON_PAD - ARROW_W - (kw ? kw + 16 : 0);
	int kx = x + l->col_w - ARROW_W - kw;
	if (it->disabled && !hot) {   /* engraved gray text */
		font_draw_fit(f, &l->buf, tx + 1, baseline + 1, tw, C_HILIGHT, it->label);
		if (kw)
			font_draw(font, &l->buf, kx + 1, baseline + 1, C_HILIGHT, it->keys, -1);
	}
	font_draw_fit(f, &l->buf, tx, baseline, tw, tc, it->label);
	if (kw)
		font_draw(font, &l->buf, kx, baseline, tc, it->keys, -1);
	if (it->close && !it->disabled) {   /* its X, where the arrow would go: a button under the pointer */
		int bx = x + l->col_w - ARROW_W + 1, by = y + (l->item_h - 14) / 2;
		RGB c = tc;
		if (hot && l->on_close) {
			fill(pm, bx, by, 16, 14, C_FACE);
			bevel(pm, bx, by, 16, 14, BEVEL_RAISED);
			c = C_TEXT;
		}
		for (int k = 0; k < 7; k++) {   /* (the title bar's X: 8 by 7, two pixels thick) */
			fill(pm, bx + 4 + k, by + 3 + k, 2, 1, c);
			fill(pm, bx + 10 - k, by + 3 + k, 2, 1, c);
		}
	}
	if (it->sub) {   /* the submenu arrow: a small solid triangle pointing right */
		RGB c = hot ? C_SELTEXT : it->disabled ? C_GRAYTEXT : C_TEXT;
		int ax = x + l->col_w - 12, ay = y + l->item_h / 2;
		for (int k = 0; k < 4; k++)
			line(pm, ax + k, ay - 3 + k, ax + k, ay + 3 - k, c);
	}
}

/* the banner's words, up its side as Windows 2000 had "Windows 2000 Professional": drawn once, white on
 * black, then laid on the banner turned a quarter (XRender turns the picture; its colors, used as
 * per-channel alpha, keep the edges smooth) */
static Surface banner_txt;
static Picture banner_mask;
static int banner_w, banner_h;   /* (the words' length and height, before turning) */

static void banner_text(Level *l)
{
	if (!banner_mask) {
		BFont *f = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=16:bold");
		if (!f)
			f = font_bold;
		const char *t = "Deskpad";
		banner_w = font_width(f, t, -1) + 2;
		banner_h = font_height(f);
		if (banner_h > BANNER_W)
			banner_h = BANNER_W;
		surface_ensure(&banner_txt, banner_w, banner_h);
		fill(banner_txt.pm, 0, 0, banner_w, banner_h, (RGB){0, 0, 0});
		font_draw(f, &banner_txt, 1, font_ascent(f) - (font_height(f) - banner_h) / 2, (RGB){255, 255, 255}, t, -1);
		XRenderPictureAttributes pa = {.component_alpha = True};
		banner_mask = XRenderCreatePicture(dpy, banner_txt.pm,
		                                   XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen)), CPComponentAlpha, &pa);
		/* (the destination's (u, v) reads the words at (w - v, u): a quarter turn, reading upwards) */
		XTransform m = {{{XDoubleToFixed(0), XDoubleToFixed(-1), XDoubleToFixed(banner_w)},
		                 {XDoubleToFixed(1), XDoubleToFixed(0), XDoubleToFixed(0)},
		                 {XDoubleToFixed(0), XDoubleToFixed(0), XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy, banner_mask, &m);
		if (f != font_bold)
			font_close(f);
	}
	int h = banner_w < l->h - 12 ? banner_w : l->h - 12;
	XRenderComposite(dpy, PictOpOver, solid_picture((RGB){255, 255, 255}), banner_mask, l->buf.pic, 0, 0,
	                 0, banner_w - h, 3 + (BANNER_W - banner_h) / 2, l->h - 6 - h, (unsigned)banner_h, (unsigned)h);
}

static void draw(Level *l)
{
	surface_ensure(&l->buf, l->w, l->h);
	Pixmap pm = l->buf.pm;
	fill(pm, 0, 0, l->w, l->h, C_FACE);
	bevel(pm, 0, 0, l->w, l->h, BEVEL_WINDOW);
	if (l->banner)   /* the side banner: dark at the top, the caption blue at the bottom */
	{
		gradient(&l->buf, 3, 3, BANNER_W, l->h - 6, (RGB){0, 0, 0}, C_ACTIVE1, 1);
		banner_text(l);
	}
	for (int i = 0; i < l->n; i++)
		draw_item(l, i);
	fx_present(&l->fx, l->win, l->buf.pic, draw_gc(), pm);
}

/* only that row, onto the screen */
static void redraw_item(Level *l, int i)
{
	if (i < 0 || i >= l->n)
		return;
	draw_item(l, i);
	if (fx_animating(&l->fx))
		return;   /* (the next frame of its fade shows it) */
	XCopyArea(dpy, l->buf.pm, l->win, draw_gc(), l->ix[i], l->iy[i], (unsigned)l->col_w, (unsigned)l->item_h, l->ix[i],
	          l->iy[i]);
}

static void close_from(int k)
{
	while (nlv > k) {
		Level *l = &lv[--nlv];
		fx_close(&l->fx);
		XDestroyWindow(dpy, l->win);
		surface_free(&l->buf);
		free(l->ix);
		free(l->iy);
		memset(l, 0, sizeof *l);
	}
	if (pending.level >= k)
		pending.at = -1;
}

enum { KIND_START, KIND_SUB, KIND_POPUP };

/* lay a level out and put it on screen: the Start menu with its bottom-left at (x, y); a submenu beside
 * its parent at height y; a popup with its top-left at (x, y) */
static int open_level(const MenuItem *items, int n, int x, int y, int kind, int parent)
{
	if (nlv == MAX_LEVELS || n <= 0)
		return 0;
	Level *l = &lv[nlv];
	memset(l, 0, sizeof *l);
	l->items = items;
	l->n = n;
	l->hover = -1;
	l->parent = parent;
	int is_start = kind == KIND_START;
	l->banner = is_start;
	l->item_h = is_start ? START_ITEM_H : ITEM_H;
	l->ix = malloc((size_t)n * sizeof *l->ix);
	l->iy = malloc((size_t)n * sizeof *l->iy);
	if (!l->ix || !l->iy) {
		free(l->ix);
		free(l->iy);
		return 0;
	}
	int textw = 0;
	for (int i = 0; i < n; i++)
		if (!items[i].separator) {
			int w = font_width(items[i].bold ? font_bold : font, items[i].label, -1);
			if (items[i].keys)   /* (its shortcut after it, a gap between) */
				w += 16 + font_width(font, items[i].keys, -1);
			if (w > textw)
				textw = w;
		}
	l->col_w = ICON_PAD + textw + ARROW_W + 8;
	if (l->col_w > MAX_COL_W)
		l->col_w = MAX_COL_W;
	if (l->col_w < (is_start ? 134 : 100))
		l->col_w = is_start ? 134 : 100;
	if (is_start && start_w > l->col_w)   /* (searching: no narrower than the menu was) */
		l->col_w = start_w;
	/* rows top to bottom; a list taller than the screen continues in another column (as Windows did) */
	int left = 3 + (l->banner ? BANNER_W : 0), limit = sh - 3, cx = left, cy = 3, cols = 1, tallest = 3;
	for (int i = 0; i < n; i++) {
		if (cy + row_h(l, i) > limit && cy > 3) {
			cx += l->col_w;
			cy = 3;
			cols++;
		}
		l->ix[i] = cx;
		l->iy[i] = cy;
		cy += row_h(l, i);
		if (cy > tallest)
			tallest = cy;
	}
	l->w = left + cols * l->col_w + 3;
	l->h = tallest + 3;
	if (is_start && start_h > l->h) {   /* (searching: no shorter either, the banner whole; the rows down by the
		                                   search box, the room left above them) */
		for (int i = 0; i < n; i++)
			l->iy[i] += start_h - l->h;
		l->h = start_h;
	}
	if (is_start) {
		l->x = x;
		l->y = y - l->h;
	} else if (kind == KIND_POPUP) {   /* down and right of the pointer; up or left when that's off screen */
		l->x = x + l->w > sw ? x - l->w : x;
		l->y = y + l->h > sh ? y - l->h : y;
	} else {   /* to the right of its parent; to the left when there's no room */
		const Level *p = &lv[nlv - 1];
		l->x = p->x + p->w - 3;
		if (l->x + l->w > sw)
			l->x = p->x - l->w + 3;
		l->y = y - 3;
		int bottom = sh - TASKBAR_H;
		if (l->h > bottom)
			bottom = sh;
		if (l->y + l->h > bottom)
			l->y = bottom - l->h;
	}
	if (l->x < 0)
		l->x = 0;
	if (l->y < 0)
		l->y = 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask;
	l->win = XCreateWindow(dpy, root, l->x, l->y, (unsigned)l->w, (unsigned)l->h, 0, CopyFromParent, InputOutput,
	                       CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
	fx_open(&l->fx, dpy, l->win, l->x, l->y, l->w, l->h, kind == KIND_START);   /* (the screen under it, before it's there) */
	XMapRaised(dpy, l->win);
	nlv++;
	draw(l);
	return 1;
}

/* level k now shows item i: close what was open past it, and open i's submenu if it has one */
static void show_item(int k, int i)
{
	pending.at = -1;
	Level *l = &lv[k];
	if (nlv > k + 1 && lv[k + 1].parent == i)
		return;   /* already open */
	close_from(k + 1);
	if (i >= 0 && l->items[i].sub && selectable(&l->items[i]))
		open_level(l->items[i].sub, l->items[i].nsub, 0, l->y + l->iy[i], KIND_SUB, i);
}

/* clicks anywhere else close the menu; keys go to it */
static void grab(void)
{
	XGrabPointer(dpy, lv[0].win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	XGrabKeyboard(dpy, lv[0].win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
}

void menu_open(const MenuItem *list, int n, int x, int y_bottom, void (*on_close)(void))
{
	menu_close();
	closed = on_close;
	query[0] = 0;
	start_items = list, start_n = n, start_x = x, start_y = y_bottom, start_w = start_h = 0;
	if (!open_level(list, n, x, y_bottom, KIND_START, -1))
		return;
	start_w = lv[0].col_w, start_h = lv[0].h;
	grab();
}

/* the Start menu again with other items (what's found, or what it had): the same window, laid out anew */
static void start_show(const MenuItem *items, int n)
{
	if (!nlv || n <= 0)
		return;
	close_from(0);   /* (gone first: the new one's shadow is made from what's under it, without the old one's) */
	if (!open_level(items, n, start_x, start_y, KIND_START, -1)) {
		menu_close();
		return;
	}
	grab();
	for (int i = 0; *query && i < n; i++)   /* (the first found lit: Enter opens it) */
		if (selectable(&items[i])) {
			set_hover(0, i);
			break;
		}
}

static void search_now(void)
{
	const MenuItem *items = NULL;
	int n = *query && search ? search(query, &items) : 0;
	if (n > 0)
		start_show(items, n);
	else
		start_show(start_items, start_n);
}

void menu_popup(const MenuItem *list, int n, int x, int y)
{
	menu_close();
	start_items = NULL;   /* (not the Start menu: nothing's searched) */
	if (!open_level(list, n, x, y, KIND_POPUP, -1))
		return;
	grab();
}

void menu_close(void)
{
	if (!nlv)
		return;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	close_from(0);
	start_items = NULL;
	query[0] = 0;
	if (closed) {
		void (*f)(void) = closed;
		closed = NULL;
		f();
	}
}

static void choose(int k, int i)
{
	const MenuItem *it = &lv[k].items[i];
	if (!selectable(it))
		return;
	if (it->sub) {   /* a click on a folder opens it straight away */
		show_item(k, i);
		return;
	}
	MenuItem copy = *it;   /* (its array may be a popup's, rebuilt by the next one) */
	menu_close();
	if (copy.command)
		spawn(copy.command);
	if (copy.action)
		copy.action(&copy);
}

static void set_hover(int k, int i);

/* a row's X clicked (or what stands for it): its owner closes what the row is; the menu stays for the others,
   unless none is left */
static void close_item(int k, int i)
{
	Level *l = &lv[k];
	const MenuItem *it = &l->items[i];
	if (!it->close || !selectable(it))
		return;
	const MenuItem *items = l->items;
	it->close(it);
	if (nlv <= k || l->items != items)
		return;   /* (the owner closed the menu, or opened another) */
	int left = 0;
	for (int j = 0; j < l->n; j++)
		left |= l->items[j].close && selectable(&l->items[j]);
	if (!left) {
		menu_close();
		return;
	}
	l->on_close = 0;
	if (l->hover == i)
		l->hover = -1;
	redraw_item(l, i);
}

static void set_hover(int k, int i)   /* (the two rows that change, not the whole menu) */
{
	int old = lv[k].hover;
	if (old != i) {
		lv[k].hover = i;
		redraw_item(&lv[k], old);
		redraw_item(&lv[k], i);
	}
}

static void move_hover(int dir)
{
	Level *l = &lv[nlv - 1];
	int i = l->hover;
	for (int k = 0; k < l->n; k++) {
		i = (i + dir + l->n) % l->n;
		if (selectable(&l->items[i]))
			break;
	}
	if (i >= 0 && selectable(&l->items[i]))
		set_hover(nlv - 1, i);
}

/* runs a submenu change that has waited its delay; returns ms until one is due, or -1 */
int menu_tick(void)
{
	int next = fx_tick();
	for (int k = 0; k < nlv; k++)   /* (the levels fading in: their next frame) */
		if (fx_animating(&lv[k].fx)) {
			int t = fx_present(&lv[k].fx, lv[k].win, lv[k].buf.pic, draw_gc(), lv[k].buf.pm);
			if (t >= 0 && (next < 0 || t < next))
				next = t;
		}
	if (pending.at < 0)
		return next;
	long left = pending.at - now_ms();
	if (left > 0)
		return next >= 0 && next < left ? next : (int)left;
	pending.at = -1;
	if (pending.level < nlv)
		show_item(pending.level, pending.item);
	return next;
}

int menu_handle(XEvent *e)
{
	if (!nlv)
		return 0;
	if (fx_event(e))
		return 1;
	switch (e->type) {
	case Expose:
		for (int k = 0; k < nlv; k++)
			if (e->xexpose.window == lv[k].win) {
				if (e->xexpose.count == 0)
					draw(&lv[k]);
				return 1;
			}
		return 0;
	case MotionNotify: {
		int x = e->xmotion.x_root, y = e->xmotion.y_root;
		int k = level_at(x, y);
		if (k < 0)
			return 1;
		int i = item_at(&lv[k], x - lv[k].x, y - lv[k].y);
		if (i >= 0 && !selectable(&lv[k].items[i]))
			i = -1;
		int open_child = nlv > k + 1 ? lv[k + 1].parent : -1;
		/* a change waiting on another level is moot now that the pointer is here (into the open
		 * submenu, or back to its parent) */
		if (pending.at >= 0 && pending.level != k)
			pending.at = -1;
		/* off the items (the edge, a separator) with a submenu open or about to open: what's lit stays lit (the item
		   on the way to its submenu, or the one the pointer moved on to), not back to the open submenu's item */
		int waiting = pending.at >= 0 && pending.level == k;
		int keep = open_child < 0 && !waiting ? -1 : lv[k].hover >= 0 ? lv[k].hover : waiting ? pending.item : open_child;
		int over = on_close_at(&lv[k], i, x - lv[k].x), same = lv[k].hover == (i >= 0 ? i : keep);
		if (over != lv[k].on_close) {
			lv[k].on_close = over;
			if (same)
				redraw_item(&lv[k], lv[k].hover);
		}
		set_hover(k, i >= 0 ? i : keep);
		for (int p = k; p > 0; p--)   /* the path to here stays lit */
			set_hover(p - 1, lv[p].parent);
		if (i >= 0 && i != open_child && (lv[k].items[i].sub || open_child >= 0)) {
			/* another item: its submenu opens (or the open one closes) once the pointer rests */
			if (pending.at < 0 || pending.level != k || pending.item != i) {
				pending.at = now_ms() + OPEN_DELAY;
				pending.level = k;
				pending.item = i;
			}
		} else if (pending.at >= 0 && i >= 0) {
			pending.at = -1;   /* back on the open path: nothing changes */
		}
		return 1;
	}
	case ButtonPress:
		if (level_at(e->xbutton.x_root, e->xbutton.y_root) < 0)
			menu_close();   /* outside: close (and the click on Start doesn't reopen it) */
		return 1;
	case ButtonRelease: {
		int x = e->xbutton.x_root, y = e->xbutton.y_root;
		int k = level_at(x, y);
		if (k >= 0) {
			int i = item_at(&lv[k], x - lv[k].x, y - lv[k].y);
			if (i >= 0 && e->xbutton.button == Button3) {
				if (!context || !lv[k].items[i].data)
					return 1;   /* (nothing to offer for folders and the like: a right-click does nothing) */
				/* a right-click on an item: its owner's context menu (Windows opened it on top; this one
				 * replaces the Start menu) */
				MenuItem it = lv[k].items[i];
				void (*f)(const MenuItem *, int, int) = context;
				menu_close();
				f(&it, x, y);
			} else if (i >= 0 && lv[k].items[i].close &&
			           (on_close_at(&lv[k], i, x - lv[k].x) || e->xbutton.button == Button2))
				close_item(k, i);   /* (its X, or a middle-click as on a browser's tab) */
			else if (i >= 0)
				choose(k, i);
		}
		return 1;
	}
	case KeyPress: {
		KeySym sym = XLookupKeysym(&e->xkey, 0);
		Level *l = &lv[nlv - 1];
		if (search && start_items && lv[0].items && !(e->xkey.state & (ControlMask | Mod1Mask | Mod4Mask))) {
			/* typing with the Start menu open: a search (as Windows has had since Vista) */
			char text[16];
			KeySym ks;
			int len = XLookupString(&e->xkey, text, sizeof text - 1, &ks, NULL);
			size_t ql = strlen(query);
			if (ks == XK_BackSpace && ql) {
				do
					ql--;
				while (ql && (query[ql] & 0xc0) == 0x80);
				query[ql] = 0;
				search_now();
				return 1;
			}
			if (ks == XK_Escape && ql) {   /* (the search cleared: the menu as it was) */
				query[0] = 0;
				search_now();
				return 1;
			}
			if (len == 1 && (unsigned char)text[0] >= 0x20 && text[0] != 0x7f && ql + 3 < sizeof query) {
				unsigned char c = (unsigned char)text[0];   /* (Latin-1, as XLookupString gives it: to UTF-8) */
				if (c < 0x80)
					query[ql++] = (char)c;
				else
					query[ql++] = (char)(0xc0 | c >> 6), query[ql++] = (char)(0x80 | (c & 0x3f));
				query[ql] = 0;
				search_now();
				return 1;
			}
		}
		if (sym == XK_Super_L || sym == XK_Super_R)
			menu_close();
		else if (sym == XK_Escape || sym == XK_Left) {   /* one level back; Escape on the last closes it */
			if (nlv > 1)
				close_from(nlv - 1);
			else if (sym == XK_Escape)
				menu_close();
		} else if (sym == XK_Delete && l->hover >= 0)
			close_item(nlv - 1, l->hover);
		else if (sym == XK_Down)
			move_hover(1);
		else if (sym == XK_Up)
			move_hover(-1);
		else if ((sym == XK_Right || sym == XK_Return || sym == XK_KP_Enter) && l->hover >= 0) {
			int k = nlv - 1, i = l->hover;
			if (sym == XK_Right && !l->items[i].sub)
				return 1;
			choose(k, i);
			if (menu_is_open() && nlv > k + 1)   /* into the submenu just opened */
				move_hover(1);
		}
		return 1;
	}
	}
	return 0;
}
