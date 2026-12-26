/* A connection's Properties: its IP settings, a page per family, and the Advanced TCP/IP Settings. */
#define _GNU_SOURCE
#include "netprops_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void addr_split(ListEd *le, const char *item, char (*v)[FORM_LEN], int *checked)
{
	Ip *ip = le->data;
	int prefix = 0;
	(void)checked;
	sscanf(item, "%255[^/]/%d", v[0], &prefix);
	if (ip->family == 4)
		nm_prefix_mask(prefix, v[1], FORM_LEN);
	else
		snprintf(v[1], FORM_LEN, "%d", prefix);
}

static const char *addr_make(ListEd *le, char (*v)[FORM_LEN], int checked, char *out, size_t n)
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

static const char *dns_make(ListEd *le, char (*v)[FORM_LEN], int checked, char *out, size_t n)
{
	Ip *ip = le->data;
	(void)checked;
	if (!nm_ip_valid(v[0], ip->family))
		return ip->family == 4 ? _("Type a DNS server's IP address, such as 1.1.1.1.") : _("Type a DNS server's IPv6 address.");
	snprintf(out, n, "%s", v[0]);
	return NULL;
}

static const char *search_make(ListEd *le, char (*v)[FORM_LEN], int checked, char *out, size_t n)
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

static void route_split(ListEd *le, const char *item, char (*v)[FORM_LEN], int *checked)
{
	Ip *ip = le->data;
	char hop[128] = "-";
	int prefix = 0;
	long metric = -1;
	(void)checked;
	sscanf(item, "%255[^/]/%d %127s %ld", v[0], &prefix, hop, &metric);
	if (ip->family == 4)
		nm_prefix_mask(prefix, v[1], FORM_LEN);
	else
		snprintf(v[1], FORM_LEN, "%d", prefix);
	snprintf(v[2], FORM_LEN, "%s", strcmp(hop, "-") ? hop : "");
	if (metric >= 0)
		snprintf(v[3], FORM_LEN, "%ld", metric);
}

static const char *route_make(ListEd *le, char (*v)[FORM_LEN], int checked, char *out, size_t n)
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

void np_ip_setup(Ip *ip, int family)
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

void np_ip_read(Ip *ip, const NmConn *c)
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

void np_ip_write(const Ip *ip, NmConn *c)
{
	const char *s = sec_of(ip);
	char l[LE_MAX][256];
	nmc_set_str(c, s, "method", ip->method);
	int manual_ok = strcmp(ip->method, "disabled") && strcmp(ip->method, "ignore") && strcmp(ip->method, "link-local");
	for (int i = 0; i < ip->addrs.n; i++)
		snprintf(l[i], 256, "%.255s", ip->addrs.items[i]);
	nmc_set_addresses(c, s, l, manual_ok ? ip->addrs.n : -1);   /* (no addresses where the method has none) */
	for (int i = 0; i < ip->dns.n; i++)
		snprintf(l[i], 256, "%.255s", ip->dns.items[i]);
	nmc_set_dns(c, s, l, manual_ok ? ip->dns.n : -1);
	for (int i = 0; i < ip->search.n; i++)
		snprintf(l[i], 256, "%.255s", ip->search.items[i]);
	char was[LE_MAX][256];
	int n = manual_ok ? ip->search.n : 0, same = nmc_list(c, s, "dns-search", was, LE_MAX) == n;
	for (int i = 0; same && i < n; i++)
		same = !strcmp(was[i], l[i]);
	if (!same || !n)
		nmc_set_strv(c, s, "dns-search", l, n);
	for (int i = 0; i < ip->routes.n; i++)
		snprintf(l[i], 256, "%.255s", ip->routes.items[i]);
	nmc_set_routes(c, s, l, manual_ok ? ip->routes.n : -1);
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
	Ip *ip = w->data;
	np_touched(w);
	if (w == ip->man_dns || w == ip->auto_ip)
		ip->dns_chosen = 1;
	ip_page_state(ip);
}

/* the page's boxes into the model (the first address, the gateway, the first two DNS servers) */
const char *np_ip_from_page(Ip *ip)
{
	if (!ip->enable->value) {
		if (!is_off(ip))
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
		if (ip->dns_chosen && !ip->man_ip->value)
			ip->ignore_auto_dns = ip->dns.n > 0;   /* (Windows' meaning: these instead of the network's) */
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
	int mdns = ip->dns.n > 0 || man || ip->ignore_auto_dns;
	ip->man_dns->value = mdns, ip->auto_dns->value = !mdns;
	ip->dns_chosen = 0;
	ui_set_text(ip->dns1, ip->dns.n > 0 ? ip->dns.items[0] : "");
	ui_set_text(ip->dns2, ip->dns.n > 1 ? ip->dns.items[1] : "");
	ip_page_state(ip);
}

struct NpAdvancedIp np_adv;

static void adv_gone(UiWindow *uw)
{
	form_close_owned(uw);   /* (an address, server or route being typed: its list goes with this) */
	np_adv.sh = NULL;
}

static void adv_cancel(Widget *w)
{
	if (np_adv.ip)   /* (what it was before) */
		*np_adv.ip = np_adv.saved;
	ui_close(w->win);
}

static void adv_wm_close(UiWindow *uw)
{
	if (np_adv.ip)
		*np_adv.ip = np_adv.saved;
	ui_close(uw);
}

static void adv_ok(Widget *w)
{
	Ip *ip = np_adv.ip;
	const char *gw = np_adv.gw->text;
	if (*gw && !nm_ip_valid(gw, ip->family)) {
		ui_message(_("Advanced TCP/IP Settings"), _("Type the default gateway's address, or leave it empty."));
		return;
	}
	char *end;
	long metric = *np_adv.metric->text ? strtol(np_adv.metric->text, &end, 10) : -1;
	if (*np_adv.metric->text && (*end || metric < 0)) {
		ui_message(_("Advanced TCP/IP Settings"), _("The interface metric is a number (or empty: automatic)."));
		return;
	}
	snprintf(ip->gateway, sizeof ip->gateway, "%.63s", gw);
	ip->metric = metric;
	if (np_adv.linklocal && !np_adv.linklocal->disabled)
		snprintf(ip->method, sizeof ip->method, "%s", np_adv.linklocal->value ? "link-local" : "auto");
	if (np_adv.v6mode && !np_adv.v6mode->disabled)
		snprintf(ip->method, sizeof ip->method, "%s", (const char *[]){"auto", "dhcp", "link-local"}[np_adv.v6mode->value]);
	if (np_adv.privacy)
		ip->privacy = np_adv.privacy->value - 1;
	ip->ignore_auto_dns = !np_adv.also_dns->value;
	snprintf(ip->dhcp_host, sizeof ip->dhcp_host, "%.255s", np_adv.dhcp_host->text);
	ip->ignore_auto_routes = np_adv.ign_routes->value;
	if (P->vpn_default && ip->never_default != np_adv.never_def->value)   /* (a VPN's General page has it too, for both
	                                                                          families) */
		P->vpn_default->value = !np_adv.never_def->value;
	ip->never_default = np_adv.never_def->value;
	ip->may_fail = !np_adv.require->value;
	if (!strcmp(ip->method, "manual") && !ip->addrs.n) {
		ui_message(_("Advanced TCP/IP Settings"), _("A fixed configuration needs at least one IP address."));
		return;
	}
	ListEd *l[4] = {&ip->addrs, &ip->dns, &ip->search, &ip->routes};
	for (int i = 0; i < 4; i++)   /* (their widgets go with the dialog) */
		l[i]->list = l[i]->add = l[i]->edit = l[i]->remove = l[i]->up = l[i]->down = NULL;
	np_adv.ip = NULL;
	ui_close(w->win);
	ip_to_page(ip);
	np_touched(NULL);
}

static void adv_open(Widget *w)
{
	Ip *ip = w->data;
	if (np_adv.sh)   /* (the other family's, or this one's again: closed as its close button would) */
		adv_wm_close(np_adv.sh->win);
	const char *err = np_ip_from_page(ip);
	if (err) {
		ui_message(_("Advanced TCP/IP Settings"), err);
		return;
	}
	const char *tabs[] = {_("IP Settings"), _("DNS"), _("Routes")};
	np_adv.sh = ui_sheet(ip->family == 6 ? _("Advanced TCP/IP Settings (IPv6)") : _("Advanced TCP/IP Settings"), tabs, 3,
	                     400, 430, NULL);
	if (!np_adv.sh)
		return;
	np_adv.ip = ip;
	np_adv.saved = *ip;
	UiWindow *uw = np_adv.sh->win;
	uw->on_destroy = adv_gone;
	XSetTransientForHint(ui_display(), uw->xwin, P->sh->win->xwin);
	np_adv.sh->apply->hidden = 1;   /* (OK and Cancel, as Windows' had) */
	np_adv.sh->ok->x = np_adv.sh->cancel->x, np_adv.sh->cancel->x = np_adv.sh->apply->x;
	np_adv.sh->ok->on_change = adv_ok;
	np_adv.sh->cancel->on_change = adv_cancel;
	uw->on_close = adv_wm_close;
	int px, py, pw, ph;
	ui_sheet_page_rect(np_adv.sh, &px, &py, &pw, &ph);
	Widget *t = np_adv.sh->tabs;
	int auto_ = is_auto(ip), v4 = ip->family == 4;
	/* IP Settings */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("IP addresses:")), t, 0);
	listed_add(&ip->addrs, uw, t, 0, px, py + 18, pw, 110, 0);
	char m[24] = "";
	if (ip->metric >= 0)
		snprintf(m, sizeof m, "%ld", ip->metric);
	int y = py + 18 + 110 + 38;
	const char *labs[] = {_("Default gateway:"), _("Interface metric:")};
	int lw = np_widest(labs, 2);
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw, 16, labs[0]), t, 0);
	np_adv.gw = ui_add(uw, UI_EDIT, px + lw, y, 160, 21, ip->gateway);
	ui_on_page(np_adv.gw, t, 0);
	y += 28;
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw, 16, labs[1]), t, 0);
	np_adv.metric = ui_add(uw, UI_EDIT, px + lw, y, 60, 21, m);
	ui_on_page(np_adv.metric, t, 0);
	ui_on_page(ui_add(uw, UI_LABEL, px + lw + 66, y + 3, pw - lw - 66, 16, _("(empty: automatic)")), t, 0);
	y += 30;
	np_adv.linklocal = np_adv.v6mode = np_adv.privacy = NULL;
	if (v4) {
		np_adv.linklocal = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Link-local address only, without DHCP (169.254.x.x)"));
		np_adv.linklocal->value = !strcmp(ip->method, "link-local");
		np_adv.linklocal->disabled = !auto_ || !strcmp(ip->method, "shared");
		ui_on_page(np_adv.linklocal, t, 0);
	} else {
		const char *modes[] = {_("Automatic (router advertisements and DHCPv6)"), _("DHCPv6 only"), _("Link-local only")};
		const char *priv[] = {_("Default"), _("Off"), _("On, preferring the public address"), _("On, preferring a temporary address")};
		const char *l2[] = {_("Automatic:"), _("Privacy extensions:")};
		int lw2 = np_widest(l2, 2);
		ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw2, 16, l2[0]), t, 0);
		np_adv.v6mode = ui_add(uw, UI_COMBO, px + lw2, y, pw - lw2, 21, "");
		ui_set_items(np_adv.v6mode, modes, 3);
		np_adv.v6mode->value = !strcmp(ip->method, "dhcp") ? 1 : !strcmp(ip->method, "link-local") ? 2 : 0;
		np_adv.v6mode->disabled = !auto_ || !strcmp(ip->method, "shared");
		ui_on_page(np_adv.v6mode, t, 0);
		y += 28;
		ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw2, 16, l2[1]), t, 0);
		np_adv.privacy = ui_add(uw, UI_COMBO, px + lw2, y, pw - lw2, 21, "");
		ui_set_items(np_adv.privacy, priv, 4);
		np_adv.privacy->value = ip->privacy < -1 || ip->privacy > 2 ? 0 : ip->privacy + 1;
		ui_on_page(np_adv.privacy, t, 0);
	}
	/* DNS */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("DNS server addresses, in order of use:")), t, 1);
	listed_add(&ip->dns, uw, t, 1, px, py + 18, pw, 84, 1);
	y = py + 18 + 84 + 34;
	np_adv.also_dns = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Also use the DNS servers the network gives"));
	np_adv.also_dns->value = !ip->ignore_auto_dns;
	np_adv.also_dns->disabled = !auto_;
	ui_on_page(np_adv.also_dns, t, 1);
	y += 26;
	ui_on_page(ui_add(uw, UI_LABEL, px, y, pw, 16, _("Append these DNS suffixes (in order):")), t, 1);
	listed_add(&ip->search, uw, t, 1, px, y + 18, pw, 64, 1);
	y += 18 + 64 + 34;
	const char *l3[] = {_("Name sent to the DHCP server:")};
	int lw3 = np_widest(l3, 1);
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, lw3, 16, l3[0]), t, 1);
	np_adv.dhcp_host = ui_add(uw, UI_EDIT, px + lw3, y, pw - lw3, 21, ip->dhcp_host);
	np_adv.dhcp_host->disabled = !auto_;
	ui_on_page(np_adv.dhcp_host, t, 1);
	/* Routes */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Routes to other networks:")), t, 2);
	listed_add(&ip->routes, uw, t, 2, px, py + 18, pw, 150, 0);
	y = py + 18 + 150 + 38;
	np_adv.ign_routes = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Ignore the routes the network gives"));
	np_adv.ign_routes->value = ip->ignore_auto_routes;
	np_adv.ign_routes->disabled = !auto_;
	np_adv.never_def = ui_add(uw, UI_CHECK, px, y + 22, pw, 18, _("Use this connection only for resources on its network"));
	np_adv.never_def->value = ip->never_default;
	np_adv.require = ui_add(uw, UI_CHECK, px, y + 44, pw, 18,
	                        v4 ? _("Require IPv4 for this connection to complete") : _("Require IPv6 for this connection to complete"));
	np_adv.require->value = !ip->may_fail;
	ui_on_page(np_adv.ign_routes, t, 2);
	ui_on_page(np_adv.never_def, t, 2);
	ui_on_page(np_adv.require, t, 2);
	ui_show(uw);
}

void np_ip_page(Ip *ip, int px, int py, int pw)
{
	UiWindow *uw = P->sh->win;
	int v4 = ip->family == 4;
	ip->enable = np_check(px, py, pw, v4 ? _("Use IPv4 on this connection") : _("Use IPv6 on this connection"), 1);
	ip->enable->data = ip;
	ip->enable->on_change = ip_clicked;
	np_label(px, py + 24, pw, _("You can get IP settings assigned automatically if your network supports them. Otherwise, "
	                            "ask your network administrator for the settings to use."))->h = 44;
	int y = py + 72;
	ip->auto_ip = np_on(ui_add(uw, UI_RADIO, px, y, pw, 18, _("Obtain an IP address automatically")));
	ip->man_ip = np_on(ui_add(uw, UI_RADIO, px, y + 22, pw, 18, _("Use the following IP address:")));
	ip->auto_ip->group = ip->man_ip->group = 10 + ip->family;
	const char *labs[] = {_("IP address:"), v4 ? _("Subnet mask:") : _("Prefix length:"), _("Default gateway:"),
	                      _("Preferred DNS server:"), _("Alternate DNS server:")};
	int lw = np_widest(labs, 5), fx = px + 18, ew = v4 ? 140 : pw - 18 - lw;
	y += 46;
	ip->l_addr = np_label(fx, y, lw, labs[0]);
	ip->addr = np_edit(fx + lw, y, ew, "");
	ip->l_mask = np_label(fx, y + 26, lw, labs[1]);
	ip->mask = np_edit(fx + lw, y + 26, v4 ? ew : 50, "");
	ip->l_gw = np_label(fx, y + 52, lw, labs[2]);
	ip->gw = np_edit(fx + lw, y + 52, ew, "");
	y += 84;
	ip->auto_dns = np_on(ui_add(uw, UI_RADIO, px, y, pw, 18, _("Obtain DNS server address automatically")));
	ip->man_dns = np_on(ui_add(uw, UI_RADIO, px, y + 22, pw, 18, _("Use the following DNS server addresses:")));
	ip->auto_dns->group = ip->man_dns->group = 20 + ip->family;
	y += 46;
	ip->l_dns1 = np_label(fx, y, lw, labs[3]);
	ip->dns1 = np_edit(fx + lw, y, ew, "");
	ip->l_dns2 = np_label(fx, y + 26, lw, labs[4]);
	ip->dns2 = np_edit(fx + lw, y + 26, ew, "");
	Widget *r[] = {ip->auto_ip, ip->man_ip, ip->auto_dns, ip->man_dns};
	for (int i = 0; i < 4; i++)
		r[i]->data = ip, r[i]->on_change = ip_clicked;
	ip->advanced = np_on(ui_add(uw, UI_BUTTON, px + pw - 90, y + 58, 90, 23, _("Advanced...")));
	ip->advanced->data = ip;
	ip->advanced->on_change = adv_open;
	ip_to_page(ip);
}
