/* The taskbar: Start, Quick Launch (pinned programs), a button per window, and the notification area
 * with the tray icons and the clock. */
#include "taskbar_internal.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define TIP_DELAY 500            /* ms over a button before its tooltip shows */

Window tb_bar;
Surface tb_buf;
int tb_start_down;           /* Start menu open (the button stays pressed) */
int tb_hidden;            /* auto_hide: collapsed to 2px edge strip */
long tb_hide_due = -1;       /* ms when auto-hide collapses after pointer leave */
char tb_shown_clock[40];
int tb_clock_x0 = -1, tb_clock_x1 = -1, tb_clock_y0, tb_area_right;   /* (where the clock is on the bar: a click there opens its calendar) */
int tb_pager_x0 = -1, tb_pager_x1 = -1, tb_pager_y0 = -1, tb_pager_y1 = -1;   /* virtual desktop buttons */
SubBar tb_sub_bars[8];
int tb_nsub_bars;

struct TaskButton tb_tasks[256];   /* cut: the title didn't fit */
int tb_ntasks;
Client *tb_pressed_task;     /* held down, not yet released */

char *tb_pinned[MAX_PINNED]; /* desktop file ids, in order */
int tb_npinned, tb_ql_x;        /* ql_x: where the first Quick Launch button starts */
int tb_ql_hover = -1, tb_ql_pressed = -1;

/* show desktop: the windows it minimized, to bring back on the next click */
Client *tb_hidden_by_desk[256];
int tb_nhidden, tb_desk_pressed, tb_desk_hover;

/* the tooltip: a pale yellow box above the pointer, as in Windows */
Window tb_tip;
static Surface tip_buf;
static char tip_text[512];       /* (its lines, if there are several) */
static int tip_x;
static long tip_due = -1;        /* when the pending tooltip shows (ms), -1: none */
static const void *tip_owner;    /* what it's for: a change of button restarts it */

/* the Start button: 54 pixels as in Windows, wider when its (translated) caption needs it */
int tb_start_width(void)
{
	static int w;
	if (!w) {
		w = 25 + font_width(font_bold, _("Start"), -1) + 7;
		if (w < 54)
			w = 54;
	}
	return w;
}

Window taskbar_window(void)
{
	return tb_bar;
}

int taskbar_is_window(Window w)
{
	if (!w)
		return 0;
	if (w == tb_bar)
		return 1;
	for (int i = 0; i < tb_nsub_bars; i++)
		if (tb_sub_bars[i].w == w)
			return 1;
	return 0;
}

int tb_is_vertical(void)
{
	return settings.tb_edge == EDGE_LEFT || settings.tb_edge == EDGE_RIGHT;
}

void tb_bar_rect(int *x, int *y, int *w, int *h)
{
	int hid = settings.auto_hide && tb_hidden;
	int t = hid ? 2 : TASKBAR_H;
	int s = hid ? 2 : TASKBAR_SIDE_W;
	const MonRect *m = taskbar_mon();
	*x = m->x, *y = m->y, *w = m->w, *h = m->h;
	switch (settings.tb_edge) {
	case EDGE_TOP:    *h = t; break;
	case EDGE_LEFT:   *w = s; break;
	case EDGE_RIGHT:  *x += m->w - s; *w = s; break;
	default:          *y += m->h - t; *h = t; break;
	}
}

/* where what opens from the bar does, on its inner side: under it when it's along the top, else down to its top */
int tb_popup_y(void)
{
	const MonRect *m = taskbar_mon();
	return settings.tb_edge == EDGE_TOP ? m->y + TASKBAR_H : m->y + m->h - TASKBAR_H;
}

void tb_bar_place(void)
{
	if (!tb_bar)
		return;
	int x, y, w, h;
	tb_bar_rect(&x, &y, &w, &h);
	XMoveResizeWindow(dpy, tb_bar, x, y, (unsigned)w, (unsigned)h);
	if (settings.always_on_top || (settings.auto_hide && !tb_hidden))
		XRaiseWindow(dpy, tb_bar);
}

static void sub_bars_destroy(void)
{
	for (int i = 0; i < tb_nsub_bars; i++) {
		if (tb_sub_bars[i].w)
			XDestroyWindow(dpy, tb_sub_bars[i].w);
		surface_free(&tb_sub_bars[i].buf);
	}
	tb_nsub_bars = 0;
}

static void sub_bars_rebuild(void)
{
	sub_bars_destroy();
	if (!settings.multi_monitor || monitor_count() <= 1)
		return;
	int nm = monitor_count();
	for (int m = 0; m < nm && tb_nsub_bars < 8; m++) {
		if (m == taskbar_mon_index())
			continue;
		int mx, my, mw, mh;
		monitor_rect(m, &mx, &my, &mw, &mh);
		SubBar *sb = &tb_sub_bars[tb_nsub_bars++];
		memset(sb, 0, sizeof *sb);
		sb->mon = m;
		sb->x = mx;
		sb->bw = mw;
		sb->bh = TASKBAR_H;
		sb->y = settings.tb_edge == EDGE_TOP ? my : my + mh - TASKBAR_H;
		XSetWindowAttributes a = {0};
		a.override_redirect = True;
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask;
		sb->w = XCreateWindow(dpy, root, sb->x, sb->y, (unsigned)sb->bw, (unsigned)sb->bh, 0, CopyFromParent,
		                      InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
		XMapRaised(dpy, sb->w);
	}
}

void taskbar_enter(Window w)
{
	if (w != tb_bar)
		return;
	tb_hide_due = -1;
	if (settings.auto_hide && tb_hidden) {
		tb_hidden = 0;
		tb_bar_place();
		taskbar_draw();
	}
}

void taskbar_apply_settings(void)
{
	static int hid;
	if (!settings.auto_hide) {
		tb_hidden = 0;
		tb_hide_due = -1;
	} else if (!hid && !tb_hidden)   /* (just set to hide: it does, till the pointer comes) */
		tb_hide_due = now_ms() + HIDE_DELAY;
	hid = settings.auto_hide;
	tb_bar_place();
	sub_bars_rebuild();
	taskbar_draw();
}

void tb_open_run(const MenuItem *it)
{
	(void)it;
	run_open();
}

void tb_start_closed(void)
{
	tb_start_down = 0;
	clients_restack();   /* (opened over a full-screen game: the game comes back over the taskbar) */
	taskbar_draw();
}

/* ---- the tooltip ---- */

void tb_tip_hide(void)
{
	tip_due = -1;
	tip_owner = NULL;
	if (tb_tip) {
		XDestroyWindow(dpy, tb_tip);
		tb_tip = None;
	}
}

/* over a button with something to say: show it after the delay (now, if one is already showing) */
void tb_tip_want(const void *owner, const char *text, int x)
{
	if (owner == tip_owner)
		return;
	int showing = tb_tip != None;
	tb_tip_hide();
	if (!owner)
		return;
	tip_owner = owner;
	snprintf(tip_text, sizeof tip_text, "%s", text);
	tip_x = x;
	tip_due = showing ? 0 : now_ms() + TIP_DELAY;
}

/* the clock's: the date, as Windows had it, and the other places' time */
static const char clock_tip[] = "clock";   /* (its address is the tooltip's owner) */

static void clock_tip_text(char *out, size_t n, int fresh)
{
	time_t now = clock_now();
	struct tm tm;
	OtherClock o[2];
	localtime_r(&now, &tm);
	if (!strftime(out, n, _("%A, %x"), &tm))
		*out = 0;
	int k = clocks_elsewhere(now, fresh, o);
	for (int i = 0; i < k; i++) {
		size_t l = strlen(out);
		setf(out + l, n - l, *o[i].day ? "\n%s: %s (%s)" : "\n%s: %s", o[i].name, o[i].time, o[i].day);
	}
}

void tb_clock_tip_want(int x)
{
	if (tip_owner == clock_tip)
		return;
	char t[sizeof tip_text];
	clock_tip_text(t, sizeof t, 1);
	tb_tip_want(clock_tip, t, x);
}

static void tip_show(void)
{
	tip_due = -1;
	int w = 0, lines = 0, lh = font_height(font), len;
	for (const char *p = tip_text; p; p = p[len] ? p + len + 1 : NULL, lines++) {
		len = (int)strcspn(p, "\n");
		w = imax(w, font_width(font, p, len));
	}
	int h = lines * lh + 6;   /* (logical: the text size's) */
	w += 8;
	int pw = wm_px(w), ph = wm_px(h), x = tip_x;   /* (where it goes: the screen's) */
	if (wm_rtl)   /* (right to left: its right edge at the pointer) */
		x -= pw;
	const MonRect *m = taskbar_mon();
	int y = settings.tb_edge == EDGE_TOP ? tb_popup_y() + 2 : tb_popup_y() - ph - 2;
	if (x + pw > m->x + m->w)
		x = m->x + m->w - pw;
	if (x < m->x)
		x = m->x;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	tb_tip = XCreateWindow(dpy, root, x, y, (unsigned)pw, (unsigned)ph, 0, CopyFromParent, InputOutput, CopyFromParent,
	                       CWOverrideRedirect | CWSaveUnder, &a);
	XMapRaised(dpy, tb_tip);
	draw_at(0, 0, wm_pct);
	surface_ensure(&tip_buf, w, h);
	tip_buf.mirror = wm_rtl;
	fill(tip_buf.pm, 0, 0, w, h, C_INFO);
	fill(tip_buf.pm, 0, 0, w, 1, C_TEXT);
	fill(tip_buf.pm, 0, h - 1, w, 1, C_TEXT);
	fill(tip_buf.pm, 0, 0, 1, h, C_TEXT);
	fill(tip_buf.pm, w - 1, 0, 1, h, C_TEXT);
	int ty = 3 + font_ascent(font);
	for (const char *p = tip_text; p; p = p[len] ? p + len + 1 : NULL, ty += lh) {
		len = (int)strcspn(p, "\n");
		font_draw(font, &tip_buf, 4, ty, C_TEXT, p, len);
	}
	draw_at_end();
	wm_present(&tip_buf, tb_tip, pw, ph);
}

/* ---- drawing ---- */

/* (right under a full-screen window that's always on top itself, a game's behind its own small window) */
static void bar_on_top(Window bar, int m)
{
	Window over = client_over_taskbar(m);
	XWindowChanges wc = {.sibling = over, .stack_mode = over ? Below : Above};
	XConfigureWindow(dpy, bar, CWStackMode | (over ? CWSibling : 0), &wc);
}

void taskbar_on_top(void)
{
	if (settings.always_on_top) {
		bar_on_top(tb_bar, taskbar_mon_index());
		for (int i = 0; i < tb_nsub_bars; i++)
			if (tb_sub_bars[i].w)
				bar_on_top(tb_sub_bars[i].w, tb_sub_bars[i].mon);
	}
}

void taskbar_resize(void)
{
	tb_tip_hide();
	tb_bar_place();
	sub_bars_rebuild();
	taskbar_on_top();
	taskbar_draw();
}

void taskbar_init(void)
{
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.background_pixel = pixel(C_FACE);
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask;
	int x, y, w, h;
	tb_bar_rect(&x, &y, &w, &h);
	tb_bar = XCreateWindow(dpy, root, x, y, (unsigned)w, (unsigned)h, 0, CopyFromParent, InputOutput,
	                       CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
	XMapRaised(dpy, tb_bar);
	if (settings.auto_hide)
		tb_hide_due = now_ms() + HIDE_DELAY;
	sub_bars_rebuild();
	menu_set_context(tb_menu_context);
	menu_set_search(tb_start_search);
	int n;
	apps_programs(&n);   /* (the apps, for the pinned ones' names and icons) */
	tb_ql_load();
}

int taskbar_tick(void)
{
	char clk[40];
	time_t t = clock_now();   /* (before its text is made: a second that turns between them is seen to at once) */
	tb_clock_text(clk, sizeof clk);
	if (strcmp(clk, tb_shown_clock) != 0) {
		tb_clock_changed(clk);
		if (tb_tip && tip_owner == clock_tip) {   /* (its tooltip's up: that too) */
			char now[sizeof tip_text];
			clock_tip_text(now, sizeof now, 0);
			if (strcmp(now, tip_text) != 0) {
				snprintf(tip_text, sizeof tip_text, "%s", now);
				XDestroyWindow(dpy, tb_tip);
				tip_show();
			}
		}
	}
	int next = settings.show_clock && settings.clock_seconds && !(settings.auto_hide && tb_hidden) ? clock_until(t + 1)
	                                                                                              : clock_until(t - t % 60 + 60);
	if (tb_hide_due >= 0) {
		long left = tb_hide_due - now_ms();
		if (left <= 0) {
			tb_hide_due = -1;
			if (menu_is_open() || calendar_is_open())   /* (once it's closed, then) */
				tb_hide_due = now_ms() + HIDE_DELAY, next = next < HIDE_DELAY ? next : HIDE_DELAY;
			else if (settings.auto_hide) {
				tb_hidden = 1;
				tb_bar_place();
				taskbar_draw();
			}
		} else if (left < next)
			next = (int)left;
	}
	if (tip_due >= 0) {
		long left = tip_due - now_ms();
		if (left <= 0)
			tip_show();
		else if (left < next)
			next = (int)left;
	}
	return next;
}
