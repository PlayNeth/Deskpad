/* deskpad-connections: the network and Bluetooth, as Windows had its own tray icons and folders for them.
 *   deskpad-connections --tray       the tray icons (Deskpad starts it): the network's (a click lists the wireless
 *                                    networks, or opens Network Connections) and Bluetooth's (its devices)
 *   deskpad-connections network      Network Connections     (Control Panel)
 *   deskpad-connections wireless     Wireless Networks
 *   deskpad-connections bluetooth    Bluetooth Devices       (Control Panel)
 *   deskpad-connections bluetooth-add                        Add a Device
 *   deskpad-connections new          New Connection (a VPN, PPPoE, a hotspot...)
 *   deskpad-connections edit UUID    a connection's Properties
 * NetworkManager and BlueZ do the work, through D-Bus; either may be missing (its icon then stays out).
 * Airplane mode (every radio off: rfkill.c) in both icons' menus.
 * deskpad.conf [connections] network_icon, bluetooth_icon: which icons the tray shows. One tray at a time
 * (_DESKPAD_CONNECTIONS); told to look at the settings again by a message to it. */
#define _GNU_SOURCE
#include "conn.h"
#include "net.h"
#include "draw.h"
#include "font.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ICON 16

static Display *dpy;
static Window root;
static Atom a_tray_sel, a_opcode, a_manager, a_xembed_info, a_me;
static UiWindow *owner;
static struct {
	Window win;
	int docked, shown;
	Surface buf;
} trays[2];
static Window tip_win;
static int tip_for = -1;

/* ---------- D-Bus properties ---------- */

int call_now(sd_bus_message **reply, const char *dest, const char *path, const char *iface, const char *method,
             const char *types, ...)
{
	sd_bus *b = bus_system();
	sd_bus_message *m = NULL;
	*reply = NULL;
	int r = b ? sd_bus_message_new_method_call(b, &m, dest, path, iface, method) : -1;
	if (r >= 0 && types && *types) {
		va_list ap;
		va_start(ap, types);
		r = sd_bus_message_appendv(m, types, ap);
		va_end(ap);
	}
	if (r >= 0)
		r = sd_bus_call(b, m, BUS_WAIT, NULL, reply);
	sd_bus_message_unref(m);
	return r < 0 ? -1 : 0;
}

int prop_get(const char *dest, const char *path, const char *iface, const char *name, const char *type,
             sd_bus_message **reply)
{
	if (call_now(reply, dest, path, "org.freedesktop.DBus.Properties", "Get", "ss", iface, name) < 0 ||
	    sd_bus_message_enter_container(*reply, 'v', type) <= 0)
		return -1;
	return 0;
}

int prop_s(const char *dest, const char *path, const char *iface, const char *name, char *out, size_t n)
{
	sd_bus_message *r;
	const char *s = NULL;
	int ok = prop_get(dest, path, iface, name, "s", &r) >= 0 && sd_bus_message_read(r, "s", &s) > 0;
	if (n)
		snprintf(out, n, "%s", ok ? s : "");
	sd_bus_message_unref(r);
	return ok ? 0 : -1;
}

int prop_u(const char *dest, const char *path, const char *iface, const char *name, uint32_t *out)
{
	sd_bus_message *r;
	int ok = prop_get(dest, path, iface, name, "u", &r) >= 0 && sd_bus_message_read(r, "u", out) >= 0;
	sd_bus_message_unref(r);
	return ok ? 0 : -1;
}

int prop_o(const char *dest, const char *path, const char *iface, const char *name, char *out, size_t n)
{
	sd_bus_message *r;
	const char *o = NULL;
	int ok = prop_get(dest, path, iface, name, "o", &r) >= 0 && sd_bus_message_read(r, "o", &o) >= 0;
	if (ok)
		snprintf(out, n, "%s", o);
	sd_bus_message_unref(r);
	return ok ? 0 : -1;
}

int prop_ao(const char *dest, const char *path, const char *iface, const char *name, char (*out)[128], int max)
{
	sd_bus_message *r;
	int n = 0;
	if (prop_get(dest, path, iface, name, "ao", &r) >= 0 && sd_bus_message_enter_container(r, 'a', "o") >= 0) {
		const char *o;
		while (n < max && sd_bus_message_read(r, "o", &o) > 0)
			snprintf(out[n++], 128, "%s", o);
	}
	sd_bus_message_unref(r);
	return n;
}

int prop_set_b(const char *dest, const char *path, const char *iface, const char *name, int v,
               void (*done)(const char *error, void *arg), void *arg)
{
	return bus_call_async(dest, path, "org.freedesktop.DBus.Properties", "Set", done, arg, "ssv", iface, name, "b", v);
}

/* ---------- the pictures ---------- */

static void monitor(Drawable d, int x, int y)
{
	fill(d, x, y, 8, 7, C_DKSHADOW);
	fill(d, x + 1, y + 1, 6, 5, (RGB){0, 128, 128});
	fill(d, x + 3, y + 7, 2, 1, C_DKSHADOW);
	fill(d, x + 1, y + 8, 6, 1, C_SHADOW);
}

/* the network: two computers (wired), or the signal's bars (wireless); a red cross when it's not connected */
void icon_network(Drawable d, int x, int y, int kind, int strength, int offline)
{
	if (kind == NK_WIFI) {
		int bars = strength >= 75 ? 4 : strength >= 50 ? 3 : strength >= 25 ? 2 : strength > 0 ? 1 : 0;
		for (int i = 0; i < 4; i++) {
			int h = 4 + 3 * i;
			fill(d, x + 1 + 4 * i, y + 15 - h, 3, h, i < bars ? (RGB){0, 0, 128} : C_SHADOW);
			line(d, x + 1 + 4 * i, y + 15 - h, x + 3 + 4 * i, y + 15 - h, i < bars ? (RGB){80, 120, 230} : C_LIGHT);
		}
	} else {
		monitor(d, x, y + 1);
		monitor(d, x + 7, y + 6);
	}
	if (offline) {
		const RGB red = {210, 0, 0};
		for (int i = 0; i < 6; i++) {
			fill(d, x + 9 + i, y + 9 + i, 2, 1, red);
			fill(d, x + 14 - i, y + 9 + i, 2, 1, red);
		}
	}
}

/* Bluetooth's rune, white on blue (grey when it's off) */
void icon_bluetooth(Drawable d, int x, int y, int on)
{
	RGB back = on ? (RGB){0, 82, 204} : C_SHADOW, w = {255, 255, 255};
	fill(d, x + 4, y + 1, 8, 14, back);
	fill(d, x + 3, y + 2, 10, 12, back);
	line(d, x + 8, y + 3, x + 8, y + 12, w);
	line(d, x + 8, y + 3, x + 10, y + 5, w);
	line(d, x + 10, y + 5, x + 5, y + 10, w);
	line(d, x + 8, y + 12, x + 10, y + 10, w);
	line(d, x + 10, y + 10, x + 5, y + 5, w);
}

/* a 16-pixel picture at twice the size (the windows' big icons): drawn small, then each pixel a 2 x 2 block */
static void doubled(Drawable d, int x, int y, Pixmap t)
{
	XImage *im = XGetImage(dpy, t, 0, 0, 16, 16, AllPlanes, ZPixmap);
	for (int yy = 0; im && yy < 16; yy++)
		for (int xx = 0; xx < 16; xx++) {
			XSetForeground(dpy, draw_gc(), XGetPixel(im, xx, yy));
			dfillrect(d, draw_gc(), x + 2 * xx, y + 2 * yy, 2, 2);
		}
	if (im)
		XDestroyImage(im);
}

void icon_at(Drawable d, int x, int y, int size, int bluetooth, int kind, int strength, int off)
{
	Pixmap t = d;
	int tx = x, ty = y;
	if (size >= 32) {
		t = XCreatePixmap(dpy, root, 16, 16, (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
		fill(t, 0, 0, 16, 16, C_WINDOW);
		tx = ty = 0;
	}
	if (bluetooth)
		icon_bluetooth(t, tx, ty, !off);
	else
		icon_network(t, tx, ty, kind, strength, off);
	if (size >= 32) {
		doubled(d, x, y, t);
		XFreePixmap(dpy, t);
	}
}

/* ---------- the tray ---------- */

static int tray_wanted(int which)
{
	const NetSummary *n = net_summary();
	const BtSummary *b = bt_summary();
	return tray_icon_on(which) && (which == TRAY_NET ? n->available : b->available);
}

static void tray_draw(int which)
{
	if (!trays[which].win)
		return;
	Surface *s = &trays[which].buf;
	surface_ensure(s, ICON, ICON);
	fill(s->pm, 0, 0, ICON, ICON, C_FACE);
	if (which == TRAY_NET) {
		const NetSummary *n = net_summary();
		icon_network(s->pm, 0, 0, n->kind == NK_NONE && n->wifi_present ? NK_WIFI : n->kind, n->strength,
		             n->kind == NK_NONE);
	} else
		icon_bluetooth(s->pm, 0, 0, bt_summary()->powered);
	dcopy(s->pm, trays[which].win, draw_gc(), 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, 0);
}

static void dock(int which)
{
	Window tray = XGetSelectionOwner(dpy, a_tray_sel);
	if (!tray || !trays[which].win)
		return;
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = tray;
	e.xclient.message_type = a_opcode;
	e.xclient.format = 32;
	e.xclient.data.l[0] = CurrentTime;
	e.xclient.data.l[1] = 0;   /* SYSTEM_TRAY_REQUEST_DOCK */
	e.xclient.data.l[2] = (long)trays[which].win;
	XSendEvent(dpy, tray, False, NoEventMask, &e);
	XFlush(dpy);
	trays[which].docked = 1;
}

static void tip_timeout(void *arg);

static void tip_hide(void)
{
	ui_timer_cancel(tip_timeout, NULL);
	if (tip_win)
		XDestroyWindow(dpy, tip_win);
	tip_win = None;
	tip_for = -1;
}

static void tip_timeout(void *arg)
{
	(void)arg;
	tip_hide();
}

/* the tooltip: what it's connected to, as Windows showed it over its icons */
static void tip_show(void *arg)
{
	int which = (int)(intptr_t)arg;
	tip_hide();
	const char *text = which == TRAY_NET ? net_summary()->tip : bt_summary()->tip;
	if (!*text || !trays[which].docked)
		return;
	BFont *f = ui_font(0);
	char buf[256];
	snprintf(buf, sizeof buf, "%s", text);
	int w = 0, lines = 0;
	for (char *save = NULL, *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save), lines++) {
		int lw = font_width(f, l, -1);
		w = lw > w ? lw : w;
	}
	int lh = font_height(f), W = w + 8, H = lines * lh + 6, rx, ry, sw, sh;
	Window child;
	XTranslateCoordinates(dpy, trays[which].win, root, 0, 0, &rx, &ry, &child);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical) */
	ui_screen_size(&sw, &sh);
	int x = rx + ICON / 2 - W / 2, y = ry - H - 4;
	x = x + W > sw ? sw - W : x < 0 ? 0 : x;
	XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel((RGB){255, 255, 225})};
	tip_win = XCreateWindow(dpy, root, dpx(x), dpx(y < 0 ? ry + ICON + 4 : y), (unsigned)dpx(W), (unsigned)dpx(H), 1, CopyFromParent,
	                        InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &a);
	XMapRaised(dpy, tip_win);
	Surface s = {0};
	surface_ensure(&s, W, H);
	fill(s.pm, 0, 0, W, H, (RGB){255, 255, 225});
	snprintf(buf, sizeof buf, "%s", text);
	int k = 0;
	for (char *save = NULL, *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save), k++)
		font_draw(f, &s, 4, 3 + k * lh + font_ascent(f), C_TEXT, l, -1);
	dcopy(s.pm, tip_win, draw_gc(), 0, 0, W, H, 0, 0);
	surface_free(&s);
	tip_for = which;
	ui_timer(6000, tip_timeout, NULL);
}

static void tray_show(int which, int on)
{
	if (on && !trays[which].win) {
		XSetWindowAttributes a = {0};
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | EnterWindowMask | LeaveWindowMask | StructureNotifyMask;
		Window w = XCreateWindow(dpy, root, 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, CopyFromParent, InputOutput, CopyFromParent,
		                         CWBackPixel | CWEventMask, &a);
		long info[2] = {0, 1};   /* (XEmbed version 0, mapped) */
		XChangeProperty(dpy, w, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
		/* (each its own name: the taskbar keeps the network's place by the clock, and Bluetooth's) */
		XClassHint ch = {which == TRAY_NET ? "deskpad-network" : "deskpad-bluetooth", "Deskpad"};
		XSetClassHint(dpy, w, &ch);
		XStoreName(dpy, w, which == TRAY_NET ? _("Network") : _("Bluetooth"));
		trays[which].win = w;
		dock(which);
	} else if (!on && trays[which].win) {
		if (tip_for == which)
			tip_hide();
		XDestroyWindow(dpy, trays[which].win);
		surface_free(&trays[which].buf);
		trays[which].win = None;
		trays[which].docked = 0;
	}
	trays[which].shown = on;
}

void tray_changed(int which)
{
	if (!owner)   /* (a window of its own: no tray) */
		return;
	int want = tray_wanted(which);
	if (want != trays[which].shown)
		tray_show(which, want);
	tray_draw(which);
	if (tip_for == which)
		tip_show((void *)(intptr_t)which);
	if (!trays[TRAY_NET].shown && !trays[TRAY_BT].shown && !tray_icon_on(TRAY_NET) && !tray_icon_on(TRAY_BT))
		ui_quit();   /* (both turned off: nothing for us to do) */
}

UiWindow *menu_owner(void)
{
	return owner;
}

int tray_icon_on(int which)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int on = config_bool(c, "connections", which == TRAY_NET ? "network_icon" : "bluetooth_icon", 1);
	config_free(c);
	return on;
}

void tray_icon_set(int which, int on)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "connections", which == TRAY_NET ? "network_icon" : "bluetooth_icon", on);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Network and Bluetooth"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	Window other = XGetSelectionOwner(dpy, a_me);
	if (other) {   /* (the tray: to look again) */
		XClientMessageEvent m = {.type = ClientMessage, .window = other, .message_type = a_me, .format = 32};
		XSendEvent(dpy, other, False, NoEventMask, (XEvent *)&m);
		XFlush(dpy);
	} else if (on)
		ui_deskpad_command("reload");   /* (Deskpad starts the tray) */
}

enum { M_WIRELESS = 1, M_CONNECTIONS, M_WIFI_TOGGLE, M_BT_DEVICES, M_BT_ADD, M_BT_TOGGLE, M_AIRPLANE };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_WIRELESS: wifi_window_open(); break;
	case M_CONNECTIONS: net_window_open(); break;
	case M_WIFI_TOGGLE: net_set_wifi(!net_summary()->wifi_enabled); break;
	case M_BT_DEVICES: bt_window_open(); break;
	case M_BT_ADD: bt_add_open(); break;
	case M_BT_TOGGLE: bt_set_power(!bt_summary()->powered); break;
	case M_AIRPLANE: airplane_set(!airplane_mode()); break;
	}
}

static void tray_click(int which, XButtonEvent *b)
{
	tip_hide();
	ui_timer_cancel(tip_show, (void *)(intptr_t)which);
	ui_timer_cancel(tip_timeout, NULL);
	if (b->button == Button1) {
		if (which == TRAY_BT)
			bt_window_open();
		else if (net_summary()->wifi_present && net_summary()->wifi_enabled)
			wifi_window_open();
		else
			net_window_open();
	} else if (b->button == Button3) {
		UiMenuItem items[6];
		int n = 0;
		if (which == TRAY_NET) {
			const NetSummary *s = net_summary();
			if (s->wifi_present) {
				items[n++] = (UiMenuItem){.label = _("View Wireless Networks"), .id = M_WIRELESS, .bold = 1,
				                          .disabled = !s->wifi_enabled};
				items[n++] = (UiMenuItem){.label = s->wifi_enabled ? _("Turn Wi-Fi Off") : _("Turn Wi-Fi On"),
				                          .id = M_WIFI_TOGGLE};
			}
			if (!s->iwd)   /* (iwd: Wi-Fi alone, in Wireless Networks) */
				items[n++] = (UiMenuItem){.label = _("Open Network Connections"), .id = M_CONNECTIONS,
				                          .bold = !s->wifi_present};
		} else {
			const BtSummary *s = bt_summary();
			items[n++] = (UiMenuItem){.label = _("Show Bluetooth Devices"), .id = M_BT_DEVICES, .bold = 1};
			items[n++] = (UiMenuItem){.label = _("Add a Device..."), .id = M_BT_ADD, .disabled = !s->powered};
			items[n++] = (UiMenuItem){.label = s->powered ? _("Turn Bluetooth Off") : _("Turn Bluetooth On"),
			                          .id = M_BT_TOGGLE};
		}
		if (airplane_possible()) {   /* (every radio off: both menus have it) */
			items[n++] = (UiMenuItem){.separator = 1};
			items[n++] = (UiMenuItem){.label = _("Airplane Mode"), .id = M_AIRPLANE, .checked = airplane_mode()};
		}
		ui_menu(owner, items, n, b->x_root, b->y_root, menu_chosen);
	}
}

static int hook(XEvent *e)
{
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		for (int i = 0; i < 2; i++)
			if (trays[i].win)
				dock(i);   /* (a tray came along: the taskbar started, or started again) */
		return 1;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_me) {
		tray_changed(TRAY_NET);   /* (the settings changed: which icons) */
		tray_changed(TRAY_BT);
		return 1;
	}
	for (int i = 0; i < 2; i++) {
		if (!trays[i].win || e->xany.window != trays[i].win)
			continue;
		switch (e->type) {
		case Expose:
			if (!e->xexpose.count)
				tray_draw(i);
			break;
		case ReparentNotify:   /* (the tray went away: the root's again, until another comes) */
			if (e->xreparent.parent == root) {
				XUnmapWindow(dpy, trays[i].win);
				trays[i].docked = 0;
			}
			break;
		case EnterNotify:
			ui_timer_cancel(tip_show, (void *)(intptr_t)i);
			ui_timer(500, tip_show, (void *)(intptr_t)i);
			break;
		case LeaveNotify:
			ui_timer_cancel(tip_show, (void *)(intptr_t)i);
			tip_hide();
			break;
		case ButtonPress:
			tray_click(i, &e->xbutton);
			break;
		}
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "--tray";
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-connections");
	if (ui_init()) {
		fprintf(stderr, "deskpad-connections: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	root = DefaultRootWindow(dpy);
	a_me = XInternAtom(dpy, "_DESKPAD_CONNECTIONS", False);
	if (!strcmp(what, "--tray")) {
		if (XGetSelectionOwner(dpy, a_me) != None)
			return 0;   /* (one is running already) */
		owner = ui_window("deskpad-connections", 10, 10, 1);
		if (!owner)
			return 1;
		XSetSelectionOwner(dpy, a_me, owner->xwin, CurrentTime);
		char name[64];
		snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
		a_tray_sel = XInternAtom(dpy, name, False);
		a_opcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
		a_manager = XInternAtom(dpy, "MANAGER", False);
		a_xembed_info = XInternAtom(dpy, "_XEMBED_INFO", False);
		XSelectInput(dpy, root, StructureNotifyMask);   /* (a tray coming along announces itself on the root) */
		ui_event_hook(hook);
		net_start();
		bt_start();
		bt_agent_start();
		rfkill_start();
		net_agent_start();   /* (NetworkManager's and iwd's passwords: asked for here, the session's whole length) */
		tray_changed(TRAY_NET);
		tray_changed(TRAY_BT);
	} else if (!strcmp(what, "network") || !strcmp(what, "wireless")) {
		net_start();
		if (XGetSelectionOwner(dpy, a_me) == None)   /* (no tray to ask for passwords: this window does) */
			net_agent_start();
		if (!strcmp(what, "network"))
			net_window_open();
		else
			wifi_window_open();
	} else if (!strcmp(what, "bluetooth") || !strcmp(what, "bluetooth-add")) {
		bt_start();
		if (XGetSelectionOwner(dpy, a_me) == None)   /* (no tray to answer pairing's questions: this window does) */
			bt_agent_start();
		if (!strcmp(what, "bluetooth"))
			bt_window_open();
		else
			bt_add_open();
	} else if (!strcmp(what, "edit") && argc > 2) {   /* (a connection's Properties: its UUID or object path) */
		net_start();
		if (XGetSelectionOwner(dpy, a_me) == None)
			net_agent_start();
		char path[256];
		snprintf(path, sizeof path, "%s", argv[2]);
		if (argv[2][0] != '/') {
			sd_bus_message *r = NULL;
			const char *o = NULL;
			if (call_now(&r, NM, NM_SETTINGS, NM ".Settings", "GetConnectionByUuid", "s", argv[2]) < 0 ||
			    sd_bus_message_read(r, "o", &o) <= 0) {
				fprintf(stderr, "deskpad-connections: no connection %s\n", argv[2]);
				sd_bus_message_unref(r);
				return 1;
			}
			snprintf(path, sizeof path, "%s", o);
			sd_bus_message_unref(r);
		}
		props_open(path);
	} else if (!strcmp(what, "new")) {
		net_start();
		newconn_open(NULL);
	} else {
		fprintf(stderr, "usage: deskpad-connections [--tray | network | wireless | bluetooth | bluetooth-add | new | edit UUID]\n");
		return 2;
	}
	ui_run();
	return 0;
}
