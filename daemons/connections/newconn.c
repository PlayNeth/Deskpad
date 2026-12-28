/* New Connection (as Windows 2000's Network Connection Wizard, in one page): what kind, then its Properties:
 *   a VPN imported from a file (OpenVPN's .ovpn, WireGuard's .conf, and whatever else the installed plugins
 *   read: nmcli imports it), a WireGuard VPN, a VPN of an installed plugin, a broadband (PPPoE) connection, mobile
 *   broadband (a 3G/4G/5G modem), a Wi-Fi hotspot, a network that hides its name, a network bridge, a bond, a
 *   VLAN, or another wired connection. */
#define _GNU_SOURCE
#include "net.h"
#include "browse.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_PLUGINS 16

static UiWindow *dlg;
#define NCHOICE 11
static Widget *choice[NCHOICE], *plugin_combo;
static struct {
	char name[32], service[128];
} plugins[MAX_PLUGINS];
static int nplugins;

enum { N_IMPORT, N_WIREGUARD, N_PLUGIN, N_PPPOE, N_MOBILE, N_HOTSPOT, N_HIDDEN, N_BRIDGE, N_BOND, N_VLAN, N_WIRED };

/* the installed VPN plugins: NetworkManager's .name files */
static void read_plugins(void)
{
	static const char *const dirs[] = {"/usr/lib/NetworkManager/VPN", "/etc/NetworkManager/VPN"};
	nplugins = 0;
	for (int k = 0; k < 2; k++) {
		DIR *d = opendir(dirs[k]);
		struct dirent *de;
		while (d && (de = readdir(d)) && nplugins < MAX_PLUGINS) {
			size_t l = strlen(de->d_name);
			if (l < 6 || strcmp(de->d_name + l - 5, ".name"))
				continue;
			char p[512], line[300], name[32] = "", service[128] = "";
			snprintf(p, sizeof p, "%s/%s", dirs[k], de->d_name);
			FILE *f = fopen(p, "r");
			while (f && fgets(line, sizeof line, f)) {
				line[strcspn(line, "\r\n")] = 0;
				if (!strncmp(line, "name=", 5))
					snprintf(name, sizeof name, "%.31s", line + 5);
				else if (!strncmp(line, "service=", 8))
					snprintf(service, sizeof service, "%.127s", line + 8);
			}
			if (f)
				fclose(f);
			int dup = 0;
			for (int i = 0; i < nplugins; i++)
				dup |= !strcmp(plugins[i].service, service);
			if (*name && *service && !dup) {
				snprintf(plugins[nplugins].name, sizeof plugins[nplugins].name, "%s", name);
				snprintf(plugins[nplugins].service, sizeof plugins[nplugins].service, "%s", service);
				nplugins++;
			}
		}
		if (d)
			closedir(d);
	}
}

static const char *plugin_label(const char *name)
{
	static const struct { const char *n, *l; } known[] = {
	    {"openvpn", "OpenVPN"}, {"vpnc", "Cisco Compatible VPN (vpnc)"}, {"openconnect", "Cisco AnyConnect, GlobalProtect... (openconnect)"},
	    {"pptp", "PPTP"}, {"l2tp", "L2TP"}, {"strongswan", "IPsec/IKEv2 (strongSwan)"}, {"libreswan", "IPsec (Libreswan)"},
	    {"fortisslvpn", "Fortinet SSL VPN"}, {"sstp", "SSTP"}, {"iodine", "Iodine (DNS tunnel)"}};
	for (int i = 0; i < (int)(sizeof known / sizeof *known); i++)
		if (!strcmp(known[i].n, name))
			return known[i].l;
	return name;
}

/* ---------- importing (nmcli connection import: it knows each plugin's file) ---------- */

static struct {
	pid_t pid;
	int fd;
	char out[4096];
	size_t len;
	UiWindow *keep;   /* (unshown: the program stays while nmcli works, its last window closed) */
} imp = {.fd = -1};

/* the UUID nmcli names the new connection with: "Connection 'NAME' (UUID) successfully added.", in the user's
   language (0: there's none, nothing was added) */
static int import_uuid(const char *out, char uuid[40])
{
	*uuid = 0;
	for (const char *p = out; (p = strchr(p, '(')); p++)
		if (strspn(p + 1, "0123456789abcdefABCDEF-") == 36 && p[37] == ')')
			snprintf(uuid, 40, "%.36s", p + 1);
	return *uuid != 0;
}

static void import_read(void *arg)
{
	(void)arg;
	size_t room = imp.len < sizeof imp.out - 1 ? sizeof imp.out - 1 - imp.len : 0;
	ssize_t n = room ? read(imp.fd, imp.out + imp.len, room) : 0;
	if (n > 0) {
		imp.len += (size_t)n;
		if (imp.len < sizeof imp.out - 1)
			return;
	} else if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	ui_unwatch(imp.fd);
	close(imp.fd);
	imp.fd = -1;
	imp.out[imp.len] = 0;
	int st = 0;
	while (waitpid(imp.pid, &st, 0) < 0 && errno == EINTR)
		;
	imp.pid = 0;
	UiWindow *keep = imp.keep;
	imp.keep = NULL;
	char uuid[40], path[128] = "";
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && import_uuid(imp.out, uuid)) {
		sd_bus_message *r = NULL;
		const char *o;
		if (call_now(&r, NM, NM_SETTINGS, NM ".Settings", "GetConnectionByUuid", "s", uuid) >= 0 &&
		    sd_bus_message_read(r, "o", &o) > 0)
			snprintf(path, sizeof path, "%s", o);
		sd_bus_message_unref(r);
		bus_kick();
		net_refresh();
		if (*path)
			props_open(path);   /* (to look it over: a password, a name) */
		if (keep)
			ui_close(keep);
		return;
	}
	char t[1200], *e = imp.out;
	while (*e == '\n')
		e++;
	snprintf(t, sizeof t, _("The file couldn't be imported as a VPN connection. Check that it's one, and that "
	                        "NetworkManager's plugin for it is installed.\n\n%.600s"), *e ? e : "");
	ui_message(_("New Connection"), t);
	if (keep)
		ui_close(keep);
}

static int file_has(const char *path, const char *what)
{
	FILE *f = fopen(path, "r");
	char line[512];
	int found = 0;
	while (f && !found && fgets(line, sizeof line, f))
		found = strstr(line, what) != NULL;
	if (f)
		fclose(f);
	return found;
}

static void import_file(const char *path)
{
	if (imp.pid)
		return;
	/* the kinds to try, the likeliest first */
	const char *types[MAX_PLUGINS + 2];
	int n = 0;
	const char *dot = strrchr(path, '.');
	if (file_has(path, "[Interface]"))
		types[n++] = "wireguard";
	if (dot && (!strcasecmp(dot, ".ovpn") || !strcasecmp(dot, ".conf")) && !file_has(path, "[Interface]"))
		types[n++] = "openvpn";
	if (dot && !strcasecmp(dot, ".pcf"))
		types[n++] = "vpnc";
	for (int i = 0; i < nplugins && n < MAX_PLUGINS + 1; i++) {
		int had = 0;
		for (int k = 0; k < n; k++)
			had |= !strcmp(types[k], plugins[i].name);
		if (!had)
			types[n++] = plugins[i].name;
	}
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0)
		return;
	pid_t pid = fork();
	if (pid < 0) {
		close(fds[0]), close(fds[1]);
		return;
	}
	if (pid == 0) {
		dup2(fds[1], 1);
		dup2(fds[1], 2);
		/* (each kind until one takes: the file and the kinds as arguments, never in the script) */
		char *argv[MAX_PLUGINS + 8];
		int k = 0;
		argv[k++] = "sh";
		argv[k++] = "-c";
		argv[k++] = "f=$1; shift; for t; do nmcli connection import type \"$t\" file \"$f\" 2>&1 && exit 0; done; exit 1";
		argv[k++] = "sh";
		argv[k++] = (char *)path;
		for (int i = 0; i < n; i++)
			argv[k++] = (char *)types[i];
		argv[k] = NULL;
		execvp("sh", argv);
		_exit(127);
	}
	close(fds[1]);
	imp.pid = pid, imp.fd = fds[0], imp.len = 0;
	imp.keep = ui_window("deskpad-connections", 1, 1, 1);
	ui_watch(imp.fd, import_read, NULL);
}

/* ---------- the kinds ---------- */

static int unique_name(const char *base, char *out, size_t n)
{
	for (int k = 1; k < 100; k++) {
		if (k == 1)
			snprintf(out, n, "%s", base);
		else
			snprintf(out, n, "%s %d", base, k);
		int used = 0;
		for (int i = 0; i < nsaved; i++)
			used |= !strcmp(saved[i].id, out);
		if (!used)
			return 0;
	}
	return -1;
}

static NmConn *fresh(const char *type, const char *name)
{
	char id[128];
	unique_name(name, id, sizeof id);
	NmConn *c = nmc_new(type, id);
	if (c) {
		nmc_set_str(c, "ipv4", "method", "auto");
		nmc_set_str(c, "ipv6", "method", "auto");
	}
	return c;
}

/* a name for a new interface ("br0", "wg1"...) that no saved connection uses */
static void free_iface(const char *base, char *out, size_t n)
{
	for (int k = 0; k < 100; k++) {
		snprintf(out, n, "%s%d", base, k);
		int used = 0;
		for (int i = 0; i < nsaved; i++)
			used |= !strcmp(saved[i].iface, out);
		if (!used)
			return;
	}
}

static void new_wireguard(void)
{
	NmConn *c = fresh("wireguard", _("WireGuard VPN"));
	if (!c)
		return;
	char key[45], ifn[16];
	free_iface("wg", ifn, sizeof ifn);
	nmc_set_str(c, "connection", "interface-name", ifn);
	if (wg_new_private_key(key) == 0)
		nmc_set_str(c, "wireguard", "private-key", key);
	explicit_bzero(key, sizeof key);
	nmc_set_str(c, "ipv4", "method", "manual");
	nmc_set_str(c, "ipv6", "method", "disabled");
	nmc_set_bool(c, "connection", "autoconnect", 0);
	props_open_new(c, 0, NULL, NULL);
}

static void new_plugin(int i)
{
	if (i < 0 || i >= nplugins)
		return;
	NmConn *c = fresh("vpn", plugin_label(plugins[i].name));
	if (!c)
		return;
	nmc_set_str(c, "vpn", "service-type", plugins[i].service);
	nmc_set_bool(c, "connection", "autoconnect", 0);
	props_open_new(c, 0, NULL, NULL);
}

static void new_pppoe(void)
{
	NmConn *c = fresh("pppoe", _("Broadband Connection"));
	if (!c)
		return;
	nmc_set_str(c, "connection", "interface-name", "ppp0");
	props_open_new(c, 0, NULL, NULL);
}

static void new_hotspot(void)
{
	char host[64] = "Deskpad", ssid[80];
	gethostname(host, sizeof host - 1);
	host[sizeof host - 1] = 0;
	snprintf(ssid, sizeof ssid, "%.24s hotspot", host);
	NmConn *c = fresh("802-11-wireless", _("Hotspot"));
	if (!c)
		return;
	nmc_set_bytes(c, "802-11-wireless", "ssid", ssid, strlen(ssid));
	nmc_set_str(c, "802-11-wireless", "mode", "ap");
	nmc_set_str(c, "802-11-wireless", "security", "802-11-wireless-security");
	nmc_set_str(c, "802-11-wireless-security", "key-mgmt", "wpa-psk");
	char rsn[1][256] = {"rsn"}, ccmp[1][256] = {"ccmp"};   /* (WPA2 only, as hotspots are) */
	nmc_set_strv(c, "802-11-wireless-security", "proto", rsn, 1);
	nmc_set_strv(c, "802-11-wireless-security", "pairwise", ccmp, 1);
	nmc_set_strv(c, "802-11-wireless-security", "group", ccmp, 1);
	nmc_set_str(c, "ipv4", "method", "shared");
	nmc_set_str(c, "ipv6", "method", "ignore");
	nmc_set_bool(c, "connection", "autoconnect", 0);
	const Dev *d = wifi_dev();
	props_open_new(c, 1, d ? d->path : NULL, NULL);
}

void hidden_network_open(void)
{
	NmConn *c = fresh("802-11-wireless", _("Wireless Network"));
	if (!c)
		return;
	nmc_set_str(c, "connection", "id", "");   /* (named after the network, once it's typed) */
	nmc_set_bool(c, "802-11-wireless", "hidden", 1);
	nmc_set_str(c, "802-11-wireless", "mode", "infrastructure");
	nmc_set_str(c, "802-11-wireless", "security", "802-11-wireless-security");
	nmc_set_str(c, "802-11-wireless-security", "key-mgmt", "wpa-psk");
	const Dev *d = wifi_dev();
	props_open_new(c, d != NULL, d ? d->path : NULL, NULL);
}

static void new_mobile(void)
{
	NmConn *c = fresh("gsm", _("Mobile Broadband"));
	if (!c)
		return;
	nmc_set_bool(c, "gsm", "auto-config", 1);   /* (the provider's settings, from the SIM: most need nothing typed) */
	nmc_set_bool(c, "gsm", "home-only", 1);     /* (no roaming, unless it's allowed) */
	props_open_new(c, 0, NULL, NULL);
}


static void new_bridge(void)
{
	NmConn *c = fresh("bridge", _("Network Bridge"));
	if (!c)
		return;
	char ifn[16];
	free_iface("br", ifn, sizeof ifn);
	nmc_set_str(c, "connection", "interface-name", ifn);
	nmc_set_i32(c, "connection", "autoconnect-slaves", 1);   /* (its adapters come up with it) */
	nmc_set_bool(c, "bridge", "stp", 1);
	props_open_new(c, 0, NULL, NULL);
}

static void new_bond(void)
{
	NmConn *c = fresh("bond", _("Bond"));
	if (!c)
		return;
	char ifn[16], opts[2][1024] = {"mode=active-backup", "miimon=100"};
	free_iface("bond", ifn, sizeof ifn);
	nmc_set_str(c, "connection", "interface-name", ifn);
	nmc_set_i32(c, "connection", "autoconnect-slaves", 1);
	nmc_set_map(c, "bond", "options", opts, 2);
	props_open_new(c, 0, NULL, NULL);
}

static void new_vlan(void)
{
	NmConn *c = fresh("vlan", _("VLAN"));
	if (c)
		props_open_new(c, 0, NULL, NULL);
}

static void new_wired(void)
{
	NmConn *c = fresh("802-3-ethernet", _("Wired Connection"));
	if (c)
		props_open_new(c, 0, NULL, NULL);
}

/* ---------- the dialog ---------- */

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	file_browse_close(uw);
}

static void picked_file(const char *path)
{
	import_file(path);
}

static void next_clicked(Widget *w)
{
	int k = 0;
	for (int i = 0; i < NCHOICE; i++)
		if (choice[i]->value)
			k = i;
	int plugin = plugin_combo->value;
	UiWindow *owner = w->win;
	if (k == N_IMPORT) {
		file_browse(NULL, NULL, NULL, "text-x-generic", picked_file);
		ui_close(owner);
		return;
	}
	ui_close(owner);
	switch (k) {
	case N_WIREGUARD: new_wireguard(); break;
	case N_PLUGIN: new_plugin(plugin); break;
	case N_PPPOE: new_pppoe(); break;
	case N_MOBILE: new_mobile(); break;
	case N_BRIDGE: new_bridge(); break;
	case N_BOND: new_bond(); break;
	case N_VLAN: new_vlan(); break;
	case N_HOTSPOT: new_hotspot(); break;
	case N_HIDDEN: hidden_network_open(); break;
	case N_WIRED: new_wired(); break;
	}
}

static void cancel_clicked(Widget *w)
{
	ui_close(w->win);
}

static void chosen(Widget *w)
{
	(void)w;
	plugin_combo->disabled = !choice[N_PLUGIN]->value || !nplugins;
	ui_redraw(dlg);
}

void newconn_open(UiWindow *owner)
{
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	read_plugins();
	net_read_saved();
	int W = 460, H = 396;
	dlg = ui_window(_("New Connection"), W, H, 1);
	if (!dlg)
		return;
	ui_window_icon_named(dlg, "preferences-system-network");
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 12, W - 24, 16, _("What kind of connection do you want to make?"))->value = 1;
	const char *labels[NCHOICE] = {
	    _("Import a VPN connection from a file (OpenVPN, WireGuard and others)"),
	    _("WireGuard VPN"),
	    _("VPN, with the plugin:"),
	    _("Broadband connection that needs a user name and password (PPPoE)"),
	    _("Mobile broadband: a 3G, 4G or 5G modem or SIM card"),
	    _("Wi-Fi hotspot: share this computer's Internet connection"),
	    _("Wireless network that doesn't broadcast its name"),
	    _("Network bridge: join adapters into one network"),
	    _("Bond: several adapters as one, for speed or a spare"),
	    _("VLAN: a virtual network on one of the adapters"),
	    _("Another wired connection (a second set of settings)"),
	};
	int y = 40;
	for (int i = 0; i < NCHOICE; i++) {
		choice[i] = ui_add(dlg, UI_RADIO, 24, y, W - 48, 18, labels[i]);
		choice[i]->group = 1;
		choice[i]->on_change = chosen;
		y += i == N_PLUGIN ? 52 : 26;
	}
	choice[0]->value = 1;
	const char *names[MAX_PLUGINS];
	for (int i = 0; i < nplugins; i++)
		names[i] = plugin_label(plugins[i].name);
	plugin_combo = ui_add(dlg, UI_COMBO, 44, 40 + 26 * 2 + 22, W - 88, 21, "");
	ui_set_items(plugin_combo, nplugins ? names : (const char *[]){_("(no VPN plugins installed)")}, nplugins ? nplugins : 1);
	plugin_combo->value = 0;
	choice[N_PLUGIN]->disabled = !nplugins;
	choice[N_HOTSPOT]->disabled = choice[N_HIDDEN]->disabled = !wifi_dev();
	chosen(NULL);
	Widget *nx = ui_add(dlg, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("Next >"));
	nx->is_default = 1;
	nx->on_change = next_clicked;
	Widget *c = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = cancel_clicked;
	if (owner)
		XSetTransientForHint(ui_display(), dlg->xwin, owner->xwin);
	dlg->focus = choice[0];
	ui_show(dlg);
}
