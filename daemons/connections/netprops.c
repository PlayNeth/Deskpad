/* A connection's Properties, as Windows' were laid out (Local Area Connection Properties, a wireless network's
 * Properties, Internet Protocol (TCP/IP) Properties and its Advanced settings), for every setting of
 * NetworkManager's a person sets by hand:
 *   wired:     General (the adapter, connecting by itself, for whom, metered), IPv4, IPv6, Authentication (802.1X),
 *              Sharing, Advanced (the adapter's: speed, MTU, its MAC address, Wake on LAN, a proxy)
 *   wireless:  General (the network's name, hidden, the mode: a hotspot too), Security (open, WEP, WPA/WPA2/WPA3
 *              Personal and Enterprise, OWE), IPv4, IPv6, Sharing, Advanced (also the band, channel, BSSID)
 *   VPN:       General (the gateway, user name and password), Options (the plugin's own settings), IPv4, IPv6
 *   WireGuard: General (keys, port), Peers, IPv4, IPv6
 *   PPPoE:     General (user name, password, service, the adapter), IPv4, IPv6
 *   mobile broadband (gsm, cdma): General (the provider's settings found by themselves, or the APN, user name
 *              and password; the SIM's PIN; roaming), IPv4, IPv6
 *   bridge:    General (its interface, the adapters in it), Bridge (spanning tree and its timers), IPv4, IPv6
 *   bond:      General (its interface, the adapters in it), Bond (the mode, link monitoring, the primary
 *              adapter, LACP's rate, the transmit hash), IPv4, IPv6
 *   VLAN:      General (the adapter it's on, its ID, its interface), IPv4, IPv6
 * A bridge's or bond's adapters are connections of their own in NetworkManager (ports: an adapter's settings
 * that name it as their master): saving it makes those for the adapters ticked, and deletes the ones unticked.
 * What isn't shown here stays as it was (nmconn.c writes the whole connection back). OK and Apply save it;
 * NetworkManager checks it, and says what's wrong. */
#include "netprops_internal.h"
#include "browse.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

Props *P;
static unsigned gens;

Widget *np_on(Widget *w)
{
	ui_on_page(w, P->sh->tabs, P->page);
	return w;
}

void np_touched(Widget *w)
{
	(void)w;
	if (P && P->sh)
		ui_sheet_changed(P->sh);
}

void np_le_touched(ListEd *le)
{
	(void)le;
	np_touched(NULL);
}

Widget *np_label(int x, int y, int w, const char *t)
{
	return np_on(ui_add(P->sh->win, UI_LABEL, x, y + 3, w, 16, t));
}

Widget *np_edit(int x, int y, int w, const char *t)
{
	Widget *e = np_on(ui_add(P->sh->win, UI_EDIT, x, y, w, 21, t ? t : ""));
	e->on_change = np_touched;
	return e;
}

Widget *np_check(int x, int y, int w, const char *t, int v)
{
	Widget *c = np_on(ui_add(P->sh->win, UI_CHECK, x, y, w, 18, t));
	c->value = v;
	c->on_change = np_touched;
	return c;
}

Widget *np_combo(int x, int y, int w, const char *const *items, int n, int v)
{
	Widget *c = np_on(ui_add(P->sh->win, UI_COMBO, x, y, w, 21, ""));
	ui_set_items(c, items, n);
	c->value = v;
	c->on_change = np_touched;
	return c;
}

void np_show(Widget *w, int on_)
{
	if (w)
		w->hidden = !on_;
}

/* the widest of some labels, for the boxes beside them to line up */
int np_widest(const char *const *t, int n)
{
	int w = 0;
	for (int i = 0; i < n; i++) {
		int k = font_width(ui_font(0), t[i], -1);
		w = k > w ? k : w;
	}
	return w + 10;
}

/* ---------- reading the network adapters (for "Connect using") ---------- */

void np_read_ifaces(const char *want)
{
	P->nifaces = 0;
	DIR *d = opendir("/sys/class/net");
	struct dirent *de;
	while (d && (de = readdir(d)) && P->nifaces < 16) {
		char p[300];
		if (de->d_name[0] == '.' || !strcmp(de->d_name, "lo"))
			continue;
		snprintf(p, sizeof p, "/sys/class/net/%s/wireless", de->d_name);
		int wireless = access(p, F_OK) == 0;
		snprintf(p, sizeof p, "/sys/class/net/%s/device", de->d_name);
		if (access(p, F_OK) != 0)
			continue;   /* (a physical adapter: not bridges, tunnels...) */
		if ((want && !strcmp(want, "wifi")) != wireless)
			continue;
		snprintf(P->ifaces[P->nifaces++], 32, "%.31s", de->d_name);
	}
	if (d)
		closedir(d);
}

/* ---------- saving ---------- */

static void set_busy(int busy)
{
	if (!P)
		return;
	P->saving = busy;
	P->sh->ok->disabled = P->sh->cancel->disabled = busy;
	ui_redraw(P->sh->win);
}

typedef struct {
	int close, activate;
	unsigned gen;   /* (the window that saved) */
	char dev[128], ap[128];
	/* a bridge's or bond's adapters: each shown, and whether it's ticked; whose ports they'd be */
	int nports;
	char port[16][32], port_type[8], uuid[40], ifn[32], id[128];
	int want[16];
} SaveCtx;

static void port_saved(const char *error, const char *path, void *arg)
{
	(void)path, (void)arg;
	if (error) {
		char t[700];
		snprintf(t, sizeof t, _("An adapter couldn't be added:\n%s"), error);
		ui_message(_("Network Connections"), t);
	}
	net_refresh();
}

/* the bridge's or bond's ports, as ticked: made for the adapters added, deleted for the ones taken out */
static void ports_sync(const SaveCtx *s)
{
	net_read_saved();
	net_windows_refill();   /* (their rows name what was read) */
	for (int k = 0; k < s->nports; k++) {
		const Saved *have = NULL;
		for (int i = 0; i < nsaved; i++)
			if (saved_is_port(&saved[i], s->uuid, s->ifn) && !strcmp(saved[i].iface, s->port[k]))
				have = &saved[i];
		if (have && !s->want[k])
			bus_call_async(NM, have->path, NM ".Settings.Connection", "Delete", NULL, NULL, "");
		else if (!have && s->want[k]) {
			char id[200];
			snprintf(id, sizeof id, "%.127s (%s)", s->id, s->port[k]);
			NmConn *c = nmc_new("802-3-ethernet", id);
			if (!c)
				continue;
			nmc_set_str(c, "connection", "interface-name", s->port[k]);
			nmc_set_str(c, "connection", "master", s->uuid);
			nmc_set_str(c, "connection", "slave-type", s->port_type);
			nmc_set_bool(c, "connection", "autoconnect", 1);
			if (nmc_save(c, port_saved, NULL) != 0)
				ui_message(_("Network Connections"), _("NetworkManager isn't running."));
			nmc_free(c);
		}
	}
}

static void save_done(const char *error, const char *path, void *arg)
{
	SaveCtx *s = arg;
	Props *p = P && P->gen == s->gen ? P : NULL;   /* (closed since, or another one opened in its place) */
	if (error) {
		char t[700];
		snprintf(t, sizeof t, _("The settings couldn't be saved:\n%s"), error);
		ui_message(_("Network Connections"), t);
		if (p)
			set_busy(0);
	} else {
		if (path && p && !*p->c->path)   /* (a new one: from now on, changed in place) */
			snprintf(p->c->path, sizeof p->c->path, "%s", path);
		if (s->nports)
			ports_sync(s);
		if (s->activate && path) {
			agent_user_connects(path);
			bus_call_async(NM, NM_PATH, NM, "ActivateConnection", done_msg, NULL, "ooo", path, *s->dev ? s->dev : "/",
			               *s->ap ? s->ap : "/");
		}
		if (p && s->close)
			ui_close(p->sh->win);
		else if (p) {
			set_busy(0);
			p->sh->apply->disabled = 1;
			if (p->vpn_editor)
				p->vpn_editor->disabled = 0;
			ui_redraw(p->sh->win);
		}
		net_refresh();
	}
	free(s);
}

static const char *collect(void)
{
	NmConn *c = P->c;
	const char *err;
	if (P->kind == K_WIFI && P->name && !*P->name->text)   /* (no name of its own: the network's) */
		ui_set_text(P->name, P->ssid->text);
	if (P->name && !*P->name->text)
		return _("Type a name for the connection.");
	if (P->name)
		nmc_set_str(c, "connection", "id", P->name->text);
	nmc_set_bool(c, "connection", "autoconnect", P->autoconnect->value);
	char perms[1][256];
	snprintf(perms[0], 256, "user:%s:", nm_me());
	char who[4][256];   /* (some of the users alone, this one or others: as it came, unless it's been changed) */
	if (P->allusers->value != (nmc_list(c, "connection", "permissions", who, 4) == 0))
		nmc_set_strv(c, "connection", "permissions", perms, P->allusers->value ? 0 : 1);
	if (P->metered)
		nmc_set_i32(c, "connection", "metered", P->metered->value);
	if (P->kind == K_WIRED || P->kind == K_WIFI) {
		const char *ifn = np_iface_chosen(1);
		if (*ifn)
			nmc_set_str(c, "connection", "interface-name", ifn);
		else
			nmc_unset(c, "connection", "interface-name");
	}
	switch (P->kind) {
	case K_WIFI:
		if ((err = np_wifi_write()))
			return err;
		break;
	case K_WIRED:
		if (P->x_on->value) {
			if ((err = np_x_write()))
				return err;
		} else
			nmc_drop(c, "802-1x");
		break;
	case K_VPN:
		if ((err = np_vpn_write()))
			return err;
		break;
	case K_WG:
		if ((err = np_wg_write()))
			return err;
		break;
	case K_PPPOE:
		if ((err = np_pppoe_write()))
			return err;
		break;
	case K_MOBILE:
		if ((err = np_mobile_write()))
			return err;
		break;
	case K_BRIDGE:
		if ((err = np_bridge_write()))
			return err;
		break;
	case K_BOND:
		if ((err = np_bond_write()))
			return err;
		break;
	case K_VLAN:
		if ((err = np_vlan_write()))
			return err;
		break;
	}
	if (P->ifname) {   /* (a bridge's, bond's or VLAN's own interface) */
		if ((err = np_ifname_check(P->ifname->text)))
			return err;
		nmc_set_str(c, "connection", "interface-name", P->ifname->text);
	}
	for (int i = 0; i < P->nadv; i++)
		if ((err = np_adv_write(&P->adv[i])))
			return err;
	for (int f = 0; f < 2; f++)
		if ((err = np_ip_from_page(&P->ip[f])))
			return err;
	if (P->share) {   /* (sharing: this one gives out addresses; not sharing any more: back to automatic) */
		if (P->share->value)
			snprintf(P->ip[0].method, sizeof P->ip[0].method, "shared");
		else if (!strcmp(P->ip[0].method, "shared"))
			snprintf(P->ip[0].method, sizeof P->ip[0].method, "auto");
	}
	if (P->kind == K_WIFI && P->mode->value == 2 && !strcmp(P->ip[0].method, "auto"))
		snprintf(P->ip[0].method, sizeof P->ip[0].method, "shared");   /* (a hotspot gives out the addresses) */
	if (P->kind == K_WG || P->kind == K_VPN) {   /* (no DHCP on a tunnel: its addresses are given, or none) */
		for (int f = 0; f < 2; f++)
			if (!strcmp(P->ip[f].method, "auto") && P->kind == K_WG)
				snprintf(P->ip[f].method, sizeof P->ip[f].method, "%s", P->ip[f].addrs.n ? "manual" : "disabled");
	}
	np_ip_write(&P->ip[0], c);
	np_ip_write(&P->ip[1], c);
	return NULL;
}

static void save(int close)
{
	if (P->saving)
		return;
	if (np_adv.sh) {   /* (its settings aren't these ones' yet: it has an OK and a Cancel of its own) */
		XRaiseWindow(ui_display(), np_adv.sh->win->xwin);
		return;
	}
	const char *err = collect();
	if (err) {
		ui_message(_("Network Connections"), err);
		return;
	}
	SaveCtx *s = calloc(1, sizeof *s);
	if (!s)
		return;
	s->close = close;
	s->gen = P->gen;
	s->activate = P->activate && !*P->c->path;
	snprintf(s->dev, sizeof s->dev, "%s", P->dev);
	snprintf(s->ap, sizeof s->ap, "%s", P->ap);
	if (P->kind == K_BRIDGE || P->kind == K_BOND) {
		NmConn *c = P->c;
		snprintf(s->port_type, sizeof s->port_type, "%s", P->kind == K_BRIDGE ? "bridge" : "bond");
		snprintf(s->uuid, sizeof s->uuid, "%s", nmc_str(c, "connection", "uuid", ""));
		snprintf(s->ifn, sizeof s->ifn, "%s", nmc_str(c, "connection", "interface-name", ""));
		snprintf(s->id, sizeof s->id, "%s", nmc_str(c, "connection", "id", ""));
		for (int i = 0; i < 16 && P->port[i]; i++) {
			snprintf(s->port[i], sizeof s->port[i], "%s", P->ifaces[i]);
			s->want[i] = P->port[i]->value;
			s->nports = i + 1;
		}
	}
	set_busy(1);
	if (nmc_save(P->c, save_done, s) != 0) {
		free(s);
		set_busy(0);
		ui_message(_("Network Connections"), _("NetworkManager isn't running."));
	}
}

static void ok_clicked(Widget *w)
{
	(void)w;
	save(1);
}

static void apply_clicked(Widget *w)
{
	(void)w;
	save(0);
}

static void props_gone(UiWindow *uw)
{
	(void)uw;
	if (np_adv.sh)
		ui_close(np_adv.sh->win);
	form_close_owned(P->sh->win);
	file_browse_close(P->sh->win);
	Widget *secret[] = {P->key1, P->key2, P->xpw, P->vpn_pw, P->wg_priv, P->pp_pw, P->mb_pw, P->mb_pin};
	for (size_t i = 0; i < sizeof secret / sizeof *secret; i++)   /* (the boxes are freed with what's in them) */
		if (secret[i])
			explicit_bzero(secret[i]->text, sizeof secret[i]->text);
	nmc_free(P->c);
	explicit_bzero(P, sizeof *P);
	free(P);
	P = NULL;
}

/* ---------- opening ---------- */

static int kind_of(const NmConn *c)
{
	const char *t = nmc_type(c);
	return !strcmp(t, "802-11-wireless") ? K_WIFI : !strcmp(t, "vpn") ? K_VPN : !strcmp(t, "wireguard") ? K_WG :
	       !strcmp(t, "pppoe") ? K_PPPOE : !strcmp(t, "gsm") || !strcmp(t, "cdma") ? K_MOBILE :
	       !strcmp(t, "bridge") ? K_BRIDGE : !strcmp(t, "bond") ? K_BOND : !strcmp(t, "vlan") ? K_VLAN : K_WIRED;
}

static void build(NmConn *c, int activate, const char *dev, const char *ap)
{
	if (P)
		ui_close(P->sh->win);
	P = calloc(1, sizeof *P);
	if (!P) {
		nmc_free(c);
		return;
	}
	P->c = c;
	P->gen = ++gens;
	P->kind = kind_of(c);
	P->activate = activate;
	snprintf(P->dev, sizeof P->dev, "%s", dev ? dev : "");
	snprintf(P->ap, sizeof P->ap, "%s", ap ? ap : "");
	snprintf(P->section, sizeof P->section, "%s", P->kind == K_WIFI ? "802-11-wireless" : "802-3-ethernet");
	np_ip_setup(&P->ip[0], 4);
	np_ip_setup(&P->ip[1], 6);
	np_ip_read(&P->ip[0], c);
	np_ip_read(&P->ip[1], c);
	for (int f = 0; f < 2; f++) {
		ListEd *l[4] = {&P->ip[f].addrs, &P->ip[f].dns, &P->ip[f].search, &P->ip[f].routes};
		for (int i = 0; i < 4; i++)
			l[i]->changed = np_le_touched;
	}
	const char *tabs[8];
	int nt = 0;
	enum { T_GENERAL, T_SECURITY, T_AUTH, T_OPTIONS, T_PEERS, T_BRIDGE, T_BOND, T_IP4, T_IP6, T_SHARING, T_ADVANCED };
	int pages[8];
	pages[nt] = T_GENERAL, tabs[nt++] = _("General");
	if (P->kind == K_WIFI)
		pages[nt] = T_SECURITY, tabs[nt++] = _("Security");
	if (P->kind == K_WIRED)
		pages[nt] = T_AUTH, tabs[nt++] = _("Authentication");
	if (P->kind == K_VPN)
		pages[nt] = T_OPTIONS, tabs[nt++] = _("Options");
	if (P->kind == K_WG)
		pages[nt] = T_PEERS, tabs[nt++] = _("Peers");
	if (P->kind == K_BRIDGE)
		pages[nt] = T_BRIDGE, tabs[nt++] = _("Bridge");
	if (P->kind == K_BOND)
		pages[nt] = T_BOND, tabs[nt++] = _("Bond");
	pages[nt] = T_IP4, tabs[nt++] = "IPv4";
	pages[nt] = T_IP6, tabs[nt++] = "IPv6";
	if (P->kind == K_WIRED || P->kind == K_WIFI) {
		pages[nt] = T_SHARING, tabs[nt++] = _("Sharing");
		pages[nt] = T_ADVANCED, tabs[nt++] = _("Advanced");
	}
	char title[200];
	snprintf(title, sizeof title, _("%s Properties"), *nmc_str(c, "connection", "id", "") ? nmc_str(c, "connection",
	                                                                                                "id", "")
	                                                                                        : _("New Connection"));
	P->sh = ui_sheet(title, tabs, nt, 400, 470, NULL);
	if (!P->sh) {
		nmc_free(c);
		free(P);
		P = NULL;
		return;
	}
	P->sh->win->on_destroy = props_gone;
	P->sh->ok->on_change = ok_clicked;
	P->sh->apply->on_change = apply_clicked;
	int px, py, pw, ph;
	ui_sheet_page_rect(P->sh, &px, &py, &pw, &ph);
	for (int i = 0; i < nt; i++) {
		P->page = i;
		switch (pages[i]) {
		case T_GENERAL:
			if (P->kind == K_WIFI)
				np_general_wifi(px, py, pw);
			else if (P->kind == K_VPN)
				np_general_vpn(px, py, pw);
			else if (P->kind == K_WG)
				np_general_wg(px, py, pw);
			else if (P->kind == K_PPPOE)
				np_general_pppoe(px, py, pw);
			else if (P->kind == K_MOBILE)
				np_general_mobile(px, py, pw);
			else if (P->kind == K_BRIDGE || P->kind == K_BOND)
				np_general_master(px, py, pw);
			else if (P->kind == K_VLAN)
				np_general_vlan(px, py, pw);
			else
				np_general_wired(px, py, pw);
			break;
		case T_SECURITY: np_security_wifi(px, py, pw); break;
		case T_AUTH: np_auth_wired(px, py, pw); break;
		case T_OPTIONS: np_options_vpn(px, py, pw, ph); break;
		case T_PEERS: np_peers_wg(px, py, pw, ph); break;
		case T_BRIDGE: np_bridge_page(px, py, pw); break;
		case T_BOND: np_bond_page(px, py, pw); break;
		case T_IP4: np_ip_page(&P->ip[0], px, py, pw); break;
		case T_IP6: np_ip_page(&P->ip[1], px, py, pw); break;
		case T_SHARING: np_sharing(px, py, pw); break;
		case T_ADVANCED: np_advanced_page(px, py, pw, ph); break;
		}
	}
	if (!*c->path)   /* (a new one: OK makes it) */
		ui_sheet_changed(P->sh);
	P->sh->win->focus = P->name ? P->name : P->sh->ok;
	if (P->kind == K_WIFI && !*P->ssid->text)
		P->sh->win->focus = P->ssid;
	ui_show(P->sh->win);
}

void props_open(const char *path)
{
	NmConn *c = nmc_load(path);
	if (!c) {
		ui_message(_("Network Connections"), _("This connection's settings couldn't be read."));
		return;
	}
	build(c, 0, NULL, NULL);
}

void props_open_new(NmConn *c, int activate, const char *dev, const char *ap)
{
	build(c, activate, dev, ap);
}
