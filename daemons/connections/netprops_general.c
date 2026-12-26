/* A connection's Properties: the General page, a wireless network's General and Security, 802.1X, Sharing. */
#include "netprops_internal.h"
#include "browse.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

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
			np_show(x[i], on_);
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
	np_show(P->l_anon, !tls), np_show(P->anon, !tls), np_show(P->l_inner, !tls && e < 3), np_show(P->inner, !tls && e < 3);
	np_show(P->l_cert, tls), np_show(P->cert, tls), np_show(P->cert_b, tls);
	np_show(P->l_pkey, tls), np_show(P->pkey, tls), np_show(P->pkey_b, tls);
	ui_set_text(P->l_xpw, tls ? _("Key password:") : _("Password:"));
	ui_redraw(P->sh->win);
}

static void eap_changed(Widget *w)
{
	np_touched(w);
	P->eap_new = 1;
	inner_fill();
	x_state();
}

static void inner_changed(Widget *w)
{
	np_touched(w);
	P->inner_new = 1;
}

static void x_pw_changed(Widget *w)
{
	np_touched(w);
	P->x_pw_new = 1;
}

static void cert_picked(const char *path)
{
	if (P && P->browse_target) {
		ui_set_text(P->browse_target, path);
		np_touched(NULL);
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

/* a certificate's box into the settings: as it came when it's as it was (one that isn't a file, but data or on a token,
   has an empty box) */
static void path_write(const char *key, const char *text)
{
	char was[1024];
	path_of("802-1x", key, was, sizeof was);
	was[FORM_LEN - 1] = 0;   /* (as long as the box holds) */
	if (strcmp(was, text))
		nmc_set_path(P->c, "802-1x", key, text);
}

/* is there a certificate: a file in its box, or one that the box can't show, not a file taken out of it */
static int cert_there(const char *key, const char *text)
{
	char was[1024];
	path_of("802-1x", key, was, sizeof was);
	return *text || (!*was && nmc_get(P->c, "802-1x", key));
}

/* the 802.1X boxes, from y on the current page */
static void x_page(int px, int py, int pw)
{
	UiWindow *uw = P->sh->win;
	const char *labs[] = {_("Authentication method:"), _("Identity:"), _("Anonymous identity:"), _("Password:"),
	                      _("Key password:"), _("Inner authentication:"), _("CA certificate:"), _("Domain:"),
	                      _("User certificate:"), _("Private key:")};
	int lw = np_widest(labs, 10), ex = px + lw, ew = pw - lw;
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
	P->l_eap = np_label(px, y, lw, labs[0]);
	int neap = P->kind == K_WIRED ? 6 : 5;   /* (MD5: wired only) */
	P->eap = np_combo(ex, y, ew, eaps, neap, e < neap ? e : 0);
	P->eap->on_change = eap_changed;
	y += 26;
	P->l_ident = np_label(px, y, lw, labs[1]);
	P->ident = np_edit(ex, y, ew, nmc_str(P->c, "802-1x", "identity", ""));
	y += 26;
	P->l_anon = np_label(px, y, lw, labs[2]);
	P->anon = np_edit(ex, y, ew, nmc_str(P->c, "802-1x", "anonymous-identity", ""));
	P->l_cert = np_label(px, y, lw, labs[8]);
	path_of("802-1x", "client-cert", t, sizeof t);
	P->cert = np_edit(ex, y, ew - 28, t);
	P->cert_b = np_on(ui_add(uw, UI_BUTTON, px + pw - 24, y, 24, 21, "..."));
	P->cert_b->data = P->cert, P->cert_b->on_change = cert_browse;
	y += 26;
	P->l_xpw = np_label(px, y, lw, labs[3]);
	int tls = e == 2;
	P->xpw = np_edit(ex, y, ew, nmc_str(P->c, "802-1x", tls ? "private-key-password" : "password", ""));
	P->xpw->password = 1;
	P->xpw->on_change = x_pw_changed;
	y += 26;
	P->l_inner = np_label(px, y, lw, labs[5]);
	P->inner = np_combo(ex, y, ew, NULL, 0, 0);
	inner_fill();
	P->inner->on_change = inner_changed;
	P->l_pkey = np_label(px, y, lw, labs[9]);
	path_of("802-1x", "private-key", t, sizeof t);
	P->pkey = np_edit(ex, y, ew - 28, t);
	P->pkey_b = np_on(ui_add(uw, UI_BUTTON, px + pw - 24, y, 24, 21, "..."));
	P->pkey_b->data = P->pkey, P->pkey_b->on_change = cert_browse;
	y += 26;
	P->l_ca = np_label(px, y, lw, labs[6]);
	path_of("802-1x", "ca-cert", t, sizeof t);
	P->ca = np_edit(ex, y, ew - 28, t);
	P->ca_b = np_on(ui_add(uw, UI_BUTTON, px + pw - 24, y, 24, 21, "..."));
	P->ca_b->data = P->ca, P->ca_b->on_change = cert_browse;
	y += 26;
	P->sysca = np_check(ex, y, ew, _("Use the system's certificates"), (int)nmc_int(P->c, "802-1x", "system-ca-certs", 0));
	y += 24;
	P->l_domain = np_label(px, y, lw, labs[7]);
	P->domain = np_edit(ex, y, ew, nmc_str(P->c, "802-1x", "domain-suffix-match", ""));
	y += 26;
	int flags = (int)nmc_int(P->c, "802-1x", tls ? "private-key-password-flags" : "password-flags", 0);
	P->x_ask = np_check(ex, y, ew, _("Ask for the password every time"), (flags & 2) != 0);
	P->x_ask->on_change = x_pw_changed;
	x_state();
}

const char *np_x_write(void)
{
	NmConn *c = P->c;
	int e = eap_now(), tls = e == 2;
	if (!*P->ident->text)
		return _("Type the identity (the user name) to sign in with.");
	if (tls && (!cert_there("client-cert", P->cert->text) || !cert_there("private-key", P->pkey->text)))
		return _("TLS needs a user certificate and its private key.");
	int new = P->eap_new || !nmc_get(c, "802-1x", "eap");   /* (the method's own settings go with another method) */
	nmc_set_str(c, "802-1x", "identity", P->ident->text);
	if (!tls && *P->anon->text)
		nmc_set_str(c, "802-1x", "anonymous-identity", P->anon->text);
	else if (!tls || new)
		nmc_unset(c, "802-1x", "anonymous-identity");
	if (new) {
		char l[1][256];
		snprintf(l[0], 256, "%s", eap_names[e]);
		nmc_set_strv(c, "802-1x", "eap", l, 1);
		nmc_unset(c, "802-1x", tls ? "password" : "private-key-password");
	}
	if (new || P->x_pw_new) {
		const char *pwkey = tls ? "private-key-password" : "password";
		nmc_set_u32(c, "802-1x", tls ? "private-key-password-flags" : "password-flags", P->x_ask->value ? 2 : 0);
		if (!P->x_ask->value && *P->xpw->text)
			nmc_set_str(c, "802-1x", pwkey, P->xpw->text);
		else
			nmc_unset(c, "802-1x", pwkey);
	}
	if (new || P->inner_new) {
		nmc_unset(c, "802-1x", "phase2-autheap");   /* (the other way to say it: not both) */
		if (e == 0)
			nmc_set_str(c, "802-1x", "phase2-auth", inner_peap[P->inner->value < 3 ? P->inner->value : 0]);
		else if (e == 1)
			nmc_set_str(c, "802-1x", "phase2-auth", inner_ttls[P->inner->value < 4 ? P->inner->value : 3]);
		else
			nmc_unset(c, "802-1x", "phase2-auth");
	}
	path_write("ca-cert", P->ca->text);
	if (tls) {
		path_write("client-cert", P->cert->text);
		path_write("private-key", P->pkey->text);
	} else if (new)
		nmc_unset(c, "802-1x", "client-cert"), nmc_unset(c, "802-1x", "private-key");
	nmc_set_bool(c, "802-1x", "system-ca-certs", P->sysca->value);
	if (*P->domain->text)
		nmc_set_str(c, "802-1x", "domain-suffix-match", P->domain->text);
	else
		nmc_unset(c, "802-1x", "domain-suffix-match");
	P->eap_new = P->inner_new = P->x_pw_new = 0;
	return NULL;
}

/* ---------- General ---------- */

void np_general_common(int px, int *y, int pw)
{
	NmConn *c = P->c;
	P->autoconnect = np_check(px, *y, pw, _("Connect automatically when it's available"),
	                          (int)nmc_int(c, "connection", "autoconnect", 1));
	*y += 22;
	char perms[4][256];
	P->allusers = np_check(px, *y, pw, _("Let every user of this computer use it"), nmc_list(c, "connection",
	                                                                                         "permissions", perms, 4) == 0);
	*y += 22;
	if (P->kind == K_WIRED || P->kind == K_WIFI || P->kind == K_MOBILE) {
		const char *met[] = {_("Automatic"), _("Yes"), _("No")};
		const char *l[] = {_("Metered connection:")};
		int lw = np_widest(l, 1);
		np_label(px, *y + 2, lw, l[0]);
		int m = (int)nmc_int(c, "connection", "metered", 0);
		P->metered = np_combo(px + lw, *y + 2, 120, met, 3, m == 1 || m == 3 ? 1 : m == 2 || m == 4 ? 2 : 0);
		*y += 30;
	}
}

void np_iface_combo(int x, int y, int w, const char *cur, int any)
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
	P->iface = np_combo(x, y, w, items, n, v);
}

const char *np_iface_chosen(int any)
{
	int i = P->iface ? P->iface->value - (any ? 1 : 0) : -1;
	return i >= 0 && i < P->nifaces ? P->ifaces[i] : "";
}

void np_general_wired(int px, int py, int pw)
{
	np_label(px, py, pw, _("Connect using:"));
	np_read_ifaces("wired");
	np_iface_combo(px, py + 20, pw, nmc_str(P->c, "connection", "interface-name", ""), 1);
	const char *l[] = {_("Connection name:")};
	int lw = np_widest(l, 1), y = py + 58;
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(P->c, "connection", "id", ""));
	y += 36;
	np_general_common(px, &y, pw);
	np_label(px, y + 6, pw, _("NetworkManager uses this connection on the adapter chosen above, or on any wired adapter. "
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
		np_show(k[i], key);
	np_show(P->l_wep_idx, wep), np_show(P->wep_idx, wep);
	x_state();
}

static void key_changed(Widget *w)
{
	np_touched(w);
	P->key_new = 1;
}

static void auth_changed(Widget *w)
{
	key_changed(w);
	sec_state();
}

static void show_typing(Widget *w)
{
	P->key1->password = P->key2->password = !w->value;
	ui_redraw(P->sh->win);
}

static int mode_of(const NmConn *c)
{
	const char *m = nmc_str(c, "802-11-wireless", "mode", "infrastructure");
	return !strcmp(m, "adhoc") ? 1 : !strcmp(m, "ap") ? 2 : 0;
}

void np_general_wifi(int px, int py, int pw)
{
	NmConn *c = P->c;
	NmSsid ssid;
	nmc_ssid(c, &ssid);
	nm_ssid_shown(&ssid, P->ssid_shown, sizeof P->ssid_shown);
	const char *l[] = {_("Network name (SSID):"), _("Connection name:"), _("Mode:"), _("Use the adapter:")};
	int lw = np_widest(l, 4), y = py;
	np_label(px, y, lw, l[0]);
	P->ssid = np_edit(px + lw, y, pw - lw, P->ssid_shown);
	y += 26;
	P->hidden = np_check(px + lw, y, pw - lw, _("Connect even if it isn't broadcasting"), (int)nmc_int(c,
	                                                                                                   "802-11-wireless", "hidden", 0));
	y += 26;
	np_label(px, y, lw, l[1]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 26;
	np_label(px, y, lw, l[2]);
	const char *modes[] = {_("Connect to an access point"), _("Computer-to-computer (ad hoc)"), _("Hotspot (be the access point)")};
	P->mode = np_combo(px + lw, y, pw - lw, modes, 3, mode_of(c));
	y += 26;
	np_label(px, y, lw, l[3]);
	np_read_ifaces("wifi");
	np_iface_combo(px + lw, y, pw - lw, nmc_str(c, "connection", "interface-name", ""), 1);
	y += 36;
	np_general_common(px, &y, pw);
	np_label(px, y + 6, pw, _("A hotspot shares this computer's other connection with whoever joins it; give it a "
	                          "network key on the Security page."))->h = 48;
}

void np_security_wifi(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *auths[] = {_("Open (no security)"), _("WEP"), _("WEP (shared key)"), _("WPA & WPA2 Personal"),
	                       _("WPA3 Personal"), _("Enhanced Open (OWE)"), _("WPA & WPA2 Enterprise"),
	                       _("WPA3 Enterprise (192-bit)"), _("Dynamic WEP (802.1X)")};
	const char *l[] = {_("Network authentication:"), _("Network key:"), _("Confirm network key:"), _("Key index:")};
	int lw = np_widest(l, 4), y = py;
	np_label(px, y, lw, l[0]);
	int a = auth_of(c);
	P->auth = np_combo(px + lw, y, pw - lw, auths, 9, a);
	P->auth->on_change = auth_changed;
	y += 34;
	const char *key = "";
	int idx = (int)nmc_int(c, "802-11-wireless-security", "wep-tx-keyidx", 0);
	char wk[16];
	snprintf(wk, sizeof wk, "wep-key%d", idx < 0 || idx > 3 ? 0 : idx);
	key = a == 1 || a == 2 ? nmc_str(c, "802-11-wireless-security", wk, "") : nmc_str(c, "802-11-wireless-security",
	                                                                                  "psk", "");
	P->l_key1 = np_label(px, y, lw, l[1]);
	P->key1 = np_edit(px + lw, y, pw - lw, key);
	P->l_key2 = np_label(px, y + 26, lw, l[2]);
	P->key2 = np_edit(px + lw, y + 26, pw - lw, key);
	P->key1->password = P->key2->password = 1;
	P->show = np_check(px + lw, y + 52, pw - lw, _("Show characters"), 0);
	P->show->on_change = show_typing;
	int flags = (int)nmc_int(c, "802-11-wireless-security", a == 1 || a == 2 ? "wep-key-flags" : "psk-flags", 0);
	P->ask_key = np_check(px + lw, y + 74, pw - lw, _("Ask for the key every time"), (flags & 2) != 0);
	P->l_wep_idx = np_label(px, y + 100, lw, l[3]);
	const char *idxs[] = {"1", "2", "3", "4"};
	P->wep_idx = np_combo(px + lw, y + 100, 60, idxs, 4, idx < 0 || idx > 3 ? 0 : idx);
	P->key1->on_change = P->key2->on_change = P->ask_key->on_change = P->wep_idx->on_change = key_changed;
	x_page(px, py + 34, pw);
	sec_state();
}

const char *np_wifi_write(void)
{
	NmConn *c = P->c;
	size_t sl = strlen(P->ssid->text);
	NmSsid was;
	if (!*P->ssid_shown || strcmp(P->ssid->text, P->ssid_shown) || nmc_ssid(c, &was) != 0) {   /* (typed: as typed) */
		if (!sl || sl > 32)
			return _("Type the network's name (up to 32 characters).");
		nmc_set_bytes(c, "802-11-wireless", "ssid", P->ssid->text, sl);
	}
	nmc_set_bool(c, "802-11-wireless", "hidden", P->hidden->value);
	if (P->mode->value != mode_of(c))   /* (else as it is: a mesh's) */
		nmc_set_str(c, "802-11-wireless", "mode", (const char *[]){"infrastructure", "adhoc", "ap"}[P->mode->value]);
	int a = P->auth->value;
	if (*c->path && a && !P->key_new && a == auth_of(c))   /* (its kind and its key as they came: only who signs in may be new) */
		return a >= 6 ? np_x_write() : NULL;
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
			if (!ask && a == 4 && !kl)   /* (WPA3's SAE: a password of any length) */
				return _("Type the network key.");
			if (!ask && a != 4 && !nm_psk_valid(k))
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
	P->key_new = 0;
	if (a >= 6)
		return np_x_write();
	nmc_drop(c, "802-1x");
	return NULL;
}

/* ---------- Authentication (wired) ---------- */

static void x_toggled(Widget *w)
{
	np_touched(w);
	x_state();
}

void np_auth_wired(int px, int py, int pw)
{
	P->x_on = np_check(px, py, pw, _("Enable IEEE 802.1X authentication for this network"), nmc_has_section(P->c,
	                                                                                                        "802-1x"));
	P->x_on->on_change = x_toggled;
	np_label(px, py + 22, pw, _("For networks that check who connects (a company's, a university's): ask its administrator "
	                            "for the settings."))->h = 32;
	x_page(px, py + 62, pw);
}

/* ---------- Sharing ---------- */

void np_sharing(int px, int py, int pw)
{
	np_label(px, py, pw, _("Internet Connection Sharing"))->value = 1;
	P->share = np_check(px, py + 26, pw, _("Share this computer's Internet connection"),
	                    !strcmp(P->ip[0].method, "shared"));
	P->share->h = 32;
	np_label(px + 20, py + 64, pw - 20, _("The computers on this network then get their addresses from this "
	                                      "computer (DHCP), and reach the Internet through its other connection. A "
	                                      "hotspot does this by itself."))->h = 64;
}
