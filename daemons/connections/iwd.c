/* iwd (net.connman.iwd), on computers without NetworkManager: its Wi-Fi in the tray and in Wireless Networks
 * (the networks in range, connecting, disconnecting, forgetting, a hidden network, scanning, Wi-Fi on and off),
 * read into the same devices and saved networks NetworkManager's are (net.h); and iwd's agent, which asks for a
 * network's key when iwd needs one. iwd keeps its networks itself (/var/lib/iwd): an enterprise (802.1X)
 * network is set up in its files there. */
#define _GNU_SOURCE
#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IWD "net.connman.iwd"
#define AGENT_PATH "/org/deskpad/iwd_agent"
#define AGENT_IFACE IWD ".Agent"

int have_iwd;

/* ---------- reading: everything iwd has, in one call ---------- */

/* one object's interface, the properties Deskpad uses */
typedef struct {
	char path[128], iface[48];
	char name[64], type[16], state[16], address[32], mode[16];
	char connected_net[128], device[128], known[128];
	int powered, connected;
} Obj;

#define MAX_OBJS 192
static Obj *objs;
static int nobjs;

static void read_value(sd_bus_message *r, Obj *o, const char *key)
{
	char type;
	const char *contents = NULL;
	if (sd_bus_message_peek_type(r, &type, &contents) <= 0 || type != 'v' || !contents) {
		sd_bus_message_skip(r, "v");
		return;
	}
	struct { const char *key; char *out; size_t n; } strs[] = {
	    {"Name", o->name, sizeof o->name},       {"Type", o->type, sizeof o->type},
	    {"State", o->state, sizeof o->state},    {"Address", o->address, sizeof o->address},
	    {"Mode", o->mode, sizeof o->mode},       {"ConnectedNetwork", o->connected_net, sizeof o->connected_net},
	    {"Device", o->device, sizeof o->device}, {"KnownNetwork", o->known, sizeof o->known}};
	if (!strcmp(contents, "s") || !strcmp(contents, "o")) {
		const char *v = NULL;
		if (sd_bus_message_read(r, "v", contents, &v) < 0 || !v)
			return;
		for (size_t i = 0; i < sizeof strs / sizeof *strs; i++)
			if (!strcmp(key, strs[i].key))
				snprintf(strs[i].out, strs[i].n, "%s", v);
		return;
	}
	if (!strcmp(contents, "b")) {
		int v = 0;
		if (sd_bus_message_read(r, "v", "b", &v) < 0)
			return;
		if (!strcmp(key, "Powered"))
			o->powered = v;
		else if (!strcmp(key, "Connected"))
			o->connected = v;
		return;
	}
	sd_bus_message_skip(r, "v");
}

/* GetManagedObjects: a{oa{sa{sv}}}, one Obj for each object's interface of iwd's */
static int read_objects(void)
{
	sd_bus *b = bus_system();
	sd_bus_message *r = NULL;
	nobjs = 0;
	if (!objs && !(objs = calloc(MAX_OBJS, sizeof *objs)))
		return -1;
	if (!b || call_now(&r, IWD, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", "") < 0)
		return -1;
	if (sd_bus_message_enter_container(r, 'a', "{oa{sa{sv}}}") > 0)
		while (sd_bus_message_enter_container(r, 'e', "oa{sa{sv}}") > 0) {
			const char *path = NULL;
			if (sd_bus_message_read(r, "o", &path) < 0 || sd_bus_message_enter_container(r, 'a', "{sa{sv}}") <= 0)
				break;
			while (sd_bus_message_enter_container(r, 'e', "sa{sv}") > 0) {
				const char *iface = NULL;
				if (sd_bus_message_read(r, "s", &iface) < 0)
					break;
				Obj *o = NULL;
				if (!strncmp(iface, IWD ".", sizeof IWD) && nobjs < MAX_OBJS) {
					o = &objs[nobjs++];
					memset(o, 0, sizeof *o);
					snprintf(o->path, sizeof o->path, "%s", path);
					snprintf(o->iface, sizeof o->iface, "%s", iface + sizeof IWD);
				}
				if (!o) {
					sd_bus_message_skip(r, "a{sv}");
				} else if (sd_bus_message_enter_container(r, 'a', "{sv}") > 0) {
					while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
						const char *key = NULL;
						if (sd_bus_message_read(r, "s", &key) < 0)
							break;
						read_value(r, o, key);
						sd_bus_message_exit_container(r);
					}
					sd_bus_message_exit_container(r);
				}
				sd_bus_message_exit_container(r);
			}
			sd_bus_message_exit_container(r);
			sd_bus_message_exit_container(r);
		}
	sd_bus_message_unref(r);
	return 0;
}

static const Obj *obj(const char *path, const char *iface)
{
	for (int i = 0; i < nobjs; i++)
		if (!strcmp(objs[i].path, path) && !strcmp(objs[i].iface, iface))
			return &objs[i];
	return NULL;
}

/* iwd's signal (100 * dBm) as NetworkManager's 0..100: -100 dBm and below none, -50 and above full */
static int strength_of(int16_t signal)
{
	int s = 2 * (signal / 100 + 100);
	return s < 0 ? 0 : s > 100 ? 100 : s;
}

static void net_from(Net *t, const Obj *n, int16_t signal)
{
	memset(t, 0, sizeof *t);
	snprintf(t->path, sizeof t->path, "%s", n->path);
	t->ssid.len = (int)strnlen(n->name, sizeof t->ssid.b);   /* (iwd's names are its SSIDs, as text) */
	memcpy(t->ssid.b, n->name, (size_t)t->ssid.len);
	nm_ssid_shown(&t->ssid, t->name, sizeof t->name);
	t->strength = strength_of(signal);
	t->secure = strcmp(n->type, "open") != 0;
	t->wep = !strcmp(n->type, "wep");
	t->enterprise = !strcmp(n->type, "8021x");
	t->active = n->connected;
}

/* the networks in range, strongest first (as iwd orders them), the one in use at the top */
static void read_nets(Dev *d)
{
	sd_bus_message *r = NULL;
	d->nnets = 0;
	if (call_now(&r, IWD, d->path, IWD ".Station", "GetOrderedNetworks", "") < 0)
		return;
	if (sd_bus_message_enter_container(r, 'a', "(on)") > 0) {
		const char *path;
		int16_t signal;
		while (d->nnets < MAX_APS && sd_bus_message_read(r, "(on)", &path, &signal) > 0) {
			const Obj *n = obj(path, "Network");
			if (!n || !*n->name)
				continue;
			Net *t = &d->nets[d->nnets++];
			net_from(t, n, signal);
			if (t->active && d->nnets > 1) {
				Net keep = *t;
				memmove(&d->nets[1], &d->nets[0], (d->nnets - 1) * sizeof *t);
				d->nets[0] = keep;
			}
		}
	}
	sd_bus_message_unref(r);
}

/* the interface's IPv4 address (iwd doesn't say: its own network setup, or a DHCP client, gave it) */
static void read_ip(Dev *d)
{
	struct ifaddrs *ifs = NULL;
	d->ip4[0] = 0;
	if (getifaddrs(&ifs) != 0)
		return;
	for (struct ifaddrs *i = ifs; i; i = i->ifa_next)
		if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !strcmp(i->ifa_name, d->iface)) {
			char a[INET_ADDRSTRLEN];
			uint32_t mask = i->ifa_netmask ? ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr) : 0;
			inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, a, sizeof a);
			snprintf(d->ip4, sizeof d->ip4, "%s/%d", a, __builtin_popcount(mask));
			break;
		}
	freeifaddrs(ifs);
}

/* (iwd says nothing when the signal changes: the strength in use read again now and then) */
static void poll_signal(void *arg)
{
	(void)arg;
	net_refresh();
}

void iwd_read(void)
{
	have_iwd = read_objects() == 0;
	ui_timer_cancel(poll_signal, NULL);
	if (have_iwd)
		ui_timer(30000, poll_signal, NULL);
	ndevs = 0;
	nsaved = 0;
	wifi_on = 0;
	if (!have_iwd)
		return;
	for (int i = 0; i < nobjs && ndevs < MAX_DEVS; i++) {
		const Obj *o = &objs[i];
		if (strcmp(o->iface, "Device"))
			continue;
		wifi_on |= o->powered;
		const Obj *st = obj(o->path, "Station");
		if (o->powered && !st)
			continue;   /* (an access point's or an ad-hoc network's: not one of these) */
		Dev *d = &devs[ndevs++];
		memset(d, 0, sizeof *d);
		d->type = DT_WIFI;
		snprintf(d->path, sizeof d->path, "%s", o->path);
		snprintf(d->iface, sizeof d->iface, "%.31s", o->name);
		snprintf(d->hw, sizeof d->hw, "%s", o->address);
		const char *s = st ? st->state : "";
		d->state = !o->powered ? ST_UNAVAILABLE : !strcmp(s, "connected") || !strcmp(s, "roaming") ? ST_ACTIVATED
		         : !strcmp(s, "connecting") ? ST_PREPARE : ST_DISCONNECTED;
		if (!st)
			continue;
		read_nets(d);
		for (int k = 0; k < d->nnets; k++)
			if (d->nets[k].active) {
				snprintf(d->active_ssid, sizeof d->active_ssid, "%s", d->nets[k].name);
				snprintf(d->conn_id, sizeof d->conn_id, "%.127s", d->nets[k].name);
				snprintf(d->active, sizeof d->active, "%s", d->nets[k].path);
				d->active_strength = d->nets[k].strength;
			}
		if (d->state == ST_ACTIVATED)
			read_ip(d);
	}
	for (int i = 0; i < nobjs && nsaved < MAX_SAVED; i++) {
		const Obj *o = &objs[i];
		if (strcmp(o->iface, "KnownNetwork") ||
		    (strcmp(o->type, "psk") && strcmp(o->type, "open") && strcmp(o->type, "wep") && strcmp(o->type, "8021x")))
			continue;   /* (Hotspot 2.0's: not a network of a name) */
		Saved *v = &saved[nsaved++];
		memset(v, 0, sizeof *v);
		snprintf(v->path, sizeof v->path, "%s", o->path);
		nm_shown(o->name, strlen(o->name), v->id, sizeof v->id);
		v->ssid.len = (int)strnlen(o->name, sizeof v->ssid.b);
		memcpy(v->ssid.b, o->name, (size_t)v->ssid.len);
		snprintf(v->type, sizeof v->type, "802-11-wireless");
		v->enterprise = !strcmp(o->type, "8021x");
		v->autoconnect = 1;
	}
}

/* ---------- what's done ---------- */

/* arg: the network's name (taken over). The agent's Cancel, or the dialog's, isn't an error to show; iwd's
   "failed" (a wrong key, mostly) is said in words */
static void connect_done(const char *error, void *arg)
{
	char *name = arg, msg[600];
	if (error && !strcmp(error, "Operation failed"))
		snprintf(msg, sizeof msg, _("Couldn't connect to %s. If it asked for a network key, check the key and try "
		                            "again."), name ? name : "");
	else if (error && !strstr(error, "borted") && !strstr(error, "anceled"))
		snprintf(msg, sizeof msg, _("It couldn't be done:\n%s"), error);
	else
		*msg = 0;
	free(name);
	if (*msg)
		ui_message(_("Wireless Networks"), msg);
	net_refresh();
}

void iwd_connect(const Net *t)
{
	if (t->enterprise && !saved_for_ssid(&t->ssid)) {
		char msg[400];
		snprintf(msg, sizeof msg, _("%s is an enterprise (802.1X) network. iwd connects to one once it's set up in "
		                            "its own files, in /var/lib/iwd."), t->name);
		ui_message(_("Wireless Networks"), msg);
		return;
	}
	/* (the key, if iwd needs one: asked for by the agent) */
	char *name = strdup(t->name);
	if (bus_call_async(IWD, t->path, IWD ".Network", "Connect", connect_done, name, "") < 0)
		free(name);
	net_refresh();
}

void iwd_disconnect(const Dev *d)
{
	bus_call_async(IWD, d->path, IWD ".Station", "Disconnect", done_msg, (void *)_("Wireless Networks"), "");
}

void iwd_forget(const char *known_path)
{
	bus_call_async(IWD, known_path, IWD ".KnownNetwork", "Forget", done_msg, (void *)_("Wireless Networks"), "");
}

void iwd_scan(const Dev *d)
{
	bus_call_async(IWD, d->path, IWD ".Station", "Scan", NULL, NULL, "");   /* (already scanning: fine) */
}

void iwd_set_powered(int on, int quiet)
{
	for (int i = 0; i < nobjs; i++)
		if (!strcmp(objs[i].iface, "Device"))
			prop_set_b(IWD, objs[i].path, IWD ".Device", "Powered", on, quiet ? NULL : done_msg,
			           quiet ? NULL : (void *)_("Wireless Networks"));
	net_refresh();
}

/* a network that doesn't broadcast its name: connected to by name (iwd asks for the key, if any) */
static int hidden_ok(char (*v)[FORM_LEN], int checked, void *arg)
{
	(void)checked, (void)arg;
	Dev *d = wifi_dev();
	size_t n = strlen(v[0]);
	if (!n || n > 32) {
		ui_message(_("Other Network"), _("A network's name is 1 to 32 characters long."));
		return 1;
	}
	char *name = d ? strdup(v[0]) : NULL;
	if (d && bus_call_async(IWD, d->path, IWD ".Station", "ConnectHiddenNetwork", connect_done, name, "s", v[0]) < 0)
		free(name);
	return 0;
}

void iwd_hidden_open(void)
{
	FormSpec f = {.title = _("Other Network"),
	              .intro = _("Type the name of a network that doesn't show its name. If it's secured, its network key "
	                         "is asked for next."),
	              .intro_h = 30, .width = 360, .labels = {_("Network name:")}, .n = 1, .ok = _("Connect")};
	form_open(NULL, &f, hidden_ok, NULL);
}

/* ---------- the agent ---------- */

static sd_bus_message *asking;   /* (iwd's question, to be answered when the dialog is) */
static UiWindow *ask_win;
static char ask_type[16];
static int ask_fields;

/* the question goes; answered (cancelled) when iwd still waits for it: a new one came instead */
static void ask_drop(int answer)
{
	if (asking && answer) {
		sd_bus_reply_method_errorf(asking, AGENT_IFACE ".Error.Canceled", "Canceled");
		bus_kick();
	}
	sd_bus_message_unref(asking);
	asking = NULL;
	if (ask_win) {
		UiWindow *w = ask_win;
		ask_win = NULL;
		ui_close(w);
	}
}

static void ask_cancelled(void *arg)
{
	(void)arg;
	ask_win = NULL;   /* (closing already) */
	if (asking) {
		sd_bus_reply_method_errorf(asking, AGENT_IFACE ".Error.Canceled", "Canceled");
		bus_kick();
	}
	sd_bus_message_unref(asking);
	asking = NULL;
}

static int ask_ok(char (*v)[FORM_LEN], int checked, void *arg)
{
	(void)checked, (void)arg;
	size_t n = strlen(v[ask_fields - 1]);
	/* (iwd's psk is WPA3's SAE too, whose passwords can be shorter: only too long a one is said wrong here) */
	if (!strcmp(ask_type, "psk") && n > 63 && !nm_psk_valid(v[ask_fields - 1])) {
		ui_message(_("Wireless Networks"), _("A network key is 8 to 63 characters long (or 64 hex digits)."));
		return 1;
	}
	if (!n) {
		ui_message(_("Wireless Networks"), _("Type the network key."));
		return 1;
	}
	if (asking) {
		if (ask_fields == 2)
			sd_bus_reply_method_return(asking, "ss", v[0], v[1]);
		else
			sd_bus_reply_method_return(asking, "s", v[0]);
		bus_kick();
	}
	sd_bus_message_unref(asking);
	asking = NULL;
	ask_win = NULL;   /* (the form closes itself) */
	return 0;
}

/* a call that isn't iwd's */
static int refused(sd_bus_message *m)
{
	return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_ACCESS_DENIED, "Only iwd asks this agent");
}

/* what: 0 the network key, 1 a private key's password, 2 a user name and password, 3 a password (user: given) */
static int ask(sd_bus_message *m, int what)
{
	const char *path = NULL, *user = NULL;
	if (!from_daemon(m, IWD))
		return refused(m);
	if (what == 3 ? sd_bus_message_read(m, "os", &path, &user) < 0 : sd_bus_message_read(m, "o", &path) < 0)
		return -EINVAL;
	ask_drop(1);   /* (one question at a time: a new one's what iwd waits for now) */
	char raw[64] = "", name[SSID_SHOWN];
	const Obj *n = obj(path, "Network");   /* (as last read; one just found, as a hidden one: asked for) */
	if (n) {
		snprintf(raw, sizeof raw, "%s", n->name);
		snprintf(ask_type, sizeof ask_type, "%s", n->type);
	} else {
		prop_s(IWD, path, IWD ".Network", "Name", raw, sizeof raw);
		prop_s(IWD, path, IWD ".Network", "Type", ask_type, sizeof ask_type);
	}
	nm_shown(raw, strlen(raw), name, sizeof name);
	static char intro[300];
	if (what == 1)
		snprintf(intro, sizeof intro, _("The network %s needs the password of your private key to connect."), name);
	else if (what == 2 || what == 3)
		snprintf(intro, sizeof intro, _("The network %s needs you to sign in."), name);
	else
		snprintf(intro, sizeof intro, _("The network %s needs a network key (a password). Type it to connect."), name);
	const char *values[FORM_MAX] = {user ? user : ""};
	FormSpec f = {.title = _("Wireless Network Connection"), .intro = intro, .intro_h = 44, .width = 380,
	              .values = values, .show = 1, .ok = _("Connect"), .cancelled = ask_cancelled};
	if (what == 2) {
		f.labels[0] = _("User name:");
		f.labels[1] = _("Password:");
		f.n = 2;
		f.secret = 2;
	} else {
		f.labels[0] = what == 0 ? _("Network key:") : _("Password:");
		f.n = 1;
		f.secret = 1;
	}
	ask_fields = f.n;
	if (what == 3)   /* (the user name's iwd's: the password alone) */
		values[0] = "";
	asking = sd_bus_message_ref(m);
	ask_win = form_open(NULL, &f, ask_ok, NULL);
	if (!ask_win) {
		sd_bus_message_unref(asking);
		asking = NULL;
		return sd_bus_reply_method_errorf(m, AGENT_IFACE ".Error.Canceled", "Canceled");
	}
	return 1;   /* (answered later) */
}

static int m_passphrase(sd_bus_message *m, void *ud, sd_bus_error *e) { (void)ud, (void)e; return ask(m, 0); }
static int m_key_pass(sd_bus_message *m, void *ud, sd_bus_error *e) { (void)ud, (void)e; return ask(m, 1); }
static int m_user_pass(sd_bus_message *m, void *ud, sd_bus_error *e) { (void)ud, (void)e; return ask(m, 2); }
static int m_pass(sd_bus_message *m, void *ud, sd_bus_error *e) { (void)ud, (void)e; return ask(m, 3); }

static int m_release(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, IWD))
		return refused(m);
	ask_drop(0);
	return sd_bus_reply_method_return(m, "");
}

static int m_cancel(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	(void)ud, (void)e;
	if (!from_daemon(m, IWD))
		return refused(m);
	ask_drop(0);   /* (iwd gave up waiting: the question's gone, unanswered) */
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable agent_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", m_release, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPassphrase", "o", "s", m_passphrase, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPrivateKeyPassphrase", "o", "s", m_key_pass, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestUserNameAndPassword", "o", "ss", m_user_pass, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestUserPassword", "os", "s", m_pass, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "s", "", m_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

static void do_register(void)
{
	bus_call_async(IWD, "/net/connman/iwd", IWD ".AgentManager", "RegisterAgent", NULL, NULL, "o", AGENT_PATH);
}

/* ---------- watching ---------- */

static void changed(void *arg)
{
	(void)arg;
	net_refresh();
}

static int objects_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)m, (void)ud, (void)err;
	net_refresh();
	return 0;
}

/* iwd started (again): its agent registered again, everything read */
static int owner_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *name, *old, *now;
	if (sd_bus_message_read(m, "sss", &name, &old, &now) <= 0 || strcmp(name, IWD))
		return 0;
	ask_drop(0);   /* (the one that asked is gone) */
	if (*now && ud)
		do_register();
	net_refresh();
	return 0;
}


void iwd_watch(void)
{
	sd_bus *b = bus_system();
	if (!b)
		return;
	static const char *const ifaces[] = {IWD ".Device", IWD ".Station", IWD ".Network", IWD ".KnownNetwork",
	                                     IWD ".Adapter"};
	for (size_t i = 0; i < sizeof ifaces / sizeof *ifaces; i++)
		bus_on_changed(IWD, NULL, ifaces[i], changed, NULL);
	sd_bus_match_signal(b, NULL, IWD, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", objects_changed, NULL);
	sd_bus_match_signal(b, NULL, IWD, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", objects_changed,
	                    NULL);
	sd_bus_match_signal(b, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	                    "NameOwnerChanged", owner_changed, NULL);
}

void iwd_agent_start(void)
{
	static int started;
	sd_bus *b = bus_system();
	if (started || !b)
		return;
	started = 1;
	if (sd_bus_add_object_vtable(b, NULL, AGENT_PATH, AGENT_IFACE, agent_vt, NULL) < 0)
		return;
	sd_bus_match_signal(b, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	                    "NameOwnerChanged", owner_changed, (void *)1);
	do_register();
}
