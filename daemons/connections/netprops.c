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
#define _GNU_SOURCE
#include "net.h"
#include "browse.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { K_WIRED, K_WIFI, K_VPN, K_WG, K_PPPOE, K_MOBILE, K_BRIDGE, K_BOND, K_VLAN };

/* ---------- IP settings: one per family ---------- */

typedef struct {
	int family;                  /* 4 or 6 */
	char method[16];
	ListEd addrs, dns, search, routes;   /* "address/prefix"; "address"; "domain"; "dest/prefix next-hop metric" */
	char gateway[64], dhcp_host[256];
	long metric;                 /* (-1: automatic) */
	int ignore_auto_dns, ignore_auto_routes, never_default, may_fail, privacy;
	/* the page */
	Widget *enable, *auto_ip, *man_ip, *addr, *mask, *gw, *auto_dns, *man_dns, *dns1, *dns2, *advanced;
	Widget *l_addr, *l_mask, *l_gw, *l_dns1, *l_dns2;
} Ip;

/* ---------- the adapter's Advanced properties ---------- */

enum { A_SPEED, A_MTU, A_CLONE, A_LOCK, A_WOL, A_BSSID, A_BAND, A_CHANNEL, A_POWERSAVE, A_PROXY, A_PAC, A_N };

typedef struct {
	int id, choice;
	char text[128];
} Adv;

typedef struct {
	NmConn *c;
	UiSheet *sh;
	int kind, page, activate;
	char dev[128], ap[128];      /* (a new one: to connect on, once it's saved) */
	char section[32];            /* (802-3-ethernet or 802-11-wireless) */
	/* General */
	Widget *name, *autoconnect, *allusers, *metered, *iface;
	char ifaces[16][32];
	int nifaces;
	/* wireless */
	Widget *ssid, *hidden, *mode, *auth, *key1, *key2, *l_key1, *l_key2, *show, *ask_key, *wep_idx, *l_wep_idx;
	/* 802.1X */
	Widget *x_on, *eap, *ident, *anon, *xpw, *inner, *ca, *ca_b, *sysca, *domain, *cert, *cert_b, *pkey, *pkey_b;
	Widget *l_eap, *l_ident, *l_anon, *l_xpw, *l_inner, *l_ca, *l_domain, *l_cert, *l_pkey, *x_ask;
	Widget *browse_target;
	/* Sharing */
	Widget *share;
	/* Advanced */
	Adv adv[A_N];
	int nadv;
	Widget *adv_list, *adv_combo, *adv_edit, *adv_note;
	/* VPN */
	Widget *vpn_user, *vpn_pw, *vpn_ask, *vpn_gw, *vpn_default;
	ListEd opts, secrets;
	char service[128];
	/* WireGuard */
	Widget *wg_priv, *wg_pub, *wg_port, *wg_mtu, *wg_ifname;
	ListEd peers;
	/* PPPoE */
	Widget *pp_user, *pp_pw, *pp_service;
	/* mobile broadband */
	Widget *mb_auto, *mb_apn, *mb_user, *mb_pw, *mb_pin, *mb_roam, *mb_number, *l_mb_apn, *l_mb_user, *l_mb_pw;
	/* bridges, bonds and VLANs: the interface; a bridge's or bond's adapters (ticked: ports) */
	Widget *ifname, *port[16];
	/* bridge */
	Widget *br_stp, *br_prio, *br_fwd, *br_hello, *br_age, *br_ageing, *br_snoop;
	Widget *l_br[4];
	/* bond */
	Widget *bd_mode, *bd_mii, *bd_primary, *bd_lacp, *bd_hash, *l_bd_primary, *l_bd_lacp, *l_bd_hash;
	int bd_y;                    /* (where the mode's own settings start: only its own are shown, one under another) */
	ListEd bond_opts;            /* (bond.options as they were: what isn't on the page stays) */
	/* VLAN */
	Widget *vl_id;
	Ip ip[2];
	int saving;
} Props;

static Props *P;

static Widget *on(Widget *w)
{
	ui_on_page(w, P->sh->tabs, P->page);
	return w;
}

static void touched(Widget *w)
{
	(void)w;
	if (P && P->sh)
		ui_sheet_changed(P->sh);
}

static void le_touched(ListEd *le)
{
	(void)le;
	touched(NULL);
}

static Widget *label(int x, int y, int w, const char *t)
{
	return on(ui_add(P->sh->win, UI_LABEL, x, y + 3, w, 16, t));
}

static Widget *edit(int x, int y, int w, const char *t)
{
	Widget *e = on(ui_add(P->sh->win, UI_EDIT, x, y, w, 21, t ? t : ""));
	e->on_change = touched;
	return e;
}

static Widget *check(int x, int y, int w, const char *t, int v)
{
	Widget *c = on(ui_add(P->sh->win, UI_CHECK, x, y, w, 18, t));
	c->value = v;
	c->on_change = touched;
	return c;
}

static Widget *combo(int x, int y, int w, const char *const *items, int n, int v)
{
	Widget *c = on(ui_add(P->sh->win, UI_COMBO, x, y, w, 21, ""));
	ui_set_items(c, items, n);
	c->value = v;
	c->on_change = touched;
	return c;
}

static void show(Widget *w, int on_)
{
	if (w)
		w->hidden = !on_;
}

/* the widest of some labels, for the boxes beside them to line up */
static int widest(const char *const *t, int n)
{
	int w = 0;
	for (int i = 0; i < n; i++) {
		int k = font_width(ui_font(0), t[i], -1);
		w = k > w ? k : w;
	}
	return w + 10;
}

/* ---------- reading the network adapters (for "Connect using") ---------- */

static void read_ifaces(const char *want)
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

/* ---------- IP: the model, read and written ---------- */

static const char *sec_of(const Ip *ip)
{
	return ip->family == 6 ? "ipv6" : "ipv4";
}

static void addr_row(ListEd *le, const char *item, char *out, size_t n)
{
	Ip *ip = le->data;
	char a[128] = "";
	int prefix = 0;
	sscanf(item, "%127[^/]/%d", a, &prefix);
	if (ip->family == 4) {
		char m[32];
		nm_prefix_mask(prefix, m, sizeof m);
		snprintf(out, n, "%s\t%s", a, m);
	} else
		snprintf(out, n, "%s\t%d", a, prefix);
}

static void addr_split(ListEd *le, const char *item, char (*v)[256], int *checked)
{
	Ip *ip = le->data;
	int prefix = 0;
	(void)checked;
	sscanf(item, "%255[^/]/%d", v[0], &prefix);
	if (ip->family == 4)
		nm_prefix_mask(prefix, v[1], 256);
	else
		snprintf(v[1], 256, "%d", prefix);
}

static const char *addr_make(ListEd *le, char (*v)[256], int checked, char *out, size_t n)
{
	Ip *ip = le->data;
	(void)checked;
	if (!nm_ip_valid(v[0], ip->family))
		return ip->family == 4 ? _("Type an IP address, such as 192.168.0.10.") : _("Type an IPv6 address.");
	int prefix = ip->family == 4 ? nm_mask_prefix(v[1]) : atoi(v[1]);
	if (prefix < 1 || prefix > (ip->family == 4 ? 32 : 128))
		return ip->family == 4 ? _("Type a subnet mask, such as 255.255.255.0.") : _("Type a prefix length from 1 to 128.");
	snprintf(out, n, "%s/%d", v[0], prefix);
	return NULL;
}

static const char *dns_make(ListEd *le, char (*v)[256], int checked, char *out, size_t n)
{
	Ip *ip = le->data;
	(void)checked;
	if (!nm_ip_valid(v[0], ip->family))
		return ip->family == 4 ? _("Type a DNS server's IP address, such as 1.1.1.1.") : _("Type a DNS server's IPv6 address.");
	snprintf(out, n, "%s", v[0]);
	return NULL;
}

static const char *search_make(ListEd *le, char (*v)[256], int checked, char *out, size_t n)
{
	(void)le, (void)checked;
	if (!*v[0] || strchr(v[0], ' '))
		return _("Type a domain name, such as example.com.");
	snprintf(out, n, "%s", v[0]);
	return NULL;
}

static void route_row(ListEd *le, const char *item, char *out, size_t n)
{
	Ip *ip = le->data;
	char d[128] = "", hop[128] = "-", mask[32];
	int prefix = 0;
	long metric = -1;
	sscanf(item, "%127[^/]/%d %127s %ld", d, &prefix, hop, &metric);
	if (ip->family == 4)
		nm_prefix_mask(prefix, mask, sizeof mask);
	else
		snprintf(mask, sizeof mask, "%d", prefix);
	char m[24] = "";
	if (metric >= 0)
		snprintf(m, sizeof m, "%ld", metric);
	snprintf(out, n, "%s\t%s\t%s\t%s", d, mask, strcmp(hop, "-") ? hop : "", m);
}

static void route_split(ListEd *le, const char *item, char (*v)[256], int *checked)
{
	Ip *ip = le->data;
	char hop[128] = "-";
	int prefix = 0;
	long metric = -1;
	(void)checked;
	sscanf(item, "%255[^/]/%d %127s %ld", v[0], &prefix, hop, &metric);
	if (ip->family == 4)
		nm_prefix_mask(prefix, v[1], 256);
	else
		snprintf(v[1], 256, "%d", prefix);
	snprintf(v[2], 256, "%s", strcmp(hop, "-") ? hop : "");
	if (metric >= 0)
		snprintf(v[3], 256, "%ld", metric);
}

static const char *route_make(ListEd *le, char (*v)[256], int checked, char *out, size_t n)
{
	Ip *ip = le->data;
	(void)checked;
	if (!nm_ip_valid(v[0], ip->family))
		return _("Type the destination network's address.");
	int prefix = ip->family == 4 ? nm_mask_prefix(v[1]) : atoi(v[1]);
	if (prefix < 0 || prefix > (ip->family == 4 ? 32 : 128) || (ip->family == 6 && !*v[1]))
		return ip->family == 4 ? _("Type a subnet mask, such as 255.255.255.0.") : _("Type a prefix length from 0 to 128.");
	if (*v[2] && !nm_ip_valid(v[2], ip->family))
		return _("Type the gateway's address, or leave it empty.");
	char *end;
	long metric = *v[3] ? strtol(v[3], &end, 10) : -1;
	if (*v[3] && (*end || metric < 0))
		return _("The metric is a number (or empty: automatic).");
	snprintf(out, n, "%s/%d %s %ld", v[0], prefix, *v[2] ? v[2] : "-", metric);
	return NULL;
}

static void list_from(ListEd *le, char (*items)[256], int n)
{
	le->n = 0;
	for (int i = 0; i < n && le->n < LE_MAX; i++)
		snprintf(le->items[le->n++], LE_LEN, "%.255s", items[i]);
}

static void ip_setup(Ip *ip, int family)
{
	memset(ip, 0, sizeof *ip);
	ip->family = family;
	ListEd *l[4] = {&ip->addrs, &ip->dns, &ip->search, &ip->routes};
	for (int i = 0; i < 4; i++)
		l[i]->data = ip, l[i]->editing = -1;
	ip->addrs.title = _("TCP/IP Address");
	ip->addrs.form = (FormSpec){.n = 2, .labels = {_("IP address:"), family == 4 ? _("Subnet mask:") : _("Prefix length:")}};
	ip->addrs.row = addr_row, ip->addrs.split = addr_split, ip->addrs.make = addr_make;
	ip->addrs.ncols = 2;
	ip->addrs.cols[0] = _("IP address"), ip->addrs.cols[1] = family == 4 ? _("Subnet mask") : _("Prefix");
	ip->addrs.col_w[0] = 160, ip->addrs.col_w[1] = 120;
	ip->dns.title = _("TCP/IP DNS Server");
	ip->dns.form = (FormSpec){.n = 1, .labels = {_("DNS server:")}};
	ip->dns.make = dns_make;
	ip->dns.ncols = 1, ip->dns.cols[0] = _("DNS server"), ip->dns.col_w[0] = 260;
	ip->search.title = _("TCP/IP Domain Suffix");
	ip->search.form = (FormSpec){.n = 1, .labels = {_("Domain suffix:")}};
	ip->search.make = search_make;
	ip->search.ncols = 1, ip->search.cols[0] = _("Domain suffix"), ip->search.col_w[0] = 260;
	ip->routes.title = _("TCP/IP Route");
	ip->routes.form = (FormSpec){.n = 4, .labels = {_("Destination:"), family == 4 ? _("Subnet mask:") : _("Prefix length:"),
	                                                 _("Gateway:"), _("Metric:")}};
	ip->routes.row = route_row, ip->routes.split = route_split, ip->routes.make = route_make;
	ip->routes.ncols = 4;
	ip->routes.cols[0] = _("Destination"), ip->routes.cols[1] = family == 4 ? _("Subnet mask") : _("Prefix");
	ip->routes.cols[2] = _("Gateway"), ip->routes.cols[3] = _("Metric");
	ip->routes.col_w[0] = 96, ip->routes.col_w[1] = 90, ip->routes.col_w[2] = 90, ip->routes.col_w[3] = 50;
}

static void ip_read(Ip *ip, const NmConn *c)
{
	const char *s = sec_of(ip);
	snprintf(ip->method, sizeof ip->method, "%s", nmc_str(c, s, "method", "auto"));
	char d[LE_MAX][1024], l[LE_MAX][256];
	int n = nmc_dicts(c, s, "address-data", d, LE_MAX);
	ip->addrs.n = 0;
	for (int i = 0; i < n; i++) {
		char a[128], p[16];
		if (nmc_dict_get(d[i], "address", a, sizeof a) && nmc_dict_get(d[i], "prefix", p, sizeof p))
			snprintf(ip->addrs.items[ip->addrs.n++], LE_LEN, "%s/%s", a, p);
	}
	n = nmc_list(c, s, "dns", l, LE_MAX);
	list_from(&ip->dns, l, n);
	n = nmc_list(c, s, "dns-search", l, LE_MAX);
	list_from(&ip->search, l, n);
	n = nmc_dicts(c, s, "route-data", d, LE_MAX);
	ip->routes.n = 0;
	for (int i = 0; i < n; i++) {
		char dest[128], p[16], hop[128], m[24];
		if (!nmc_dict_get(d[i], "dest", dest, sizeof dest) || !nmc_dict_get(d[i], "prefix", p, sizeof p))
			continue;
		if (!nmc_dict_get(d[i], "next-hop", hop, sizeof hop) || !*hop)
			snprintf(hop, sizeof hop, "-");
		if (!nmc_dict_get(d[i], "metric", m, sizeof m))
			snprintf(m, sizeof m, "-1");
		snprintf(ip->routes.items[ip->routes.n++], LE_LEN, "%s/%s %s %s", dest, p, hop, m);
	}
	snprintf(ip->gateway, sizeof ip->gateway, "%s", nmc_str(c, s, "gateway", ""));
	snprintf(ip->dhcp_host, sizeof ip->dhcp_host, "%s", nmc_str(c, s, "dhcp-hostname", ""));
	ip->metric = (long)nmc_int(c, s, "route-metric", -1);
	ip->ignore_auto_dns = (int)nmc_int(c, s, "ignore-auto-dns", 0);
	ip->ignore_auto_routes = (int)nmc_int(c, s, "ignore-auto-routes", 0);
	ip->never_default = (int)nmc_int(c, s, "never-default", 0);
	ip->may_fail = (int)nmc_int(c, s, "may-fail", 1);
	ip->privacy = (int)nmc_int(c, s, "ip6-privacy", -1);
}

static void ip_write(const Ip *ip, NmConn *c)
{
	const char *s = sec_of(ip);
	char l[LE_MAX][256];
	nmc_set_str(c, s, "method", ip->method);
	int manual_ok = strcmp(ip->method, "disabled") && strcmp(ip->method, "ignore") && strcmp(ip->method, "link-local");
	for (int i = 0; i < ip->addrs.n; i++)
		snprintf(l[i], 256, "%.255s", ip->addrs.items[i]);
	nmc_set_addresses(c, s, l, manual_ok ? ip->addrs.n : 0);   /* (no addresses where the method has none) */
	for (int i = 0; i < ip->dns.n; i++)
		snprintf(l[i], 256, "%.255s", ip->dns.items[i]);
	nmc_set_dns(c, s, l, manual_ok ? ip->dns.n : 0);
	for (int i = 0; i < ip->search.n; i++)
		snprintf(l[i], 256, "%.255s", ip->search.items[i]);
	nmc_set_strv(c, s, "dns-search", l, manual_ok ? ip->search.n : 0);
	for (int i = 0; i < ip->routes.n; i++)
		snprintf(l[i], 256, "%.255s", ip->routes.items[i]);
	nmc_set_routes(c, s, l, manual_ok ? ip->routes.n : 0);
	if (*ip->gateway && manual_ok && ip->addrs.n)
		nmc_set_str(c, s, "gateway", ip->gateway);
	else
		nmc_unset(c, s, "gateway");
	if (*ip->dhcp_host)
		nmc_set_str(c, s, "dhcp-hostname", ip->dhcp_host);
	else
		nmc_unset(c, s, "dhcp-hostname");
	nmc_set_i64(c, s, "route-metric", ip->metric < 0 ? -1 : ip->metric);
	nmc_set_bool(c, s, "ignore-auto-dns", manual_ok && ip->ignore_auto_dns);
	nmc_set_bool(c, s, "ignore-auto-routes", manual_ok && ip->ignore_auto_routes);
	nmc_set_bool(c, s, "never-default", ip->never_default);
	nmc_set_bool(c, s, "may-fail", ip->may_fail);
	if (ip->family == 6)
		nmc_set_i32(c, s, "ip6-privacy", ip->privacy);
}

/* ---------- IP: the page (as Internet Protocol (TCP/IP) Properties) ---------- */

static int is_auto(const Ip *ip)
{
	return strcmp(ip->method, "manual") != 0;
}

static int is_off(const Ip *ip)
{
	return !strcmp(ip->method, "disabled") || !strcmp(ip->method, "ignore");
}

static void ip_page_state(Ip *ip)
{
	int on_ = ip->enable->value, man = ip->man_ip->value;
	ip->auto_ip->disabled = ip->man_ip->disabled = !on_;
	Widget *f[] = {ip->addr, ip->mask, ip->gw, ip->l_addr, ip->l_mask, ip->l_gw};
	for (int i = 0; i < 6; i++)
		f[i]->disabled = !on_ || !man;
	if (man) {   /* (a fixed address: the DNS servers have to be given too, as in Windows) */
		ip->man_dns->value = 1;
		ip->auto_dns->value = 0;
	}
	ip->auto_dns->disabled = !on_ || man;
	ip->man_dns->disabled = !on_;
	Widget *g[] = {ip->dns1, ip->dns2, ip->l_dns1, ip->l_dns2};
	for (int i = 0; i < 4; i++)
		g[i]->disabled = !on_ || !ip->man_dns->value;
	ip->advanced->disabled = !on_;
	ui_redraw(P->sh->win);
}

static void ip_clicked(Widget *w)
{
	touched(w);
	ip_page_state(w->data);
}

/* the page's boxes into the model (the first address, the gateway, the first two DNS servers) */
static const char *ip_from_page(Ip *ip)
{
	if (!ip->enable->value) {
		snprintf(ip->method, sizeof ip->method, "disabled");
		return NULL;
	}
	if (ip->man_ip->value) {
		if (!nm_ip_valid(ip->addr->text, ip->family))
			return ip->family == 4 ? _("Type an IP address, such as 192.168.0.10.") : _("Type an IPv6 address.");
		int prefix = ip->family == 4 ? nm_mask_prefix(ip->mask->text) : atoi(ip->mask->text);
		if (prefix < 1 || prefix > (ip->family == 4 ? 32 : 128))
			return ip->family == 4 ? _("Type a subnet mask, such as 255.255.255.0.") : _("Type a prefix length from 1 to 128.");
		if (*ip->gw->text && !nm_ip_valid(ip->gw->text, ip->family))
			return _("Type the default gateway's address, or leave it empty.");
		snprintf(ip->method, sizeof ip->method, "manual");
		char first[LE_LEN];
		snprintf(first, sizeof first, "%s/%d", ip->addr->text, prefix);
		if (!ip->addrs.n)
			ip->addrs.n = 1;
		snprintf(ip->addrs.items[0], LE_LEN, "%s", first);
		snprintf(ip->gateway, sizeof ip->gateway, "%.63s", ip->gw->text);
	} else {
		if (!is_auto(ip)) {   /* (from a fixed address to automatic: the fixed one goes, as in Windows) */
			ip->addrs.n = 0;
			ip->gateway[0] = 0;
		}
		if (!is_auto(ip) || is_off(ip))   /* (the automatic way it had, else the usual one) */
			snprintf(ip->method, sizeof ip->method, "auto");
	}
	if (ip->man_dns->value) {
		const char *d[2] = {ip->dns1->text, ip->dns2->text};
		for (int i = 0; i < 2; i++)
			if (*d[i] && !nm_ip_valid(d[i], ip->family))
				return _("Type the DNS servers' IP addresses, or leave them empty.");
		/* (the two boxes: the list's first two; more from Advanced stay after them) */
		char rest[LE_MAX][LE_LEN];
		int nrest = 0;
		for (int i = 2; i < ip->dns.n; i++)
			memcpy(rest[nrest++], ip->dns.items[i], LE_LEN);
		ip->dns.n = 0;
		for (int i = 0; i < 2; i++)
			if (*d[i])
				snprintf(ip->dns.items[ip->dns.n++], LE_LEN, "%s", d[i]);
		for (int i = 0; i < nrest; i++)
			memcpy(ip->dns.items[ip->dns.n++], rest[i], LE_LEN);
		if (!ip->man_ip->value && ip->dns.n)
			ip->ignore_auto_dns = 1;   /* (Windows' meaning: these instead of the network's) */
	} else {
		ip->dns.n = 0;
		ip->ignore_auto_dns = 0;
	}
	return NULL;
}

static void ip_to_page(Ip *ip)
{
	ip->enable->value = !is_off(ip);
	int man = !strcmp(ip->method, "manual");
	ip->man_ip->value = man, ip->auto_ip->value = !man;
	char a[128] = "", m[32] = "";
	int prefix = 0;
	if (ip->addrs.n && sscanf(ip->addrs.items[0], "%127[^/]/%d", a, &prefix) == 2) {
		if (ip->family == 4)
			nm_prefix_mask(prefix, m, sizeof m);
		else
			snprintf(m, sizeof m, "%d", prefix);
	}
	ui_set_text(ip->addr, man ? a : "");
	ui_set_text(ip->mask, man ? m : "");
	ui_set_text(ip->gw, man ? ip->gateway : "");
	int mdns = ip->dns.n > 0 || man;
	ip->man_dns->value = mdns, ip->auto_dns->value = !mdns;
	ui_set_text(ip->dns1, ip->dns.n > 0 ? ip->dns.items[0] : "");
	ui_set_text(ip->dns2, ip->dns.n > 1 ? ip->dns.items[1] : "");
	ip_page_state(ip);
}

/* ---------- Advanced TCP/IP Settings ---------- */

static struct {
	UiSheet *sh;
	Ip *ip, saved;
	Widget *gw, *metric, *linklocal, *v6mode, *privacy, *also_dns, *dhcp_host, *ign_routes, *never_def, *require;
} A;

static void adv_gone(UiWindow *uw)
{
	(void)uw;
	A.sh = NULL;
}

static void adv_cancel(Widget *w)
{
	if (A.ip)   /* (what it was before) */
		*A.ip = A.saved;
	ui_close(w->win);
}

static void adv_wm_close(UiWindow *uw)
{
	if (A.ip)
		*A.ip = A.saved;
	ui_close(uw);
}

static void adv_ok(Widget *w)
{
	Ip *ip = A.ip;
	const char *gw = A.gw->text;
	if (*gw && !nm_ip_valid(gw, ip->family)) {
		ui_message(_("Advanced TCP/IP Settings"), _("Type the default gateway's address, or leave it empty."));
		return;
	}
	char *end;
	long metric = *A.metric->text ? strtol(A.metric->text, &end, 10) : -1;
	if (*A.metric->text && (*end || metric < 0)) {
		ui_message(_("Advanced TCP/IP Settings"), _("The interface metric is a number (or empty: automatic)."));
		return;
	}
	snprintf(ip->gateway, sizeof ip->gateway, "%.63s", gw);
	ip->metric = metric;
	if (A.linklocal && !A.linklocal->disabled)
		snprintf(ip->method, sizeof ip->method, "%s", A.linklocal->value ? "link-local" : "auto");
	if (A.v6mode && !A.v6mode->disabled)
		snprintf(ip->method, sizeof ip->method, "%s", (const char *[]){"auto", "dhcp", "link-local"}[A.v6mode->value]);
	if (A.privacy)
		ip->privacy = A.privacy->value - 1;
	ip->ignore_auto_dns = !A.also_dns->value;
	snprintf(ip->dhcp_host, sizeof ip->dhcp_host, "%.255s", A.dhcp_host->text);
	ip->ignore_auto_routes = A.ign_routes->value;
	ip->never_default = A.never_def->value;
	ip->may_fail = !A.require->value;
	if (!strcmp(ip->method, "manual") && !ip->addrs.n) {
		ui_message(_("Advanced TCP/IP Settings"), _("A fixed configuration needs at least one IP address."));
		return;
	}
	ListEd *l[4] = {&ip->addrs, &ip->dns, &ip->search, &ip->routes};
	for (int i = 0; i < 4; i++)   /* (their widgets go with the dialog) */
		l[i]->list = l[i]->add = l[i]->edit = l[i]->remove = l[i]->up = l[i]->down = NULL;
	A.ip = NULL;
	ui_close(w->win);
	ip_to_page(ip);
	touched(NULL);
}

static void adv_open(Widget *w)
{
	Ip *ip = w->data;
	const char *err = ip_from_page(ip);
	if (err) {
		ui_message(_("Advanced TCP/IP Settings"), err);
		return;
	}
	if (A.sh)
		ui_close(A.sh->win);
	const char *tabs[] = {_("IP Settings"), _("DNS"), _("Routes")};
	A.sh = ui_sheet(ip->family == 6 ? _("Advanced TCP/IP Settings (IPv6)") : _("Advanced TCP/IP Settings"), tabs, 3,
	                400, 430, NULL);
	if (!A.sh)
		return;
	A.ip = ip;
	A.saved = *ip;
	UiWindow *uw = A.sh->win;
	uw->on_destroy = adv_gone;
	XSetTransientForHint(ui_display(), uw->xwin, P->sh->win->xwin);
	A.sh->apply->hidden = 1;   /* (OK and Cancel, as Windows' had) */
	A.sh->ok->x = A.sh->cancel->x, A.sh->cancel->x = A.sh->apply->x;
	A.sh->ok->on_change = adv_ok;
	A.sh->cancel->on_change = adv_cancel;
	uw->on_close = adv_wm_close;
	int px, py, pw, ph;
	ui_sheet_page_rect(A.sh, &px, &py, &pw, &ph);
	Widget *t = A.sh->tabs;
	int auto_ = is_auto(ip), v4 = ip->family == 4;
	/* IP Settings */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("IP addresses:")), t, 0);
	listed_add(&ip->addrs, uw, t, 0, px, py + 18, pw, 110, 0);
	char m[24] = "";
	if (ip->metric >= 0)
		snprintf(m, sizeof m, "%ld", ip->metric);
	int y = py + 18 + 110 + 38;
	const char *labs[] = {_("Default gateway:"), _("Interface metric:")};
	int lw = widest(labs, 2);
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw, 16, labs[0]), t, 0);
	A.gw = ui_add(uw, UI_EDIT, px + lw, y, 160, 21, ip->gateway);
	ui_on_page(A.gw, t, 0);
	y += 28;
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw, 16, labs[1]), t, 0);
	A.metric = ui_add(uw, UI_EDIT, px + lw, y, 60, 21, m);
	ui_on_page(A.metric, t, 0);
	ui_on_page(ui_add(uw, UI_LABEL, px + lw + 66, y + 3, pw - lw - 66, 16, _("(empty: automatic)")), t, 0);
	y += 30;
	A.linklocal = A.v6mode = A.privacy = NULL;
	if (v4) {
		A.linklocal = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Link-local address only, without DHCP (169.254.x.x)"));
		A.linklocal->value = !strcmp(ip->method, "link-local");
		A.linklocal->disabled = !auto_;
		ui_on_page(A.linklocal, t, 0);
	} else {
		const char *modes[] = {_("Automatic (router advertisements and DHCPv6)"), _("DHCPv6 only"), _("Link-local only")};
		const char *priv[] = {_("Default"), _("Off"), _("On, preferring the public address"), _("On, preferring a temporary address")};
		const char *l2[] = {_("Automatic:"), _("Privacy extensions:")};
		int lw2 = widest(l2, 2);
		ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw2, 16, l2[0]), t, 0);
		A.v6mode = ui_add(uw, UI_COMBO, px + lw2, y, pw - lw2, 21, "");
		ui_set_items(A.v6mode, modes, 3);
		A.v6mode->value = !strcmp(ip->method, "dhcp") ? 1 : !strcmp(ip->method, "link-local") ? 2 : 0;
		A.v6mode->disabled = !auto_ || !strcmp(ip->method, "shared");
		ui_on_page(A.v6mode, t, 0);
		y += 28;
		ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw2, 16, l2[1]), t, 0);
		A.privacy = ui_add(uw, UI_COMBO, px + lw2, y, pw - lw2, 21, "");
		ui_set_items(A.privacy, priv, 4);
		A.privacy->value = ip->privacy < -1 || ip->privacy > 2 ? 0 : ip->privacy + 1;
		ui_on_page(A.privacy, t, 0);
	}
	/* DNS */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("DNS server addresses, in order of use:")), t, 1);
	listed_add(&ip->dns, uw, t, 1, px, py + 18, pw, 84, 1);
	y = py + 18 + 84 + 34;
	A.also_dns = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Also use the DNS servers the network gives"));
	A.also_dns->value = !ip->ignore_auto_dns;
	A.also_dns->disabled = !auto_;
	ui_on_page(A.also_dns, t, 1);
	y += 26;
	ui_on_page(ui_add(uw, UI_LABEL, px, y, pw, 16, _("Append these DNS suffixes (in order):")), t, 1);
	listed_add(&ip->search, uw, t, 1, px, y + 18, pw, 64, 1);
	y += 18 + 64 + 34;
	const char *l3[] = {_("Name sent to the DHCP server:")};
	int lw3 = widest(l3, 1);
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw3, 16, l3[0]), t, 1);
	A.dhcp_host = ui_add(uw, UI_EDIT, px + lw3, y, pw - lw3, 21, ip->dhcp_host);
	A.dhcp_host->disabled = !auto_;
	ui_on_page(A.dhcp_host, t, 1);
	/* Routes */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Routes to other networks:")), t, 2);
	listed_add(&ip->routes, uw, t, 2, px, py + 18, pw, 150, 0);
	y = py + 18 + 150 + 38;
	A.ign_routes = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Ignore the routes the network gives"));
	A.ign_routes->value = ip->ignore_auto_routes;
	A.ign_routes->disabled = !auto_;
	A.never_def = ui_add(uw, UI_CHECK, px, y + 22, pw, 18, _("Use this connection only for resources on its network"));
	A.never_def->value = ip->never_default;
	A.require = ui_add(uw, UI_CHECK, px, y + 44, pw, 18,
	                   v4 ? _("Require IPv4 for this connection to complete") : _("Require IPv6 for this connection to complete"));
	A.require->value = !ip->may_fail;
	ui_on_page(A.ign_routes, t, 2);
	ui_on_page(A.never_def, t, 2);
	ui_on_page(A.require, t, 2);
	ui_show(uw);
}

static void ip_page(Ip *ip, int px, int py, int pw)
{
	UiWindow *uw = P->sh->win;
	int v4 = ip->family == 4;
	ip->enable = check(px, py, pw, v4 ? _("Use IPv4 on this connection") : _("Use IPv6 on this connection"), 1);
	ip->enable->data = ip;
	ip->enable->on_change = ip_clicked;
	label(px, py + 24, pw, _("You can get IP settings assigned automatically if your network supports them. Otherwise, "
	                         "ask your network administrator for the settings to use."))->h = 44;
	int y = py + 72;
	ip->auto_ip = on(ui_add(uw, UI_RADIO, px, y, pw, 18, _("Obtain an IP address automatically")));
	ip->man_ip = on(ui_add(uw, UI_RADIO, px, y + 22, pw, 18, _("Use the following IP address:")));
	ip->auto_ip->group = ip->man_ip->group = 10 + ip->family;
	const char *labs[] = {_("IP address:"), v4 ? _("Subnet mask:") : _("Prefix length:"), _("Default gateway:"),
	                      _("Preferred DNS server:"), _("Alternate DNS server:")};
	int lw = widest(labs, 5), fx = px + 18, ew = v4 ? 140 : pw - 18 - lw;
	y += 46;
	ip->l_addr = label(fx, y, lw, labs[0]);
	ip->addr = edit(fx + lw, y, ew, "");
	ip->l_mask = label(fx, y + 26, lw, labs[1]);
	ip->mask = edit(fx + lw, y + 26, v4 ? ew : 50, "");
	ip->l_gw = label(fx, y + 52, lw, labs[2]);
	ip->gw = edit(fx + lw, y + 52, ew, "");
	y += 84;
	ip->auto_dns = on(ui_add(uw, UI_RADIO, px, y, pw, 18, _("Obtain DNS server address automatically")));
	ip->man_dns = on(ui_add(uw, UI_RADIO, px, y + 22, pw, 18, _("Use the following DNS server addresses:")));
	ip->auto_dns->group = ip->man_dns->group = 20 + ip->family;
	y += 46;
	ip->l_dns1 = label(fx, y, lw, labs[3]);
	ip->dns1 = edit(fx + lw, y, ew, "");
	ip->l_dns2 = label(fx, y + 26, lw, labs[4]);
	ip->dns2 = edit(fx + lw, y + 26, ew, "");
	Widget *r[] = {ip->auto_ip, ip->man_ip, ip->auto_dns, ip->man_dns};
	for (int i = 0; i < 4; i++)
		r[i]->data = ip, r[i]->on_change = ip_clicked;
	ip->advanced = on(ui_add(uw, UI_BUTTON, px + pw - 90, y + 58, 90, 23, _("Advanced...")));
	ip->advanced->data = ip;
	ip->advanced->on_change = adv_open;
	ip_to_page(ip);
}

/* ---------- 802.1X ---------- */

static const char *const eap_names[] = {"peap", "ttls", "tls", "pwd", "fast", "md5"};
static const char *const inner_peap[] = {"mschapv2", "gtc", "md5"};
static const char *const inner_ttls[] = {"pap", "chap", "mschap", "mschapv2"};

static int eap_now(void)
{
	return P->eap ? P->eap->value : 0;
}

static void inner_fill(void)
{
	int e = eap_now();
	const char *peap[] = {"MSCHAPv2", "GTC", "MD5"}, *ttls[] = {"PAP", "CHAP", "MSCHAP", "MSCHAPv2"};
	char cur[16];
	const char *had = nmc_str(P->c, "802-1x", "phase2-auth", "mschapv2");
	snprintf(cur, sizeof cur, "%s", had);
	if (e == 1) {
		ui_set_items(P->inner, ttls, 4);
		P->inner->value = 3;
		for (int i = 0; i < 4; i++)
			if (!strcmp(cur, inner_ttls[i]))
				P->inner->value = i;
	} else {
		ui_set_items(P->inner, peap, 3);
		P->inner->value = 0;
		for (int i = 0; i < 3; i++)
			if (!strcmp(cur, inner_peap[i]))
				P->inner->value = i;
	}
}

static void x_state(void)
{
	if (!P->eap)
		return;
	int on_ = !P->x_on || P->x_on->value, e = eap_now(), tls = e == 2;
	if (P->kind == K_WIFI) {   /* (the Security page: shown for the enterprise kinds only) */
		int a = P->auth->value;
		on_ = a == 6 || a == 7 || a == 8;
		Widget *x[] = {P->l_eap, P->eap, P->l_ident, P->ident, P->l_anon, P->anon, P->l_xpw, P->xpw, P->l_inner,
		               P->inner, P->l_ca, P->ca, P->ca_b, P->sysca, P->l_domain, P->domain, P->l_cert, P->cert,
		               P->cert_b, P->l_pkey, P->pkey, P->pkey_b, P->x_ask};
		for (int i = 0; i < (int)(sizeof x / sizeof *x); i++)
			show(x[i], on_);
		if (!on_) {
			ui_redraw(P->sh->win);
			return;
		}
	}
	Widget *all[] = {P->l_eap, P->eap, P->l_ident, P->ident, P->l_anon, P->anon, P->l_xpw, P->xpw, P->l_inner, P->inner,
	                 P->l_ca, P->ca, P->ca_b, P->sysca, P->l_domain, P->domain, P->l_cert, P->cert, P->cert_b,
	                 P->l_pkey, P->pkey, P->pkey_b, P->x_ask};
	for (int i = 0; i < (int)(sizeof all / sizeof *all); i++)
		all[i]->disabled = !on_;
	/* TLS: a certificate and its key instead of a password and an inner method */
	show(P->l_anon, !tls), show(P->anon, !tls), show(P->l_inner, !tls && e < 3), show(P->inner, !tls && e < 3);
	show(P->l_cert, tls), show(P->cert, tls), show(P->cert_b, tls);
	show(P->l_pkey, tls), show(P->pkey, tls), show(P->pkey_b, tls);
	ui_set_text(P->l_xpw, tls ? _("Key password:") : _("Password:"));
	ui_redraw(P->sh->win);
}

static void eap_changed(Widget *w)
{
	touched(w);
	inner_fill();
	x_state();
}

static void cert_picked(const char *path)
{
	if (P && P->browse_target) {
		ui_set_text(P->browse_target, path);
		touched(NULL);
		ui_redraw(P->sh->win);
	}
}

static void cert_browse(Widget *w)
{
	static const char *const exts[] = {".pem", ".crt", ".cer", ".der", ".key", ".p12", ".pfx", NULL};
	P->browse_target = w->data;
	file_browse(P->sh->win, *P->browse_target->text ? P->browse_target->text : NULL, exts, "text-x-generic", cert_picked);
}

static void path_of(const char *sec, const char *key, char *out, size_t n)
{
	char b[1100];
	out[0] = 0;
	if (nmc_bytes(P->c, sec, key, b, sizeof b) > 0 && !strncmp(b, "file://", 7))
		snprintf(out, n, "%.*s", (int)n - 1, b + 7);
}

/* the 802.1X boxes, from y on the current page */
static void x_page(int px, int py, int pw)
{
	UiWindow *uw = P->sh->win;
	const char *labs[] = {_("Authentication method:"), _("Identity:"), _("Anonymous identity:"), _("Password:"),
	                      _("Key password:"), _("Inner authentication:"), _("CA certificate:"), _("Domain:"),
	                      _("User certificate:"), _("Private key:")};
	int lw = widest(labs, 10), ex = px + lw, ew = pw - lw;
	const char *eaps[] = {"PEAP", "TTLS", "TLS", "PWD", "FAST", "MD5"};
	char had[16] = "peap", t[1024];
	char l[4][256];
	if (nmc_list(P->c, "802-1x", "eap", l, 4) > 0)
		snprintf(had, sizeof had, "%.15s", l[0]);
	int e = 0;
	for (int i = 0; i < 6; i++)
		if (!strcmp(had, eap_names[i]))
			e = i;
	int y = py;
	P->l_eap = label(px, y, lw, labs[0]);
	int neap = P->kind == K_WIRED ? 6 : 5;   /* (MD5: wired only) */
	P->eap = combo(ex, y, ew, eaps, neap, e < neap ? e : 0);
	P->eap->on_change = eap_changed;
	y += 26;
	P->l_ident = label(px, y, lw, labs[1]);
	P->ident = edit(ex, y, ew, nmc_str(P->c, "802-1x", "identity", ""));
	y += 26;
	P->l_anon = label(px, y, lw, labs[2]);
	P->anon = edit(ex, y, ew, nmc_str(P->c, "802-1x", "anonymous-identity", ""));
	P->l_cert = label(px, y, lw, labs[8]);
	path_of("802-1x", "client-cert", t, sizeof t);
	P->cert = edit(ex, y, ew - 28, t);
	P->cert_b = on(ui_add(uw, UI_BUTTON, px + pw - 24, y, 24, 21, "..."));
	P->cert_b->data = P->cert, P->cert_b->on_change = cert_browse;
	y += 26;
	P->l_xpw = label(px, y, lw, labs[3]);
	int tls = e == 2;
	P->xpw = edit(ex, y, ew, nmc_str(P->c, "802-1x", tls ? "private-key-password" : "password", ""));
	P->xpw->password = 1;
	y += 26;
	P->l_inner = label(px, y, lw, labs[5]);
	P->inner = combo(ex, y, ew, NULL, 0, 0);
	inner_fill();
	P->l_pkey = label(px, y, lw, labs[9]);
	path_of("802-1x", "private-key", t, sizeof t);
	P->pkey = edit(ex, y, ew - 28, t);
	P->pkey_b = on(ui_add(uw, UI_BUTTON, px + pw - 24, y, 24, 21, "..."));
	P->pkey_b->data = P->pkey, P->pkey_b->on_change = cert_browse;
	y += 26;
	P->l_ca = label(px, y, lw, labs[6]);
	path_of("802-1x", "ca-cert", t, sizeof t);
	P->ca = edit(ex, y, ew - 28, t);
	P->ca_b = on(ui_add(uw, UI_BUTTON, px + pw - 24, y, 24, 21, "..."));
	P->ca_b->data = P->ca, P->ca_b->on_change = cert_browse;
	y += 26;
	P->sysca = check(ex, y, ew, _("Use the system's certificates"), (int)nmc_int(P->c, "802-1x", "system-ca-certs", 0));
	y += 24;
	P->l_domain = label(px, y, lw, labs[7]);
	P->domain = edit(ex, y, ew, nmc_str(P->c, "802-1x", "domain-suffix-match", ""));
	y += 26;
	int flags = (int)nmc_int(P->c, "802-1x", tls ? "private-key-password-flags" : "password-flags", 0);
	P->x_ask = check(ex, y, ew, _("Ask for the password every time"), (flags & 2) != 0);
	x_state();
}

static const char *x_write(void)
{
	NmConn *c = P->c;
	int e = eap_now(), tls = e == 2;
	if (!*P->ident->text)
		return _("Type the identity (the user name) to sign in with.");
	if (tls && (!*P->cert->text || !*P->pkey->text))
		return _("TLS needs a user certificate and its private key.");
	char l[1][256];
	snprintf(l[0], 256, "%s", eap_names[e]);
	nmc_set_strv(c, "802-1x", "eap", l, 1);
	nmc_set_str(c, "802-1x", "identity", P->ident->text);
	if (!tls && *P->anon->text)
		nmc_set_str(c, "802-1x", "anonymous-identity", P->anon->text);
	else
		nmc_unset(c, "802-1x", "anonymous-identity");
	const char *pwkey = tls ? "private-key-password" : "password";
	nmc_unset(c, "802-1x", tls ? "password" : "private-key-password");
	nmc_set_u32(c, "802-1x", tls ? "private-key-password-flags" : "password-flags", P->x_ask->value ? 2 : 0);
	if (!P->x_ask->value && *P->xpw->text)
		nmc_set_str(c, "802-1x", pwkey, P->xpw->text);
	else
		nmc_unset(c, "802-1x", pwkey);
	if (e == 0)
		nmc_set_str(c, "802-1x", "phase2-auth", inner_peap[P->inner->value < 3 ? P->inner->value : 0]);
	else if (e == 1)
		nmc_set_str(c, "802-1x", "phase2-auth", inner_ttls[P->inner->value < 4 ? P->inner->value : 3]);
	else
		nmc_unset(c, "802-1x", "phase2-auth");
	nmc_set_path(c, "802-1x", "ca-cert", P->ca->text);
	nmc_set_path(c, "802-1x", "client-cert", tls ? P->cert->text : NULL);
	nmc_set_path(c, "802-1x", "private-key", tls ? P->pkey->text : NULL);
	nmc_set_bool(c, "802-1x", "system-ca-certs", P->sysca->value);
	if (*P->domain->text)
		nmc_set_str(c, "802-1x", "domain-suffix-match", P->domain->text);
	else
		nmc_unset(c, "802-1x", "domain-suffix-match");
	return NULL;
}

/* ---------- General ---------- */

static void general_common(int px, int *y, int pw)
{
	NmConn *c = P->c;
	P->autoconnect = check(px, *y, pw, _("Connect automatically when it's available"),
	                       (int)nmc_int(c, "connection", "autoconnect", 1));
	*y += 22;
	char perms[4][256];
	P->allusers = check(px, *y, pw, _("Let every user of this computer use it"), nmc_list(c, "connection", "permissions", perms, 4) == 0);
	*y += 22;
	if (P->kind == K_WIRED || P->kind == K_WIFI || P->kind == K_MOBILE) {
		const char *met[] = {_("Automatic"), _("Yes"), _("No")};
		const char *l[] = {_("Metered connection:")};
		int lw = widest(l, 1);
		label(px, *y + 2, lw, l[0]);
		int m = (int)nmc_int(c, "connection", "metered", 0);
		P->metered = combo(px + lw, *y + 2, 120, met, 3, m == 1 || m == 3 ? 1 : m == 2 || m == 4 ? 2 : 0);
		*y += 30;
	}
}

static void iface_combo(int x, int y, int w, const char *cur, int any)
{
	const char *items[18];
	int n = 0, v = 0, found = -1;
	for (int i = 0; i < P->nifaces; i++)
		if (cur && !strcmp(cur, P->ifaces[i]))
			found = i;
	if (cur && *cur && found < 0 && P->nifaces < 16) {   /* (one that isn't plugged in now: still offered) */
		snprintf(P->ifaces[P->nifaces], 32, "%s", cur);
		found = P->nifaces++;
	}
	if (any)
		items[n++] = _("Any adapter");
	for (int i = 0; i < P->nifaces; i++) {
		if (i == found)
			v = n;
		items[n++] = P->ifaces[i];
	}
	P->iface = combo(x, y, w, items, n, v);
}

static const char *iface_chosen(int any)
{
	int i = P->iface ? P->iface->value - (any ? 1 : 0) : -1;
	return i >= 0 && i < P->nifaces ? P->ifaces[i] : "";
}

static void general_wired(int px, int py, int pw)
{
	label(px, py, pw, _("Connect using:"));
	read_ifaces("wired");
	iface_combo(px, py + 20, pw, nmc_str(P->c, "connection", "interface-name", ""), 1);
	const char *l[] = {_("Connection name:")};
	int lw = widest(l, 1), y = py + 58;
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(P->c, "connection", "id", ""));
	y += 36;
	general_common(px, &y, pw);
	label(px, y + 6, pw, _("NetworkManager uses this connection on the adapter chosen above, or on any wired adapter. "
	                       "The other pages set its addresses and how it signs in."))->h = 48;
}

/* ---------- wireless: General and Security ---------- */

static int auth_of(const NmConn *c)
{
	if (!nmc_has_section(c, "802-11-wireless-security"))
		return 0;
	const char *k = nmc_str(c, "802-11-wireless-security", "key-mgmt", "none");
	const char *alg = nmc_str(c, "802-11-wireless-security", "auth-alg", "open");
	if (!strcmp(k, "none"))
		return !strcmp(alg, "shared") ? 2 : 1;
	if (!strcmp(k, "wpa-psk"))
		return 3;
	if (!strcmp(k, "sae"))
		return 4;
	if (!strcmp(k, "owe"))
		return 5;
	if (!strcmp(k, "wpa-eap"))
		return 6;
	if (!strcmp(k, "wpa-eap-suite-b-192"))
		return 7;
	return 8;
}

static void sec_state(void)
{
	int a = P->auth->value, key = a >= 1 && a <= 4, wep = a == 1 || a == 2;
	Widget *k[] = {P->l_key1, P->key1, P->l_key2, P->key2, P->show, P->ask_key};
	for (int i = 0; i < 6; i++)
		show(k[i], key);
	show(P->l_wep_idx, wep), show(P->wep_idx, wep);
	x_state();
}

static void auth_changed(Widget *w)
{
	touched(w);
	sec_state();
}

static void show_typing(Widget *w)
{
	P->key1->password = P->key2->password = !w->value;
	ui_redraw(P->sh->win);
}

static void general_wifi(int px, int py, int pw)
{
	NmConn *c = P->c;
	char ssid[64];
	nmc_bytes(c, "802-11-wireless", "ssid", ssid, sizeof ssid);
	const char *l[] = {_("Network name (SSID):"), _("Connection name:"), _("Mode:"), _("Use the adapter:")};
	int lw = widest(l, 4), y = py;
	label(px, y, lw, l[0]);
	P->ssid = edit(px + lw, y, pw - lw, ssid);
	y += 26;
	P->hidden = check(px + lw, y, pw - lw, _("Connect even if it isn't broadcasting"), (int)nmc_int(c, "802-11-wireless", "hidden", 0));
	y += 26;
	label(px, y, lw, l[1]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 26;
	label(px, y, lw, l[2]);
	const char *modes[] = {_("Connect to an access point"), _("Computer-to-computer (ad hoc)"), _("Hotspot (be the access point)")};
	const char *m = nmc_str(c, "802-11-wireless", "mode", "infrastructure");
	P->mode = combo(px + lw, y, pw - lw, modes, 3, !strcmp(m, "adhoc") ? 1 : !strcmp(m, "ap") ? 2 : 0);
	y += 26;
	label(px, y, lw, l[3]);
	read_ifaces("wifi");
	iface_combo(px + lw, y, pw - lw, nmc_str(c, "connection", "interface-name", ""), 1);
	y += 36;
	general_common(px, &y, pw);
	label(px, y + 6, pw, _("A hotspot shares this computer's other connection with whoever joins it; give it a "
	                       "network key on the Security page."))->h = 48;
}

static void security_wifi(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *auths[] = {_("Open (no security)"), _("WEP"), _("WEP (shared key)"), _("WPA & WPA2 Personal"),
	                       _("WPA3 Personal"), _("Enhanced Open (OWE)"), _("WPA & WPA2 Enterprise"),
	                       _("WPA3 Enterprise (192-bit)"), _("Dynamic WEP (802.1X)")};
	const char *l[] = {_("Network authentication:"), _("Network key:"), _("Confirm network key:"), _("Key index:")};
	int lw = widest(l, 4), y = py;
	label(px, y, lw, l[0]);
	int a = auth_of(c);
	P->auth = combo(px + lw, y, pw - lw, auths, 9, a);
	P->auth->on_change = auth_changed;
	y += 34;
	const char *key = "";
	int idx = (int)nmc_int(c, "802-11-wireless-security", "wep-tx-keyidx", 0);
	char wk[16];
	snprintf(wk, sizeof wk, "wep-key%d", idx < 0 || idx > 3 ? 0 : idx);
	key = a == 1 || a == 2 ? nmc_str(c, "802-11-wireless-security", wk, "") : nmc_str(c, "802-11-wireless-security", "psk", "");
	P->l_key1 = label(px, y, lw, l[1]);
	P->key1 = edit(px + lw, y, pw - lw, key);
	P->l_key2 = label(px, y + 26, lw, l[2]);
	P->key2 = edit(px + lw, y + 26, pw - lw, key);
	P->key1->password = P->key2->password = 1;
	P->show = check(px + lw, y + 52, pw - lw, _("Show characters"), 0);
	P->show->on_change = show_typing;
	int flags = (int)nmc_int(c, "802-11-wireless-security", a == 1 || a == 2 ? "wep-key-flags" : "psk-flags", 0);
	P->ask_key = check(px + lw, y + 74, pw - lw, _("Ask for the key every time"), (flags & 2) != 0);
	P->l_wep_idx = label(px, y + 100, lw, l[3]);
	const char *idxs[] = {"1", "2", "3", "4"};
	P->wep_idx = combo(px + lw, y + 100, 60, idxs, 4, idx < 0 || idx > 3 ? 0 : idx);
	x_page(px, py + 34, pw);
	sec_state();
}

static const char *wifi_write(void)
{
	NmConn *c = P->c;
	size_t sl = strlen(P->ssid->text);
	if (!sl || sl > 32)
		return _("Type the network's name (up to 32 characters).");
	nmc_set_bytes(c, "802-11-wireless", "ssid", P->ssid->text, sl);
	nmc_set_bool(c, "802-11-wireless", "hidden", P->hidden->value);
	nmc_set_str(c, "802-11-wireless", "mode", (const char *[]){"infrastructure", "adhoc", "ap"}[P->mode->value]);
	int a = P->auth->value;
	if (a == 0) {
		nmc_drop(c, "802-11-wireless-security");
		nmc_drop(c, "802-1x");
		nmc_unset(c, "802-11-wireless", "security");
		return NULL;
	}
	const char *S = "802-11-wireless-security";
	nmc_set_str(c, "802-11-wireless", "security", S);   /* (older NetworkManagers want it said) */
	static const char *const km[] = {"", "none", "none", "wpa-psk", "sae", "owe", "wpa-eap", "wpa-eap-suite-b-192", "ieee8021x"};
	nmc_set_str(c, S, "key-mgmt", km[a]);
	if (a == 1 || a == 2) {
		nmc_set_str(c, S, "auth-alg", a == 2 ? "shared" : "open");
		nmc_unset(c, S, "psk"), nmc_unset(c, S, "psk-flags");
	} else
		nmc_unset(c, S, "auth-alg");
	if (a >= 1 && a <= 4) {
		const char *k = P->key1->text;
		size_t kl = strlen(k);
		if (strcmp(k, P->key2->text))
			return _("The network keys don't match. Type the same key in both boxes.");
		int ask = P->ask_key->value;
		if (!ask && !kl)
			return _("Type the network key, or tick Ask for the key every time.");
		if (a <= 2) {
			int idx = P->wep_idx->value;
			char wk[16];
			int hex = 1;
			for (size_t i = 0; i < kl; i++)
				hex &= isxdigit((unsigned char)k[i]) != 0;
			/* (5 or 13 characters, or 10 or 26 hex digits: a key; anything else: a passphrase) */
			int is_key = kl == 5 || kl == 13 || (hex && (kl == 10 || kl == 26));
			snprintf(wk, sizeof wk, "wep-key%d", idx);
			for (int i = 0; i < 4; i++) {
				char o[16];
				snprintf(o, sizeof o, "wep-key%d", i & 3);
				if (i != idx)
					nmc_unset(c, S, o);
			}
			nmc_set_u32(c, S, "wep-tx-keyidx", (uint32_t)idx);
			nmc_set_u32(c, S, "wep-key-type", is_key || ask ? 1 : 2);
			nmc_set_u32(c, S, "wep-key-flags", ask ? 2 : 0);
			if (!ask)
				nmc_set_str(c, S, wk, k);
			else
				nmc_unset(c, S, wk);
		} else {
			if (!ask && (kl < 8 || kl > 64))
				return _("A network key is 8 to 63 characters long (or 64 hex digits).");
			nmc_set_u32(c, S, "psk-flags", ask ? 2 : 0);
			if (!ask)
				nmc_set_str(c, S, "psk", k);
			else
				nmc_unset(c, S, "psk");
		}
	} else
		nmc_unset(c, S, "psk");
	if (a != 1 && a != 2) {   /* (not WEP: its keys go) */
		static const char *const wep[] = {"wep-key0", "wep-key1", "wep-key2", "wep-key3", "wep-key-type",
		                                  "wep-tx-keyidx", "wep-key-flags"};
		for (int i = 0; i < 7; i++)
			nmc_unset(c, S, wep[i]);
	}
	if (a >= 6)
		return x_write();
	nmc_drop(c, "802-1x");
	return NULL;
}

/* ---------- Authentication (wired) ---------- */

static void x_toggled(Widget *w)
{
	touched(w);
	x_state();
}

static void auth_wired(int px, int py, int pw)
{
	P->x_on = check(px, py, pw, _("Enable IEEE 802.1X authentication for this network"), nmc_has_section(P->c, "802-1x"));
	P->x_on->on_change = x_toggled;
	label(px, py + 22, pw, _("For networks that check who connects (a company's, a university's): ask its administrator "
	                         "for the settings."))->h = 32;
	x_page(px, py + 62, pw);
}

/* ---------- Sharing ---------- */

static void sharing(int px, int py, int pw)
{
	label(px, py, pw, _("Internet Connection Sharing"))->value = 1;
	P->share = check(px, py + 26, pw, _("Share this computer's Internet connection"),
	                 !strcmp(P->ip[0].method, "shared"));
	P->share->h = 32;
	label(px + 20, py + 64, pw - 20, _("The computers on this network then get their addresses from this "
	                                   "computer (DHCP), and reach the Internet through its other connection. A "
	                                   "hotspot does this by itself."))->h = 64;
}

/* ---------- Advanced: the adapter's properties (as a driver's Advanced page) ---------- */

static const char *adv_label(int id)
{
	switch (id) {
	case A_SPEED: return _("Link speed & duplex");
	case A_MTU: return _("MTU (packet size)");
	case A_CLONE: return _("Network address (MAC)");
	case A_LOCK: return _("Only on the adapter with MAC");
	case A_WOL: return _("Wake on LAN");
	case A_BSSID: return _("Only the access point (BSSID)");
	case A_BAND: return _("Band");
	case A_CHANNEL: return _("Channel");
	case A_POWERSAVE: return _("Power saving");
	case A_PROXY: return _("Proxy");
	case A_PAC: return _("Proxy configuration URL");
	}
	return "";
}

/* the choices of one (none: a text box only); the last of the network address's takes the text box too */
static int adv_choices(int id, const char **out)
{
	switch (id) {
	case A_SPEED:
		out[0] = _("As the adapter has it"), out[1] = _("Auto negotiation"), out[2] = _("10 Mbps half duplex");
		out[3] = _("10 Mbps full duplex"), out[4] = _("100 Mbps half duplex"), out[5] = _("100 Mbps full duplex");
		out[6] = _("1 Gbps full duplex"), out[7] = _("2.5 Gbps full duplex"), out[8] = _("10 Gbps full duplex");
		return 9;
	case A_CLONE:
		out[0] = _("Default"), out[1] = _("The adapter's own"), out[2] = _("As it is now"), out[3] = _("Random each time");
		out[4] = _("Stable for each network"), out[5] = _("This address:");
		return 6;
	case A_WOL:
		out[0] = _("Default"), out[1] = _("Off"), out[2] = _("Magic packet"), out[3] = _("As the adapter has it");
		return 4;
	case A_BAND:
		out[0] = _("Automatic"), out[1] = "2.4 GHz", out[2] = "5 GHz";
		return 3;
	case A_POWERSAVE:
		out[0] = _("Default"), out[1] = _("Off"), out[2] = _("On");
		return 3;
	case A_PROXY:
		out[0] = _("None"), out[1] = _("Automatic (a configuration URL)");
		return 2;
	}
	return 0;
}

static const int speeds[] = {0, 0, 10, 10, 100, 100, 1000, 2500, 10000};
static const char *const clones[] = {"", "permanent", "preserve", "random", "stable"};

static void mac_text(const char *sec, const char *key, char *out, size_t n)
{
	const NmVal *v = nmc_get(P->c, sec, key);
	out[0] = 0;
	if (v && v->type == 'a' && v->n == 6) {
		snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X", (unsigned)v->kids[0].x.u, (unsigned)v->kids[1].x.u,
		         (unsigned)v->kids[2].x.u, (unsigned)v->kids[3].x.u, (unsigned)v->kids[4].x.u, (unsigned)v->kids[5].x.u);
	} else if (v && v->type == 's')
		snprintf(out, n, "%s", v->x.s);
}

static int mac_parse(const char *s, unsigned char m[6])
{
	unsigned v[6];
	char end;
	if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &end) != 6 &&
	    sscanf(s, "%2x-%2x-%2x-%2x-%2x-%2x%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &end) != 6)
		return -1;
	for (int i = 0; i < 6; i++)
		m[i] = (unsigned char)v[i];
	return 0;
}

static void adv_read(Adv *a)
{
	NmConn *c = P->c;
	const char *S = P->section;
	a->choice = 0, a->text[0] = 0;
	switch (a->id) {
	case A_SPEED: {
		int an = (int)nmc_int(c, S, "auto-negotiate", 0), sp = (int)nmc_int(c, S, "speed", 0);
		const char *dup = nmc_str(c, S, "duplex", "");
		if (an && !sp)
			a->choice = 1;
		else if (sp)
			for (int i = 2; i < 9; i++)
				if (speeds[i] == sp && (i == 2 || i == 4 ? !strcmp(dup, "half") : i == 3 || i == 5 ? strcmp(dup, "half") : 1))
					a->choice = i;
		break;
	}
	case A_MTU: {
		long m = (long)nmc_int(c, S, "mtu", 0);
		if (m > 0)
			snprintf(a->text, sizeof a->text, "%ld", m);
		break;
	}
	case A_CLONE: {
		char t[64];
		snprintf(t, sizeof t, "%s", nmc_str(c, S, "assigned-mac-address", ""));
		if (!*t)
			mac_text(S, "cloned-mac-address", t, sizeof t);
		for (int i = 1; i < 5; i++)
			if (!strcmp(t, clones[i]))
				a->choice = i;
		if (*t && !a->choice)
			a->choice = 5, snprintf(a->text, sizeof a->text, "%s", t);
		break;
	}
	case A_LOCK:
		mac_text(S, "mac-address", a->text, sizeof a->text);
		break;
	case A_WOL: {
		int64_t w = nmc_int(c, S, "wake-on-lan", 1);
		a->choice = w == 1 ? 0 : w == 0 ? 1 : w == 0x8000 ? 3 : 2;
		break;
	}
	case A_BSSID:
		mac_text(S, "bssid", a->text, sizeof a->text);
		break;
	case A_BAND: {
		const char *b = nmc_str(c, S, "band", "");
		a->choice = !strcmp(b, "bg") ? 1 : !strcmp(b, "a") ? 2 : 0;
		break;
	}
	case A_CHANNEL: {
		long ch = (long)nmc_int(c, S, "channel", 0);
		if (ch > 0)
			snprintf(a->text, sizeof a->text, "%ld", ch);
		break;
	}
	case A_POWERSAVE: {
		int64_t p = nmc_int(c, S, "powersave", 0);
		a->choice = p == 2 ? 1 : p == 3 ? 2 : 0;
		break;
	}
	case A_PROXY:
		a->choice = nmc_int(c, "proxy", "method", 0) == 1;
		break;
	case A_PAC:
		snprintf(a->text, sizeof a->text, "%s", nmc_str(c, "proxy", "pac-url", ""));
		break;
	}
}

static const char *adv_write(const Adv *a)
{
	NmConn *c = P->c;
	const char *S = P->section;
	unsigned char mac[6];
	switch (a->id) {
	case A_SPEED:
		if (a->choice == 0) {
			nmc_set_bool(c, S, "auto-negotiate", 0);
			nmc_unset(c, S, "speed"), nmc_unset(c, S, "duplex");
		} else if (a->choice == 1) {
			nmc_set_bool(c, S, "auto-negotiate", 1);
			nmc_unset(c, S, "speed"), nmc_unset(c, S, "duplex");
		} else {
			nmc_set_bool(c, S, "auto-negotiate", 0);
			nmc_set_u32(c, S, "speed", (uint32_t)speeds[a->choice]);
			nmc_set_str(c, S, "duplex", a->choice == 2 || a->choice == 4 ? "half" : "full");
		}
		break;
	case A_MTU: {
		char *end;
		long m = *a->text ? strtol(a->text, &end, 10) : 0;
		if (*a->text && (*end || m < 68 || m > 65535))
			return _("The MTU is a number from 68 to 65535 (empty: automatic).");
		nmc_set_u32(c, S, "mtu", (uint32_t)m);
		break;
	}
	case A_CLONE:
		nmc_unset(c, S, "cloned-mac-address");
		if (a->choice == 5) {
			if (mac_parse(a->text, mac) != 0)
				return _("Type the network address as six pairs of hex digits, such as 02:1A:2B:3C:4D:5E.");
			char t[24];
			snprintf(t, sizeof t, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
			nmc_set_str(c, S, "assigned-mac-address", t);
		} else if (a->choice)
			nmc_set_str(c, S, "assigned-mac-address", clones[a->choice]);
		else
			nmc_unset(c, S, "assigned-mac-address");
		break;
	case A_LOCK:
	case A_BSSID: {
		const char *key = a->id == A_LOCK ? "mac-address" : "bssid";
		if (!*a->text)
			nmc_unset(c, S, key);
		else if (mac_parse(a->text, mac) != 0)
			return _("Type the address as six pairs of hex digits, such as 00:1A:2B:3C:4D:5E.");
		else
			nmc_set_bytes(c, S, key, mac, 6);
		break;
	}
	case A_WOL:
		nmc_set_u32(c, S, "wake-on-lan", a->choice == 0 ? 1 : a->choice == 1 ? 0 : a->choice == 2 ? 0x40 : 0x8000);
		break;
	case A_BAND:
		if (a->choice)
			nmc_set_str(c, S, "band", a->choice == 1 ? "bg" : "a");
		else
			nmc_unset(c, S, "band"), nmc_unset(c, S, "channel");
		break;
	case A_CHANNEL: {
		char *end;
		long ch = *a->text ? strtol(a->text, &end, 10) : 0;
		if (*a->text && (*end || ch < 1 || ch > 200))
			return _("The channel is a number (empty: automatic).");
		if (ch && !nmc_get(c, S, "band"))
			return _("A channel needs a band: choose one too.");
		nmc_set_u32(c, S, "channel", (uint32_t)ch);
		break;
	}
	case A_POWERSAVE:
		nmc_set_u32(c, S, "powersave", a->choice == 1 ? 2 : a->choice == 2 ? 3 : 0);
		break;
	case A_PROXY:
		nmc_set_i32(c, "proxy", "method", a->choice);
		break;
	case A_PAC:
		if (*a->text)
			nmc_set_str(c, "proxy", "pac-url", a->text);
		else
			nmc_unset(c, "proxy", "pac-url");
		break;
	}
	return NULL;
}

static void adv_show(void)
{
	int i = P->adv_list->value;
	if (i < 0 || i >= P->nadv)
		return;
	Adv *a = &P->adv[i];
	const char *ch[12] = {0};
	int n = adv_choices(a->id, ch);
	show(P->adv_combo, n > 0);
	ui_set_items(P->adv_combo, ch, n);
	P->adv_combo->value = a->choice;
	int text = !n || (a->id == A_CLONE && a->choice == 5);
	show(P->adv_edit, text);
	P->adv_edit->y = P->adv_combo->y + (n ? 28 : 0);   /* (a box alone: where the list would be) */
	P->adv_note->y = P->adv_edit->y + 28;
	ui_set_text(P->adv_edit, a->text);
	const char *note = a->id == A_MTU ? _("Empty: as the network says (usually 1500).") :
	                   a->id == A_PAC ? _("A proxy auto-config (PAC) file's address, for Automatic.") :
	                   a->id == A_CHANNEL ? _("Empty: any channel.") : a->id == A_LOCK || a->id == A_BSSID ? _("Empty: any.") : "";
	ui_set_text(P->adv_note, note);
	ui_redraw(P->sh->win);
}

static void adv_picked(Widget *w)
{
	(void)w;
	adv_show();
}

static void adv_value(Widget *w)
{
	int i = P->adv_list->value;
	if (i < 0 || i >= P->nadv)
		return;
	Adv *a = &P->adv[i];
	if (w == P->adv_combo)
		a->choice = w->value;
	else
		snprintf(a->text, sizeof a->text, "%.127s", w->text);
	touched(w);
	if (w == P->adv_combo && a->id == A_CLONE)
		adv_show();
}

static void advanced_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = P->sh->win;
	static const int wired[] = {A_SPEED, A_MTU, A_CLONE, A_LOCK, A_WOL, A_PROXY, A_PAC};
	static const int wifi[] = {A_MTU, A_CLONE, A_LOCK, A_BSSID, A_BAND, A_CHANNEL, A_POWERSAVE, A_PROXY, A_PAC};
	const int *ids = P->kind == K_WIFI ? wifi : wired;
	P->nadv = P->kind == K_WIFI ? 9 : 7;
	const char *rows[A_N];
	for (int i = 0; i < P->nadv; i++) {
		P->adv[i].id = ids[i];
		adv_read(&P->adv[i]);
		rows[i] = adv_label(ids[i]);
	}
	label(px, py, pw, _("The following properties are available for this connection. Click the property you want "
	                    "to change on the left, and then choose its value on the right."))->h = 44;
	int y = py + 50, lw = pw * 55 / 100;
	label(px, y, lw, _("Property:"));
	label(px + lw + 10, y, pw - lw - 10, _("Value:"));
	P->adv_list = on(ui_add(uw, UI_LIST, px, y + 20, lw, ph - (y + 20 - py), ""));
	ui_set_items(P->adv_list, rows, P->nadv);
	P->adv_list->view = UI_VIEW_DETAILS;
	P->adv_list->full_row = 1;
	P->adv_list->sort_col = -1;
	const char *cols[] = {_("Property")};
	ui_list_columns(P->adv_list, cols, (const int[]){lw - 22}, (const int[]){0}, 1);
	P->adv_list->value = 0;
	P->adv_list->on_change = adv_picked;
	int vx = px + lw + 10, vw = pw - lw - 10;
	P->adv_combo = combo(vx, y + 20, vw, NULL, 0, 0);
	P->adv_combo->on_change = adv_value;
	P->adv_edit = edit(vx, y + 48, vw, "");
	P->adv_edit->on_change = adv_value;
	P->adv_note = label(vx, y + 76, vw, "");
	P->adv_note->h = 60;
	adv_show();
}

/* ---------- VPN ---------- */

static void opt_row(ListEd *le, const char *item, char *out, size_t n)
{
	const char *eq = strchr(item, '=');
	int secret = le == &P->secrets;
	snprintf(out, n, "%.*s\t%s", eq ? (int)(eq - item) : (int)strlen(item), item, secret ? "******" : eq ? eq + 1 : "");
}

static void opt_split(ListEd *le, const char *item, char (*v)[256], int *checked)
{
	(void)le, (void)checked;
	const char *eq = strchr(item, '=');
	snprintf(v[0], 256, "%.*s", eq ? (int)(eq - item) : 255, item);
	snprintf(v[1], 256, "%s", eq ? eq + 1 : "");
}

static const char *opt_make(ListEd *le, char (*v)[256], int checked, char *out, size_t n)
{
	(void)le, (void)checked;
	if (!*v[0] || strchr(v[0], '='))
		return _("Type the option's name (without =).");
	snprintf(out, n, "%s=%s", v[0], v[1]);
	return NULL;
}

static const char *vpn_kind(const char *service)
{
	const char *dot = strrchr(service, '.');
	return dot ? dot + 1 : service;
}

/* a value of vpn.data's ("key=value" items) */
static const char *opt_get(const char *key, char *out, size_t n)
{
	size_t kl = strlen(key);
	out[0] = 0;
	for (int i = 0; i < P->opts.n; i++)
		if (!strncmp(P->opts.items[i], key, kl) && P->opts.items[i][kl] == '=') {
			snprintf(out, n, "%s", P->opts.items[i] + kl + 1);
			return out;
		}
	return NULL;
}

static void opt_set(ListEd *le, const char *key, const char *value)
{
	size_t kl = strlen(key);
	for (int i = 0; i < le->n; i++)
		if (!strncmp(le->items[i], key, kl) && le->items[i][kl] == '=') {
			if (value)
				snprintf(le->items[i], LE_LEN, "%s=%s", key, value);
			else
				memmove(le->items[i], le->items[i + 1], (size_t)(--le->n - i) * LE_LEN);
			return;
		}
	if (value && le->n < LE_MAX)
		snprintf(le->items[le->n++], LE_LEN, "%s=%s", key, value);
}

static int have_editor(void)
{
	const char *path = getenv("PATH");
	char p[1024];
	for (const char *s = path ? path : "/usr/bin"; s && *s;) {
		const char *e = strchr(s, ':');
		int len = e ? (int)(e - s) : (int)strlen(s);
		snprintf(p, sizeof p, "%.*s/nm-connection-editor", len, s);
		if (access(p, X_OK) == 0)
			return 1;
		s = e ? e + 1 : NULL;
	}
	return 0;
}

static void plugin_editor(Widget *w)
{
	(void)w;
	char arg[80];
	snprintf(arg, sizeof arg, "--edit=%s", nmc_str(P->c, "connection", "uuid", ""));
	if (fork() == 0) {
		setsid();
		if (fork() == 0) {
			execlp("nm-connection-editor", "nm-connection-editor", arg, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	ui_close(P->sh->win);   /* (the two would overwrite each other's changes) */
}

/* the secret plugins call their password; vpnc's are named differently */
static const char *pw_key(void)
{
	return !strcmp(vpn_kind(P->service), "vpnc") ? "Xauth password" : "password";
}

static void general_vpn(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("Type:"), _("Gateway:"), _("User name:"), _("Password:")};
	int lw = widest(l, 5), y = py;
	snprintf(P->service, sizeof P->service, "%s", nmc_str(c, "vpn", "service-type", ""));
	char d[LE_MAX][1024];
	P->opts.n = 0;
	int n = nmc_map(c, "vpn", "data", d, LE_MAX);
	for (int i = 0; i < n; i++)
		memcpy(P->opts.items[P->opts.n++], d[i], LE_LEN);
	n = nmc_map(c, "vpn", "secrets", d, LE_MAX);
	P->secrets.n = 0;
	for (int i = 0; i < n; i++)
		memcpy(P->secrets.items[P->secrets.n++], d[i], LE_LEN);
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	label(px, y, lw, l[1]);
	char kind[64];
	snprintf(kind, sizeof kind, "%.63s", vpn_kind(P->service));
	if (*kind)
		kind[0] = (char)toupper((unsigned char)kind[0]);
	label(px + lw, y, pw - lw, !strcmp(kind, "Openvpn") ? "OpenVPN" : kind);
	y += 24;
	char gw[256] = "";
	if (!opt_get("remote", gw, sizeof gw) && !opt_get("gateway", gw, sizeof gw))
		opt_get("IPSec gateway", gw, sizeof gw);
	label(px, y, lw, l[2]);
	P->vpn_gw = edit(px + lw, y, pw - lw, gw);
	y += 28;
	char user[256] = "";
	if (!opt_get("username", user, sizeof user) && !opt_get("user", user, sizeof user))
		opt_get("Xauth username", user, sizeof user);
	if (!*user)
		snprintf(user, sizeof user, "%s", nmc_str(c, "vpn", "user-name", ""));
	label(px, y, lw, l[3]);
	P->vpn_user = edit(px + lw, y, pw - lw, user);
	y += 28;
	char pwv[256] = "", fk[64], flags[16] = "";
	for (int i = 0; i < P->secrets.n; i++)
		if (!strncmp(P->secrets.items[i], pw_key(), strlen(pw_key())) && P->secrets.items[i][strlen(pw_key())] == '=')
			snprintf(pwv, sizeof pwv, "%s", P->secrets.items[i] + strlen(pw_key()) + 1);
	snprintf(fk, sizeof fk, "%s-flags", pw_key());
	opt_get(fk, flags, sizeof flags);
	label(px, y, lw, l[4]);
	P->vpn_pw = edit(px + lw, y, pw - lw, pwv);
	P->vpn_pw->password = 1;
	y += 26;
	P->vpn_ask = check(px + lw, y, pw - lw, _("Ask for the password every time"), (atoi(flags) & 2) != 0);
	y += 30;
	general_common(px, &y, pw);
	P->vpn_default = check(px, y, pw, _("Use default gateway on remote network"), !nmc_int(c, "ipv4", "never-default", 0));
	y += 30;
	if (have_editor()) {
		Widget *b = on(ui_add(P->sh->win, UI_BUTTON, px, y, 170, 23, _("Plugin Settings...")));
		b->on_change = plugin_editor;
		label(px + 178, y + 1, pw - 178, _("(nm-connection-editor)"));
	}
}

static void options_vpn(int px, int py, int pw, int ph)
{
	label(px, py, pw, _("The VPN plugin's own settings, as it saved them:"));
	P->opts.title = _("VPN Option");
	P->opts.form = (FormSpec){.n = 2, .labels = {_("Name:"), _("Value:")}};
	P->opts.row = opt_row, P->opts.split = opt_split, P->opts.make = opt_make;
	P->opts.ncols = 2, P->opts.cols[0] = _("Name"), P->opts.cols[1] = _("Value");
	P->opts.col_w[0] = 140, P->opts.col_w[1] = pw - 140 - 22;
	P->opts.changed = le_touched;
	int lh = (ph - 20 - 30 - 20 - 30) * 3 / 5;
	listed_add(&P->opts, P->sh->win, P->sh->tabs, P->page, px, py + 18, pw, lh, 0);
	int y = py + 18 + lh + 34;
	label(px, y, pw, _("Secrets (passwords and keys):"));
	P->secrets.title = _("VPN Secret");
	P->secrets.form = (FormSpec){.n = 2, .labels = {_("Name:"), _("Value:")}, .secret = 2, .show = 1};
	P->secrets.row = opt_row, P->secrets.split = opt_split, P->secrets.make = opt_make;
	P->secrets.ncols = 2, P->secrets.cols[0] = _("Name"), P->secrets.cols[1] = _("Value");
	P->secrets.col_w[0] = 140, P->secrets.col_w[1] = pw - 140 - 22;
	P->secrets.changed = le_touched;
	listed_add(&P->secrets, P->sh->win, P->sh->tabs, P->page, px, y + 18, pw, ph - (y + 18 - py) - 30, 0);
}

static const char *vpn_write(void)
{
	NmConn *c = P->c;
	char v[256];
	/* (the General page's boxes into the plugin's own keys, where it has them) */
	const char *gwk = opt_get("remote", v, sizeof v) ? "remote" : opt_get("gateway", v, sizeof v) ? "gateway" :
	                  opt_get("IPSec gateway", v, sizeof v) ? "IPSec gateway" : NULL;
	if (gwk)
		opt_set(&P->opts, gwk, *P->vpn_gw->text ? P->vpn_gw->text : NULL);
	else if (*P->vpn_gw->text)
		opt_set(&P->opts, !strcmp(vpn_kind(P->service), "openvpn") ? "remote" : "gateway", P->vpn_gw->text);
	const char *uk = opt_get("username", v, sizeof v) ? "username" : opt_get("user", v, sizeof v) ? "user" :
	                 opt_get("Xauth username", v, sizeof v) ? "Xauth username" : "username";
	opt_set(&P->opts, uk, *P->vpn_user->text ? P->vpn_user->text : NULL);
	char fk[64];
	snprintf(fk, sizeof fk, "%s-flags", pw_key());
	/* (a password only where there's one to keep, or to ask for: some plugins have none) */
	if (*P->vpn_pw->text || P->vpn_ask->value || opt_get(fk, v, sizeof v)) {
		opt_set(&P->opts, fk, P->vpn_ask->value ? "2" : "0");
		opt_set(&P->secrets, pw_key(), !P->vpn_ask->value && *P->vpn_pw->text ? P->vpn_pw->text : NULL);
	}
	nmc_set_map(c, "vpn", "data", P->opts.items, P->opts.n);
	nmc_set_map(c, "vpn", "secrets", P->secrets.items, P->secrets.n);
	nmc_unset(c, "vpn", "user-name");
	P->ip[0].never_default = !P->vpn_default->value;
	P->ip[1].never_default = !P->vpn_default->value;
	return NULL;
}

/* ---------- WireGuard ---------- */

static void wg_pub_update(void)
{
	char pub[45];
	ui_set_text(P->wg_pub, wg_public_key(P->wg_priv->text, pub) == 0 ? pub : "");
	ui_redraw(P->sh->win);
}

static void wg_priv_changed(Widget *w)
{
	touched(w);
	wg_pub_update();
}

static void wg_generate(Widget *w)
{
	char k[45];
	if (wg_new_private_key(k) == 0) {
		ui_set_text(P->wg_priv, k);
		explicit_bzero(k, sizeof k);
		wg_pub_update();
		touched(w);
	}
}

static void peer_row(ListEd *le, const char *item, char *out, size_t n)
{
	(void)le;
	char pk[64], ep[128], ips[256];
	nmc_dict_get(item, "public-key", pk, sizeof pk);
	nmc_dict_get(item, "endpoint", ep, sizeof ep);
	nmc_dict_get(item, "allowed-ips", ips, sizeof ips);
	snprintf(out, n, "%.12s...\t%s\t%s", pk, ep, ips);
}

static void peer_split(ListEd *le, const char *item, char (*v)[256], int *checked)
{
	(void)le, (void)checked;
	static const char *const k[] = {"public-key", "preshared-key", "endpoint", "allowed-ips", "persistent-keepalive"};
	for (int i = 0; i < 5; i++)
		nmc_dict_get(item, k[i], v[i], 256);
	if (!strcmp(v[4], "0"))
		v[4][0] = 0;
}

static const char *peer_make(ListEd *le, char (*v)[256], int checked, char *out, size_t n)
{
	(void)le, (void)checked;
	if (!wg_key_valid(v[0]))
		return _("Type the peer's public key (44 characters of base64).");
	if (*v[1] && !wg_key_valid(v[1]))
		return _("A preshared key is 44 characters of base64 (or leave it empty).");
	if (!*v[3])
		return _("Type the addresses to send through this peer, such as 0.0.0.0/0 for everything.");
	char *end;
	long ka = *v[4] ? strtol(v[4], &end, 10) : 0;
	if (*v[4] && (*end || ka < 0 || ka > 65535))
		return _("Keepalive is a number of seconds (or empty: off).");
	snprintf(out, n, "public-key=%s\x1f" "endpoint=%s\x1f" "allowed-ips=%s\x1f" "persistent-keepalive=%ld%s%s", v[0],
	         v[2], v[3], ka, *v[1] ? "\x1f" "preshared-key=" : "", v[1]);
	return NULL;
}

static void general_wg(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("Interface name:"), _("Private key:"), _("Public key:"), _("Listen port:"), _("MTU:")};
	int lw = widest(l, 6), y = py;
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	label(px, y, lw, l[1]);
	P->iface = NULL;
	P->wg_ifname = edit(px + lw, y, 100, nmc_str(c, "connection", "interface-name", "wg0"));
	y += 28;
	label(px, y, lw, l[2]);
	P->wg_priv = edit(px + lw, y, pw - lw - 84, nmc_str(c, "wireguard", "private-key", ""));
	P->wg_priv->password = 1;
	P->wg_priv->on_change = wg_priv_changed;
	Widget *g = on(ui_add(P->sh->win, UI_BUTTON, px + pw - 78, y - 1, 78, 23, _("Generate")));
	g->on_change = wg_generate;
	y += 28;
	label(px, y, lw, l[3]);
	P->wg_pub = edit(px + lw, y, pw - lw, "");
	P->wg_pub->disabled = 1;   /* (to read, and copy: worked out from the private key) */
	wg_pub_update();
	y += 28;
	char t[24] = "";
	long port = (long)nmc_int(c, "wireguard", "listen-port", 0), mtu = (long)nmc_int(c, "wireguard", "mtu", 0);
	if (port)
		snprintf(t, sizeof t, "%ld", port);
	label(px, y, lw, l[4]);
	P->wg_port = edit(px + lw, y, 70, t);
	label(px + lw + 76, y, pw - lw - 76, _("(empty: any)"));
	y += 28;
	t[0] = 0;
	if (mtu)
		snprintf(t, sizeof t, "%ld", mtu);
	label(px, y, lw, l[5]);
	P->wg_mtu = edit(px + lw, y, 70, t);
	label(px + lw + 76, y, pw - lw - 76, _("(empty: automatic)"));
	y += 36;
	general_common(px, &y, pw);
}

static void peers_wg(int px, int py, int pw, int ph)
{
	label(px, py, pw, _("The other ends of the tunnel:"));
	P->peers.title = _("WireGuard Peer");
	P->peers.form = (FormSpec){.n = 5, .width = 420, .secret = 2,
	                           .labels = {_("Public key:"), _("Preshared key:"), _("Endpoint (host:port):"),
	                                      _("Allowed IPs:"), _("Keepalive (seconds):")}};
	P->peers.row = peer_row, P->peers.split = peer_split, P->peers.make = peer_make;
	P->peers.ncols = 3, P->peers.cols[0] = _("Public key"), P->peers.cols[1] = _("Endpoint");
	P->peers.cols[2] = _("Allowed IPs");
	P->peers.col_w[0] = 100, P->peers.col_w[1] = 110, P->peers.col_w[2] = pw - 210 - 22;
	P->peers.changed = le_touched;
	char d[LE_MAX][1024];
	int n = nmc_dicts(P->c, "wireguard", "peers", d, LE_MAX);
	P->peers.n = 0;
	for (int i = 0; i < n; i++)
		memcpy(P->peers.items[P->peers.n++], d[i], LE_LEN);
	listed_add(&P->peers, P->sh->win, P->sh->tabs, P->page, px, py + 18, pw, ph - 18 - 30, 0);
}

static const char *wg_write(void)
{
	NmConn *c = P->c;
	if (!wg_key_valid(P->wg_priv->text))
		return _("Type a private key, or click Generate for a new one.");
	const char *ifn = P->wg_ifname->text;
	if (!*ifn || strlen(ifn) > 15 || strchr(ifn, '/') || strchr(ifn, ' '))
		return _("Type an interface name of up to 15 characters, such as wg0.");
	nmc_set_str(c, "connection", "interface-name", ifn);
	nmc_set_str(c, "wireguard", "private-key", P->wg_priv->text);
	nmc_set_u32(c, "wireguard", "private-key-flags", 0);
	char *end;
	long port = *P->wg_port->text ? strtol(P->wg_port->text, &end, 10) : 0;
	if (*P->wg_port->text && (*end || port < 1 || port > 65535))
		return _("The listen port is a number from 1 to 65535 (or empty).");
	long mtu = *P->wg_mtu->text ? strtol(P->wg_mtu->text, &end, 10) : 0;
	if (*P->wg_mtu->text && (*end || mtu < 1280 || mtu > 65535))
		return _("The MTU is a number from 1280 to 65535 (or empty).");
	nmc_set_u32(c, "wireguard", "listen-port", (uint32_t)port);
	nmc_set_u32(c, "wireguard", "mtu", (uint32_t)mtu);
	if (!P->peers.n)
		return _("Add the peer to connect to, on the Peers page.");
	nmc_set_peers(c, P->peers.items, P->peers.n);
	return NULL;
}

/* ---------- PPPoE ---------- */

static void general_pppoe(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("User name:"), _("Password:"), _("Service name:"), _("Connect using:")};
	int lw = widest(l, 5), y = py;
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	label(px, y, lw, l[1]);
	P->pp_user = edit(px + lw, y, pw - lw, nmc_str(c, "pppoe", "username", ""));
	y += 28;
	label(px, y, lw, l[2]);
	P->pp_pw = edit(px + lw, y, pw - lw, nmc_str(c, "pppoe", "password", ""));
	P->pp_pw->password = 1;
	y += 28;
	label(px, y, lw, l[3]);
	P->pp_service = edit(px + lw, y, pw - lw, nmc_str(c, "pppoe", "service", ""));
	label(px + lw, y + 24, pw - lw, _("(empty, unless your provider gave you one)"));
	y += 50;
	label(px, y, lw, l[4]);
	read_ifaces("wired");
	iface_combo(px + lw, y, pw - lw, nmc_str(c, "pppoe", "parent", ""), 0);
	y += 36;
	general_common(px, &y, pw);
}

static const char *pppoe_write(void)
{
	NmConn *c = P->c;
	if (!*P->pp_user->text)
		return _("Type the user name your provider gave you.");
	const char *parent = iface_chosen(0);
	if (!*parent)
		return _("Choose the network adapter the modem is plugged into.");
	nmc_set_str(c, "pppoe", "username", P->pp_user->text);
	if (*P->pp_pw->text)
		nmc_set_str(c, "pppoe", "password", P->pp_pw->text);
	else
		nmc_unset(c, "pppoe", "password");
	if (*P->pp_service->text)
		nmc_set_str(c, "pppoe", "service", P->pp_service->text);
	else
		nmc_unset(c, "pppoe", "service");
	nmc_set_str(c, "pppoe", "parent", parent);
	if (!*nmc_str(c, "connection", "interface-name", ""))
		nmc_set_str(c, "connection", "interface-name", "ppp0");
	return NULL;
}

/* ---------- mobile broadband ---------- */

static void mb_state(void)
{
	int manual = !P->mb_auto || !P->mb_auto->value;
	Widget *w[] = {P->mb_apn, P->mb_user, P->mb_pw, P->l_mb_apn, P->l_mb_user, P->l_mb_pw};
	for (size_t i = 0; i < sizeof w / sizeof *w; i++)
		if (w[i])
			w[i]->disabled = !manual;
	ui_redraw(P->sh->win);
}

static void mb_auto_clicked(Widget *w)
{
	touched(w);
	mb_state();
}

static void general_mobile(int px, int py, int pw)
{
	NmConn *c = P->c;
	int cdma = !strcmp(nmc_type(c), "cdma");
	const char *sec = cdma ? "cdma" : "gsm";
	const char *l[] = {_("Connection name:"), _("Access point (APN):"), _("User name:"), _("Password:"), _("SIM PIN:"),
	                   _("Number to dial:")};
	int lw = widest(l, 6), y = py;
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 34;
	if (!cdma) {
		P->mb_auto = check(px, y, pw, _("Find my provider's settings automatically (from the SIM card)"),
		                   (int)nmc_int(c, "gsm", "auto-config", 0));
		P->mb_auto->on_change = mb_auto_clicked;
		y += 26;
		P->l_mb_apn = label(px, y, lw, l[1]);
		P->mb_apn = edit(px + lw, y, pw - lw, nmc_str(c, "gsm", "apn", ""));
		y += 28;
	} else {
		label(px, y, lw, l[5]);
		P->mb_number = edit(px + lw, y, pw - lw, nmc_str(c, "cdma", "number", "#777"));
		y += 28;
	}
	P->l_mb_user = label(px, y, lw, l[2]);
	P->mb_user = edit(px + lw, y, pw - lw, nmc_str(c, sec, "username", ""));
	y += 28;
	P->l_mb_pw = label(px, y, lw, l[3]);
	P->mb_pw = edit(px + lw, y, pw - lw, nmc_str(c, sec, "password", ""));
	P->mb_pw->password = 1;
	y += 28;
	if (!cdma) {
		label(px, y, lw, l[4]);
		P->mb_pin = edit(px + lw, y, 90, nmc_str(c, "gsm", "pin", ""));
		P->mb_pin->password = 1;
		label(px + lw + 98, y, pw - lw - 98, _("(empty: asked for)"));
		y += 32;
		P->mb_roam = check(px, y, pw, _("Allow roaming (charges may apply abroad)"), !nmc_int(c, "gsm", "home-only", 0));
		y += 26;
	}
	general_common(px, &y, pw);
	mb_state();
}

static const char *mobile_write(void)
{
	NmConn *c = P->c;
	int cdma = !strcmp(nmc_type(c), "cdma");
	const char *sec = cdma ? "cdma" : "gsm";
	if (cdma) {
		nmc_set_str(c, "cdma", "number", *P->mb_number->text ? P->mb_number->text : "#777");
	} else {
		int autocfg = P->mb_auto->value;
		if (!autocfg && !*P->mb_apn->text)
			return _("Type the access point (APN) your provider gave you, or let the settings be found automatically.");
		nmc_set_bool(c, "gsm", "auto-config", autocfg);
		if (*P->mb_apn->text && !autocfg)
			nmc_set_str(c, "gsm", "apn", P->mb_apn->text);
		else
			nmc_unset(c, "gsm", "apn");
		const char *pin = P->mb_pin->text;
		if (*pin && (strspn(pin, "0123456789") != strlen(pin) || strlen(pin) < 4 || strlen(pin) > 8))
			return _("A SIM card's PIN is 4 to 8 digits.");
		if (*pin)
			nmc_set_str(c, "gsm", "pin", pin);
		else
			nmc_unset(c, "gsm", "pin");
		nmc_set_bool(c, "gsm", "home-only", !P->mb_roam->value);
	}
	int manual = cdma || !P->mb_auto->value;
	if (manual && *P->mb_user->text)
		nmc_set_str(c, sec, "username", P->mb_user->text);
	else
		nmc_unset(c, sec, "username");
	if (manual && *P->mb_pw->text)
		nmc_set_str(c, sec, "password", P->mb_pw->text);
	else
		nmc_unset(c, sec, "password");
	return NULL;
}

/* ---------- bridges and bonds: the interface, and the adapters in it ---------- */

/* the saved port of that adapter for this bridge or bond (NULL: none) */
static const Saved *port_of(const char *adapter)
{
	const char *uuid = nmc_str(P->c, "connection", "uuid", ""), *ifn = nmc_str(P->c, "connection", "interface-name", "");
	for (int i = 0; i < nsaved; i++)
		if (saved_is_port(&saved[i], uuid, ifn) && !strcmp(saved[i].iface, adapter))
			return &saved[i];
	return NULL;
}

static void general_master(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("Interface name:")};
	int lw = widest(l, 2), y = py;
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	label(px, y, lw, l[1]);
	P->ifname = edit(px + lw, y, 120, nmc_str(c, "connection", "interface-name", ""));
	y += 34;
	label(px, y, pw, P->kind == K_BRIDGE ? _("Adapters joined by the bridge:") : _("Adapters in the bond:"));
	y += 20;
	read_ifaces("wired");
	net_read_saved();
	int rows = P->nifaces < 6 ? P->nifaces : 6;   /* (a tick for each wired adapter) */
	for (int i = 0; i < rows; i++)
		P->port[i] = check(px + 16, y + i * 20, pw - 16, P->ifaces[i], port_of(P->ifaces[i]) != NULL);
	if (!P->nifaces)
		label(px + 16, y, pw - 16, _("(no wired adapters)"));
	y += (rows ? rows : 1) * 20 + 8;
	label(px, y, pw, _("An adapter in it stops using its own connection while this one is on."))->h = 32;
	y += 38;
	general_common(px, &y, pw);
}

static const char *ifname_check(const char *t)
{
	if (!*t)
		return _("Type a name for the interface, such as br0.");
	if (strlen(t) > 15 || strchr(t, '/') || strchr(t, ' ') || strchr(t, ':'))
		return _("An interface name is at most 15 characters, without spaces, '/' or ':'.");
	return NULL;
}

/* ---------- a bridge's settings ---------- */

static void bridge_state(void)
{
	int on = P->br_stp->value;
	Widget *w[] = {P->br_prio, P->br_fwd, P->br_hello, P->br_age, P->l_br[0], P->l_br[1], P->l_br[2], P->l_br[3]};
	for (size_t i = 0; i < sizeof w / sizeof *w; i++)
		w[i]->disabled = !on;
	ui_redraw(P->sh->win);
}

static void stp_clicked(Widget *w)
{
	touched(w);
	bridge_state();
}

static Widget *number(int x, int y, long v)
{
	char t[24];
	snprintf(t, sizeof t, "%ld", v);
	return edit(x, y, 70, t);
}

static void bridge_page(int px, int py, int pw)
{
	NmConn *c = P->c;
	int y = py;
	P->br_stp = check(px, y, pw, _("Spanning tree (STP): keeps network loops from forming"),
	                  (int)nmc_int(c, "bridge", "stp", 1));
	P->br_stp->h = 32;
	P->br_stp->on_change = stp_clicked;
	y += 40;
	const char *l[] = {_("Priority:"), _("Forward delay (seconds):"), _("Hello time (seconds):"), _("Maximum age (seconds):"),
	                   _("Address aging time (seconds):")};
	int lw = widest(l, 5);
	long v[4] = {(long)nmc_int(c, "bridge", "priority", 32768), (long)nmc_int(c, "bridge", "forward-delay", 15),
	             (long)nmc_int(c, "bridge", "hello-time", 2), (long)nmc_int(c, "bridge", "max-age", 20)};
	Widget **e[4] = {&P->br_prio, &P->br_fwd, &P->br_hello, &P->br_age};
	for (int i = 0; i < 4; i++) {
		P->l_br[i] = label(px + 16, y, lw, l[i]);
		*e[i] = number(px + 16 + lw, y, v[i]);
		y += 28;
	}
	y += 8;
	label(px, y, lw + 16, l[4]);
	P->br_ageing = number(px + 16 + lw, y, (long)nmc_int(c, "bridge", "ageing-time", 300));
	y += 34;
	P->br_snoop = check(px, y, pw, _("IGMP snooping: send multicast only where it's asked for"),
	                    (int)nmc_int(c, "bridge", "multicast-snooping", 1));
	y += 30;
	label(px, y, pw, _("The lowest priority becomes the root bridge. Leave the timers as they are unless the network's "
	                   "other bridges use different ones."))->h = 48;
	bridge_state();
}

static const char *num_in(Widget *w, long lo, long hi, long *out, const char *what)
{
	char *end;
	long v = strtol(w->text, &end, 10);
	if (!*w->text || *end || v < lo || v > hi) {
		static char t[200];
		snprintf(t, sizeof t, _("%s is a number from %ld to %ld."), what, lo, hi);
		return t;
	}
	*out = v;
	return NULL;
}

static const char *bridge_write(void)
{
	NmConn *c = P->c;
	long prio, fwd, hello, age, ageing;
	const char *err;
	if ((err = num_in(P->br_prio, 0, 65535, &prio, _("The priority"))) ||
	    (err = num_in(P->br_fwd, 2, 30, &fwd, _("The forward delay"))) ||
	    (err = num_in(P->br_hello, 1, 10, &hello, _("The hello time"))) ||
	    (err = num_in(P->br_age, 6, 40, &age, _("The maximum age"))) ||
	    (err = num_in(P->br_ageing, 0, 1000000, &ageing, _("The address aging time"))))
		return err;
	nmc_set_bool(c, "bridge", "stp", P->br_stp->value);
	nmc_set_u32(c, "bridge", "priority", (uint32_t)prio);
	nmc_set_u32(c, "bridge", "forward-delay", (uint32_t)fwd);
	nmc_set_u32(c, "bridge", "hello-time", (uint32_t)hello);
	nmc_set_u32(c, "bridge", "max-age", (uint32_t)age);
	nmc_set_u32(c, "bridge", "ageing-time", (uint32_t)ageing);
	nmc_set_bool(c, "bridge", "multicast-snooping", P->br_snoop->value);
	return NULL;
}

/* ---------- a bond's settings (bond.options) ---------- */

static const char *const bond_modes[] = {"balance-rr", "active-backup", "balance-xor", "broadcast", "802.3ad",
                                         "balance-tlb", "balance-alb"};
static const char *const bond_hashes[] = {"layer2", "layer2+3", "layer3+4", "encap2+3", "encap3+4"};

static const char *bond_opt(const char *key, const char *def)
{
	size_t kl = strlen(key);
	for (int i = 0; i < P->bond_opts.n; i++)
		if (!strncmp(P->bond_opts.items[i], key, kl) && P->bond_opts.items[i][kl] == '=')
			return P->bond_opts.items[i] + kl + 1;
	return def;
}

static void bond_put(const char *key, const char *value)
{
	size_t kl = strlen(key);
	for (int i = 0; i < P->bond_opts.n; i++)
		if (!strncmp(P->bond_opts.items[i], key, kl) && P->bond_opts.items[i][kl] == '=') {
			if (value)
				snprintf(P->bond_opts.items[i], LE_LEN, "%s=%s", key, value);
			else
				memmove(&P->bond_opts.items[i], &P->bond_opts.items[i + 1],
				        (size_t)(--P->bond_opts.n - i) * sizeof *P->bond_opts.items);
			return;
		}
	if (value && P->bond_opts.n < LE_MAX)
		snprintf(P->bond_opts.items[P->bond_opts.n++], LE_LEN, "%s=%s", key, value);
}

static void bond_state(void)
{
	int m = P->bd_mode->value, y = P->bd_y;
	int on[3] = {m == 1 || m == 5 || m == 6, m == 4, m == 2 || m == 4};
	Widget *row[3][2] = {{P->l_bd_primary, P->bd_primary}, {P->l_bd_lacp, P->bd_lacp}, {P->l_bd_hash, P->bd_hash}};
	for (int i = 0; i < 3; i++) {
		show(row[i][0], on[i]), show(row[i][1], on[i]);
		if (on[i]) {
			row[i][0]->y = y + 3, row[i][1]->y = y;
			y += 30;
		}
	}
	ui_redraw(P->sh->win);
}

static void bond_mode_changed(Widget *w)
{
	touched(w);
	bond_state();
}

static void bond_page(int px, int py, int pw)
{
	char d[LE_MAX][1024];
	int n = nmc_map(P->c, "bond", "options", d, LE_MAX);
	P->bond_opts.n = 0;
	for (int i = 0; i < n; i++)
		snprintf(P->bond_opts.items[P->bond_opts.n++], LE_LEN, "%.*s", LE_LEN - 1, d[i]);
	const char *modes[] = {_("Round robin (balance-rr)"), _("Active backup: one at a time, the others spare"),
	                       _("XOR (balance-xor)"), _("Broadcast: everything on every adapter"),
	                       _("802.3ad (LACP): with a switch that supports it"), _("Adaptive transmit load balancing"),
	                       _("Adaptive load balancing")};
	const char *mode = bond_opt("mode", "balance-rr");
	int mv = 0;
	for (int i = 0; i < 7; i++)
		if (!strcmp(mode, bond_modes[i]) || (mode[0] >= '0' && mode[0] <= '6' && !mode[1] && atoi(mode) == i))
			mv = i;   /* (by name, or by its number) */
	const char *l[] = {_("Mode:"), _("Link monitoring every (ms):"), _("Primary adapter:"), _("LACP rate:"),
	                   _("Transmit hash policy:")};
	int lw = widest(l, 5), y = py;
	label(px, y, pw, l[0]);
	y += 20;
	P->bd_mode = combo(px, y, pw, modes, 7, mv);
	P->bd_mode->on_change = bond_mode_changed;
	y += 34;
	label(px, y, lw, l[1]);
	P->bd_mii = edit(px + lw, y, 70, bond_opt("miimon", "100"));
	y += 34;
	P->bd_y = y;
	read_ifaces("wired");
	const char *prim[17];
	int np = 0, pv = 0;
	prim[np++] = _("(none)");
	for (int i = 0; i < P->nifaces; i++) {
		if (!strcmp(bond_opt("primary", ""), P->ifaces[i]))
			pv = np;
		prim[np++] = P->ifaces[i];
	}
	P->l_bd_primary = label(px, y, lw, l[2]);
	P->bd_primary = combo(px + lw, y, pw - lw, prim, np, pv);
	y += 30;
	const char *rates[] = {_("Slow (every 30 seconds)"), _("Fast (every second)")};
	const char *lr = bond_opt("lacp_rate", "slow");
	P->l_bd_lacp = label(px, y, lw, l[3]);
	P->bd_lacp = combo(px + lw, y, pw - lw, rates, 2, !strcmp(lr, "fast") || !strcmp(lr, "1"));
	y += 30;
	const char *hv = bond_opt("xmit_hash_policy", "layer2");
	int hi = 0;
	for (int i = 0; i < 5; i++)
		if (!strcmp(hv, bond_hashes[i]))
			hi = i;
	const char *hashes[] = {_("Layer 2 (MAC addresses)"), _("Layer 2+3 (MAC and IP addresses)"),
	                        _("Layer 3+4 (IP addresses and ports)"), _("Encapsulated 2+3"), _("Encapsulated 3+4")};
	P->l_bd_hash = label(px, y, lw, l[4]);
	P->bd_hash = combo(px + lw, y, pw - lw, hashes, 5, hi);
	y += 40;
	label(px, y, pw, _("Active backup works with any switch. The balancing modes need every adapter on the same switch; "
	                   "802.3ad needs it set up for LACP too."))->h = 48;
	bond_state();
}

static const char *bond_write(void)
{
	long mii;
	const char *err = num_in(P->bd_mii, 0, 100000, &mii, _("Link monitoring"));
	if (err)
		return err;
	int m = P->bd_mode->value;
	char t[24];
	snprintf(t, sizeof t, "%ld", mii);
	bond_put("mode", bond_modes[m]);
	bond_put("miimon", t);
	int pi = P->bd_primary->value - 1;
	bond_put("primary", (m == 1 || m == 5 || m == 6) && pi >= 0 && pi < P->nifaces ? P->ifaces[pi] : NULL);
	bond_put("lacp_rate", m == 4 ? (P->bd_lacp->value ? "fast" : "slow") : NULL);
	bond_put("xmit_hash_policy", m == 2 || m == 4 ? bond_hashes[P->bd_hash->value] : NULL);
	char items[LE_MAX][1024];
	for (int i = 0; i < P->bond_opts.n; i++)
		snprintf(items[i], sizeof items[i], "%s", P->bond_opts.items[i]);
	nmc_set_map(P->c, "bond", "options", items, P->bond_opts.n);
	return NULL;
}

/* ---------- VLAN ---------- */

static void vlan_name_auto(Widget *w)
{
	touched(w);
	/* (the interface named after the adapter and the ID, as `ip link` names them, until it's typed over) */
	char want[40];
	snprintf(want, sizeof want, "%.15s.%.10s", iface_chosen(0), P->vl_id->text);
	if (strlen(want) <= 15 && (!*P->ifname->text || strchr(P->ifname->text, '.'))) {
		ui_set_text(P->ifname, want);
		ui_damage(P->ifname);
	}
}

static void general_vlan(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("On the adapter:"), _("VLAN ID:"), _("Interface name:")};
	int lw = widest(l, 4), y = py;
	label(px, y, lw, l[0]);
	P->name = edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 34;
	label(px, y, lw, l[1]);
	read_ifaces("wired");
	iface_combo(px + lw, y, pw - lw, nmc_str(c, "vlan", "parent", ""), 0);
	P->iface->on_change = vlan_name_auto;
	y += 30;
	label(px, y, lw, l[2]);
	long id = (long)nmc_int(c, "vlan", "id", 0);
	char t[24] = "";
	if (id > 0)
		snprintf(t, sizeof t, "%ld", id);
	P->vl_id = edit(px + lw, y, 70, t);
	P->vl_id->on_change = vlan_name_auto;
	label(px + lw + 78, y, pw - lw - 78, _("(1 to 4094)"));
	y += 30;
	label(px, y, lw, l[3]);
	P->ifname = edit(px + lw, y, 120, nmc_str(c, "connection", "interface-name", ""));
	y += 36;
	general_common(px, &y, pw);
	label(px, y + 6, pw, _("The switch the adapter is plugged into must carry this VLAN to it (a tagged or trunk port)."))->h = 32;
}

static const char *vlan_write(void)
{
	NmConn *c = P->c;
	long id;
	const char *err = num_in(P->vl_id, 1, 4094, &id, _("The VLAN ID"));
	if (err)
		return err;
	const char *parent = iface_chosen(0);
	if (!*parent)
		return _("Choose the adapter the VLAN is on.");
	nmc_set_str(c, "vlan", "parent", parent);
	nmc_set_u32(c, "vlan", "id", (uint32_t)id);
	return NULL;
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
	if (error) {
		char t[700];
		snprintf(t, sizeof t, _("The settings couldn't be saved:\n%s"), error);
		ui_message(_("Network Connections"), t);
		set_busy(0);
	} else {
		if (path && P && !*P->c->path)   /* (a new one: from now on, changed in place) */
			snprintf(P->c->path, sizeof P->c->path, "%s", path);
		if (s->nports)
			ports_sync(s);
		if (s->activate && path)
			bus_call_async(NM, NM_PATH, NM, "ActivateConnection", NULL, NULL, "ooo", path, *s->dev ? s->dev : "/",
			               *s->ap ? s->ap : "/");
		if (P && s->close)
			ui_close(P->sh->win);
		else if (P) {
			set_busy(0);
			P->sh->apply->disabled = 1;
			ui_redraw(P->sh->win);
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
	nmc_set_strv(c, "connection", "permissions", perms, P->allusers->value ? 0 : 1);
	if (P->metered)
		nmc_set_i32(c, "connection", "metered", P->metered->value);
	if (P->kind == K_WIRED || P->kind == K_WIFI) {
		const char *ifn = iface_chosen(1);
		if (*ifn)
			nmc_set_str(c, "connection", "interface-name", ifn);
		else
			nmc_unset(c, "connection", "interface-name");
	}
	switch (P->kind) {
	case K_WIFI:
		if ((err = wifi_write()))
			return err;
		break;
	case K_WIRED:
		if (P->x_on->value) {
			if ((err = x_write()))
				return err;
		} else
			nmc_drop(c, "802-1x");
		break;
	case K_VPN:
		if ((err = vpn_write()))
			return err;
		break;
	case K_WG:
		if ((err = wg_write()))
			return err;
		break;
	case K_PPPOE:
		if ((err = pppoe_write()))
			return err;
		break;
	case K_MOBILE:
		if ((err = mobile_write()))
			return err;
		break;
	case K_BRIDGE:
		if ((err = bridge_write()))
			return err;
		break;
	case K_BOND:
		if ((err = bond_write()))
			return err;
		break;
	case K_VLAN:
		if ((err = vlan_write()))
			return err;
		break;
	}
	if (P->ifname) {   /* (a bridge's, bond's or VLAN's own interface) */
		if ((err = ifname_check(P->ifname->text)))
			return err;
		nmc_set_str(c, "connection", "interface-name", P->ifname->text);
	}
	for (int i = 0; i < P->nadv; i++)
		if ((err = adv_write(&P->adv[i])))
			return err;
	for (int f = 0; f < 2; f++)
		if ((err = ip_from_page(&P->ip[f])))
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
	ip_write(&P->ip[0], c);
	ip_write(&P->ip[1], c);
	return NULL;
}

static void save(int close)
{
	if (P->saving)
		return;
	const char *err = collect();
	if (err) {
		ui_message(_("Network Connections"), err);
		return;
	}
	SaveCtx *s = calloc(1, sizeof *s);
	if (!s)
		return;
	s->close = close;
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
	if (A.sh)
		ui_close(A.sh->win);
	form_close_all();
	file_browse_close(P->sh->win);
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
	P->kind = kind_of(c);
	P->activate = activate;
	snprintf(P->dev, sizeof P->dev, "%s", dev ? dev : "");
	snprintf(P->ap, sizeof P->ap, "%s", ap ? ap : "");
	snprintf(P->section, sizeof P->section, "%s", P->kind == K_WIFI ? "802-11-wireless" : "802-3-ethernet");
	ip_setup(&P->ip[0], 4);
	ip_setup(&P->ip[1], 6);
	ip_read(&P->ip[0], c);
	ip_read(&P->ip[1], c);
	for (int f = 0; f < 2; f++) {
		ListEd *l[4] = {&P->ip[f].addrs, &P->ip[f].dns, &P->ip[f].search, &P->ip[f].routes};
		for (int i = 0; i < 4; i++)
			l[i]->changed = le_touched;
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
	snprintf(title, sizeof title, _("%s Properties"), *nmc_str(c, "connection", "id", "") ? nmc_str(c, "connection", "id", "")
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
				general_wifi(px, py, pw);
			else if (P->kind == K_VPN)
				general_vpn(px, py, pw);
			else if (P->kind == K_WG)
				general_wg(px, py, pw);
			else if (P->kind == K_PPPOE)
				general_pppoe(px, py, pw);
			else if (P->kind == K_MOBILE)
				general_mobile(px, py, pw);
			else if (P->kind == K_BRIDGE || P->kind == K_BOND)
				general_master(px, py, pw);
			else if (P->kind == K_VLAN)
				general_vlan(px, py, pw);
			else
				general_wired(px, py, pw);
			break;
		case T_SECURITY: security_wifi(px, py, pw); break;
		case T_AUTH: auth_wired(px, py, pw); break;
		case T_OPTIONS: options_vpn(px, py, pw, ph); break;
		case T_PEERS: peers_wg(px, py, pw, ph); break;
		case T_BRIDGE: bridge_page(px, py, pw); break;
		case T_BOND: bond_page(px, py, pw); break;
		case T_IP4: ip_page(&P->ip[0], px, py, pw); break;
		case T_IP6: ip_page(&P->ip[1], px, py, pw); break;
		case T_SHARING: sharing(px, py, pw); break;
		case T_ADVANCED: advanced_page(px, py, pw, ph); break;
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

