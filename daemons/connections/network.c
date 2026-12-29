/* The network, through NetworkManager's D-Bus API: what's read of it (devices, saved connections, the active
 * ones), the tray's summary, and the Network Connections folder (as Windows 2000's): each wired and wireless
 * adapter and each VPN, broadband (PPPoE), mobile broadband, hotspot, bridge, bond and VLAN connection (a modem
 * isn't listed itself: its connections are), with Status (and its Details, and Repair),
 * Connect, Properties, Delete and New Connection. What NetworkManager has is read again a moment after it says
 * something changed. */
#define _GNU_SOURCE
#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Dev devs[MAX_DEVS];
int ndevs, have_nm, wifi_on;
Saved saved[MAX_SAVED];
int nsaved;
Active actives[MAX_ACTIVE];
int nactive;

static NetSummary summary;
static int saved_dirty = 1;
static UiWindow *win, *status_w;
#define STATUS_PARTS 5
static Widget *net_wireless, *net_new, *net_note;
static Widget *dev_list, *status_text[STATUS_PARTS], *dev_connect, *dev_props, *dev_delete, *dev_status, *net_tray, *status_repair;
static char status_of[128];   /* (Status: the row's device path, or its connection's) */
static int status_details;

/* a connection being made: the active connection, the one NetworkManager made for it (gone if it fails) */
static struct {
	char active[128], created[128], name[SSID_SHOWN];
	time_t since;
	int busy;   /* (from when it's asked for till it's made, or isn't) */
} pending;

static void refresh_soon(void);
static void changed(void *arg);

const char *pending_name(void)
{
	return pending.busy ? pending.name : NULL;
}

/* ---------- reading ---------- */

static int dev_kind(const Dev *d)
{
	return d->type == DT_WIRED || d->type == DT_MODEM ? NK_WIRED : d->type == DT_WIFI ? NK_WIFI : NK_NONE;
}

/* the first IPv4 address of a device, or of an active connection: "192.168.0.5/24" */
static void read_ip(const char *path, const char *iface, char *out, size_t size)
{
	char cfg[128];
	*out = 0;
	if (prop_o(NM, path, iface, "Ip4Config", cfg, sizeof cfg) != 0 || !strcmp(cfg, "/"))
		return;
	sd_bus_message *r = NULL;
	if (prop_get(NM, cfg, NM ".IP4Config", "AddressData", "aa{sv}", &r) >= 0 &&
	    sd_bus_message_enter_container(r, 'a', "a{sv}") > 0 && sd_bus_message_enter_container(r, 'a', "{sv}") > 0) {
		const char *key, *addr = NULL;
		uint32_t prefix = 0;
		while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
			if (sd_bus_message_read(r, "s", &key) < 0)
				break;
			if (!strcmp(key, "address"))
				sd_bus_message_read(r, "v", "s", &addr);
			else if (!strcmp(key, "prefix"))
				sd_bus_message_read(r, "v", "u", &prefix);
			else
				sd_bus_message_skip(r, "v");
			sd_bus_message_exit_container(r);
		}
		if (addr)
			snprintf(out, size, "%s/%u", addr, prefix);
	}
	sd_bus_message_unref(r);
}

static int by_strength(const void *a, const void *b)
{
	const Net *x = a, *y = b;
	if (x->active != y->active)
		return y->active - x->active;
	return y->strength - x->strength;
}

/* an access point's properties, in one call (there may be dozens, each read again as they change) */
static int read_ap(const char *path, Net *t)
{
	sd_bus_message *r = NULL;
	uint32_t flags = 0, wpa = 0, rsn = 0;
	int ok = call_now(&r, NM, path, "org.freedesktop.DBus.Properties", "GetAll", "s", NM ".AccessPoint") >= 0 &&
	         sd_bus_message_enter_container(r, 'a', "{sv}") > 0;
	while (ok && sd_bus_message_enter_container(r, 'e', "sv") > 0) {
		const char *key;
		sd_bus_message_read(r, "s", &key);
		if (!strcmp(key, "Ssid") && sd_bus_message_enter_container(r, 'v', "ay") > 0) {
			const void *p;
			size_t len;
			if (sd_bus_message_read_array(r, 'y', &p, &len) >= 0) {
				t->ssid.len = len < sizeof t->ssid.b ? (int)len : (int)sizeof t->ssid.b;
				memcpy(t->ssid.b, p, (size_t)t->ssid.len);
				nm_ssid_shown(&t->ssid, t->name, sizeof t->name);
			}
			sd_bus_message_exit_container(r);
		} else if (!strcmp(key, "Strength")) {
			uint8_t v = 0;
			sd_bus_message_read(r, "v", "y", &v);
			t->strength = v;
		} else if (!strcmp(key, "Flags") || !strcmp(key, "WpaFlags") || !strcmp(key, "RsnFlags"))
			sd_bus_message_read(r, "v", "u", !strcmp(key, "Flags") ? &flags : !strcmp(key, "WpaFlags") ? &wpa : &rsn);
		else
			sd_bus_message_skip(r, "v");
		sd_bus_message_exit_container(r);
	}
	sd_bus_message_unref(r);
	t->secure = (flags & 1) || wpa || rsn;
	t->wep = (flags & 1) && !wpa && !rsn;                     /* (privacy, without WPA: WEP) */
	t->enterprise = ((wpa | rsn) & 0x200) != 0;              /* (802.1X) */
	t->sae = (rsn & 0x400) && !((wpa | rsn) & 0x100);        /* (WPA3 only: no PSK) */
	t->owe = (rsn & 0x800) != 0 && !(rsn & 0x700);           /* (Enhanced Open) */
	if (t->owe)
		t->secure = 0;   /* (no key to type) */
	snprintf(t->path, sizeof t->path, "%.127s", path);
	int named = 0;
	for (int i = 0; i < t->ssid.len; i++)
		named |= t->ssid.b[i];
	return ok && named ? 0 : -1;   /* (a hidden network: no name, or only NULs, to show) */
}

/* the networks in range (all of them while Wireless Networks is open; else the one in use only, for the tray) */
static void read_aps(Dev *d)
{
	char aps[MAX_APS][128], cur[128] = "";
	int n = 0;
	sd_bus_message *r = NULL;
	prop_o(NM, d->path, DEV ".Wireless", "ActiveAccessPoint", cur, sizeof cur);
	if (strcmp(cur, "/") && *cur)   /* (first: there may be more than there's room for) */
		snprintf(aps[n++], 128, "%s", cur);
	if (wifi_open() && call_now(&r, NM, d->path, DEV ".Wireless", "GetAllAccessPoints", "") >= 0 &&
	    sd_bus_message_enter_container(r, 'a', "o") > 0) {
		const char *o;
		while (n < MAX_APS && sd_bus_message_read(r, "o", &o) > 0)
			if (strcmp(o, cur))
				snprintf(aps[n++], 128, "%s", o);
	}
	sd_bus_message_unref(r);
	d->nnets = 0;
	d->active_ssid[0] = 0, d->active_strength = 0;
	for (int i = 0; i < n; i++) {
		Net t = {0};
		if (read_ap(aps[i], &t) != 0)
			continue;
		t.active = !strcmp(aps[i], cur);
		if (t.active)
			snprintf(d->active_ssid, sizeof d->active_ssid, "%s", t.name), d->active_strength = t.strength;
		int at = -1;
		for (int k = 0; k < d->nnets; k++)
			if (nm_ssid_eq(&d->nets[k].ssid, &t.ssid))
				at = k;
		if (at < 0 && d->nnets < MAX_APS)
			d->nets[d->nnets++] = t;
		else if (at >= 0 && (t.active || (!d->nets[at].active && t.strength > d->nets[at].strength)))
			d->nets[at] = t;   /* (one entry a name: the one in use, else the strongest) */
	}
	qsort(d->nets, (size_t)d->nnets, sizeof *d->nets, by_strength);
}

/* the saved connections: each one's settings, read only when they've changed (NetworkManager says so) */
void net_read_saved(void)
{
	char conns[MAX_SAVED][128];
	int nc = prop_ao(NM, NM_SETTINGS, NM ".Settings", "Connections", conns, MAX_SAVED);
	nsaved = 0;
	saved_dirty = 0;
	for (int i = 0; i < nc; i++) {
		NmConn *c = nmc_load_light(conns[i]);
		if (!c)
			continue;
		Saved *s = &saved[nsaved++];
		memset(s, 0, sizeof *s);
		snprintf(s->path, sizeof s->path, "%.127s", conns[i]);
		snprintf(s->id, sizeof s->id, "%s", nmc_str(c, "connection", "id", ""));
		snprintf(s->type, sizeof s->type, "%s", nmc_type(c));
		snprintf(s->uuid, sizeof s->uuid, "%s", nmc_str(c, "connection", "uuid", ""));
		snprintf(s->iface, sizeof s->iface, "%s", nmc_str(c, "connection", "interface-name", ""));
		s->priority = (int)nmc_int(c, "connection", "autoconnect-priority", 0);
		s->autoconnect = (int)nmc_int(c, "connection", "autoconnect", 1);
		nmc_ssid(c, &s->ssid);
		snprintf(s->mode, sizeof s->mode, "%s", nmc_str(c, "802-11-wireless", "mode", ""));
		s->enterprise = nmc_has_section(c, "802-1x");
		/* (NetworkManager 1.46 still writes master and slave-type; controller and port-type are newer names) */
		snprintf(s->master, sizeof s->master, "%.63s", nmc_str(c, "connection", "master", nmc_str(c, "connection", "controller", "")));
		snprintf(s->port_type, sizeof s->port_type, "%.15s",
		         nmc_str(c, "connection", "slave-type", nmc_str(c, "connection", "port-type", "")));
		nmc_free(c);
	}
	bus_kick();
}

const Saved *saved_for_ssid(const NmSsid *ssid)
{
	const Saved *best = NULL;
	for (int i = 0; i < nsaved; i++)   /* (several: the one tried first, as NetworkManager would) */
		if (!strcmp(saved[i].type, "802-11-wireless") && nm_ssid_eq(&saved[i].ssid, ssid) &&
		    strcmp(saved[i].mode, "ap") && (!best || saved[i].priority > best->priority))
			best = &saved[i];
	return best;
}

const Active *active_of(const char *conn_path)
{
	for (int i = 0; i < nactive; i++)
		if (!strcmp(actives[i].conn, conn_path))
			return &actives[i];
	return NULL;
}

static void read_actives(void)
{
	char paths[MAX_ACTIVE][128];
	int n = prop_ao(NM, NM_PATH, NM, "ActiveConnections", paths, MAX_ACTIVE);
	nactive = 0;
	for (int i = 0; i < n; i++) {
		Active *a = &actives[nactive];
		memset(a, 0, sizeof *a);
		snprintf(a->path, sizeof a->path, "%.127s", paths[i]);
		if (prop_o(NM, a->path, NM ".Connection.Active", "Connection", a->conn, sizeof a->conn) != 0)
			continue;
		prop_u(NM, a->path, NM ".Connection.Active", "State", &a->state);
		char d[1][128];
		if (prop_ao(NM, a->path, NM ".Connection.Active", "Devices", d, 1) > 0)
			snprintf(a->dev, sizeof a->dev, "%s", d[0]);
		nactive++;
	}
}

static void read_all(void)
{
	char paths[128][128];   /* (every container and virtual machine has one too: the adapters may come after them) */
	have_nm = 0;
	ndevs = 0;
	sd_bus *b = bus_system();
	sd_bus_message *r = NULL;
	int n = 0;
	if (b && call_now(&r, NM, NM_PATH, NM, "GetDevices", "") >= 0) {
		have_nm = 1;
		if (sd_bus_message_enter_container(r, 'a', "o") > 0) {
			const char *o;
			while (n < 128 && sd_bus_message_read(r, "o", &o) > 0)
				snprintf(paths[n++], 128, "%s", o);
		}
	}
	sd_bus_message_unref(r);
	int on = 0;
	r = NULL;
	if (have_nm && prop_get(NM, NM_PATH, NM, "WirelessEnabled", "b", &r) >= 0 && sd_bus_message_read(r, "b", &on) > 0)
		wifi_on = on;
	sd_bus_message_unref(r);
	for (int i = 0; i < n && ndevs < MAX_DEVS; i++) {
		Dev *d = &devs[ndevs];
		memset(d, 0, sizeof *d);
		snprintf(d->path, sizeof d->path, "%.127s", paths[i]);
		if (prop_u(NM, d->path, DEV, "DeviceType", &d->type) != 0 ||
		    (d->type != DT_WIRED && d->type != DT_WIFI && d->type != DT_MODEM))
			continue;   /* (wired, wireless and modems only: not the loopback, bridges, VPNs...) */
		prop_s(NM, d->path, DEV, "Interface", d->iface, sizeof d->iface);
		prop_s(NM, d->path, DEV, "HwAddress", d->hw, sizeof d->hw);
		prop_u(NM, d->path, DEV, "State", &d->state);
		if (prop_o(NM, d->path, DEV, "ActiveConnection", d->active, sizeof d->active) == 0 && strcmp(d->active, "/"))
			prop_s(NM, d->active, NM ".Connection.Active", "Id", d->conn_id, sizeof d->conn_id);
		else
			d->active[0] = 0;
		if (d->type == DT_WIRED)
			prop_u(NM, d->path, DEV ".Wired", "Speed", &d->speed);
		else if (d->type == DT_WIFI) {
			uint32_t kbps = 0;
			prop_u(NM, d->path, DEV ".Wireless", "Bitrate", &kbps);
			d->speed = kbps / 1000;
			read_aps(d);
		}
		if (d->state == ST_ACTIVATED)
			read_ip(d->path, DEV, d->ip4, sizeof d->ip4);
		ndevs++;
	}
	if (!have_nm)
		iwd_read();
	else
		have_iwd = 0;   /* (its timer, if it was there, reads once more and isn't set again) */
	if (have_nm && (win || wifi_open())) {   /* (the windows': the tray needs none of this) */
		read_actives();
		if (saved_dirty)
			net_read_saved();
		for (int i = 0; popup_shows(TRAY_NET) && i < nsaved; i++) {   /* (it says the VPNs' addresses) */
			Active *a = saved_is_vpn(&saved[i]) ? (Active *)active_of(saved[i].path) : NULL;
			if (a && a->state == 2)
				read_ip(a->path, NM ".Connection.Active", a->ip4, sizeof a->ip4);
		}
	}
	bus_kick();
}

/* the tray's picture and tooltip: the connection the computer is using (a wired one first, as NetworkManager
   prefers it) */
static void summarize(void)
{
	memset(&summary, 0, sizeof summary);
	summary.available = have_nm || have_iwd;
	summary.iwd = !have_nm && have_iwd;
	summary.wifi_enabled = wifi_on;
	const Dev *use = NULL;
	for (int i = 0; i < ndevs; i++) {
		summary.wifi_present |= devs[i].type == DT_WIFI;
		if (devs[i].state == ST_ACTIVATED && (!use || (use->type == DT_WIFI && devs[i].type == DT_WIRED)))
			use = &devs[i];
	}
	if (!summary.available)
		return;
	if (!use) {
		snprintf(summary.tip, sizeof summary.tip, "%s", airplane_mode() ? _("Airplane mode is on")
		                                                : summary.wifi_present && !wifi_on ? _("Wi-Fi is off")
		                                                : _("Not connected"));
		return;
	}
	summary.kind = dev_kind(use);
	summary.strength = use->active_strength;
	if (use->type == DT_WIFI && *use->active_ssid)
		snprintf(summary.tip, sizeof summary.tip, _("Wireless Network Connection (%s)\nSignal strength: %d%%"),
		         use->active_ssid, use->active_strength);
	else if (use->type == DT_WIFI)   /* (a hotspot: no access point but itself) */
		snprintf(summary.tip, sizeof summary.tip, _("Wireless Network Connection (%s)"), use->conn_id);
	else if (use->type == DT_MODEM)
		snprintf(summary.tip, sizeof summary.tip, _("Mobile Broadband (%s)"), use->conn_id);
	else if (use->speed)
		snprintf(summary.tip, sizeof summary.tip, _("Local Area Connection\nSpeed: %u Mbps"), use->speed);
	else
		snprintf(summary.tip, sizeof summary.tip, "%s", _("Local Area Connection"));
}

const NetSummary *net_summary(void)
{
	return &summary;
}

Dev *wifi_dev(void)
{
	for (int i = 0; i < ndevs; i++)
		if (devs[i].type == DT_WIFI)
			return &devs[i];
	return NULL;
}

Dev *find_dev(const char *path)
{
	for (int i = 0; i < ndevs; i++)
		if (!strcmp(devs[i].path, path))
			return &devs[i];
	return NULL;
}

/* ---------- Network Connections: its rows (adapters, then the connections of their own) ---------- */

typedef struct {
	int dev;     /* (an adapter: its index; else -1) */
	int saved;   /* (a VPN, PPPoE or hotspot connection: its index in saved[]) */
	char path[128];   /* (the adapter's or the connection's: the indexes are found again by it) */
} Row;

static Row rows[MAX_DEVS + MAX_SAVED];
static int nrows;

static int own_row(const Saved *s)
{
	static const char *const own[] = {"vpn", "wireguard", "pppoe", "gsm", "cdma", "bridge", "bond", "vlan"};
	for (size_t i = 0; i < sizeof own / sizeof *own; i++)
		if (!strcmp(s->type, own[i]))
			return 1;
	return !strcmp(s->type, "802-11-wireless") && !strcmp(s->mode, "ap");
}

const char *net_kind_label(const char *type)
{
	static const struct { const char *type, *label; } k[] = {
	    {"vpn", N_("VPN")}, {"wireguard", N_("WireGuard VPN")}, {"pppoe", N_("Broadband (PPPoE)")},
	    {"gsm", N_("Mobile Broadband")}, {"cdma", N_("Mobile Broadband")}, {"bridge", N_("Network Bridge")},
	    {"bond", N_("Bond")}, {"vlan", N_("VLAN")}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (!strcmp(type, k[i].type))
			return _(k[i].label);
	return _("Wi-Fi hotspot");
}

/* a port of that bridge or bond (named by its UUID or its interface, as NetworkManager allows both) */
int saved_is_port(const Saved *s, const char *master_uuid, const char *master_iface)
{
	return *s->master && ((*master_uuid && !strcmp(s->master, master_uuid)) ||
	                      (master_iface && *master_iface && !strcmp(s->master, master_iface)));
}

static const char *dev_name(const Dev *d, char *out, size_t n)
{
	int k = 0, same = 0;
	for (int i = 0; i < ndevs; i++)
		if (devs[i].type == d->type) {
			same++;
			if (&devs[i] == d)
				k = same;
		}
	const char *base = d->type == DT_WIFI ? _("Wireless Network Connection") : _("Local Area Connection");
	if (k > 1)
		snprintf(out, n, "%s %d", base, k);
	else
		snprintf(out, n, "%s", base);
	return out;
}

static const char *dev_state(const Dev *d)
{
	if (d->type == DT_WIFI && !wifi_on)
		return _("Disabled");
	if (d->state == ST_ACTIVATED)
		return _("Connected");
	if (d->state > ST_DISCONNECTED && d->state < ST_ACTIVATED)
		return _("Connecting...");
	if (d->state == ST_UNAVAILABLE && d->type == DT_WIRED)
		return _("Network cable unplugged");
	return _("Disconnected");
}

static const char *saved_kind(const Saved *s)
{
	return net_kind_label(s->type);
}

static const char *saved_state(const Saved *s)
{
	const Active *a = active_of(s->path);
	return !a ? _("Disconnected") : a->state == 2 ? _("Connected") : a->state == 1 ? _("Connecting...") : _("Disconnecting...");
}

/* row i, its indexes as they are now (what's read again may have moved, or lost, its adapter or connection) */
static const Row *row_at(int i)
{
	if (i < 0 || i >= nrows)
		return NULL;
	Row *r = &rows[i];
	if (r->dev >= 0) {
		const Dev *d = find_dev(r->path);
		if (!d)
			return NULL;
		r->dev = (int)(d - devs);
		return r;
	}
	for (int k = 0; k < nsaved; k++)
		if (!strcmp(saved[k].path, r->path)) {
			r->saved = k;
			return r;
		}
	return NULL;
}

static void draw_row_icon(Widget *wd, Surface *s)
{
	const Row *r = row_at(wd->value);
	if (!r)
		return;
	if (r->dev >= 0) {
		const Dev *d = &devs[r->dev];
		icon_network(s, wd->x, wd->y, wd->icon_size, dev_kind(d), d->active_strength, d->state != ST_ACTIVATED);
		return;
	}
	const Saved *sv = &saved[r->saved];
	const Active *a = active_of(sv->path);
	int wireless = !strcmp(sv->type, "802-11-wireless");
	icon_network(s, wd->x, wd->y, wd->icon_size, wireless ? NK_WIFI : NK_WIRED, 100, !a || a->state != 2);
	if (saved_is_vpn(sv))
		icons_show(s, "dialog-password", wd->x + wd->icon_size / 2, wd->y + wd->icon_size / 2, wd->icon_size / 2);
}

static const Row *chosen(void)
{
	return row_at(dev_list ? dev_list->value : -1);
}

static int row_busy(const Row *r)   /* (connected, or on its way) */
{
	if (r->dev >= 0) {
		const Dev *d = &devs[r->dev];
		return d->state == ST_ACTIVATED || (d->state > ST_DISCONNECTED && d->state < ST_ACTIVATED);
	}
	return active_of(saved[r->saved].path) != NULL;
}

static void buttons_state(void)
{
	const Row *r = chosen();
	ui_set_text(dev_connect, r && row_busy(r) ? _("Disconnect") : _("Connect"));
	const Dev *d = r && r->dev >= 0 ? &devs[r->dev] : NULL;
	dev_connect->disabled = !r || (d && d->type == DT_WIFI && !wifi_on) ||
	                        (d && d->type == DT_WIRED && d->state == ST_UNAVAILABLE);
	dev_status->disabled = dev_props->disabled = !r;
	dev_delete->disabled = !r || r->dev >= 0;
}

static void fill_devs(void)
{
	if (!win)
		return;
	static char text[MAX_DEVS + MAX_SAVED][400];
	const char *items[MAX_DEVS + MAX_SAVED] = {0};
	char keep[128] = "";
	int was = dev_list->value;   /* (the same one chosen again: by its path, as rows come and go) */
	if (was >= 0 && was < nrows)
		snprintf(keep, sizeof keep, "%s", rows[was].path);
	nrows = 0;
	for (int i = 0; i < ndevs; i++)
		if (devs[i].type != DT_MODEM) {   /* (a modem: its connections are the rows) */
			rows[nrows] = (Row){i, -1, ""};
			snprintf(rows[nrows++].path, sizeof rows->path, "%.127s", devs[i].path);
		}
	for (int i = 0; i < nsaved; i++)
		if (own_row(&saved[i])) {
			rows[nrows] = (Row){-1, i, ""};
			snprintf(rows[nrows++].path, sizeof rows->path, "%.127s", saved[i].path);
		}
	int sel = -1;
	for (int i = 0; i < nrows; i++) {
		char name[96], state[200];
		const Row *r = &rows[i];
		if (r->dev >= 0) {
			const Dev *d = &devs[r->dev];
			if (d->state == ST_ACTIVATED && *d->conn_id)
				snprintf(state, sizeof state, "%s (%s)", dev_state(d), d->conn_id);
			else
				snprintf(state, sizeof state, "%s", dev_state(d));
			snprintf(text[i], sizeof text[i], "%s\t%s\t%s\t%s", dev_name(d, name, sizeof name),
			         d->type == DT_WIFI ? _("Wireless") : _("LAN"), state, d->iface);
			if (!strcmp(keep, d->path))
				sel = i;
		} else {
			const Saved *s = &saved[r->saved];
			const Active *a = active_of(s->path);
			const Dev *d = a ? find_dev(a->dev) : NULL;
			/* (a bridge, bond or VLAN makes its own interface: not one of the adapters) */
			const char *ifn = d ? d->iface : a && *s->iface ? s->iface : "";
			snprintf(text[i], sizeof text[i], "%s\t%s\t%s\t%s", s->id, saved_kind(s), saved_state(s), ifn);
			if (!strcmp(keep, s->path))
				sel = i;
		}
		items[i] = text[i];
	}
	int had = dev_list->value;
	ui_list_refill(dev_list, items, nrows);
	dev_list->value = sel >= 0 ? sel : had >= 0 && had < nrows ? had : nrows ? 0 : -1;
	buttons_state();
	net_wireless->disabled = !wifi_dev();
	net_new->disabled = !have_nm;
	net_note->hidden = have_nm;
	ui_redraw(win);
}

/* ---------- Status ---------- */

static void addr_lines(const char *cfg, const char *iface, char *t, size_t n, int *k)
{
	/* an IPConfig's addresses, gateway and DNS servers, a line each */
	sd_bus_message *r = NULL;
	int six = strstr(iface, "IP6") != NULL;
	if (prop_get(NM, cfg, iface, "AddressData", "aa{sv}", &r) >= 0 &&
	    sd_bus_message_enter_container(r, 'a', "a{sv}") > 0) {
		while (sd_bus_message_enter_container(r, 'a', "{sv}") > 0) {
			const char *key, *addr = NULL;
			uint32_t prefix = 0;
			while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
				sd_bus_message_read(r, "s", &key);
				if (!strcmp(key, "address"))
					sd_bus_message_read(r, "v", "s", &addr);
				else if (!strcmp(key, "prefix"))
					sd_bus_message_read(r, "v", "u", &prefix);
				else
					sd_bus_message_skip(r, "v");
				sd_bus_message_exit_container(r);
			}
			sd_bus_message_exit_container(r);
			if (!addr || *k >= (int)n)
				continue;
			if (six)
				*k += snprintf(t + *k, n - (size_t)*k, _("IPv6 address: %s/%u\n"), addr, prefix);
			else {
				char mask[32];
				nm_prefix_mask((int)prefix, mask, sizeof mask);
				*k += snprintf(t + *k, n - (size_t)*k, _("IP address: %s\nSubnet mask: %s\n"), addr, mask);
			}
		}
	}
	sd_bus_message_unref(r);
	char gw[64] = "";
	prop_s(NM, cfg, iface, "Gateway", gw, sizeof gw);
	if (*gw && *k < (int)n)
		*k += snprintf(t + *k, n - (size_t)*k, six ? _("IPv6 gateway: %s\n") : _("Default gateway: %s\n"), gw);
	r = NULL;   /* (the DNS servers: NameserverData's text when it has it) */
	if (prop_get(NM, cfg, iface, "NameserverData", "aa{sv}", &r) >= 0 &&
	    sd_bus_message_enter_container(r, 'a', "a{sv}") > 0) {
		int first = 1;
		while (sd_bus_message_enter_container(r, 'a', "{sv}") > 0) {
			const char *key, *addr = NULL;
			while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
				sd_bus_message_read(r, "s", &key);
				if (!strcmp(key, "address"))
					sd_bus_message_read(r, "v", "s", &addr);
				else
					sd_bus_message_skip(r, "v");
				sd_bus_message_exit_container(r);
			}
			sd_bus_message_exit_container(r);
			if (addr && *k < (int)n) {
				*k += snprintf(t + *k, n - (size_t)*k, first ? _("DNS servers: %s\n") : "                     %s\n", addr);
				first = 0;
			}
		}
	}
	sd_bus_message_unref(r);
}

/* Status' text, in as many labels one under the other as it takes: one holds 511 bytes, and the details are longer.
   Each has whole lines */
static void status_say(const char *t)
{
	int y = 28;
	for (int i = 0; i < STATUS_PARTS; i++) {
		Widget *l = status_text[i];
		size_t n = strlen(t), cut = n;
		if (n >= sizeof l->text)
			for (cut = sizeof l->text - 1; cut > 1 && t[cut] != '\n';)
				cut--;
		char part[sizeof l->text];
		snprintf(part, sizeof part, "%.*s", (int)cut, t);
		ui_set_text(l, part);
		l->hidden = !cut;
		l->y = y, l->h = cut ? ui_label_h(part, l->w) : 0;
		y += l->h - 2;   /* (the 2 it has under its last line) */
		t += cut + (t[cut] == '\n');
	}
}

static void show_status(void)
{
	char t[2400], name[160], line[300];
	int k = 0;
	Dev *d = find_dev(status_of);
	const Saved *sv = NULL;
	for (int i = 0; !d && i < nsaved; i++)
		if (!strcmp(saved[i].path, status_of))
			sv = &saved[i];
	if (!d && !sv) {
		ui_close(status_w);
		return;
	}
	const Active *a = sv ? active_of(sv->path) : NULL;
	if (sv && a)
		d = find_dev(a->dev);
	k += snprintf(t + k, sizeof t - (size_t)k, "%s\n\n", sv ? sv->id : dev_name(d, name, sizeof name));
	int up = sv ? a && a->state == 2 : d->state == ST_ACTIVATED;
	k += snprintf(t + k, sizeof t - (size_t)k, _("Status: %s\n"), sv ? saved_state(sv) : dev_state(d));
	if (up && d && !sv) {
		if (d->type == DT_WIFI && *d->active_ssid) {
			k += snprintf(t + k, sizeof t - (size_t)k, _("Network: %s\n"), d->active_ssid);
			k += snprintf(t + k, sizeof t - (size_t)k, _("Signal strength: %d%%\n"), d->active_strength);
		}
		if (d->speed)
			k += snprintf(t + k, sizeof t - (size_t)k, _("Speed: %u Mbps\n"), d->speed);
	}
	if (up) {
		/* (the active connection's own addresses: a VPN's, or the adapter's) */
		char cfg[128], ap[128];
		snprintf(ap, sizeof ap, "%s", a ? a->path : d ? d->active : "");
		k += snprintf(t + k, sizeof t - (size_t)k, "\n");
		if (*ap && prop_o(NM, ap, NM ".Connection.Active", "Ip4Config", cfg, sizeof cfg) == 0 && strcmp(cfg, "/"))
			addr_lines(cfg, NM ".IP4Config", t, sizeof t, &k);
		if (status_details && *ap && prop_o(NM, ap, NM ".Connection.Active", "Ip6Config", cfg, sizeof cfg) == 0 &&
		    strcmp(cfg, "/") && k < (int)sizeof t)
			addr_lines(cfg, NM ".IP6Config", t, sizeof t, &k);
		if (status_details && *ap && k < (int)sizeof t &&
		    prop_o(NM, ap, NM ".Connection.Active", "Dhcp4Config", cfg, sizeof cfg) == 0 && strcmp(cfg, "/")) {
			/* (the DHCP server, and when the lease runs out) */
			sd_bus_message *r = NULL;
			if (prop_get(NM, cfg, NM ".DHCP4Config", "Options", "a{sv}", &r) >= 0 &&
			    sd_bus_message_enter_container(r, 'a', "{sv}") > 0) {
				const char *key, *v;
				while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
					sd_bus_message_read(r, "s", &key);
					if (!strcmp(key, "dhcp_server_identifier") && sd_bus_message_read(r, "v", "s", &v) > 0 && k < (int)sizeof t)
						k += snprintf(t + k, sizeof t - (size_t)k, _("DHCP server: %s\n"), v);
					else if (!strcmp(key, "expiry") && sd_bus_message_read(r, "v", "s", &v) > 0 && k < (int)sizeof t) {
						time_t e = (time_t)atoll(v);
						char when[64];
						strftime(when, sizeof when, "%x %X", localtime(&e));
						k += snprintf(t + k, sizeof t - (size_t)k, _("Lease expires: %s\n"), when);
					} else
						sd_bus_message_skip(r, "v");
					sd_bus_message_exit_container(r);
				}
			}
			sd_bus_message_unref(r);
		}
	}
	if (d && k < (int)sizeof t) {
		snprintf(line, sizeof line, _("\nAdapter: %s (%s)"), d->iface, *d->hw ? d->hw : "-");
		snprintf(t + k, sizeof t - (size_t)k, "%s", line);
	}
	status_say(t);
	if (status_repair)
		status_repair->disabled = !up || sv;
	ui_redraw(status_w);
}

static void status_gone(UiWindow *uw)
{
	(void)uw;
	status_w = NULL;
	status_repair = NULL;
}

static void close_clicked(Widget *w)
{
	ui_close(w->win);
}

static void details_clicked(Widget *w)
{
	status_details = !status_details;
	ui_set_text(w, status_details ? _("Fewer Details") : _("Details..."));
	show_status();
}

/* Repair (as Windows XP's): the connection made again, which asks DHCP for its address afresh */
static void repair_clicked(Widget *w)
{
	(void)w;
	Dev *d = find_dev(status_of);
	char conn[128];
	if (!d || !*d->active || prop_o(NM, d->active, NM ".Connection.Active", "Connection", conn, sizeof conn) != 0)
		return;
	agent_user_connects(conn);
	bus_call_async(NM, NM_PATH, NM, "ActivateConnection", done_msg, NULL, "ooo", conn, d->path, "/");
	ui_message(_("Repair"), _("The connection is being made again. It may take a few seconds."));
}

static void status_open(const char *what, const char *title)
{
	if (status_w)
		ui_close(status_w);
	snprintf(status_of, sizeof status_of, "%s", what);
	status_details = 0;
	int W = 340, H = 420;
	status_w = ui_window(title, W, H, 1);
	if (!status_w)
		return;
	ui_window_icon_named(status_w, "preferences-system-network");
	status_w->on_destroy = status_gone;
	ui_add(status_w, UI_GROUP, 12, 8, W - 24, H - 8 - 48, _("Connection"));
	for (int i = 0; i < STATUS_PARTS; i++)
		status_text[i] = ui_add(status_w, UI_LABEL, 24, 28, W - 48, 16, "");
	Widget *det = ui_add(status_w, UI_BUTTON, 12, H - 35, 90, 23, _("Details..."));
	det->on_change = details_clicked;
	status_repair = ui_add(status_w, UI_BUTTON, 108, H - 35, 75, 23, _("Repair"));
	status_repair->on_change = repair_clicked;
	Widget *c = ui_add(status_w, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_default = c->is_cancel = 1;
	c->on_change = close_clicked;
	show_status();
	ui_show(status_w);
}

/* ---------- refreshing ---------- */

void net_windows_refill(void)
{
	fill_devs();
	wifi_fill();
	wifi_prefs_fill();
	popup_fill(TRAY_NET);
	if (status_w)
		show_status();
}

static void refreshed(void *arg)
{
	(void)arg;
	read_all();
	summarize();
	/* a connection being made: did it work? */
	if (*pending.active) {
		uint32_t st = 0;
		int gone = prop_u(NM, pending.active, NM ".Connection.Active", "State", &st) != 0;
		for (int i = 0; gone && i < nactive; i++)   /* (not read this time: gone only if it isn't listed either) */
			gone = strcmp(actives[i].path, pending.active) != 0;
		if (agent_asking())   /* (a password's being typed: the minute starts again once it's given) */
			pending.since = time(NULL);
		if (st == 2)   /* (activated) */
			pending.active[0] = 0, pending.busy = 0;
		else if (gone || st == 4 || time(NULL) - pending.since > 60) {   /* (deactivated, or it's given up) */
			char t[300];
			snprintf(t, sizeof t, _("Couldn't connect to %s. If it asks for a password, check that it was typed "
			                        "correctly, then try again."), pending.name);
			if (*pending.created)   /* (the one made for it, with the wrong password: gone) */
				bus_call_async(NM, pending.created, NM ".Settings.Connection", "Delete", NULL, NULL, "");
			pending.active[0] = 0, pending.busy = 0;
			ui_message(_("Wireless Networks"), t);
		}
	}
	if (pending.busy && !*pending.active) {   /* (asked for: nothing may come of it) */
		pending.busy = time(NULL) - pending.since <= 5;
		ui_timer_cancel(changed, NULL);
		ui_timer(1000, changed, NULL);
	}
	net_windows_refill();
	tray_changed(TRAY_NET);
}

void net_read_now(void) { refreshed(NULL); }

static void refresh_soon(void)
{
	ui_timer_cancel(refreshed, NULL);
	ui_timer(win || wifi_open() ? 250 : 1000, refreshed, NULL);   /* (the tray alone: a signal's ups and downs can wait) */
}

void net_refresh(void)
{
	saved_dirty = 1;
	refresh_soon();
}

static void changed(void *arg)
{
	(void)arg;
	refresh_soon();
}

static int settings_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)m, (void)ud, (void)err;
	net_refresh();
	return 0;
}

/* NetworkManager stopped, or started (again): its connections have other paths then, and it doesn't say they're new */
static void nm_owner(int here, void *ud)
{
	(void)here, (void)ud;
	net_refresh();
}

static void pending_tick(void *arg)
{
	(void)arg;
	if (*pending.active) {
		refreshed(NULL);
		ui_timer(2000, pending_tick, NULL);
	}
}

void pending_start(const char *active, const char *created, const char *name)
{
	snprintf(pending.active, sizeof pending.active, "%s", active ? active : "");
	snprintf(pending.created, sizeof pending.created, "%s", created ? created : "");
	if (name)
		snprintf(pending.name, sizeof pending.name, "%s", name);
	pending.since = time(NULL);
	pending.busy = active || created || name;
	ui_timer_cancel(pending_tick, NULL);
	if (*pending.active)
		ui_timer(2000, pending_tick, NULL);
	refresh_soon();
}

void net_start(void)
{
	static int started;
	if (started)
		return;
	started = 1;
	sd_bus *b = bus_system();
	if (!b)
		return;
	/* (any property of NetworkManager's, its devices', access points' or connections': read again) */
	bus_on_changed(NM, NULL, NM, changed, NULL);
	bus_on_changed(NM, NULL, DEV, changed, NULL);
	bus_on_changed(NM, NULL, DEV ".Wireless", changed, NULL);
	bus_on_changed(NM, NULL, NM ".AccessPoint", changed, NULL);
	bus_on_changed(NM, NULL, NM ".Connection.Active", changed, NULL);
	/* (the saved connections: added, removed, changed) */
	sd_bus_match_signal(b, NULL, NM, NM_SETTINGS, NM ".Settings", "NewConnection", settings_changed, NULL);
	sd_bus_match_signal(b, NULL, NM, NM_SETTINGS, NM ".Settings", "ConnectionRemoved", settings_changed, NULL);
	sd_bus_match_signal(b, NULL, NM, NULL, NM ".Settings.Connection", "Updated", settings_changed, NULL);
	bus_on_owner(NM, nm_owner, NULL);
	iwd_watch();
	read_all();
	summarize();
}

/* ---------- connecting ---------- */

void done_msg(const char *error, void *arg)
{
	if (error) {
		char t[600];
		snprintf(t, sizeof t, _("It couldn't be done:\n%s"), error);
		ui_message(arg ? (const char *)arg : _("Network Connections"), t);
	}
	refresh_soon();
}

void net_agent_start(void)
{
	agent_start();
	iwd_agent_start();
}

void net_set_wifi(int on)
{
	if (have_iwd) {
		iwd_set_powered(on, 0);
		return;
	}
	prop_set_b(NM, NM_PATH, NM, "WirelessEnabled", on, done_msg, (void *)_("Wireless Networks"));
}

void net_set_radios(int on)
{
	if (have_iwd)
		iwd_set_powered(on, 1);
	if (!have_nm)
		return;
	prop_set_b(NM, NM_PATH, NM, "WirelessEnabled", on, NULL, NULL);
	prop_set_b(NM, NM_PATH, NM, "WwanEnabled", on, NULL, NULL);
}

/* ---------- Network Connections ---------- */

static void win_gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
	if (status_w)
		ui_close(status_w);
}

static void row_status(const Row *r)
{
	char title[200], name[96];
	if (r->dev >= 0) {
		snprintf(title, sizeof title, _("%s Status"), dev_name(&devs[r->dev], name, sizeof name));
		status_open(devs[r->dev].path, title);
	} else {
		snprintf(title, sizeof title, _("%s Status"), saved[r->saved].id);
		status_open(saved[r->saved].path, title);
	}
}

static void row_connect(const Row *r)
{
	if (r->dev >= 0) {
		Dev *d = &devs[r->dev];
		if (row_busy(r)) {
			pending.active[0] = 0;
			bus_call_async(NM, d->path, DEV, "Disconnect", done_msg, NULL, "");
		} else if (d->type == DT_WIFI)
			wifi_window_open();
		else   /* (a wired one: NetworkManager picks its connection) */
			bus_call_async(NM, NM_PATH, NM, "ActivateConnection", done_msg, NULL, "ooo", "/", d->path, "/");
		return;
	}
	saved_toggle(&saved[r->saved]);
}

int saved_is_vpn(const Saved *s)
{
	return !strcmp(s->type, "vpn") || !strcmp(s->type, "wireguard");
}

void saved_toggle(const Saved *s)
{
	const Active *a = active_of(s->path);
	if (a)
		bus_call_async(NM, NM_PATH, NM, "DeactivateConnection", done_msg, NULL, "o", a->path);
	else {
		const Dev *w = wifi_dev();   /* (a hotspot: on the wireless adapter) */
		const char *dev = !strcmp(s->type, "802-11-wireless") && w ? w->path : "/";
		agent_user_connects(s->path);
		bus_call_async(NM, NM_PATH, NM, "ActivateConnection", done_msg, NULL, "ooo", s->path, dev, "/");
	}
}

/* a wired adapter's Properties: the connection it's using, else one it could use, else a new one for it */
static void wired_props(const Dev *d)
{
	char conn[128] = "", avail[4][128];
	if (*d->active && prop_o(NM, d->active, NM ".Connection.Active", "Connection", conn, sizeof conn) == 0 && *conn) {
		props_open(conn);
		return;
	}
	if (prop_ao(NM, d->path, DEV, "AvailableConnections", avail, 4) > 0) {
		props_open(avail[0]);
		return;
	}
	for (int i = 0; i < nsaved; i++)   /* (one saved for it, or for any wired adapter, it can't use now) */
		if (!strcmp(saved[i].type, "802-3-ethernet") && !*saved[i].master &&   /* (not a bridge's port) */
		    (!*saved[i].iface || !strcmp(saved[i].iface, d->iface))) {
			props_open(saved[i].path);
			return;
		}
	char name[96];
	NmConn *c = nmc_new("802-3-ethernet", dev_name(d, name, sizeof name));
	if (!c)
		return;
	nmc_set_str(c, "connection", "interface-name", d->iface);
	nmc_set_str(c, "ipv4", "method", "auto");
	nmc_set_str(c, "ipv6", "method", "auto");
	props_open_new(c, 0, NULL, NULL);
}

static void row_props(const Row *r)
{
	if (r->dev < 0)
		props_open(saved[r->saved].path);
	else if (devs[r->dev].type == DT_WIFI)
		wifi_prefs_open();
	else
		wired_props(&devs[r->dev]);
}

static void deleted(int yes, void *arg)
{
	char *path = arg;
	if (yes) {
		const Saved *m = NULL;
		for (int i = 0; i < nsaved; i++)
			if (!strcmp(saved[i].path, path))
				m = &saved[i];
		if (m && (!strcmp(m->type, "bridge") || !strcmp(m->type, "bond")))   /* (its ports go with it) */
			for (int i = 0; i < nsaved; i++)
				if (saved_is_port(&saved[i], m->uuid, m->iface))
					bus_call_async(NM, saved[i].path, NM ".Settings.Connection", "Delete", NULL, NULL, "");
		bus_call_async(NM, path, NM ".Settings.Connection", "Delete", done_msg, NULL, "");
	}
	free(path);
}

static void row_delete(const Row *r)
{
	if (r->dev >= 0)
		return;
	char t[300];
	snprintf(t, sizeof t, _("Are you sure you want to delete the connection %s?"), saved[r->saved].id);
	char *path = strdup(saved[r->saved].path);
	if (path)
		ui_confirm(_("Confirm Connection Delete"), t, "dialog-question", _("Yes"), _("No"), deleted, path);
}

static void status_clicked(Widget *w)
{
	(void)w;
	const Row *r = chosen();
	if (r)
		row_status(r);
}

static void connect_clicked(Widget *w)
{
	(void)w;
	const Row *r = chosen();
	if (r)
		row_connect(r);
}

static void props_clicked(Widget *w)
{
	(void)w;
	const Row *r = chosen();
	if (r)
		row_props(r);
}

static void delete_clicked(Widget *w)
{
	(void)w;
	const Row *r = chosen();
	if (r)
		row_delete(r);
}

static void row_picked(Widget *w)
{
	(void)w;
	buttons_state();
	ui_redraw(win);
}

/* double-click: Status of a connected one, else connect it (as Windows did) */
static void row_activated(Widget *w)
{
	(void)w;
	const Row *r = chosen();
	if (r && row_busy(r))
		row_status(r);
	else if (r)
		row_connect(r);
}

enum { C_STATUS = 1, C_CONNECT, C_PROPS, C_DELETE, C_NEW };

static void context_chosen(UiWindow *uw, int id)
{
	(void)uw;
	const Row *r = chosen();
	if (id == C_NEW)
		newconn_open(win);
	else if (r && id == C_STATUS)
		row_status(r);
	else if (r && id == C_CONNECT)
		row_connect(r);
	else if (r && id == C_PROPS)
		row_props(r);
	else if (r && id == C_DELETE)
		row_delete(r);
}

static void row_context(Widget *w, int item, int x, int y)
{
	if (item >= 0) {
		w->value = item;
		row_picked(w);
	}
	const Row *r = chosen();
	if (item < 0 || !r) {
		UiMenuItem m[] = {{.label = _("New Connection..."), .id = C_NEW}};
		ui_menu(win, m, 1, x, y, context_chosen);
		return;
	}
	UiMenuItem m[] = {
	    {.label = row_busy(r) ? _("Disconnect") : _("Connect"), .id = C_CONNECT, .bold = !row_busy(r), .disabled = dev_connect->disabled},
	    {.label = _("Status"), .id = C_STATUS, .bold = row_busy(r)},
	    {.separator = 1},
	    {.label = _("Delete"), .id = C_DELETE, .disabled = r->dev >= 0},
	    {.separator = 1},
	    {.label = _("Properties"), .id = C_PROPS},
	};
	ui_menu(win, m, 6, x, y, context_chosen);
}

static void new_clicked(Widget *w)
{
	(void)w;
	newconn_open(win);
}

static void wireless_clicked(Widget *w)
{
	(void)w;
	wifi_window_open();
}

static void net_tray_toggled(Widget *w)
{
	tray_icon_set(TRAY_NET, w->value);
}

void net_window_open(void)
{
	refreshed(NULL);   /* (every open window filled again from it) */
	if (have_iwd) {   /* (iwd's Wi-Fi is all there is to show) */
		wifi_window_open();
		return;
	}
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	int W = 580, H = 400;
	win = ui_window(_("Network Connections"), W, H, 1);
	if (!win)
		return;
	ui_window_icon_named(win, "preferences-system-network");
	win->on_destroy = win_gone;
	dev_list = ui_add(win, UI_LIST, 12, 12, W - 24, H - 12 - 118, "");
	dev_list->view = UI_VIEW_DETAILS;
	dev_list->full_row = 1;
	dev_list->sort_col = -1;
	dev_list->draw = draw_row_icon;
	const char *const cols[] = {_("Name"), _("Type"), _("Status"), _("Device")};
	const int widths[] = {190, 120, 170, W - 24 - 20 - 480}, right[] = {0, 0, 0, 0};
	ui_list_columns(dev_list, cols, widths, right, 4);
	dev_list->on_change = row_picked;
	dev_list->on_activate = row_activated;
	dev_list->on_context = row_context;
	int y = H - 98;
	dev_status = ui_add(win, UI_BUTTON, 12, y, 80, 23, _("Status"));
	dev_status->on_change = status_clicked;
	dev_connect = ui_add(win, UI_BUTTON, 98, y, 80, 23, _("Connect"));
	dev_connect->on_change = connect_clicked;
	dev_props = ui_add(win, UI_BUTTON, 184, y, 80, 23, _("Properties"));
	dev_props->on_change = props_clicked;
	dev_delete = ui_add(win, UI_BUTTON, 270, y, 80, 23, _("Delete"));
	dev_delete->on_change = delete_clicked;
	net_new = ui_add(win, UI_BUTTON, W - 12 - 144, y, 144, 23, _("New Connection..."));
	net_new->on_change = new_clicked;
	net_wireless = ui_add(win, UI_BUTTON, W - 12 - 144, y + 29, 144, 23, _("Wireless Networks..."));
	net_wireless->on_change = wireless_clicked;
	net_tray = ui_add(win, UI_CHECK, 12, y + 32, W - 24 - 154, 18, _("Show the network icon on the taskbar"));
	net_tray->value = tray_icon_on(TRAY_NET);
	net_tray->on_change = net_tray_toggled;
	Widget *c = ui_add(win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_cancel = 1;
	c->on_change = close_clicked;
	net_note = ui_add(win, UI_LABEL, 12, H - 32, W - 110, 16, _("NetworkManager isn't running, so there's nothing to show."));
	if (have_nm) {   /* (the connections' own rows: read only while there's a window to show them in) */
		read_actives();
		net_read_saved();
	}
	fill_devs();
	win->focus = dev_list;
	ui_show(win);
}
