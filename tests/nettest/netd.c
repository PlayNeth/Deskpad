/* netd: a pretend NetworkManager, a pretend BlueZ and a pretend UPower on the system bus: as much of them as Deskpad's icons by the clock ask for.
 * Told what there is a line at a time, tabs between:
 *   wifi SSID STRENGTH OPEN|KEY   a network in range        saved SSID        its connection, saved
 *   vpn NAME                      a saved WireGuard one     wire 0|1          the cable, unplugged or in
 *   bt NAME ICON BATTERY          a paired device (-1: no battery)            radio 0|1   airplane mode, from elsewhere
 *   up NAME                       that device, connected     level NAME %      its battery, as UPower has it
 *   upower 0|1                    UPower, gone or there
 *   gone SSID                     out of range
 *   on SSID | NAME                that's connected, from the start
 * and says what it's asked: "activate NAME", "new SSID KEY", "end NAME", "leave", "scan", "radio 0", "auto SSID 0", "power 0",
 * "connect NAME", "disconnect NAME". A connection takes half a second (Bluetooth's, one and a half); with the key "wrong key" it fails. */
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>

#define NM "org.freedesktop.NetworkManager"
#define P "/org/freedesktop/NetworkManager"
#define DEV NM ".Device"
#define N 32

typedef struct { char name[64], key[80]; int strength, secure; char path[80]; } Ap;
typedef struct { char name[64], path[80]; int vpn, there, automatic, bad; } Conn;
typedef struct { char path[80]; int conn; uint32_t state; double due; } Act;
typedef struct { char name[64], icon[48], path[80], address[24], cell[90]; int up, battery, level; double due; } Bt;

static sd_bus *bus;
static Ap aps[N];
static Conn conns[N];
static Act acts[N];
static Bt bts[N];
static int naps, nconns, nacts, nbts, radio = 1, wire, power = 1;

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static Act *act_of(int vpn)   /* the wireless one, or a VPN's */
{
	for (int i = nacts - 1; i >= 0; i--)
		if (acts[i].state && acts[i].state < 4 && conns[acts[i].conn].vpn == vpn)
			return &acts[i];
	return NULL;
}

static void changed(void)   /* (anything did: all of it is read again) */
{
	sd_bus_emit_properties_changed(bus, P, NM, "ActiveConnections", NULL);
	sd_bus_emit_properties_changed(bus, P "/Devices/1", DEV, "State", NULL);
}

/* ---------- properties ---------- */

static Ap *ap_in_use(void)
{
	Act *a = act_of(0);
	for (int i = 0; a && i < naps; i++)
		if (!strcmp(aps[i].name, conns[a->conn].name))
			return &aps[i];
	return NULL;
}

static int get(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{
	(void)b, (void)iface, (void)u, (void)e;
	int id = atoi(strrchr(path, '/') + 1), wired = !strcmp(path, P "/Devices/2");
	Act *w = act_of(0);
	if (!strcmp(prop, "WirelessEnabled")) return sd_bus_message_append(r, "b", radio);
	if (!strcmp(prop, "ActiveConnections") || !strcmp(prop, "Connections")) {
		sd_bus_message_open_container(r, 'a', "o");
		for (int i = 0; *prop == 'A' && i < nacts; i++)
			if (acts[i].state && acts[i].state < 4)
				sd_bus_message_append(r, "o", acts[i].path);
		for (int i = 0; *prop == 'C' && i < nconns; i++)
			if (conns[i].there)
				sd_bus_message_append(r, "o", conns[i].path);
		return sd_bus_message_close_container(r);
	}
	if (!strcmp(prop, "DeviceType")) return sd_bus_message_append(r, "u", wired ? 1 : 2);
	if (!strcmp(prop, "Interface")) return sd_bus_message_append(r, "s", wired ? "enp3s0" : "wlan0");
	if (!strcmp(prop, "HwAddress")) return sd_bus_message_append(r, "s", "02:00:00:00:00:01");
	if (!strcmp(prop, "Speed")) return sd_bus_message_append(r, "u", 1000);
	if (!strcmp(prop, "Bitrate")) return sd_bus_message_append(r, "u", 300000);
	if (!strcmp(prop, "ActiveAccessPoint")) return sd_bus_message_append(r, "o", ap_in_use() ? ap_in_use()->path : "/");
	if (!strcmp(prop, "Ssid")) return sd_bus_message_append_array(r, 'y', aps[id].name, strlen(aps[id].name));
	if (!strcmp(prop, "Strength")) return sd_bus_message_append(r, "y", aps[id].strength);
	if (!strcmp(prop, "Flags")) return sd_bus_message_append(r, "u", aps[id].secure);
	if (!strcmp(prop, "WpaFlags")) return sd_bus_message_append(r, "u", 0);
	if (!strcmp(prop, "RsnFlags")) return sd_bus_message_append(r, "u", aps[id].secure ? 0x188 : 0);
	if (!strcmp(prop, "Id")) return sd_bus_message_append(r, "s", conns[acts[id].conn].name);
	if (!strcmp(prop, "Connection")) return sd_bus_message_append(r, "o", conns[acts[id].conn].path);
	if (!strcmp(prop, "Devices")) return sd_bus_message_append(r, "ao", 1, P "/Devices/1");
	if (!strcmp(prop, "AddressData"))
		return sd_bus_message_append(r, "aa{sv}", 1, 2, "address", "s", id == 1 ? "192.168.0.23" : id == 2 ? "10.0.0.7" : "10.8.0.2",
		                             "prefix", "u", 24);
	if (!strcmp(prop, "ActiveConnection")) return sd_bus_message_append(r, "o", !wired && w ? w->path : "/");
	if (!strcmp(prop, "State")) {
		if (!strcmp(iface, DEV))
			return sd_bus_message_append(r, "u", wired ? (wire ? 100 : 20) : !radio ? 20 : !w ? 30 : w->state == 2 ? 100 : 50);
		return sd_bus_message_append(r, "u", acts[id].state);
	}
	if (!strcmp(prop, "Ip4Config")) {
		if (!strcmp(iface, DEV))
			return sd_bus_message_append(r, "o", wired && wire ? P "/IP4Config/2" : !wired && w && w->state == 2 ? P "/IP4Config/1" : "/");
		return sd_bus_message_append(r, "o", conns[acts[id].conn].vpn ? P "/IP4Config/3" : P "/IP4Config/1");
	}
	return -1;
}

/* ---------- what it's asked ---------- */

static Act *activate(int c, uint32_t state)
{
	for (int i = 0; i < nacts; i++)   /* (the wireless one gives way to another) */
		if (acts[i].state < 4 && (acts[i].conn == c || (!conns[c].vpn && !conns[acts[i].conn].vpn)))
			acts[i].state = 4;
	Act *a = &acts[nacts];
	*a = (Act){.conn = c, .state = state, .due = now() + 0.5};
	snprintf(a->path, sizeof a->path, P "/ActiveConnection/%d", nacts++);
	return a;
}

static int conn_named(const char *path)
{
	for (int i = 0; i < nconns; i++)
		if (!strcmp(conns[i].path, path) || !strcmp(conns[i].name, path))
			return i;
	return 0;
}

static int conn_new(const char *name, int vpn)
{
	Conn *c = &conns[nconns];
	*c = (Conn){.vpn = vpn, .there = 1, .automatic = 1};
	snprintf(c->name, sizeof c->name, "%s", name);
	snprintf(c->path, sizeof c->path, P "/Settings/%d", nconns);
	return nconns++;
}

static int settings_signal(const char *what, int c)
{
	return sd_bus_emit_signal(bus, P "/Settings", NM ".Settings", what, "o", conns[c].path);
}

static int m_devices(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	return sd_bus_reply_method_return(m, "ao", 2, P "/Devices/1", P "/Devices/2");
}

static int m_activate(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *c, *d, *o;
	sd_bus_message_read(m, "ooo", &c, &d, &o);
	int i = conn_named(c);
	printf("activate %s\n", conns[i].name);
	Act *a = activate(i, 1);
	changed();
	return sd_bus_reply_method_return(m, "o", a->path);
}

static int m_deactivate(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *p;
	sd_bus_message_read(m, "o", &p);
	Act *a = &acts[atoi(strrchr(p, '/') + 1)];
	printf("end %s\n", conns[a->conn].name);
	a->state = 4;
	changed();
	return sd_bus_reply_method_return(m, "");
}

static int m_add(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *sec, *key, *v, *d, *ap;
	char psk[80] = "";
	sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
	while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
		sd_bus_message_read(m, "s", &sec);
		sd_bus_message_enter_container(m, 'a', "{sv}");
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			sd_bus_message_read(m, "s", &key);
			if (!strcmp(key, "psk") && sd_bus_message_read(m, "v", "s", &v) >= 0)
				snprintf(psk, sizeof psk, "%s", v);
			else if (strcmp(key, "psk"))
				sd_bus_message_skip(m, "v");
			sd_bus_message_exit_container(m);
		}
		sd_bus_message_exit_container(m);
		sd_bus_message_exit_container(m);
	}
	sd_bus_message_exit_container(m);
	sd_bus_message_read(m, "oo", &d, &ap);
	Ap *t = &aps[atoi(strrchr(ap, '/') + 1)];
	printf("new %s %s\n", t->name, psk);
	int c = conn_new(t->name, 0);
	conns[c].bad = !strcmp(psk, "wrong key");
	Act *a = activate(c, 1);
	settings_signal("NewConnection", c);
	changed();
	return sd_bus_reply_method_return(m, "oo", conns[c].path, a->path);
}

static int m_leave(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	Act *a = act_of(0);
	puts("leave");
	if (a)
		a->state = 4;
	changed();
	return sd_bus_reply_method_return(m, "");
}

static int m_aps(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	sd_bus_message *r;
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_open_container(r, 'a', "o");
	for (int i = 0; radio && i < naps; i++)
		if (aps[i].strength >= 0)
			sd_bus_message_append(r, "o", aps[i].path);
	sd_bus_message_close_container(r);
	int k = sd_bus_send(bus, r, NULL);
	sd_bus_message_unref(r);
	return k;
}

static int m_scan(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	puts("scan");
	return sd_bus_reply_method_return(m, "");
}

static int m_settings(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const Conn *c = &conns[atoi(strrchr(sd_bus_message_get_path(m), '/') + 1)];
	sd_bus_message *r;
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_open_container(r, 'a', "{sa{sv}}");
	sd_bus_message_append(r, "{sa{sv}}", "connection", 4, "id", "s", c->name, "type", "s", c->vpn ? "wireguard" : "802-11-wireless", "uuid", "s",
	                      c->path, "autoconnect", "b", c->automatic);
	if (!c->vpn) {
		sd_bus_message_open_container(r, 'e', "sa{sv}");
		sd_bus_message_append(r, "s", "802-11-wireless");
		sd_bus_message_open_container(r, 'a', "{sv}");
		sd_bus_message_open_container(r, 'e', "sv");
		sd_bus_message_append(r, "s", "ssid");
		sd_bus_message_open_container(r, 'v', "ay");
		sd_bus_message_append_array(r, 'y', c->name, strlen(c->name));
		sd_bus_message_close_container(r);
		sd_bus_message_close_container(r);
		sd_bus_message_close_container(r);
		sd_bus_message_close_container(r);
	}
	sd_bus_message_close_container(r);
	int k = sd_bus_send(bus, r, NULL);
	sd_bus_message_unref(r);
	return k;
}

static int m_update(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	Conn *c = &conns[atoi(strrchr(sd_bus_message_get_path(m), '/') + 1)];
	const char *sec, *key;
	c->automatic = 1;
	sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
	while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
		sd_bus_message_read(m, "s", &sec);
		sd_bus_message_enter_container(m, 'a', "{sv}");
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			sd_bus_message_read(m, "s", &key);
			if (!strcmp(key, "autoconnect"))
				sd_bus_message_read(m, "v", "b", &c->automatic);
			else
				sd_bus_message_skip(m, "v");
			sd_bus_message_exit_container(m);
		}
		sd_bus_message_exit_container(m);
		sd_bus_message_exit_container(m);
	}
	printf("auto %s %d\n", c->name, c->automatic);
	sd_bus_emit_signal(bus, c->path, NM ".Settings.Connection", "Updated", "");
	return sd_bus_reply_method_return(m, "");
}

static int m_delete(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	int i = atoi(strrchr(sd_bus_message_get_path(m), '/') + 1);
	printf("delete %s\n", conns[i].name);
	conns[i].there = 0;
	settings_signal("ConnectionRemoved", i);
	return sd_bus_reply_method_return(m, "");
}

static int set_radio(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *v, void *u, sd_bus_error *e)
{
	(void)b, (void)path, (void)iface, (void)prop, (void)u, (void)e;
	sd_bus_message_read(v, "b", &radio);
	printf("radio %d\n", radio);
	Act *a = act_of(0);
	if (!radio && a)
		a->state = 4;
	changed();
	return 1;
}

/* ---------- BlueZ ---------- */

static int bt_get(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{
	(void)b, (void)path, (void)iface, (void)e;
	const Bt *d = u;
	if (!strcmp(prop, "Powered")) return sd_bus_message_append(r, "b", power);
	if (!strcmp(prop, "Alias")) return sd_bus_message_append(r, "s", d->name);
	if (!strcmp(prop, "Address")) return sd_bus_message_append(r, "s", d->address);
	if (!strcmp(prop, "Icon")) return sd_bus_message_append(r, "s", d->icon);
	if (!strcmp(prop, "Connected")) return sd_bus_message_append(r, "b", d->up > 0);
	if (!strcmp(prop, "Percentage")) return sd_bus_message_append(r, "y", d->battery);
	return sd_bus_message_append(r, "b", 1);   /* (Paired, Trusted) */
}

/* ---------- UPower: of a controller, what the kernel has (its address as part of a name, and in small letters) ---------- */

#define UPP "/org/freedesktop/UPower"

static int up_get(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{
	(void)b, (void)path, (void)iface, (void)e;
	const Bt *d = u;
	char low[24], name[60];
	for (int i = 0; i < 24; i++)
		low[i] = (char)(d->address[i] >= 'A' && d->address[i] <= 'F' ? d->address[i] + 32 : d->address[i]);
	snprintf(name, sizeof name, "ps-controller-battery-%s", low);
	if (!strcmp(prop, "NativePath")) return sd_bus_message_append(r, "s", name);
	if (!strcmp(prop, "Percentage")) return sd_bus_message_append(r, "d", (double)d->level);
	return sd_bus_message_append(r, "u", !strcmp(prop, "Type") ? 9 : 2);   /* (a touchpad, it says; discharging) */
}

static int up_list(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	sd_bus_message *r = NULL;
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_open_container(r, 'a', "o");
	for (int i = 0; i < nbts; i++)
		if (bts[i].level)
			sd_bus_message_append(r, "o", bts[i].cell);
	sd_bus_message_close_container(r);
	int n = sd_bus_send(bus, r, NULL);
	sd_bus_message_unref(r);
	return n < 0 ? n : 1;
}

static int bt_power(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *v, void *u, sd_bus_error *e)
{
	(void)b, (void)path, (void)iface, (void)prop, (void)u, (void)e;
	sd_bus_message_read(v, "b", &power);
	printf("power %d\n", power);
	sd_bus_emit_properties_changed(bus, "/org/bluez/hci0", "org.bluez.Adapter1", "Powered", NULL);
	return 1;
}

static sd_bus_message *waiting;

static int bt_connect(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)e;
	Bt *d = u;
	int on = !strcmp(sd_bus_message_get_member(m), "Connect");
	printf("%s %s\n", on ? "connect" : "disconnect", d->name);
	d->up = 0, d->due = on ? now() + 1.5 : 0;
	if (on) {   /* (answered once it's connected, as BlueZ does) */
		d->up = -1;
		waiting = sd_bus_message_ref(m);
		return 1;
	}
	sd_bus_emit_properties_changed(bus, d->path, "org.bluez.Device1", "Connected", NULL);
	return sd_bus_reply_method_return(m, "");
}

static int nothing(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	return sd_bus_reply_method_return(m, "");
}

#define PROP(name, sig) SD_BUS_PROPERTY(name, sig, get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE)
#define BPROP(name, sig) SD_BUS_PROPERTY(name, sig, bt_get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE)
#define UPROP(name, sig) SD_BUS_PROPERTY(name, sig, up_get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE)
static const sd_bus_vtable nm_vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("GetDevices", "", "ao", m_devices, 0),
    SD_BUS_METHOD("ActivateConnection", "ooo", "o", m_activate, 0), SD_BUS_METHOD("DeactivateConnection", "o", "", m_deactivate, 0),
    SD_BUS_METHOD("AddAndActivateConnection", "a{sa{sv}}oo", "oo", m_add, 0), PROP("ActiveConnections", "ao"),
    SD_BUS_WRITABLE_PROPERTY("WirelessEnabled", "b", get, set_radio, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE), SD_BUS_VTABLE_END},
dev_vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("DeviceType", "u"), PROP("Interface", "s"), PROP("HwAddress", "s"),
    PROP("State", "u"), PROP("ActiveConnection", "o"), PROP("Ip4Config", "o"), SD_BUS_METHOD("Disconnect", "", "", m_leave, 0), SD_BUS_VTABLE_END},
wifi_vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("Bitrate", "u"), PROP("ActiveAccessPoint", "o"),
    SD_BUS_METHOD("GetAllAccessPoints", "", "ao", m_aps, 0), SD_BUS_METHOD("RequestScan", "a{sv}", "", m_scan, 0), SD_BUS_VTABLE_END},
wired_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("Speed", "u"), SD_BUS_VTABLE_END},
ap_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("Ssid", "ay"), PROP("Strength", "y"), PROP("Flags", "u"),
           PROP("WpaFlags", "u"), PROP("RsnFlags", "u"), SD_BUS_VTABLE_END},
ip_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("AddressData", "aa{sv}"), SD_BUS_VTABLE_END},
act_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("Id", "s"), PROP("Connection", "o"), PROP("State", "u"),
            PROP("Devices", "ao"), PROP("Ip4Config", "o"), SD_BUS_VTABLE_END},
sets_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), PROP("Connections", "ao"), SD_BUS_VTABLE_END},
set_vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("GetSettings", "", "a{sa{sv}}", m_settings, 0),
    SD_BUS_METHOD("Update", "a{sa{sv}}", "", m_update, 0), SD_BUS_METHOD("Delete", "", "", m_delete, 0), SD_BUS_VTABLE_END},
agents_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("RegisterAgent", "os", "", nothing, 0),
               SD_BUS_METHOD("RequestDefaultAgent", "o", "", nothing, 0), SD_BUS_VTABLE_END},
adapter_vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("StartDiscovery", "", "", nothing, 0), SD_BUS_METHOD("StopDiscovery", "", "", nothing, 0),
    SD_BUS_WRITABLE_PROPERTY("Powered", "b", bt_get, bt_power, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE), SD_BUS_VTABLE_END},
bt_vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), BPROP("Alias", "s"), BPROP("Address", "s"), BPROP("Icon", "s"), BPROP("Paired", "b"),
    BPROP("Trusted", "b"), BPROP("Connected", "b"), SD_BUS_METHOD("Connect", "", "", bt_connect, 0),
    SD_BUS_METHOD("Disconnect", "", "", bt_connect, 0), SD_BUS_VTABLE_END},
up_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("EnumerateDevices", "", "ao", up_list, 0), SD_BUS_VTABLE_END},
cell_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), UPROP("NativePath", "s"), UPROP("Percentage", "d"), UPROP("State", "u"),
             UPROP("Type", "u"), SD_BUS_VTABLE_END},
battery_vt[] = {SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED), BPROP("Percentage", "y"), SD_BUS_VTABLE_END};

/* objects numbered from 0: those there are */
static int find_n(const char *path, const char *under, int n, void **found)
{
	size_t l = strlen(under);
	if (strncmp(path, under, l) || atoi(path + l) >= n)
		return 0;
	*found = NULL;
	return 1;
}
static int f_ap(sd_bus *b, const char *p, const char *i, void *u, void **f, sd_bus_error *e) { (void)b, (void)i, (void)u, (void)e; return find_n(p, P "/AccessPoint/", naps, f); }
static int f_sets(sd_bus *b, const char *p, const char *i, void *u, void **f, sd_bus_error *e) { (void)b, (void)i, (void)u, (void)e; *f = NULL; return !strcmp(p, P "/Settings"); }
static int f_set(sd_bus *b, const char *p, const char *i, void *u, void **f, sd_bus_error *e) { (void)b, (void)i, (void)u, (void)e; return find_n(p, P "/Settings/", nconns, f); }
static int f_act(sd_bus *b, const char *p, const char *i, void *u, void **f, sd_bus_error *e) { (void)b, (void)i, (void)u, (void)e; return find_n(p, P "/ActiveConnection/", nacts, f); }
static int f_ip(sd_bus *b, const char *p, const char *i, void *u, void **f, sd_bus_error *e) { (void)b, (void)i, (void)u, (void)e; return find_n(p, P "/IP4Config/", 4, f); }

static void told(char *l)
{
	char *f[4] = {0}, *save = NULL;
	int n = 0;
	for (char *t = strtok_r(l, "\t\n", &save); t && n < 4; t = strtok_r(NULL, "\t\n", &save))
		f[n++] = t;
	if (n < 2)
		return;
	if (!strcmp(f[0], "wifi")) {
		int i = 0;
		while (i < naps && strcmp(aps[i].name, f[1]))
			i++;
		naps += i == naps;
		snprintf(aps[i].name, sizeof aps[i].name, "%s", f[1]);
		snprintf(aps[i].path, sizeof aps[i].path, P "/AccessPoint/%d", i);
		aps[i].strength = atoi(f[2]), aps[i].secure = !strcmp(f[3], "KEY");
	} else if (!strcmp(f[0], "up") || !strcmp(f[0], "level")) {
		for (int i = 0; i < nbts; i++)
			if (strcmp(bts[i].name, f[1]))
				;
			else if (*f[0] == 'u') {
				bts[i].up = 1;
				sd_bus_emit_properties_changed(bus, bts[i].path, "org.bluez.Device1", "Connected", NULL);
			} else if (bts[i].level) {
				bts[i].level = atoi(f[2]);
				sd_bus_emit_properties_changed(bus, bts[i].cell, "org.freedesktop.UPower.Device", "Percentage", NULL);
			} else {
				bts[i].level = atoi(f[2]);
				sd_bus_add_object_vtable(bus, NULL, bts[i].cell, "org.freedesktop.UPower.Device", cell_vt, &bts[i]);
				sd_bus_emit_signal(bus, UPP, "org.freedesktop.UPower", "DeviceAdded", "o", bts[i].cell);
			}
		return;
	} else if (!strcmp(f[0], "upower")) {
		if (atoi(f[1]))
			sd_bus_request_name(bus, "org.freedesktop.UPower", 0);
		else
			sd_bus_release_name(bus, "org.freedesktop.UPower");
		return;
	} else if (!strcmp(f[0], "gone")) {
		for (int i = 0; i < naps; i++)
			if (!strcmp(aps[i].name, f[1]))
				aps[i].strength = -1;
	} else if (!strcmp(f[0], "saved") || !strcmp(f[0], "vpn"))
		settings_signal("NewConnection", conn_new(f[1], *f[0] == 'v'));
	else if (!strcmp(f[0], "wire"))
		wire = atoi(f[1]);
	else if (!strcmp(f[0], "radio"))
		radio = atoi(f[1]);
	else if (!strcmp(f[0], "on"))
		activate(conn_named(f[1]), 2);
	else if (!strcmp(f[0], "bt")) {
		Bt *d = &bts[nbts];
		snprintf(d->name, sizeof d->name, "%s", f[1]), snprintf(d->icon, sizeof d->icon, "%s", f[2]);
		snprintf(d->path, sizeof d->path, "/org/bluez/hci0/dev_%d", nbts++);
		snprintf(d->address, sizeof d->address, "02:00:00:00:AB:%02X", nbts);
		snprintf(d->cell, sizeof d->cell, UPP "/devices/battery_%d", nbts);
		d->battery = atoi(f[3]);
		sd_bus_add_object_vtable(bus, NULL, d->path, "org.bluez.Device1", bt_vt, d);
		if (d->battery >= 0)
			sd_bus_add_object_vtable(bus, NULL, d->path, "org.bluez.Battery1", battery_vt, d);
		sd_bus_emit_object_added(bus, d->path);
	}
	changed();
}

static void due(void)
{
	double t = now();
	for (int i = 0; i < nacts; i++)
		if (acts[i].state == 1 && t > acts[i].due)
			acts[i].state = conns[acts[i].conn].bad ? 4 : 2, changed();
	for (int i = 0; i < nbts; i++)
		if (bts[i].up < 0 && t > bts[i].due) {
			bts[i].up = 1;
			sd_bus_emit_properties_changed(bus, bts[i].path, "org.bluez.Device1", "Connected", NULL);
			sd_bus_reply_method_return(waiting, "");
			waiting = sd_bus_message_unref(waiting);
		}
}

int main(void)
{
	char line[300];
	setvbuf(stdout, NULL, _IOLBF, 0), setvbuf(stdin, NULL, _IONBF, 0);
	if (sd_bus_open_system(&bus) < 0)
		return 1;
	int bad = sd_bus_add_object_vtable(bus, NULL, P, NM, nm_vt, NULL) < 0 || sd_bus_add_object_vtable(bus, NULL, P "/Devices/1", DEV, dev_vt, NULL) < 0 ||
	          sd_bus_add_object_vtable(bus, NULL, P "/Devices/1", DEV ".Wireless", wifi_vt, NULL) < 0 ||
	          sd_bus_add_object_vtable(bus, NULL, P "/Devices/2", DEV, dev_vt, NULL) < 0 ||
	          sd_bus_add_object_vtable(bus, NULL, P "/Devices/2", DEV ".Wired", wired_vt, NULL) < 0 ||
	          sd_bus_add_fallback_vtable(bus, NULL, P "/Settings", NM ".Settings", sets_vt, f_sets, NULL) < 0 ||
	          sd_bus_add_fallback_vtable(bus, NULL, P "/Settings", NM ".Settings.Connection", set_vt, f_set, NULL) < 0 ||
	          sd_bus_add_fallback_vtable(bus, NULL, P "/AccessPoint", NM ".AccessPoint", ap_vt, f_ap, NULL) < 0 ||
	          sd_bus_add_fallback_vtable(bus, NULL, P "/ActiveConnection", NM ".Connection.Active", act_vt, f_act, NULL) < 0 ||
	          sd_bus_add_fallback_vtable(bus, NULL, P "/IP4Config", NM ".IP4Config", ip_vt, f_ip, NULL) < 0 ||
	          sd_bus_add_object_manager(bus, NULL, "/") < 0 || sd_bus_add_object_vtable(bus, NULL, "/org/bluez", "org.bluez.AgentManager1", agents_vt, NULL) < 0 ||
	          sd_bus_add_object_vtable(bus, NULL, "/org/bluez/hci0", "org.bluez.Adapter1", adapter_vt, bts) < 0 ||
	          sd_bus_add_object_vtable(bus, NULL, UPP, "org.freedesktop.UPower", up_vt, NULL) < 0 ||
	          sd_bus_request_name(bus, "org.freedesktop.UPower", 0) < 0 || sd_bus_request_name(bus, NM, 0) < 0 || sd_bus_request_name(bus, "org.bluez", 0) < 0;
	if (bad)
		return 2;
	puts("ready");
	for (;;) {
		due();
		while (sd_bus_process(bus, NULL) > 0)
			;
		struct pollfd p[2] = {{0, POLLIN, 0}, {sd_bus_get_fd(bus), POLLIN, 0}};
		sd_bus_flush(bus);
		poll(p, 2, 50);
		if (p[0].revents && !fgets(line, sizeof line, stdin))
			return 0;
		if (p[0].revents)
			told(line);
	}
}
