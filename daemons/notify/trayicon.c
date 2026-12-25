/* An icon of deskpad-notify's in the taskbar's tray: put there and taken away, its tooltip, and its events
 * (what's drawn, said and done is whoever's it is: the battery's, Keep Awake's). */
#define _GNU_SOURCE
#include "notify.h"
#include "font.h"
#include "ui.h"

#include <X11/Xutil.h>
#include <stdio.h>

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

void trayicon_draw(TrayIcon *t)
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

static void tip_timeout(void *arg) { tip_hide(arg); }

static void tip_show(void *arg)
{
	TrayIcon *ti = arg;
	Display *dpy = ui_display();
	Window root = DefaultRootWindow(dpy), child;
	tip_hide(ti);
	if (!ti->win)
		return;
	char t[256];
	ti->tip(t, sizeof t);
	BFont *f = ui_font(0);
	int W = font_width(f, t, -1) + 8, H = font_height(f) + 6, rx, ry, sw, sh;
	XTranslateCoordinates(dpy, ti->win, root, 0, 0, &rx, &ry, &child);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical) */
	ui_screen_size(&sw, &sh);
	int x = rx + ICON / 2 - W / 2, y = ry - H - 4;
	x = x + W > sw ? sw - W : x;
	x = x < 0 ? 0 : x;
	const RGB bg = {255, 255, 225};
	XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel(bg)};
	int ty = y < 0 ? ry + ICON + 4 : y;
	if (ty + H > sh)
		ty = sh - H;
	if (ty < 0)
		ty = 0;
	ti->tip_win = XCreateWindow(dpy, root, dpx(x), dpx(ty), (unsigned)dpx(W), (unsigned)dpx(H), 1, CopyFromParent,
	                            InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &a);
	XMapRaised(dpy, ti->tip_win);
	Surface s = {0};
	surface_ensure(&s, W, H);
	fill(s.pm, 0, 0, W, H, bg);
	font_draw(f, &s, 4, 3 + font_ascent(f), C_TEXT, t, -1);
	dcopy(s.pm, ti->tip_win, draw_gc(), 0, 0, W, H, 0, 0);
	surface_free(&s);
	ui_timer(6000, tip_timeout, ti);
}

/* ---------- there, or not ---------- */

void trayicon_show(TrayIcon *t, int on)
{
	Display *dpy = ui_display();
	init();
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
		ui_timer_cancel(tip_show, t);
		tip_hide(t);
		XDestroyWindow(dpy, t->win);
		t->win = None;
		surface_free(&t->buf);
	}
	trayicon_draw(t);
}

int trayicon_event(TrayIcon *t, XEvent *e)
{
	if (!t->win)
		return 0;
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		ui_tray_dock(t->win);   /* (a tray came along: the taskbar started, or started again) */
		return 0;   /* (the others in this program dock too) */
	}
	if (e->xany.window != t->win)
		return 0;
	switch (e->type) {
	case Expose:
		if (!e->xexpose.count)
			trayicon_draw(t);
		break;
	case ReparentNotify:   /* (the tray went away: hidden until another) */
		if (e->xreparent.parent == DefaultRootWindow(ui_display()))
			XUnmapWindow(ui_display(), t->win);
		break;
	case EnterNotify:
		ui_timer_cancel(tip_show, t);
		ui_timer(500, tip_show, t);
		break;
	case LeaveNotify:
		ui_timer_cancel(tip_show, t);
		tip_hide(t);
		break;
	case ButtonPress:
		ui_timer_cancel(tip_show, t);
		tip_hide(t);
		t->press(&e->xbutton);   /* (it may be gone after this) */
		break;
	}
	return 1;
}
