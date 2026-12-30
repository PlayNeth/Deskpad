/* Bluetooth, through BlueZ's D-Bus API:
 *   Bluetooth Devices: the paired devices, each connected or not; Connect, Disconnect, Remove, Properties;
 *   Bluetooth on and off;
 *   Add a Device: what's in range (the adapter looking while it's open), and Pair (then trusted and connected);
 *   the agent: the questions pairing asks (does this number match? type the PIN), as dialogs.
 * What BlueZ has (its ObjectManager's objects) is read again a moment after it says something changed. */
#define _GNU_SOURCE
#include "conn.h"
#include "icons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define BLUEZ "org.bluez"
#define ADAPTER BLUEZ ".Adapter1"
#define DEVICE BLUEZ ".Device1"
#define BATTERY BLUEZ ".Battery1"
#define AGENT_PATH "/org/deskpad/bluetooth/agent"
#define MAX_BT 64

typedef struct {
	char path[128], name[128], address[24], icon[48];
	int paired, connected, trusted, rssi, has_rssi, battery;   /* (battery: %, -1 when it doesn't say) */
} BtDev;

static char adapter[128];
static int have_bluez, powered, discovering;
static BtDev bdevs[MAX_BT];
static int nbdevs;
static BtSummary summary;
static UiWindow *win, *add_w;
static Widget *dev_list, *add_list, *power_c, *conn_b, *remove_b, *props_b, *add_b, *pair_b, *bt_tray, *add_status, *no_service, *no_adapter;
static char dev_rows[MAX_BT][128], add_rows[MAX_BT][128];   /* (each row's device, as the list was filled) */
static int ndev_rows, nadd, pairing;

/* ---------- reading ---------- */

static void read_props(sd_bus_message *r, int is_adapter, BtDev *d)
{
	while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
		const char *key, *contents;
		char type;
		if (sd_bus_message_read(r, "s", &key) < 0 || sd_bus_message_peek_type(r, &type, &contents) < 0)
			break;
		const char *s = NULL;
		int b = 0;
		int16_t n = 0;
		if (!strcmp(contents, "s") || !strcmp(contents, "o")) {
			sd_bus_message_read(r, "v", contents, &s);
			if (!is_adapter && !strcmp(key, "Alias") && s)   /* (its owner's choice: shown as text, whatever it is) */
				nm_shown(s, strlen(s), d->name, sizeof d->name);
			else if (!is_adapter && !strcmp(key, "Address"))
				snprintf(d->address, sizeof d->address, "%s", s);
			else if (!is_adapter && !strcmp(key, "Icon"))
				snprintf(d->icon, sizeof d->icon, "%s", s);
		} else if (!strcmp(contents, "b")) {
			sd_bus_message_read(r, "v", "b", &b);
			if (is_adapter) {
				if (!strcmp(key, "Powered"))
					powered = b;
				else if (!strcmp(key, "Discovering"))
					discovering = b;
			} else if (!strcmp(key, "Paired"))
				d->paired = b;
			else if (!strcmp(key, "Connected"))
				d->connected = b;
			else if (!strcmp(key, "Trusted"))
				d->trusted = b;
		} else if (!strcmp(contents, "n") && !is_adapter && !strcmp(key, "RSSI")) {
			sd_bus_message_read(r, "v", "n", &n);
			d->rssi = n, d->has_rssi = 1;
		} else
			sd_bus_message_skip(r, "v");
		sd_bus_message_exit_container(r);
	}
}

static int read_battery(sd_bus_message *r)   /* (its interface's properties: the percentage) */
{
	int at = -1;
	sd_bus_message_enter_container(r, 'a', "{sv}");
	while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
		const char *key;
		uint8_t v;
		if (sd_bus_message_read(r, "s", &key) < 0)
			break;
		if (!strcmp(key, "Percentage") && sd_bus_message_read(r, "v", "y", &v) >= 0)
			at = v;
		else if (strcmp(key, "Percentage"))
			sd_bus_message_skip(r, "v");
		sd_bus_message_exit_container(r);
	}
	sd_bus_message_exit_container(r);
	return at;
}

static int by_name(const void *a, const void *b)
{
	const BtDev *x = a, *y = b;
	if (x->connected != y->connected)
		return y->connected - x->connected;
	return strcasecmp(x->name, y->name);
}

static void read_all(void)
{
	sd_bus *bus = bus_system();
	sd_bus_message *r = NULL;
	have_bluez = 0;
	nbdevs = 0;
	adapter[0] = 0;
	powered = discovering = 0;
	if (!bus || call_now(&r, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", "") < 0) {
		sd_bus_message_unref(r);
		return;
	}
	have_bluez = 1;
	if (sd_bus_message_enter_container(r, 'a', "{oa{sa{sv}}}") > 0)
		while (sd_bus_message_enter_container(r, 'e', "oa{sa{sv}}") > 0) {
			const char *path;
			sd_bus_message_read(r, "o", &path);
			sd_bus_message_enter_container(r, 'a', "{sa{sv}}");
			BtDev *d = NULL;
			int battery = -1;
			while (sd_bus_message_enter_container(r, 'e', "sa{sv}") > 0) {
				const char *iface;
				sd_bus_message_read(r, "s", &iface);
				int is_adapter = !strcmp(iface, ADAPTER), is_dev = !strcmp(iface, DEVICE);
				if (!strcmp(iface, BATTERY))   /* (before its device's own, or after it) */
					battery = read_battery(r);
				else if ((is_adapter && !*adapter) || (is_dev && nbdevs < MAX_BT)) {
					d = is_dev ? &bdevs[nbdevs] : NULL;
					if (d) {
						memset(d, 0, sizeof *d);
						snprintf(d->path, sizeof d->path, "%s", path);
					} else
						snprintf(adapter, sizeof adapter, "%s", path);   /* (the first adapter: the one used) */
					sd_bus_message_enter_container(r, 'a', "{sv}");
					read_props(r, is_adapter, d);
					sd_bus_message_exit_container(r);
					if (d) {
						if (!*d->name)
							snprintf(d->name, sizeof d->name, "%s", d->address);
						nbdevs++;
					}
				} else
					sd_bus_message_skip(r, "a{sv}");
				sd_bus_message_exit_container(r);
			}
			if (d)
				d->battery = battery;
			sd_bus_message_exit_container(r);
			sd_bus_message_exit_container(r);
		}
	sd_bus_message_unref(r);
	bus_kick();
	qsort(bdevs, (size_t)nbdevs, sizeof *bdevs, by_name);
}

static void summarize(void)
{
	memset(&summary, 0, sizeof summary);
	summary.available = have_bluez && *adapter;
	summary.powered = powered;
	int k = 0;
	char names[200] = "";
	for (int i = 0; i < nbdevs; i++)
		if (bdevs[i].connected) {
			summary.connected++;
			if (k++ < 3)
				snprintf(names + strlen(names), sizeof names - strlen(names), "\n%s", bdevs[i].name);
		}
	if (!summary.available)
		return;
	if (!powered)
		snprintf(summary.tip, sizeof summary.tip, "%s", _("Bluetooth is off"));
	else if (summary.connected)
		snprintf(summary.tip, sizeof summary.tip, P_("Bluetooth: %d device connected%s", "Bluetooth: %d devices connected%s",
		                                             summary.connected), summary.connected, names);
	else
		snprintf(summary.tip, sizeof summary.tip, "%s", _("Bluetooth: no device connected"));
}

const BtSummary *bt_summary(void)
{
	return &summary;
}

/* ---------- the windows: filled again ---------- */

/* what kind of device, from the icon name BlueZ gives it */
static const char *kind_of(const BtDev *d)
{
	static const struct { const char *icon, *name; } kinds[] = {
	    {"audio-headset", N_("Headset")}, {"audio-headphones", N_("Headphones")}, {"audio-card", N_("Speakers")},
	    {"input-mouse", N_("Mouse")}, {"input-keyboard", N_("Keyboard")}, {"input-gaming", N_("Game controller")},
	    {"input-tablet", N_("Tablet")}, {"phone", N_("Phone")}, {"computer", N_("Computer")},
	    {"camera-video", N_("Camera")}, {"printer", N_("Printer")}, {"video-display", N_("Display")}};
	for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
		if (!strcmp(d->icon, kinds[i].icon))
			return _(kinds[i].name);
	return _("Device");
}

/* the picture of its kind, as the pop-up has it too (Bluetooth's own, when it has none) */
const char *bt_icon(const char *icon)
{
	return *icon && icons_lookup(icon, 16) ? icon : "bluetooth";
}

static int battery_of(const BtDev *d)   /* (%, -1 when nothing says; BlueZ doesn't know a controller's) */
{
	return !d->connected ? -1 : d->battery >= 0 ? d->battery : btbattery_of(d->address);
}

static const char *status_of(const BtDev *d)
{
	static char t[80];
	int battery = battery_of(d);
	snprintf(t, sizeof t, "%s", d->connected ? _("Connected") : _("Paired"));
	if (battery >= 0)
		snprintf(t + strlen(t), sizeof t - strlen(t), " (%d%%)", battery);
	return t;
}

static BtDev *by_path(const char *path)
{
	for (int i = 0; i < nbdevs; i++)
		if (!strcmp(bdevs[i].path, path))
			return &bdevs[i];
	return NULL;
}

/* the row chosen: found by its path (what's read again is sorted again, and devices come and go) */
static BtDev *chosen(void)
{
	int k = dev_list ? dev_list->value : -1;
	return k >= 0 && k < ndev_rows ? by_path(dev_rows[k]) : NULL;
}

static void fill_devs(void)
{
	if (!win)
		return;
	static char rows[MAX_BT][300];
	const char *items[MAX_BT] = {0}, *icons[MAX_BT];
	int n = 0;
	char keep[128] = "";
	if (dev_list->value >= 0 && dev_list->value < ndev_rows)
		snprintf(keep, sizeof keep, "%s", dev_rows[dev_list->value]);
	int sel = -1;
	for (int i = 0; i < nbdevs; i++) {
		const BtDev *d = &bdevs[i];
		if (!d->paired)
			continue;
		snprintf(rows[n], sizeof rows[n], "%s\t%s\t%s", d->name, kind_of(d), status_of(d));
		icons[n] = bt_icon(d->icon);
		if (!strcmp(d->path, keep))
			sel = n;
		snprintf(dev_rows[n], sizeof dev_rows[n], "%.127s", d->path);
		items[n] = rows[n];
		n++;
	}
	ndev_rows = n;
	ui_list_refill(dev_list, items, n);
	ui_set_item_icons(dev_list, icons, n);
	dev_list->value = sel >= 0 ? sel : n ? 0 : -1;
	BtDev *d = chosen();
	ui_set_text(conn_b, d && d->connected ? _("Disconnect") : _("Connect"));
	conn_b->disabled = !d || !powered;
	remove_b->disabled = props_b->disabled = !d;
	add_b->disabled = !powered || !*adapter;
	power_c->value = powered;
	power_c->disabled = !*adapter;
	no_service->hidden = have_bluez;
	no_adapter->hidden = !have_bluez || *adapter;
	ui_redraw(win);
}

static void fill_add(void)
{
	if (!add_w)
		return;
	static char rows[MAX_BT][300];
	const char *items[MAX_BT] = {0}, *icons[MAX_BT];
	char keep[128] = "";
	if (add_list->value >= 0 && add_list->value < nadd)
		snprintf(keep, sizeof keep, "%s", add_rows[add_list->value]);
	nadd = 0;
	int sel = -1;
	for (int i = 0; i < nbdevs; i++) {
		const BtDev *d = &bdevs[i];
		if (d->paired)
			continue;
		char sig[32] = "";
		if (d->has_rssi)
			snprintf(sig, sizeof sig, "%d dBm", d->rssi);
		snprintf(rows[nadd], sizeof rows[nadd], "%s\t%s\t%s", d->name, kind_of(d), sig);
		icons[nadd] = bt_icon(d->icon);
		if (!strcmp(d->path, keep))
			sel = nadd;
		snprintf(add_rows[nadd], sizeof add_rows[nadd], "%.127s", d->path);
		items[nadd] = rows[nadd];
		nadd++;
	}
	ui_list_refill(add_list, items, nadd);
	ui_set_item_icons(add_list, icons, nadd);
	add_list->value = sel >= 0 ? sel : nadd ? 0 : -1;
	pair_b->disabled = add_list->value < 0 || pairing;
	ui_set_text(add_status, pairing ? _("Pairing...") : discovering ? _("Looking for devices...") : "");
	ui_redraw(add_w);
}

static void battery_changed(void)
{
	fill_devs();
	popup_fill(TRAY_BT);
}

static int refresh_due;

static void refreshed(void *arg)
{
	(void)arg;
	refresh_due = 0;
	read_all();
	summarize();
	if (*adapter)   /* (it may have been plugged in now) */
		btbattery_start(battery_changed);
	fill_devs();
	fill_add();
	popup_fill(TRAY_BT);
	tray_changed(TRAY_BT);
}

static void refresh_soon(void)   /* (not put off by the next change: while it looks for devices they never stop) */
{
	if (refresh_due)
		return;
	refresh_due = 1;
	ui_timer(250, refreshed, NULL);
}

static int bus_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)m, (void)ud, (void)err;
	refresh_soon();
	return 0;
}

static void props_changed(void *arg)
{
	(void)arg;
	refresh_soon();
}

static void bt_done(const char *error, void *arg)
{
	if (error) {
		char t[600];
		snprintf(t, sizeof t, _("It couldn't be done:\n%s"), error);
		ui_message(arg ? (const char *)arg : _("Bluetooth Devices"), t);
	}
	refresh_soon();
}

int bt_paired(BtShown *out, int max)
{
	int n = 0;
	for (int i = 0; i < nbdevs && n < max; i++) {
		const BtDev *d = &bdevs[i];
		if (!d->paired)
			continue;
		out[n] = (BtShown){.connected = d->connected, .battery = battery_of(d)};
		snprintf(out[n].path, sizeof out[n].path, "%.127s", d->path);
		snprintf(out[n].name, sizeof out[n].name, "%.127s", d->name);
		snprintf(out[n++].icon, sizeof out->icon, "%.47s", d->icon);
	}
	return n;
}

static void conn_answered(const char *error, void *path)
{
	if (path)
		popup_answered(path);
	free(path);
	refreshed(NULL);   /* (at once: asked again before it's known to be connected, it'd be an error) */
	bt_done(error, NULL);
}

void bt_connect(const char *path, int on)
{
	char *p = strdup(path);
	if (bus_call_async(BLUEZ, path, DEVICE, on ? "Connect" : "Disconnect", conn_answered, p, "") != 0)
		conn_answered(NULL, p);
}

void bt_set_power(int on)
{
	if (*adapter)
		prop_set_b(BLUEZ, adapter, ADAPTER, "Powered", on, bt_done, NULL);
}

/* ---------- the agent: pairing's questions ---------- */

static sd_bus_message *asking;   /* (the question waiting for an answer: replied to when it's given) */
static UiWindow *ask_w;
static Widget *ask_edit;
static int ask_numeric;

static const char *dev_label(const char *path)
{
	for (int i = 0; i < nbdevs; i++)
		if (!strcmp(bdevs[i].path, path))
			return bdevs[i].name;
	return _("the device");
}

static void answer(int yes, const char *pin)
{
	if (!asking)
		return;
	sd_bus_message *m = asking;
	asking = NULL;
	if (!yes)
		sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Rejected");
	else if (pin && ask_numeric)
		sd_bus_reply_method_return(m, "u", (uint32_t)strtoul(pin, NULL, 10));
	else if (pin)
		sd_bus_reply_method_return(m, "s", pin);
	else
		sd_bus_reply_method_return(m, "");
	sd_bus_message_unref(m);
	bus_kick();
}

static void ask_gone(UiWindow *uw)
{
	(void)uw;
	if (ask_edit)
		explicit_bzero(ask_edit->text, sizeof ask_edit->text);
	ask_w = NULL;
	ask_edit = NULL;
	answer(0, NULL);   /* (closed without an answer: no) */
}

static void ask_ok(Widget *w)
{
	(void)w;
	size_t n = ask_edit ? strlen(ask_edit->text) : 0;
	if (ask_edit && ask_numeric && (!n || n > 6 || strspn(ask_edit->text, "0123456789") != n)) {
		ui_message(_("Bluetooth Pairing"), _("The passkey is a number of up to six digits."));
		return;
	}
	answer(1, ask_edit ? ask_edit->text : NULL);
	ui_close(ask_w);
}

static void ask_no(Widget *w)
{
	(void)w;
	answer(0, NULL);
	ui_close(ask_w);
}

/* a question from BlueZ: kept, and asked in a dialog (an edit for a PIN or passkey; else yes or no) */
static int ask(sd_bus_message *m, const char *text, int edit, int numeric)
{
	if (asking)   /* (one at a time) */
		return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Busy");
	if (ask_w)
		ui_close(ask_w);
	asking = sd_bus_message_ref(m);
	ask_numeric = numeric;
	int W = 360, H = edit ? 160 : 130;
	ask_w = ui_window(_("Bluetooth Pairing"), W, H, 1);
	if (!ask_w) {
		answer(0, NULL);
		return 1;
	}
	ui_window_icon_named(ask_w, "bluetooth");
	ask_w->on_destroy = ask_gone;
	ui_add(ask_w, UI_LABEL, 12, 12, W - 24, 48, text);
	if (edit) {
		ask_edit = ui_add(ask_w, UI_EDIT, 12, 66, W - 24, 21, "");
		ask_w->focus = ask_edit;
		ask_edit->on_activate = ask_ok;
	}
	Widget *ok = ui_add(ask_w, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, edit ? _("OK") : _("Yes"));
	ok->is_default = 1;
	ok->on_change = ask_ok;
	Widget *no = ui_add(ask_w, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, edit ? _("Cancel") : _("No"));
	no->is_cancel = 1;
	no->on_change = ask_no;
	ui_show(ask_w);
	return 1;   /* (replied to later) */
}

/* a call that isn't BlueZ's */
static int refused(sd_bus_message *m)
{
	return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_ACCESS_DENIED, "Only BlueZ asks this agent");
}

static int a_release(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	return sd_bus_reply_method_return(m, "");
}

static int a_pin(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev;
	sd_bus_message_read(m, "o", &dev);
	char t[300];
	snprintf(t, sizeof t, _("Type the PIN for %s (often 0000 or 1234, or the one in its manual):"), dev_label(dev));
	return ask(m, t, 1, 0);
}

static int a_passkey(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev;
	sd_bus_message_read(m, "o", &dev);
	char t[300];
	snprintf(t, sizeof t, _("Type the passkey shown on %s:"), dev_label(dev));
	return ask(m, t, 1, 1);
}

static int a_show_pin(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev, *pin;
	sd_bus_message_read(m, "os", &dev, &pin);
	char t[300];
	snprintf(t, sizeof t, _("Type %s on %s, then press Enter on it."), pin, dev_label(dev));
	ui_message(_("Bluetooth Pairing"), t);
	return sd_bus_reply_method_return(m, "");
}

static int a_show_passkey(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev;
	uint32_t key;
	uint16_t entered;
	sd_bus_message_read(m, "ouq", &dev, &key, &entered);
	if (!entered) {   /* (BlueZ says it again as each digit's typed: once is enough) */
		char t[300];
		snprintf(t, sizeof t, _("Type %06u on %s, then press Enter on it."), key, dev_label(dev));
		ui_message(_("Bluetooth Pairing"), t);
	}
	return sd_bus_reply_method_return(m, "");
}

static int a_confirm(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev;
	uint32_t key;
	sd_bus_message_read(m, "ou", &dev, &key);
	char t[300];
	snprintf(t, sizeof t, _("Does %s show the number %06u?"), dev_label(dev), key);
	return ask(m, t, 0, 0);
}

static int a_authorize(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev;
	sd_bus_message_read(m, "o", &dev);
	char t[300];
	snprintf(t, sizeof t, _("Pair with %s?"), dev_label(dev));
	return ask(m, t, 0, 0);
}

static int a_service(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	const char *dev, *uuid;
	sd_bus_message_read(m, "os", &dev, &uuid);
	for (int i = 0; i < nbdevs; i++)   /* (a paired device's: yes; another's: asked) */
		if (!strcmp(bdevs[i].path, dev) && (bdevs[i].paired || bdevs[i].trusted))
			return sd_bus_reply_method_return(m, "");
	char t[300];
	snprintf(t, sizeof t, _("%s wants to connect. Let it?"), dev_label(dev));
	return ask(m, t, 0, 0);
}

/* the question goes, unanswered: BlueZ gave up waiting, or it's gone itself */
static void ask_drop(void)
{
	asking = sd_bus_message_unref(asking);
	if (ask_w)
		ui_close(ask_w);
}

static int a_cancel(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, BLUEZ))
		return refused(m);
	ask_drop();
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable agent_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", a_release, 0),
    SD_BUS_METHOD("RequestPinCode", "o", "s", a_pin, 0),
    SD_BUS_METHOD("DisplayPinCode", "os", "", a_show_pin, 0),
    SD_BUS_METHOD("RequestPasskey", "o", "u", a_passkey, 0),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", a_show_passkey, 0),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", a_confirm, 0),
    SD_BUS_METHOD("RequestAuthorization", "o", "", a_authorize, 0),
    SD_BUS_METHOD("AuthorizeService", "os", "", a_service, 0),
    SD_BUS_METHOD("Cancel", "", "", a_cancel, 0),
    SD_BUS_VTABLE_END};

static void registered(const char *error, void *arg)
{
	(void)arg;
	if (!error)   /* (the default agent: pairing's questions come here, whoever started it) */
		bus_call_async(BLUEZ, "/org/bluez", BLUEZ ".AgentManager1", "RequestDefaultAgent", NULL, NULL, "o", AGENT_PATH);
}

static void agent_register(void)
{
	bus_call_async(BLUEZ, "/org/bluez", BLUEZ ".AgentManager1", "RegisterAgent", registered, NULL, "os", AGENT_PATH,
	               "KeyboardDisplay");
}

static int agent_on;

/* bluetoothd stopped, or started (again): the agent registered with it, everything read */
static void bluez_owner(int here, void *ud)
{
	(void)ud;
	ask_drop();
	if (here && agent_on)
		agent_register();
	refresh_soon();
}

void bt_agent_start(void)
{
	sd_bus *b = bus_system();
	if (agent_on || !b || sd_bus_add_object_vtable(b, NULL, AGENT_PATH, BLUEZ ".Agent1", agent_vt, NULL) < 0)
		return;
	agent_on = 1;
	if (have_bluez)
		agent_register();
}

void bt_start(void)
{
	static int started;
	if (started)
		return;
	started = 1;
	sd_bus *b = bus_system();
	if (!b)
		return;
	sd_bus_match_signal(b, NULL, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", bus_changed, NULL);
	sd_bus_match_signal(b, NULL, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", bus_changed, NULL);
	bus_on_owner(BLUEZ, bluez_owner, NULL);
	bus_on_changed(BLUEZ, NULL, ADAPTER, props_changed, NULL);
	bus_on_changed(BLUEZ, NULL, DEVICE, props_changed, NULL);
	bus_on_changed(BLUEZ, NULL, BATTERY, props_changed, NULL);
	read_all();
	summarize();
	if (*adapter)
		btbattery_start(battery_changed);
}

/* ---------- Bluetooth Devices ---------- */

static void close_clicked(Widget *w)
{
	ui_close(w->win);
}

static void win_gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
	dev_list = NULL;
}

static void conn_clicked(Widget *w)
{
	(void)w;
	BtDev *d = chosen();
	if (d)
		bt_connect(d->path, !d->connected);
}

static void remove_answered(int yes, void *arg)
{
	char *path = arg;
	if (yes && *adapter)
		bus_call_async(BLUEZ, adapter, ADAPTER, "RemoveDevice", bt_done, NULL, "o", path);
	free(path);
}

static void remove_clicked(Widget *w)
{
	(void)w;
	BtDev *d = chosen();
	if (!d)
		return;
	char t[300];
	snprintf(t, sizeof t, _("Remove %s? To use it again, it has to be paired again."), d->name);
	char *path = strdup(d->path);   /* (each question its own device) */
	if (path)
		ui_confirm(_("Bluetooth Devices"), t, "dialog-question", _("Yes"), _("No"), remove_answered, path);
}

static void props_clicked(Widget *w)
{
	(void)w;
	BtDev *d = chosen();
	if (!d)
		return;
	char t[600];
	snprintf(t, sizeof t, _("%s\n\nType: %s\nAddress: %s\nStatus: %s\nTrusted: %s"), d->name, kind_of(d), d->address,
	         status_of(d), d->trusted ? _("Yes") : _("No"));
	ui_message(_("Bluetooth Devices"), t);
}

static void power_toggled(Widget *w)
{
	bt_set_power(w->value);
}

static void picked(Widget *w)
{
	(void)w;
	fill_devs();
}

static void add_clicked(Widget *w)
{
	(void)w;
	bt_add_open();
}

static void bt_tray_toggled(Widget *w)
{
	tray_icon_set(TRAY_BT, w->value);
}

void bt_window_open(void)
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	int W = 460, H = 360;
	win = ui_window(_("Bluetooth Devices"), W, H, 1);
	if (!win)
		return;
	ui_window_icon_named(win, "bluetooth");
	win->on_destroy = win_gone;
	power_c = ui_add(win, UI_CHECK, 12, 12, 200, 18, _("Bluetooth on"));
	power_c->on_change = power_toggled;
	dev_list = ui_add(win, UI_LIST, 12, 38, W - 24, H - 38 - 112, "");
	dev_list->view = UI_VIEW_DETAILS;
	dev_list->full_row = 1;
	dev_list->sort_col = -1;
	const char *const cols[] = {_("Name"), _("Type"), _("Status")};
	const int widths[] = {156, 124, W - 24 - 20 - 280}, right[] = {0, 0, 0};
	ui_list_columns(dev_list, cols, widths, right, 3);
	dev_list->on_change = picked;
	dev_list->on_activate = conn_clicked;
	int y = H - 66 - 28;
	add_b = ui_add(win, UI_BUTTON, 12, y, 86, 23, _("Add..."));
	add_b->on_change = add_clicked;
	remove_b = ui_add(win, UI_BUTTON, 104, y, 86, 23, _("Remove"));
	remove_b->on_change = remove_clicked;
	conn_b = ui_add(win, UI_BUTTON, 196, y, 86, 23, _("Connect"));
	conn_b->on_change = conn_clicked;
	props_b = ui_add(win, UI_BUTTON, W - 12 - 86, y, 86, 23, _("Properties"));
	props_b->on_change = props_clicked;
	bt_tray = ui_add(win, UI_CHECK, 12, y + 34, W - 24, 18, _("Show the Bluetooth icon on the taskbar"));
	bt_tray->value = tray_icon_on(TRAY_BT);
	bt_tray->on_change = bt_tray_toggled;
	Widget *c = ui_add(win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_cancel = 1;
	c->on_change = close_clicked;
	read_all();
	summarize();
	no_service = ui_add(win, UI_LABEL, 12, H - 32, W - 110, 16, _("The Bluetooth service (bluetoothd) isn't running."));
	no_adapter = ui_add(win, UI_LABEL, 12, H - 32, W - 110, 16, _("No Bluetooth adapter was found."));
	fill_devs();
	fill_add();   /* (read again: Add a Device's rows too) */
	win->focus = dev_list;
	ui_show(win);
}

/* ---------- Add a Device ---------- */

static char paired_path[128];

static void connected_after(const char *error, void *arg)
{
	(void)error, (void)arg;
	refresh_soon();
}

static void paired(const char *error, void *arg)
{
	(void)arg;
	pairing = 0;
	if (error) {
		char t[600];
		snprintf(t, sizeof t, _("Pairing didn't work:\n%s"), error);
		ui_message(_("Add a Device"), t);
		refresh_soon();
		return;
	}
	/* (trusted, so it can come back by itself; and connected now) */
	prop_set_b(BLUEZ, paired_path, DEVICE, "Trusted", 1, NULL, NULL);
	bus_call_async(BLUEZ, paired_path, DEVICE, "Connect", connected_after, NULL, "");
	if (add_w)
		ui_close(add_w);
	bt_window_open();
	refresh_soon();
}

static void pair_clicked(Widget *w)
{
	(void)w;
	int i = add_list->value;
	if (i < 0 || i >= nadd || pairing)
		return;
	snprintf(paired_path, sizeof paired_path, "%s", add_rows[i]);   /* (the one shown there) */
	if (bus_call_async(BLUEZ, paired_path, DEVICE, "Pair", paired, NULL, "") >= 0) {
		pairing = 1;
		fill_add();
	}
}

static void add_gone(UiWindow *uw)
{
	(void)uw;
	add_w = NULL;
	if (*adapter)   /* (no more looking: it costs the adapter's time and power) */
		bus_call_async(BLUEZ, adapter, ADAPTER, "StopDiscovery", NULL, NULL, "");
}

void bt_add_open(void)
{
	if (add_w) {
		XRaiseWindow(ui_display(), add_w->xwin);
		return;
	}
	read_all();
	summarize();
	if (!*adapter || !powered) {
		ui_message(_("Add a Device"), !*adapter ? _("No Bluetooth adapter was found.") : _("Turn Bluetooth on first."));
		return;
	}
	int W = 420, H = 340;
	add_w = ui_window(_("Add a Device"), W, H, 1);
	if (!add_w)
		return;
	ui_window_icon_named(add_w, "bluetooth");
	add_w->on_destroy = add_gone;
	ui_add(add_w, UI_LABEL, 12, 12, W - 24, 30, _("Put the device in pairing mode (see its manual), then choose it "
	                                              "below and click Pair."));
	add_list = ui_add(add_w, UI_LIST, 12, 46, W - 24, H - 46 - 80, "");
	add_list->view = UI_VIEW_DETAILS;
	add_list->full_row = 1;
	add_list->sort_col = -1;
	const char *const cols[] = {_("Name"), _("Type"), _("Signal")};
	const int widths[] = {190, 110, W - 24 - 20 - 300}, right[] = {0, 0, 1};
	ui_list_columns(add_list, cols, widths, right, 3);
	add_list->on_activate = pair_clicked;
	add_status = ui_add(add_w, UI_LABEL, 12, H - 64, W - 24 - 96, 16, "");
	pair_b = ui_add(add_w, UI_BUTTON, W - 12 - 86, H - 68, 86, 23, _("Pair"));
	pair_b->on_change = pair_clicked;
	Widget *c = ui_add(add_w, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_cancel = 1;
	c->on_change = close_clicked;
	bus_call_async(BLUEZ, adapter, ADAPTER, "StartDiscovery", NULL, NULL, "");
	fill_add();
	fill_devs();
	add_w->focus = add_list;
	ui_show(add_w);
}
