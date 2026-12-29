/* deskpad-connections: the network and Bluetooth, as Windows had its own tray icons and folders for them.
 *   deskpad-connections --tray       the tray icons (Deskpad starts it): the network's and Bluetooth's, each with what a
 *                                    click on it shows (popup.c)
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
#include "icons.h"
#include "trayicon.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Display *dpy;
static Atom a_me;
static UiWindow *owner;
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
	if (r >= 0)   /* (a daemon that's been stopped isn't started by being looked at) */
		sd_bus_message_set_auto_start(m, 0);
	if (r >= 0)
		r = sd_bus_call(b, m, BUS_WAIT, NULL, reply);
	sd_bus_message_unref(m);
	bus_kick();   /* (what came meanwhile waits to be handled: a password asked for, say) */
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

/* the network: two computers (wired), or the signal's bars (wireless); a red cross when it's not connected */
const char *network_icon(int kind, int strength, int offline)
{
	static char name[64];
	const char *bars = strength >= 75 ? "excellent" : strength >= 50 ? "good" : strength >= 25 ? "ok" : strength > 0 ? "weak" : "none";
	if (kind == NK_WIFI && !offline)
		snprintf(name, sizeof name, "network-wireless-signal-%s", bars);
	else
		snprintf(name, sizeof name, "%s", kind == NK_WIFI ? "network-wireless-offline" : offline ? "network-wired-disconnected" : "network-wired");
	return name;
}

void icon_network(Surface *s, int x, int y, int size, int kind, int strength, int offline)
{
	icons_show(s, network_icon(kind, strength, offline), x, y, size);
}

void icon_bluetooth(Surface *s, int x, int y, int size, int on)
{
	icons_show(s, on ? "bluetooth" : "bluetooth-disabled", x, y, size);
}

/* ---------- the tray ---------- */

static int tray_wanted(int which)
{
	const NetSummary *n = net_summary();
	const BtSummary *b = bt_summary();
	return tray_icon_on(which) && (which == TRAY_NET ? n->available : b->available);
}

static void net_draw(Surface *s)
{
	const NetSummary *n = net_summary();
	icon_network(s, 0, 0, TRAYICON, n->kind == NK_NONE && n->wifi_present ? NK_WIFI : n->kind, n->strength, n->kind == NK_NONE);
}

static void bt_draw(Surface *s) { icon_bluetooth(s, 0, 0, TRAYICON, bt_summary()->powered); }

/* the tooltips: what they're connected to, as Windows showed it over its icons */
static void net_tip(char *t, size_t n) { snprintf(t, n, "%s", net_summary()->tip); }
static void bt_tip(char *t, size_t n) { snprintf(t, n, "%s", bt_summary()->tip); }

static void net_press(XButtonEvent *b);
static void bt_press(XButtonEvent *b);

/* (each its own name: the taskbar keeps the network's place by the clock, and Bluetooth's) */
static TrayIcon trays[2] = {
	[TRAY_NET] = {.name = "deskpad-network", .draw = net_draw, .tip = net_tip, .press = net_press},
	[TRAY_BT] = {.name = "deskpad-bluetooth", .draw = bt_draw, .tip = bt_tip, .press = bt_press},
};

void tray_changed(int which)
{
	if (!owner)   /* (a window of its own: no tray) */
		return;
	trays[which].title = which == TRAY_NET ? _("Network") : _("Bluetooth");
	trayicon_show(&trays[which], tray_wanted(which));
	if (trays[which].tip_win)   /* (being looked at: what it says now) */
		trayicon_say(&trays[which], NULL, 6000);
	if (!trays[TRAY_NET].on && !trays[TRAY_BT].on && !tray_icon_on(TRAY_NET) && !tray_icon_on(TRAY_BT)) {   /* (both turned off: nothing for us to do, once the windows
	                                                              still open are closed) */
		UiWindow *w = owner;
		owner = NULL;
		ui_close(w);
	}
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
	if (b->button == Button1) {
		if (traypop_wanted(b->time))
			popup_open(which, &trays[which]);
	} else if (b->button == Button3) {
		traypop_close();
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

static void net_press(XButtonEvent *b) { tray_click(TRAY_NET, b); }
static void bt_press(XButtonEvent *b) { tray_click(TRAY_BT, b); }

static int hook(XEvent *e)
{
	if (e->type == ClientMessage && e->xclient.message_type == a_me) {
		tray_changed(TRAY_NET);   /* (the settings changed: which icons) */
		tray_changed(TRAY_BT);
		return 1;
	}
	int open = popup_shows(TRAY_BT) ? TRAY_BT : TRAY_NET;
	if (traypop() && e->type == ButtonPress && trays[!open].win && e->xbutton.window == trays[!open].win)
		traypop_close();   /* (the other icon: its own comes instead) */
	else if (traypop_event(e, trays[open].win))
		return 1;
	return trayicon_event(&trays[TRAY_NET], e) || trayicon_event(&trays[TRAY_BT], e);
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
	a_me = XInternAtom(dpy, "_DESKPAD_CONNECTIONS", False);
	if (!strcmp(what, "--tray")) {
		if (XGetSelectionOwner(dpy, a_me) != None)
			return 0;   /* (one is running already) */
		owner = ui_window("deskpad-connections", 10, 10, 1);
		if (!owner)
			return 1;
		XSetSelectionOwner(dpy, a_me, owner->xwin, CurrentTime);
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
		if (XGetSelectionOwner(dpy, a_me) == None)
			net_agent_start();
		newconn_open(NULL);
	} else {
		fprintf(stderr, "usage: deskpad-connections [--tray | network | wireless | bluetooth | bluetooth-add | new | edit UUID]\n");
		return 2;
	}
	ui_run();
	return 0;
}
