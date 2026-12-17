/* A connection's Properties: VPN, WireGuard, PPPoE and mobile broadband. */
#define _GNU_SOURCE
#include "netprops_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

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
	pid_t p = fork();
	if (p == 0) {
		setsid();
		if (fork() == 0) {
			execlp("nm-connection-editor", "nm-connection-editor", arg, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p < 0) {
		char t[300];
		snprintf(t, sizeof t, _("It couldn't be done:\n%s"), strerror(errno));
		ui_message(_("Network Connections"), t);
		return;
	}
	while (waitpid(p, NULL, 0) < 0 && errno == EINTR)   /* (the one between: gone at once, leaving the editor) */
		;
	ui_close(P->sh->win);   /* (the two would overwrite each other's changes) */
}

/* the secret plugins call their password; vpnc's are named differently */
static const char *pw_key(void)
{
	return !strcmp(vpn_kind(P->service), "vpnc") ? "Xauth password" : "password";
}

void np_general_vpn(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("Type:"), _("Gateway:"), _("User name:"), _("Password:")};
	int lw = np_widest(l, 5), y = py;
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
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	np_label(px, y, lw, l[1]);
	char kind[64];
	snprintf(kind, sizeof kind, "%.63s", vpn_kind(P->service));
	if (*kind)
		kind[0] = (char)toupper((unsigned char)kind[0]);
	np_label(px + lw, y, pw - lw, !strcmp(kind, "Openvpn") ? "OpenVPN" : kind);
	y += 24;
	char gw[256] = "";
	if (!opt_get("remote", gw, sizeof gw) && !opt_get("gateway", gw, sizeof gw))
		opt_get("IPSec gateway", gw, sizeof gw);
	np_label(px, y, lw, l[2]);
	P->vpn_gw = np_edit(px + lw, y, pw - lw, gw);
	y += 28;
	char user[256] = "";
	if (!opt_get("username", user, sizeof user) && !opt_get("user", user, sizeof user))
		opt_get("Xauth username", user, sizeof user);
	if (!*user)
		snprintf(user, sizeof user, "%s", nmc_str(c, "vpn", "user-name", ""));
	np_label(px, y, lw, l[3]);
	P->vpn_user = np_edit(px + lw, y, pw - lw, user);
	y += 28;
	char pwv[256] = "", fk[64], flags[16] = "";
	for (int i = 0; i < P->secrets.n; i++)
		if (!strncmp(P->secrets.items[i], pw_key(), strlen(pw_key())) && P->secrets.items[i][strlen(pw_key())] == '=')
			snprintf(pwv, sizeof pwv, "%s", P->secrets.items[i] + strlen(pw_key()) + 1);
	snprintf(fk, sizeof fk, "%s-flags", pw_key());
	opt_get(fk, flags, sizeof flags);
	np_label(px, y, lw, l[4]);
	P->vpn_pw = np_edit(px + lw, y, pw - lw, pwv);
	P->vpn_pw->password = 1;
	y += 26;
	P->vpn_ask = np_check(px + lw, y, pw - lw, _("Ask for the password every time"), (atoi(flags) & 2) != 0);
	y += 30;
	np_general_common(px, &y, pw);
	P->vpn_default = np_check(px, y, pw, _("Use default gateway on remote network"), !nmc_int(c, "ipv4",
	                                                                                          "never-default", 0));
	y += 30;
	if (have_editor()) {
		Widget *b = np_on(ui_add(P->sh->win, UI_BUTTON, px, y, 170, 23, _("Plugin Settings...")));
		b->on_change = plugin_editor;
		np_label(px + 178, y + 1, pw - 178, _("(nm-connection-editor)"));
	}
}

void np_options_vpn(int px, int py, int pw, int ph)
{
	np_label(px, py, pw, _("The VPN plugin's own settings, as it saved them:"));
	P->opts.title = _("VPN Option");
	P->opts.form = (FormSpec){.n = 2, .labels = {_("Name:"), _("Value:")}};
	P->opts.row = opt_row, P->opts.split = opt_split, P->opts.make = opt_make;
	P->opts.ncols = 2, P->opts.cols[0] = _("Name"), P->opts.cols[1] = _("Value");
	P->opts.col_w[0] = 140, P->opts.col_w[1] = pw - 140 - 22;
	P->opts.changed = np_le_touched;
	int lh = (ph - 20 - 30 - 20 - 30) * 3 / 5;
	listed_add(&P->opts, P->sh->win, P->sh->tabs, P->page, px, py + 18, pw, lh, 0);
	int y = py + 18 + lh + 34;
	np_label(px, y, pw, _("Secrets (passwords and keys):"));
	P->secrets.title = _("VPN Secret");
	P->secrets.form = (FormSpec){.n = 2, .labels = {_("Name:"), _("Value:")}, .secret = 2, .show = 1};
	P->secrets.row = opt_row, P->secrets.split = opt_split, P->secrets.make = opt_make;
	P->secrets.ncols = 2, P->secrets.cols[0] = _("Name"), P->secrets.cols[1] = _("Value");
	P->secrets.col_w[0] = 140, P->secrets.col_w[1] = pw - 140 - 22;
	P->secrets.changed = np_le_touched;
	listed_add(&P->secrets, P->sh->win, P->sh->tabs, P->page, px, y + 18, pw, ph - (y + 18 - py) - 30, 0);
}

const char *np_vpn_write(void)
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
	np_touched(w);
	wg_pub_update();
}

static void wg_generate(Widget *w)
{
	char k[45];
	if (wg_new_private_key(k) == 0) {
		ui_set_text(P->wg_priv, k);
		explicit_bzero(k, sizeof k);
		wg_pub_update();
		np_touched(w);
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

void np_general_wg(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("Interface name:"), _("Private key:"), _("Public key:"), _("Listen port:"), _("MTU:")};
	int lw = np_widest(l, 6), y = py;
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	np_label(px, y, lw, l[1]);
	P->iface = NULL;
	P->wg_ifname = np_edit(px + lw, y, 100, nmc_str(c, "connection", "interface-name", "wg0"));
	y += 28;
	np_label(px, y, lw, l[2]);
	P->wg_priv = np_edit(px + lw, y, pw - lw - 84, nmc_str(c, "wireguard", "private-key", ""));
	P->wg_priv->password = 1;
	P->wg_priv->on_change = wg_priv_changed;
	Widget *g = np_on(ui_add(P->sh->win, UI_BUTTON, px + pw - 78, y - 1, 78, 23, _("Generate")));
	g->on_change = wg_generate;
	y += 28;
	np_label(px, y, lw, l[3]);
	P->wg_pub = np_edit(px + lw, y, pw - lw, "");
	P->wg_pub->disabled = 1;   /* (to read, and copy: worked out from the private key) */
	wg_pub_update();
	y += 28;
	char t[24] = "";
	long port = (long)nmc_int(c, "wireguard", "listen-port", 0), mtu = (long)nmc_int(c, "wireguard", "mtu", 0);
	if (port)
		snprintf(t, sizeof t, "%ld", port);
	np_label(px, y, lw, l[4]);
	P->wg_port = np_edit(px + lw, y, 70, t);
	np_label(px + lw + 76, y, pw - lw - 76, _("(empty: any)"));
	y += 28;
	t[0] = 0;
	if (mtu)
		snprintf(t, sizeof t, "%ld", mtu);
	np_label(px, y, lw, l[5]);
	P->wg_mtu = np_edit(px + lw, y, 70, t);
	np_label(px + lw + 76, y, pw - lw - 76, _("(empty: automatic)"));
	y += 36;
	np_general_common(px, &y, pw);
}

void np_peers_wg(int px, int py, int pw, int ph)
{
	np_label(px, py, pw, _("The other ends of the tunnel:"));
	P->peers.title = _("WireGuard Peer");
	P->peers.form = (FormSpec){.n = 5, .width = 420, .secret = 2,
	                           .labels = {_("Public key:"), _("Preshared key:"), _("Endpoint (host:port):"),
	                                      _("Allowed IPs:"), _("Keepalive (seconds):")}};
	P->peers.row = peer_row, P->peers.split = peer_split, P->peers.make = peer_make;
	P->peers.ncols = 3, P->peers.cols[0] = _("Public key"), P->peers.cols[1] = _("Endpoint");
	P->peers.cols[2] = _("Allowed IPs");
	P->peers.col_w[0] = 100, P->peers.col_w[1] = 110, P->peers.col_w[2] = pw - 210 - 22;
	P->peers.changed = np_le_touched;
	char d[LE_MAX][1024];
	int n = nmc_dicts(P->c, "wireguard", "peers", d, LE_MAX);
	P->peers.n = 0;
	for (int i = 0; i < n; i++)
		memcpy(P->peers.items[P->peers.n++], d[i], LE_LEN);
	listed_add(&P->peers, P->sh->win, P->sh->tabs, P->page, px, py + 18, pw, ph - 18 - 30, 0);
}

const char *np_wg_write(void)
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

void np_general_pppoe(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("User name:"), _("Password:"), _("Service name:"), _("Connect using:")};
	int lw = np_widest(l, 5), y = py;
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	np_label(px, y, lw, l[1]);
	P->pp_user = np_edit(px + lw, y, pw - lw, nmc_str(c, "pppoe", "username", ""));
	y += 28;
	np_label(px, y, lw, l[2]);
	P->pp_pw = np_edit(px + lw, y, pw - lw, nmc_str(c, "pppoe", "password", ""));
	P->pp_pw->password = 1;
	y += 28;
	np_label(px, y, lw, l[3]);
	P->pp_service = np_edit(px + lw, y, pw - lw, nmc_str(c, "pppoe", "service", ""));
	np_label(px + lw, y + 24, pw - lw, _("(empty, unless your provider gave you one)"));
	y += 50;
	np_label(px, y, lw, l[4]);
	np_read_ifaces("wired");
	np_iface_combo(px + lw, y, pw - lw, nmc_str(c, "pppoe", "parent", ""), 0);
	y += 36;
	np_general_common(px, &y, pw);
}

const char *np_pppoe_write(void)
{
	NmConn *c = P->c;
	if (!*P->pp_user->text)
		return _("Type the user name your provider gave you.");
	const char *parent = np_iface_chosen(0);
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
	np_touched(w);
	mb_state();
}

void np_general_mobile(int px, int py, int pw)
{
	NmConn *c = P->c;
	int cdma = !strcmp(nmc_type(c), "cdma");
	const char *sec = cdma ? "cdma" : "gsm";
	const char *l[] = {_("Connection name:"), _("Access point (APN):"), _("User name:"), _("Password:"), _("SIM PIN:"),
	                   _("Number to dial:")};
	int lw = np_widest(l, 6), y = py;
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 34;
	if (!cdma) {
		P->mb_auto = np_check(px, y, pw, _("Find my provider's settings automatically (from the SIM card)"),
		                      (int)nmc_int(c, "gsm", "auto-config", 0));
		P->mb_auto->on_change = mb_auto_clicked;
		y += 26;
		P->l_mb_apn = np_label(px, y, lw, l[1]);
		P->mb_apn = np_edit(px + lw, y, pw - lw, nmc_str(c, "gsm", "apn", ""));
		y += 28;
	} else {
		np_label(px, y, lw, l[5]);
		P->mb_number = np_edit(px + lw, y, pw - lw, nmc_str(c, "cdma", "number", "#777"));
		y += 28;
	}
	P->l_mb_user = np_label(px, y, lw, l[2]);
	P->mb_user = np_edit(px + lw, y, pw - lw, nmc_str(c, sec, "username", ""));
	y += 28;
	P->l_mb_pw = np_label(px, y, lw, l[3]);
	P->mb_pw = np_edit(px + lw, y, pw - lw, nmc_str(c, sec, "password", ""));
	P->mb_pw->password = 1;
	y += 28;
	if (!cdma) {
		np_label(px, y, lw, l[4]);
		P->mb_pin = np_edit(px + lw, y, 90, nmc_str(c, "gsm", "pin", ""));
		P->mb_pin->password = 1;
		np_label(px + lw + 98, y, pw - lw - 98, _("(empty: asked for)"));
		y += 32;
		P->mb_roam = np_check(px, y, pw, _("Allow roaming (charges may apply abroad)"), !nmc_int(c, "gsm", "home-only", 0));
		y += 26;
	}
	np_general_common(px, &y, pw);
	mb_state();
}

const char *np_mobile_write(void)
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
