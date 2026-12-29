/* The toolkit's drop-down list: a combo box's, while it's open. */
#include "monitors.h"
#include "ui_internal.h"

#include <string.h>

struct UiDrop ui_drop;

void ui_drop_draw(void)
{
	if (!ui_drop.win)
		return;
	Widget *wd = ui_drop.owner;
	surface_ensure(&ui_drop.buf, ui_drop.w, ui_drop.h);
	ui_drop.buf.mirror = ui_rtl;
	Pixmap pm = ui_drop.buf.pm;
	fill(pm, 0, 0, ui_drop.w, ui_drop.h, C_WINDOW);
	int bar = wd->nitems > ui_drop.rows, iw = ui_drop.w - 2 - (bar ? SCROLL_W : 0);
	draw_clip(&ui_drop.buf, 1, 1, iw, ui_drop.h - 2);   /* (a row half scrolled off shows the half that's left) */
	for (int i = ui_drop.scroll / ROW_H; i < wd->nitems && i * ROW_H - ui_drop.scroll < ui_drop.h - 2; i++) {
		int y = 1 + i * ROW_H - ui_drop.scroll, hot = i == ui_drop.hover;
		if (hot)
			fill(pm, 1, y, iw, ROW_H, C_SELECT);
		font_draw_fit(ui_plain, &ui_drop.buf, 3, y + (ROW_H - font_height(ui_plain)) / 2 + font_ascent(ui_plain), iw - 4,
		              hot ? C_SELTEXT : C_TEXT, wd->items[i]);
	}
	draw_unclip(&ui_drop.buf);
	if (bar)
		ui_scrollbar(pm, ui_drop.w - 1 - SCROLL_W, 1, ui_drop.h - 2, ui_drop.scroll, ui_drop.rows * ROW_H,
		                  wd->nitems * ROW_H);
	/* a thin dark border, as Windows drew round list drop-downs */
	fill(pm, 0, 0, ui_drop.w, 1, C_TEXT);
	fill(pm, 0, ui_drop.h - 1, ui_drop.w, 1, C_TEXT);
	fill(pm, 0, 0, 1, ui_drop.h, C_TEXT);
	fill(pm, ui_drop.w - 1, 0, 1, ui_drop.h, C_TEXT);
	if (ui_rtl) {   /* (right to left: flipped, as its combo box's window is) */
		surface_ensure(&ui_drop.phys, ui_drop.w, ui_drop.h);
		draw_flipped(&ui_drop.phys, ui_drop.buf.pic, 0, 0, dpx(ui_drop.w), dpx(ui_drop.h));
		pm = ui_drop.phys.pm;
	}
	dcopy(pm, ui_drop.win, draw_gc(), 0, 0, ui_drop.w, ui_drop.h, 0, 0);
}

static void drop_repeat(void *arg);

void ui_drop_close(void)
{
	if (!ui_drop.win)
		return;
	ui_drop.held = 0;
	ui_timer_cancel(drop_repeat, NULL);
	XUngrabPointer(ui_dpy, CurrentTime);
	ui_uncovering(1);
	XDestroyWindow(ui_dpy, ui_drop.win);
	ui_uncovering(0);
	surface_free(&ui_drop.buf);
	surface_free(&ui_drop.phys);
	UiWindow *uw = ui_drop.owner->win;
	ui_drop.win = None;
	ui_drop.owner = NULL;
	if (uw->held)
		ui_hold(uw, 1);
	ui_redraw(uw);
}

int ui_dropped(void) { return ui_drop.win != None; }

static UiWindow *holder;

void ui_hold(UiWindow *uw, int on)
{
	uw->held = on;
	holder = on ? uw : NULL;
	if (on) {
		XGrabPointer(ui_dpy, uw->xwin, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
		             GrabModeAsync, None, None, CurrentTime);
		XGrabKeyboard(ui_dpy, uw->xwin, False, GrabModeAsync, GrabModeAsync, CurrentTime);   /* (another window of the program's, with
		                                                                                        the focus, gets none of it) */
	} else {
		XUngrabPointer(ui_dpy, CurrentTime);
		XUngrabKeyboard(ui_dpy, CurrentTime);
	}
}

void ui_hold_yield(const UiWindow *to)
{
	if (!holder || holder == to)
		return;
	ui_close(holder);
}

void ui_drop_open(Widget *wd)
{
	if (!wd->nitems)
		return;
	int rx, ry;   /* (under it, its left edge; right to left, the same: its right end in the window's terms) */
	ui_root_point(wd->win, wd->win->buf.mirror ? wd->x + wd->w : wd->x, wd->y + wd->h, &rx, &ry);
	ui_drop.owner = wd;
	ui_drop.rows = wd->nitems < 12 ? wd->nitems : 12;
	ui_drop.w = wd->w;
	for (int i = 0; i < wd->nitems; i++) {   /* (names longer than the box: the list's wide enough for them) */
		int need = font_width(ui_plain, wd->items[i], -1) + 10 + (wd->nitems > ui_drop.rows ? SCROLL_W : 0);
		ui_drop.w = need > ui_drop.w ? need : ui_drop.w;
	}
	ui_drop.h = ui_drop.rows * ROW_H + 2;
	ui_drop.x = rx;
	ui_drop.y = ry;
	MonRect m = mon_at(ui_dpy, dpx(rx), dpx(ry) - 1);   /* (the combo box's monitor) */
	int sw = dlw(m.x + m.w), sh = dlw(m.y + m.h), left = dlw(m.x);
	ui_drop.w = ui_drop.w > sw - left ? sw - left : ui_drop.w;
	if (ui_rtl)   /* (from its right edge) */
		ui_drop.x -= ui_drop.w - wd->w;
	if (ui_drop.x < left)
		ui_drop.x = left;
	if (ui_drop.x + ui_drop.w > sw)   /* (past the right edge: in from it) */
		ui_drop.x = sw - ui_drop.w;
	if (ui_drop.y + ui_drop.h > sh)   /* (no room below: above it) */
		ui_drop.y = ry - wd->h - ui_drop.h;
	ui_drop.hover = wd->value;
	ui_drop.scroll = wd->value >= ui_drop.rows ? (wd->value - ui_drop.rows + 1) * ROW_H : 0;
	ui_drop.held = 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask;
	ui_drop.win = XCreateWindow(ui_dpy, RootWindow(ui_dpy, ui_scr), dpx(ui_drop.x), dpx(ui_drop.y),
	                            (unsigned)dpx(ui_drop.w), (unsigned)dpx(ui_drop.h), 0, CopyFromParent, InputOutput, CopyFromParent,
	                            CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
	XMapRaised(ui_dpy, ui_drop.win);
	XGrabPointer(ui_dpy, ui_drop.win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	ui_drop_draw();
	ui_redraw(wd->win);
}

void ui_choose_item(Widget *wd, int i)
{
	if (i < 0 || i >= wd->nitems || i == wd->value)
		return;
	wd->value = i;
	if (wd->on_change)
		wd->on_change(wd);
}

/* typing to find an item (combos, their drop-downs, lists): the first whose text starts with what's been typed
 * in the last second; the same letter again and again goes on to the next one with it, as Windows did.
 * -1 when none matches. */
static const char *item_text(const void *wd, int i) { return ((const Widget *)wd)->items[i]; }

int ui_type_ahead(Widget *wd, const char *chars, int n, Time t, int from)
{
	return ui_type_find(wd, wd->nitems, item_text, chars, n, t, from);
}

int ui_type_find(const void *who, int count, const char *(*text)(const void *who, int i), const char *chars, int n, Time t, int from)
{
	static char typed[64];
	static int len;
	static Time last;
	static const void *last_who;
	if (n <= 0 || (unsigned char)chars[0] < ' ' || !count)
		return -1;
	if (who != last_who || t - last > 1000)
		len = 0;
	last_who = who;
	last = t;
	if (len + n < (int)sizeof typed) {
		memcpy(typed + len, chars, (size_t)n);
		len += n;
	}
	int same = 1;   /* (one letter typed over and over: cycle through the items starting with it) */
	for (int i = n; i < len && same; i++)
		same = typed[i] == typed[i % n];
	int want = same ? n : len, start = same ? from + 1 : (from < 0 ? 0 : from);
	for (int k = 0; k < count; k++) {
		int i = (start + k) % count;
		if (!strncasecmp(text(who, i), typed, (size_t)want))
			return i;
	}
	return -1;
}

static void drop_clamp(void)
{
	int max = (ui_drop.owner->nitems - ui_drop.rows) * ROW_H;
	if (ui_drop.scroll > max)
		ui_drop.scroll = max;
	if (ui_drop.scroll < 0)
		ui_drop.scroll = 0;
}

/* an arrow or the track held: a step (the track's pages stop when the thumb reaches the pointer); 1 when it moved */
static int drop_step(void)
{
	int vis = ui_drop.rows * ROW_H, total = ui_drop.owner->nitems * ROW_H, before = ui_drop.scroll;
	if (ui_drop.page) {
		int pos, len;
		ui_thumb(ui_drop.h - 2 - 2 * SCROLL_W, ui_drop.scroll, vis, total, &pos, &len);
		int at = ui_drop.ptr - SCROLL_W;
		if ((ui_drop.step < 0 && at >= pos) || (ui_drop.step > 0 && at < pos + len))
			return 0;
	}
	ui_drop.scroll += ui_drop.step;
	drop_clamp();
	return ui_drop.scroll != before;
}

static void drop_repeat(void *arg)
{
	(void)arg;
	if (!ui_drop.win || ui_drop.held != 3)
		return;
	if (drop_step())
		ui_drop_draw();
	ui_timer(ui_drop.page ? 80 : 50, drop_repeat, NULL);
}

/* pointer events while the drop-down is open (it has the grab: root positions) */
void ui_drop_event(XEvent *e)
{
	int x = (e->type == MotionNotify ? e->xmotion.x_root : e->xbutton.x_root) - ui_drop.x;
	if (ui_rtl)   /* (across it from its right) */
		x = ui_drop.w - 1 - x;
	int y = (e->type == MotionNotify ? e->xmotion.y_root : e->xbutton.y_root) - ui_drop.y;
	Widget *wd = ui_drop.owner;
	int inside = x >= 0 && y >= 0 && x < ui_drop.w && y < ui_drop.h;
	int bar = wd->nitems > ui_drop.rows, in_bar = bar && x >= ui_drop.w - 1 - SCROLL_W;
	int item = y >= 1 ? (y - 1 + ui_drop.scroll) / ROW_H : -1;
	int vis = ui_drop.rows * ROW_H, total = wd->nitems * ROW_H, track = ui_drop.h - 2 - 2 * SCROLL_W, rel = y - 1;
	if (ui_drop.held) {   /* its scroll bar has the button: the thumb follows the pointer, until it's let go */
		ui_drop.ptr = rel;
		if (e->type == MotionNotify && ui_drop.held == 1) {
			int pos, len, before = ui_drop.scroll;
			ui_thumb(track, ui_drop.scroll, vis, total, &pos, &len);
			if (track - len > 0)
				ui_drop.scroll = (int)((long long)(rel - SCROLL_W - ui_drop.grab) * (total - vis) / (track - len));
			drop_clamp();
			if (ui_drop.scroll != before)
				ui_drop_draw();
		} else if (e->type == ButtonRelease && e->xbutton.button == Button1) {
			ui_drop.held = 0;
			ui_timer_cancel(drop_repeat, NULL);
		}
		return;
	}
	if (e->type == MotionNotify) {
		if (inside && !in_bar && item >= 0 && item < wd->nitems && item != ui_drop.hover) {
			ui_drop.hover = item;
			ui_drop_draw();
		}
	} else if (e->type == ButtonPress) {
		if (!inside) {
			ui_drop_close();
			return;
		}
		int b = e->xbutton.button;
		if (b == Button4 || b == Button5) {   /* the wheel: three rows */
			ui_drop.scroll += b == Button4 ? -3 * ROW_H : 3 * ROW_H;
			drop_clamp();
			ui_drop_draw();
		} else if (in_bar && b == Button1) {   /* the scroll bar, as the lists' works */
			ui_drop.ptr = rel;
			ui_drop.page = 0;
			if (rel < SCROLL_W || rel >= ui_drop.h - 2 - SCROLL_W)
				ui_drop.step = rel < SCROLL_W ? -ROW_H : ROW_H;
			else {
				int pos, len;
				ui_thumb(track, ui_drop.scroll, vis, total, &pos, &len);
				if (rel - SCROLL_W >= pos && rel - SCROLL_W < pos + len) {
					ui_drop.held = 1;
					ui_drop.grab = rel - SCROLL_W - pos;
					return;
				}
				ui_drop.page = 1;
				ui_drop.step = rel - SCROLL_W < pos ? -(vis - ROW_H) : vis - ROW_H;
			}
			ui_drop.held = 3;
			if (drop_step())
				ui_drop_draw();
			ui_timer_cancel(drop_repeat, NULL);
			ui_timer(350, drop_repeat, NULL);   /* (held: repeats after a moment) */
		}
	} else if (e->type == ButtonRelease && inside && !in_bar && e->xbutton.button == Button1 && item >= 0 &&
	           item < wd->nitems) {
		ui_drop_close();
		ui_choose_item(wd, item);
		ui_redraw(wd->win);
	}
}
