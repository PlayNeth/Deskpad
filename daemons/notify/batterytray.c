/* The battery's tray icon (Windows' power meter by the clock): how full the computer's batteries are, a bolt
 * while they charge; its tooltip says how much is left, and a click opens Power Options. Shown while the
 * computer has a battery, unless Power Options > Advanced turns it off (deskpad.conf [power] battery_icon). */
#define _GNU_SOURCE
#include "notify.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "ui.h"

#include <X11/Xutil.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define ICON 16

static Display *dpy;
static Window root, win, tip;
static Atom a_tray_sel, a_opcode, a_manager, a_xembed_info, a_me;
static Surface buf;
static int present, percent, charging, full, enabled = -1;

static void tip_hide(void);

static int wanted(void)
{
	if (enabled < 0) {
		char path[1024];
		config_path(path, sizeof path, "deskpad.conf");
		Config *c = config_load(path);
		enabled = config_bool(c, "power", "battery_icon", 1);
		config_free(c);
	}
	return enabled && present;
}

static void draw(void)
{
	if (!win)
		return;
	surface_ensure(&buf, ICON, ICON);
	Pixmap d = buf.pm;
	GC gc = draw_gc();
	fill(d, 0, 0, ICON, ICON, C_FACE);
	/* an upright battery: its body, the cap on top, filled from the bottom (red when low) */
	const RGB green = {0, 160, 0}, red = {210, 0, 0}, yellow = {255, 220, 0};
	int bx = 4, by = 3, bw = 8, bh = 12;
	fill(d, bx + 2, by - 2, bw - 4, 2, C_DKSHADOW);
	fill(d, bx + 1, by + 1, bw - 2, bh - 2, C_WINDOW);
	int level = (bh - 2) * (percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100;
	if (percent > 0 && level < 1)
		level = 1;
	fill(d, bx + 1, by + bh - 1 - level, bw - 2, level, percent <= 10 && !charging ? red : green);
	XSetForeground(dpy, gc, pixel(C_DKSHADOW));
	drect(d, gc, bx, by, bw - 1, bh - 1);
	if (charging) {   /* (a bolt across it) */
		XPoint bolt[] = {{10, 2}, {5, 9}, {8, 9}, {6, 15}, {12, 7}, {9, 7}, {12, 2}, {10, 2}};
		XSetForeground(dpy, gc, pixel(yellow));
		dpoly(d, gc, bolt, 7, 1);
		XSetForeground(dpy, gc, pixel(C_TEXT));
		dpoly(d, gc, bolt, 8, 0);
	}
	dcopy(d, win, gc, 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, 0);
}

static void dock(void)
{
	Window tray = XGetSelectionOwner(dpy, a_tray_sel);
	if (!tray || !win)
		return;
	XClientMessageEvent e = {.type = ClientMessage, .window = tray, .message_type = a_opcode, .format = 32};
	e.data.l[0] = CurrentTime;
	e.data.l[1] = 0;   /* SYSTEM_TRAY_REQUEST_DOCK */
	e.data.l[2] = (long)win;
	XSendEvent(dpy, tray, False, NoEventMask, (XEvent *)&e);
	XFlush(dpy);
}

static void update(void)
{
	if (wanted() && !win) {
		XSetWindowAttributes a = {0};
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | EnterWindowMask | LeaveWindowMask | StructureNotifyMask;
		win = XCreateWindow(dpy, root, 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, CopyFromParent, InputOutput, CopyFromParent,
		                    CWBackPixel | CWEventMask, &a);
		long info[2] = {0, 1};   /* (XEmbed version 0, mapped) */
		XChangeProperty(dpy, win, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
		XClassHint ch = {"deskpad-battery", "Deskpad"};   /* (the taskbar keeps its place by the clock by this) */
		XSetClassHint(dpy, win, &ch);
		XStoreName(dpy, win, _("Power Meter"));
		dock();
	} else if (!wanted() && win) {
		tip_hide();
		XDestroyWindow(dpy, win);
		win = None;
		surface_free(&buf);
	}
	draw();
}

void battery_tray_set(int has, int pct, int is_charging, int is_full)
{
	if (!dpy) {
		dpy = ui_display();
		root = DefaultRootWindow(dpy);
		char name[40];
		snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
		a_tray_sel = XInternAtom(dpy, name, False);
		a_opcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
		a_manager = XInternAtom(dpy, "MANAGER", False);
		a_xembed_info = XInternAtom(dpy, "_XEMBED_INFO", False);
		a_me = XInternAtom(dpy, "_DESKPAD_NOTIFY", False);
		XWindowAttributes ra;   /* (a tray coming along announces itself on the root; added to what's asked there) */
		XGetWindowAttributes(dpy, root, &ra);
		XSelectInput(dpy, root, ra.your_event_mask | StructureNotifyMask);
	}
	if (has == present && pct == percent && is_charging == charging && is_full == full)
		return;
	present = has, percent = pct, charging = is_charging, full = is_full;
	update();
}

/* ---------- the tooltip ---------- */

static void tip_timeout(void *arg)
{
	(void)arg;
	tip_hide();
}

static void tip_hide(void)
{
	ui_timer_cancel(tip_timeout, NULL);
	if (tip)
		XDestroyWindow(dpy, tip);
	tip = None;
}

static void tip_show(void *arg)
{
	(void)arg;
	tip_hide();
	if (!win)
		return;
	char t[96];
	if (full)
		snprintf(t, sizeof t, _("Fully charged (%d%%)"), percent);
	else if (charging)
		snprintf(t, sizeof t, _("Charging (%d%%)"), percent);
	else
		snprintf(t, sizeof t, _("%d%% remaining"), percent);
	BFont *f = ui_font(0);
	int W = font_width(f, t, -1) + 8, H = font_height(f) + 6, rx, ry, sw, sh;
	Window child;
	XTranslateCoordinates(dpy, win, root, 0, 0, &rx, &ry, &child);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical) */
	ui_screen_size(&sw, &sh);
	int x = rx + dlx(ICON) / 2 - W / 2, y = ry - H - 4;
	x = x + W > sw ? sw - W : x < 0 ? 0 : x;
	const RGB bg = {255, 255, 225};
	XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel(bg)};
	int ty = y < 0 ? ry + dlx(ICON) + 4 : y;
	if (ty + H > sh)
		ty = sh - H;
	if (ty < 0)
		ty = 0;
	tip = XCreateWindow(dpy, root, dpx(x), dpx(ty), (unsigned)dpx(W), (unsigned)dpx(H), 1, CopyFromParent,
	                    InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &a);
	XMapRaised(dpy, tip);
	Surface s = {0};
	surface_ensure(&s, W, H);
	fill(s.pm, 0, 0, W, H, bg);
	font_draw(f, &s, 4, 3 + font_ascent(f), C_TEXT, t, -1);
	dcopy(s.pm, tip, draw_gc(), 0, 0, W, H, 0, 0);
	surface_free(&s);
	ui_timer(6000, tip_timeout, NULL);
}

static void open_power_options(void)
{
	pid_t p = fork();
	if (p == 0) {   /* (on its own: not this program's child for long) */
		setsid();
		if (fork() == 0) {
			execlp("deskpad-control", "deskpad-control", "power", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

int battery_tray_event(XEvent *e)
{
	if (!dpy)
		return 0;
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		dock();   /* (a tray came along: the taskbar started, or started again) */
		return 0;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_me) {
		enabled = -1;   /* (Power Options changed: whether to show it) */
		update();
		return 1;
	}
	if (!win || e->xany.window != win)
		return 0;
	switch (e->type) {
	case Expose:
		if (!e->xexpose.count)
			draw();
		break;
	case ReparentNotify:
		if (e->xreparent.parent == root)
			XUnmapWindow(dpy, win);
		break;
	case EnterNotify:
		ui_timer_cancel(tip_show, NULL);
		ui_timer(500, tip_show, NULL);
		break;
	case LeaveNotify:
		ui_timer_cancel(tip_show, NULL);
		tip_hide();
		break;
	case ButtonPress:
		tip_hide();
		if (e->xbutton.button == 1 || e->xbutton.button == 3)
			open_power_options();
		break;
	}
	return 1;
}
