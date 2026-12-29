/* Icons in the taskbar's tray (trayicon.h). */
#include "trayicon.h"
#include "font.h"
#include "monitors.h"

#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>

#define ICON TRAYICON

static Atom a_tray_sel, a_manager, a_xembed_info;

static void init(void)
{
	Display *dpy = ui_display();
	Window root = DefaultRootWindow(dpy);
	if (a_tray_sel)
		return;
	char name[40];
	snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
	a_tray_sel = XInternAtom(dpy, name, False);
	a_manager = XInternAtom(dpy, "MANAGER", False);
	a_xembed_info = XInternAtom(dpy, "_XEMBED_INFO", False);
	XWindowAttributes ra;   /* (a tray coming along announces itself on the root; added to what's asked there) */
	XGetWindowAttributes(dpy, root, &ra);
	XSelectInput(dpy, root, ra.your_event_mask | StructureNotifyMask);
}

static void draw(TrayIcon *t)
{
	if (!t->win)
		return;
	surface_ensure(&t->buf, ICON, ICON);
	fill(t->buf.pm, 0, 0, ICON, ICON, C_FACE);
	t->draw(&t->buf);
	dcopy(t->buf.pm, t->win, draw_gc(), 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, 0);
}

/* ---------- the tooltip ---------- */

static void tip_timeout(void *arg);

static void tip_hide(TrayIcon *t)
{
	ui_timer_cancel(tip_timeout, t);
	if (t->tip_win)
		XDestroyWindow(ui_display(), t->tip_win);
	t->tip_win = None;
}

static void tip_due(void *arg) { trayicon_say(arg, NULL, 6000); }

void trayicon_hush(TrayIcon *t)
{
	ui_timer_cancel(tip_due, t);
	tip_hide(t);
}

static void tip_done(TrayIcon *t)
{
	tip_hide(t);
	if (t->tip_over)
		t->tip_over();
}

static void tip_timeout(void *arg) { tip_done(arg); }

void trayicon_place(const TrayIcon *t, int w, int h, int gap, int *x, int *y)
{
	Display *dpy = ui_display();
	int rx = 0, ry = 0;
	Window child;
	XTranslateCoordinates(dpy, t->win, DefaultRootWindow(dpy), 0, 0, &rx, &ry, &child);
	MonRect m = mon_at(dpy, rx, ry);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical, from here on) */
	int left = dlx(m.x), top = dlx(m.y), right = dlx(m.x + m.w), bottom = dlx(m.y + m.h);
	*x = rx + ICON / 2 - w / 2, *y = ry - h - gap;
	if (*x + w > right)
		*x = right - w;
	if (*x < left)
		*x = left;
	if (*y < top)
		*y = ry + ICON + gap;
	if (*y + h > bottom)
		*y = bottom - h;
	if (*y < top)
		*y = top;
}

/* its size, w and h: 1 when there's something to say */
static int tip_size(const char *t, int *w, int *h)
{
	BFont *f = ui_font(0);
	int tw = 0, lines = 0;
	for (const char *l = t; l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL, lines++) {
		int lw = font_width(f, l, (int)strcspn(l, "\n"));
		tw = lw > tw ? lw : tw;
	}
	*w = tw + 8, *h = lines * font_height(f) + 6;
	return *t != 0;
}

static Window tip_window(const char *t, int x, int y, int W, int H)
{
	Display *dpy = ui_display();
	BFont *f = ui_font(0);
	XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel(C_INFO), .border_pixel = pixel(C_TEXT)};
	Window win = XCreateWindow(dpy, DefaultRootWindow(dpy), dpx(x), dpx(y), (unsigned)dpx(W), (unsigned)dpx(H), 1, CopyFromParent,
	                           InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel | CWBorderPixel, &a);
	XMapRaised(dpy, win);
	Surface s = {0};
	surface_ensure(&s, W, H);
	fill(s.pm, 0, 0, W, H, C_INFO);
	int k = 0;
	for (const char *l = t; l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL, k++)
		font_draw(f, &s, 4, 3 + k * font_height(f) + font_ascent(f), C_TEXT, l, (int)strcspn(l, "\n"));
	dcopy(s.pm, win, draw_gc(), 0, 0, W, H, 0, 0);
	surface_free(&s);
	return win;
}

Window trayicon_tip_at(const char *text, int x, int y)
{
	int w, h;
	if (!tip_size(text, &w, &h))
		return None;
	MonRect m = mon_at(ui_display(), dpx(x), dpx(y));
	int right = dlx(m.x + m.w) - 2, left = dlx(m.x);
	x = x + w > right ? right - w : x;
	return tip_window(text, x < left ? left : x, y, w, h);
}

void trayicon_say(TrayIcon *ti, const char *text, int ms)
{
	char t[256] = "";
	if (!ti->win)
		return;
	if (text)
		snprintf(t, sizeof t, "%s", text);
	else if (ti->tip)
		ti->tip(t, sizeof t);
	int w, h, x, y;
	if (!tip_size(t, &w, &h))
		return;
	trayicon_hush(ti);
	trayicon_place(ti, w, h, 4, &x, &y);
	ti->tip_win = tip_window(t, x, y, w, h);
	ui_timer(ms, tip_timeout, ti);
}

/* ---------- there, or not ---------- */

void trayicon_show(TrayIcon *t, int on)
{
	Display *dpy = ui_display();
	init();
	t->on = on;
	if (on && !t->win) {
		XSetWindowAttributes a = {0};
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | EnterWindowMask | LeaveWindowMask | StructureNotifyMask;
		t->win = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, CopyFromParent,
		                       InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &a);
		long info[2] = {0, 1};   /* (XEmbed version 0, mapped) */
		XChangeProperty(dpy, t->win, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
		XClassHint ch = {(char *)t->name, "Deskpad"};   /* (the taskbar keeps its place by the clock by this) */
		XSetClassHint(dpy, t->win, &ch);
		XStoreName(dpy, t->win, t->title);
		ui_tray_dock(t->win);
	} else if (!on && t->win) {
		trayicon_hush(t);
		XDestroyWindow(dpy, t->win);
		t->win = None;
		surface_free(&t->buf);
	}
	draw(t);
}

int trayicon_event(TrayIcon *t, XEvent *e)
{
	if (!t->on)
		return 0;
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		if (t->win)
			ui_tray_dock(t->win);   /* (a tray came along: the taskbar started, or started again) */
		else
			trayicon_show(t, 1);
		return 0;   /* (the others in this program dock too) */
	}
	if (!t->win || e->xany.window != t->win)
		return 0;
	switch (e->type) {
	case Expose:
		if (!e->xexpose.count)
			draw(t);
		break;
	case ReparentNotify:   /* (the tray went away: hidden until another) */
		if (e->xreparent.parent == DefaultRootWindow(ui_display()))
			XUnmapWindow(ui_display(), t->win);
		break;
	case DestroyNotify:   /* (a tray that took its icons with it: made again for the next) */
		trayicon_hush(t);
		t->win = None;
		surface_free(&t->buf);
		break;
	case EnterNotify:
		ui_timer_cancel(tip_due, t);
		if (t->tip)
			ui_timer(500, tip_due, t);
		break;
	case LeaveNotify:
		ui_timer_cancel(tip_due, t);
		if (!t->keep_tip)
			tip_done(t);
		break;
	case ButtonPress:
		trayicon_hush(t);
		t->press(&e->xbutton);   /* (it may be gone after this) */
		break;
	}
	return 1;
}
