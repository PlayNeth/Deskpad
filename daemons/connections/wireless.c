/* Wireless networks:
 *   Wireless Networks (as Windows XP's list): the networks in range, which are saved, connecting (asking for the
 *   key of a secured one the first time: a WPA passphrase or a WEP key; an enterprise one opens its Properties to
 *   sign in), disconnecting, Properties, Forget, a network that hides its name, scanning again, Wi-Fi on and off;
 *   the wireless adapter's Properties (as Windows XP's Wireless Networks page): the preferred networks, in the
 *   order they're tried, with Add, Remove, Properties, Move up and down. */
#define _GNU_SOURCE
#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static UiWindow *wifi, *pw_dlg, *prefs;
static Widget *wifi_list, *wifi_check, *pw_edit, *wifi_connect, *wifi_props, *wifi_forget, *wifi_note, *wifi_prefs_b;
static Widget *pref_list, *pref_up, *pref_down, *pref_remove, *pref_props, *pref_wifi;
static char pw_ap[128], pw_dev[128], pw_name[SSID_SHOWN];
static int pw_kind;   /* (0 WPA, 1 WPA3 only, 2 WEP) */

int wifi_open(void)
{
	return wifi != NULL || prefs != NULL || popup_shows(TRAY_NET);
}

/* ---------- connecting ---------- */

static int activated(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const sd_bus_error *e = sd_bus_message_get_error(m);
	if (e) {
		char t[600];
		snprintf(t, sizeof t, _("It couldn't be done:\n%s"), e->message ? e->message : e->name);
		ui_message(_("Wireless Networks"), t);
		pending_start(NULL, NULL, NULL);
		return 0;
	}
	const char *a = NULL, *created = NULL;
	if (sd_bus_message_has_signature(m, "oo"))   /* (AddAndActivate: the new connection, then the active one) */
		sd_bus_message_read(m, "oo", &created, &a);
	else
		sd_bus_message_read(m, "o", &a);
	if (created)
		agent_user_connects(created);
	pending_start(a, created, NULL);
	return 0;
}

static void activate_saved(const char *conn, const char *dev, const char *ap)
{
	sd_bus *b = bus_system();
	agent_user_connects(conn);
	if (b && sd_bus_call_method_async(b, NULL, NM, NM_PATH, NM, "ActivateConnection", activated, NULL, "ooo", conn, dev,
	                                  ap) >= 0)
		bus_kick();
}

/* a network not connected to before: a new connection for it (the key in it: NetworkManager keeps it) */
static void add_and_activate(const char *dev, const char *ap, const char *key, int kind)
{
	sd_bus *b = bus_system();
	sd_bus_message *m = NULL;
	if (!b || sd_bus_message_new_method_call(b, &m, NM, NM_PATH, NM, "AddAndActivateConnection") < 0)
		return;
	sd_bus_message_open_container(m, 'a', "{sa{sv}}");
	if (key) {
		sd_bus_message_open_container(m, 'e', "sa{sv}");
		sd_bus_message_append(m, "s", "802-11-wireless-security");
		if (kind == 2) {   /* (WEP: a key of 5 or 13 characters or 10 or 26 hex digits; else a passphrase) */
			size_t kl = strlen(key);
			int hex = kl == 10 || kl == 26;
			for (size_t i = 0; hex && i < kl; i++)
				hex = strchr("0123456789abcdefABCDEF", key[i]) != NULL;
			sd_bus_message_append(m, "a{sv}", 3, "key-mgmt", "s", "none", "wep-key0", "s", key, "wep-key-type", "u",
			                      (uint32_t)(kl == 5 || kl == 13 || hex ? 1 : 2));
		} else
			sd_bus_message_append(m, "a{sv}", 2, "key-mgmt", "s", kind == 1 ? "sae" : "wpa-psk", "psk", "s", key);
		sd_bus_message_close_container(m);
	}
	sd_bus_message_close_container(m);
	sd_bus_message_append(m, "oo", dev, ap);
	if (sd_bus_call_async(b, NULL, m, activated, NULL, 0) >= 0)
		bus_kick();
	sd_bus_message_unref(m);
}

static void pw_gone(UiWindow *uw)
{
	(void)uw;
	if (pw_edit)
		explicit_bzero(pw_edit->text, sizeof pw_edit->text);
	pw_dlg = NULL;
	pw_edit = NULL;
}

static void pw_ok(Widget *w)
{
	(void)w;
	size_t n = strlen(pw_edit->text);
	if (pw_kind == 0 && !nm_psk_valid(pw_edit->text)) {   /* (WPA3 alone, SAE, and WEP: any length) */
		ui_message(_("Wireless Networks"), _("A network key is 8 to 63 characters long (or 64 hex digits)."));
		return;
	}
	if (!n) {
		ui_message(_("Wireless Networks"), _("Type the network key."));
		return;
	}
	pending_start(NULL, NULL, pw_name);
	add_and_activate(pw_dev, pw_ap, pw_edit->text, pw_kind);
	ui_close(pw_dlg);
}

static void pw_cancel(Widget *w)
{
	(void)w;
	ui_close(pw_dlg);
}

static void pw_show(Widget *w)
{
	pw_edit->password = !w->value;
	ui_redraw(pw_dlg);
}

static void ask_password(const Net *t, const Dev *d)
{
	if (pw_dlg)
		ui_close(pw_dlg);
	snprintf(pw_ap, sizeof pw_ap, "%s", t->path);
	snprintf(pw_dev, sizeof pw_dev, "%s", d->path);
	snprintf(pw_name, sizeof pw_name, "%s", t->name);
	pw_kind = t->wep ? 2 : t->sae ? 1 : 0;
	int W = 380, H = 170;
	pw_dlg = ui_window(_("Wireless Network Connection"), W, H, 1);
	if (!pw_dlg)
		return;
	ui_window_icon_named(pw_dlg, "network-wireless");
	pw_dlg->on_destroy = pw_gone;
	char t1[300];
	snprintf(t1, sizeof t1, _("The network %s needs a network key (a password). Type it to connect."), t->name);
	ui_add(pw_dlg, UI_LABEL, 12, 12, W - 24, 44, t1);
	const char *l[] = {_("Network key:")};
	int lw = font_width(ui_font(0), l[0], -1) + 10;
	ui_add(pw_dlg, UI_LABEL, 12, 66, lw, 16, l[0]);
	pw_edit = ui_add(pw_dlg, UI_EDIT, 12 + lw, 62, W - 24 - lw, 21, "");
	pw_edit->password = 1;
	pw_edit->on_activate = pw_ok;
	Widget *sh = ui_add(pw_dlg, UI_CHECK, 12 + lw, 90, W - 24 - lw, 18, _("Show characters"));
	sh->on_change = pw_show;
	Widget *ok = ui_add(pw_dlg, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("Connect"));
	ok->is_default = 1;
	ok->on_change = pw_ok;
	Widget *c = ui_add(pw_dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = pw_cancel;
	pw_dlg->focus = pw_edit;
	ui_show(pw_dlg);
}

/* an enterprise network not set up yet: its Properties, to sign in, then connect */
static void enterprise_setup(const Net *t, const Dev *d)
{
	NmConn *c = nmc_new("802-11-wireless", t->name);
	if (!c)
		return;
	nmc_set_bytes(c, "802-11-wireless", "ssid", t->ssid.b, (size_t)t->ssid.len);
	nmc_set_str(c, "802-11-wireless", "mode", "infrastructure");
	nmc_set_str(c, "802-11-wireless", "security", "802-11-wireless-security");
	nmc_set_str(c, "802-11-wireless-security", "key-mgmt", "wpa-eap");
	char eap[1][256] = {"peap"};
	nmc_set_strv(c, "802-1x", "eap", eap, 1);
	nmc_set_str(c, "802-1x", "phase2-auth", "mschapv2");
	nmc_set_str(c, "ipv4", "method", "auto");
	nmc_set_str(c, "ipv6", "method", "auto");
	props_open_new(c, 1, d->path, t->path);
}

int wifi_needs_key(const Net *t)   /* (iwd asks for it itself; an enterprise one's more than a key) */
{
	return have_nm && t->secure && !t->enterprise && !saved_for_ssid(&t->ssid);
}

int wifi_key_ok(const Net *t, const char *key)   /* (WPA3 alone, SAE, and WEP: any length) */
{
	return t->wep || t->sae ? *key != 0 : nm_psk_valid(key);
}

void wifi_join(const Net *t, Dev *d, const char *key)
{
	if (key && wifi_needs_key(t)) {
		pending_start(NULL, NULL, t->name);
		add_and_activate(d->path, t->path, key, t->wep ? 2 : t->sae ? 1 : 0);
		return;
	}
	if (have_iwd) {
		iwd_connect(t);
		return;
	}
	const Saved *s = saved_for_ssid(&t->ssid);
	pending_start(NULL, NULL, t->name);
	if (s)
		activate_saved(s->path, d->path, t->path);
	else if (t->enterprise)
		enterprise_setup(t, d);
	else if (t->secure)
		ask_password(t, d);
	else
		add_and_activate(d->path, t->path, NULL, 0);
}

/* ---------- Wireless Networks ---------- */

static void draw_net_icon(Widget *wd, Surface *s)
{
	Dev *d = wifi_dev();
	int i = wd->value;
	if (d && i >= 0 && i < d->nnets)
		icon_network(s, wd->x, wd->y, wd->icon_size, NK_WIFI, d->nets[i].strength, 0);
}

static NmSsid row_ssid[MAX_APS];   /* (each row's network, as the list was filled) */

/* the row chosen: its network found by name (what's read again comes in another order) */
static const Net *chosen_net(void)
{
	Dev *d = wifi_dev();
	int i = wifi_list ? wifi_list->value : -1;
	for (int k = 0; d && i >= 0 && i < wifi_list->nitems && i < MAX_APS && k < d->nnets; k++)
		if (nm_ssid_eq(&d->nets[k].ssid, &row_ssid[i]))
			return &d->nets[k];
	return NULL;
}

static void wifi_buttons(void)
{
	const Net *t = chosen_net();
	ui_set_text(wifi_connect, t && t->active ? _("Disconnect") : _("Connect"));
	wifi_connect->disabled = !t;
	wifi_props->disabled = !t || have_iwd;   /* (iwd: a network's settings are its own files') */
	wifi_forget->disabled = !t || !saved_for_ssid(&t->ssid);
}

void wifi_fill(void)
{
	if (!wifi)
		return;
	Dev *d = wifi_dev();
	static char rows[MAX_APS][300];
	const char *items[MAX_APS] = {0};
	int n = d && wifi_on ? d->nnets : 0;
	NmSsid keep = {.len = -1};
	if (wifi_list->value >= 0 && wifi_list->value < wifi_list->nitems && wifi_list->value < MAX_APS)
		keep = row_ssid[wifi_list->value];
	int sel = -1;
	for (int i = 0; i < n; i++) {
		const Net *t = &d->nets[i];
		const char *status = t->active ? (d->state == ST_ACTIVATED ? _("Connected") : _("Connecting...")) :
		                     saved_for_ssid(&t->ssid) ? _("Saved") : "";
		snprintf(rows[i], sizeof rows[i], "%s\t%d%%\t%s\t%s", t->name, t->strength,
		         t->enterprise ? _("Secured (802.1X)") : t->wep ? _("Secured (WEP)") : t->secure ? _("Secured") :
		         t->owe ? _("Enhanced Open") : _("Open"), status);
		items[i] = rows[i];
		row_ssid[i] = t->ssid;
		if (nm_ssid_eq(&t->ssid, &keep))
			sel = i;
	}
	ui_list_refill(wifi_list, items, n);
	wifi_list->value = sel >= 0 ? sel : n ? 0 : -1;
	wifi_check->value = wifi_on;
	wifi_check->disabled = !d;
	wifi_note->hidden = have_nm || have_iwd;
	wifi_prefs_b->disabled = have_iwd;   /* (iwd orders them itself) */
	wifi_buttons();
	ui_redraw(wifi);
}

static void wifi_gone(UiWindow *uw)
{
	(void)uw;
	wifi = NULL;
	wifi_list = NULL;
}

void wifi_leave(const Dev *d)
{
	if (have_iwd)
		iwd_disconnect(d);
	else
		bus_call_async(NM, d->path, DEV, "Disconnect", done_msg, NULL, "");
}

static void wifi_connect_clicked(Widget *w)
{
	(void)w;
	Dev *d = wifi_dev();
	const Net *t = chosen_net();
	if (!d || !t)
		return;
	if (t->active)
		wifi_leave(d);
	else
		wifi_join(t, d, NULL);
}

static void wifi_props_clicked(Widget *w)
{
	(void)w;
	Dev *d = wifi_dev();
	const Net *t = chosen_net();
	if (!d || !t)
		return;
	const Saved *s = saved_for_ssid(&t->ssid);
	if (s) {
		props_open(s->path);
		return;
	}
	/* (not saved yet: a new one for it, set up here and connected to on OK) */
	NmConn *c = nmc_new("802-11-wireless", t->name);
	if (!c)
		return;
	nmc_set_bytes(c, "802-11-wireless", "ssid", t->ssid.b, (size_t)t->ssid.len);
	nmc_set_str(c, "802-11-wireless", "mode", "infrastructure");
	if (t->secure || t->owe) {
		nmc_set_str(c, "802-11-wireless", "security", "802-11-wireless-security");
		nmc_set_str(c, "802-11-wireless-security", "key-mgmt", t->enterprise ? "wpa-eap" : t->wep ? "none" :
		                                                       t->sae ? "sae" : t->owe ? "owe" : "wpa-psk");
	}
	nmc_set_str(c, "ipv4", "method", "auto");
	nmc_set_str(c, "ipv6", "method", "auto");
	props_open_new(c, 1, d->path, t->path);
}

static void forgotten(int yes, void *arg)
{
	char *path = arg;
	if (yes && have_iwd)
		iwd_forget(path);
	else if (yes)
		bus_call_async(NM, path, NM ".Settings.Connection", "Delete", done_msg, (void *)_("Wireless Networks"), "");
	free(path);
}

static void forget(const Saved *s)
{
	char t[400], name[SSID_SHOWN];
	nm_ssid_shown(&s->ssid, name, sizeof name);
	snprintf(t, sizeof t, _("Forget the network %s? Its key and settings are deleted; it asks for the key again the next "
	                        "time."), *name ? name : s->id);
	char *path = strdup(s->path);
	if (path)
		ui_confirm(_("Wireless Networks"), t, "dialog-question", _("Forget"), _("Cancel"), forgotten, path);
}

static void wifi_forget_clicked(Widget *w)
{
	(void)w;
	const Net *t = chosen_net();
	const Saved *s = t ? saved_for_ssid(&t->ssid) : NULL;
	if (s)
		forget(s);
}

static void wifi_picked(Widget *w)
{
	(void)w;
	wifi_buttons();
	ui_redraw(wifi);
}

static void scan_clicked(Widget *w)
{
	(void)w;
	wifi_scan();
}

void wifi_scan(void)
{
	Dev *d = wifi_dev();
	if (d && have_iwd)
		iwd_scan(d);
	else if (d)   /* (an empty a{sv}: scan everything) */
		bus_call_async(NM, d->path, DEV ".Wireless", "RequestScan", NULL, NULL, "a{sv}", 0);
	net_refresh();
}

static void wifi_toggled(Widget *w)
{
	net_set_wifi(w->value);
}

static void close_clicked(Widget *w)
{
	ui_close(w->win);
}

static void hidden_clicked(Widget *w)
{
	(void)w;
	if (have_iwd)
		iwd_hidden_open();
	else
		hidden_network_open();
}

static void adapter_clicked(Widget *w)
{
	(void)w;
	wifi_prefs_open();
}

void wifi_window_open(void)
{
	if (wifi) {
		XRaiseWindow(ui_display(), wifi->xwin);
		return;
	}
	int W = 460, H = 400;
	wifi = ui_window(_("Wireless Networks"), W, H, 1);
	if (!wifi)
		return;
	ui_window_icon_named(wifi, "network-wireless");
	wifi->on_destroy = wifi_gone;
	ui_add(wifi, UI_LABEL, 12, 12, W - 24, 30, _("Networks in range. Click one, then Connect; a secured one asks for "
	                                             "its network key the first time."));
	wifi_list = ui_add(wifi, UI_LIST, 12, 46, W - 24, H - 46 - 116, "");
	wifi_list->view = UI_VIEW_DETAILS;
	wifi_list->full_row = 1;
	wifi_list->sort_col = -1;
	wifi_list->draw = draw_net_icon;
	const char *const cols[] = {_("Network"), _("Signal"), _("Security"), _("Status")};
	const int widths[] = {150, 52, 116, W - 24 - 20 - 318}, right[] = {0, 1, 0, 0};
	ui_list_columns(wifi_list, cols, widths, right, 4);
	wifi_list->on_change = wifi_picked;
	wifi_list->on_activate = wifi_connect_clicked;
	int y = H - 100;
	wifi_connect = ui_add(wifi, UI_BUTTON, 12, y, 80, 23, _("Connect"));
	wifi_connect->on_change = wifi_connect_clicked;
	wifi_props = ui_add(wifi, UI_BUTTON, 98, y, 80, 23, _("Properties"));
	wifi_props->on_change = wifi_props_clicked;
	wifi_forget = ui_add(wifi, UI_BUTTON, 184, y, 80, 23, _("Forget"));
	wifi_forget->on_change = wifi_forget_clicked;
	Widget *r = ui_add(wifi, UI_BUTTON, W - 12 - 80, y, 80, 23, _("Refresh"));
	r->on_change = scan_clicked;
	Widget *h = ui_add(wifi, UI_BUTTON, 12, y + 29, 160, 23, _("Other Network..."));
	h->on_change = hidden_clicked;
	wifi_prefs_b = ui_add(wifi, UI_BUTTON, 178, y + 29, 160, 23, _("Preferred Networks..."));
	wifi_prefs_b->on_change = adapter_clicked;
	wifi_check = ui_add(wifi, UI_CHECK, 12, H - 30, 150, 18, _("Wi-Fi on"));
	wifi_check->on_change = wifi_toggled;
	Widget *c = ui_add(wifi, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_cancel = 1;
	c->on_change = close_clicked;
	net_refresh();   /* (every network's read now: the tray read only the one in use) */
	wifi_note = ui_add(wifi, UI_LABEL, 170, H - 30, W - 170 - 90, 16, _("NetworkManager isn't running."));
	scan_clicked(NULL);
	wifi->focus = wifi_list;
	wifi_fill();
	ui_show(wifi);
}

/* ---------- the wireless adapter's Properties: the preferred networks ---------- */

static int pref_idx[MAX_SAVED], npref;

static int by_priority(const void *a, const void *b)
{
	const Saved *x = &saved[*(const int *)a], *y = &saved[*(const int *)b];
	return x->priority != y->priority ? y->priority - x->priority : strcmp(x->id, y->id);
}

void wifi_prefs_fill(void)
{
	if (!prefs)
		return;
	npref = 0;
	for (int i = 0; i < nsaved; i++)
		if (!strcmp(saved[i].type, "802-11-wireless") && strcmp(saved[i].mode, "ap"))
			pref_idx[npref++] = i;
	qsort(pref_idx, (size_t)npref, sizeof *pref_idx, by_priority);
	static char rows[MAX_SAVED][300];
	const char *items[MAX_SAVED];
	for (int i = 0; i < npref; i++) {
		const Saved *s = &saved[pref_idx[i]];
		char name[SSID_SHOWN];
		nm_ssid_shown(&s->ssid, name, sizeof name);
		snprintf(rows[i], sizeof rows[i], "%s\t%s", *name ? name : s->id,
		         s->autoconnect ? _("Automatic") : _("Manual"));
		items[i] = rows[i];
	}
	int keep = pref_list->value;
	ui_list_refill(pref_list, items, npref);
	pref_list->value = keep >= 0 && keep < npref ? keep : npref ? 0 : -1;
	int i = pref_list->value;
	pref_up->disabled = i <= 0;
	pref_down->disabled = i < 0 || i >= npref - 1;
	pref_remove->disabled = pref_props->disabled = i < 0;
	pref_wifi->value = wifi_on;
	ui_redraw(prefs);
}

static void prefs_gone(UiWindow *uw)
{
	(void)uw;
	prefs = NULL;
}

/* the order: autoconnect-priority, highest first; each one moved gets the list's priorities written again */
static void reordered(const char *error, const char *path, void *arg)
{
	(void)path, (void)arg;
	if (error)
		done_msg(error, (void *)_("Wireless Networks"));
	net_refresh();
}

static void reorder(int from, int to)
{
	if (from < 0 || to < 0 || from >= npref || to >= npref)
		return;
	int t = pref_idx[from];
	pref_idx[from] = pref_idx[to];
	pref_idx[to] = t;
	for (int i = 0; i < npref; i++) {
		Saved *s = &saved[pref_idx[i]];
		int want = npref - i;   /* (the first the highest) */
		if (s->priority == want)
			continue;
		NmConn *c = nmc_load_light(s->path);   /* (Update keeps the secrets it isn't given) */
		if (!c)
			continue;
		nmc_set_i32(c, "connection", "autoconnect-priority", want);
		s->priority = want;
		nmc_save(c, reordered, NULL);
		nmc_free(c);
	}
	pref_list->value = to;
	wifi_prefs_fill();
}

static void pref_up_clicked(Widget *w)
{
	(void)w;
	reorder(pref_list->value, pref_list->value - 1);
}

static void pref_down_clicked(Widget *w)
{
	(void)w;
	reorder(pref_list->value, pref_list->value + 1);
}

static void pref_props_clicked(Widget *w)
{
	(void)w;
	int i = pref_list->value;
	if (i >= 0 && i < npref)
		props_open(saved[pref_idx[i]].path);
}

static void pref_remove_clicked(Widget *w)
{
	(void)w;
	int i = pref_list->value;
	if (i >= 0 && i < npref)
		forget(&saved[pref_idx[i]]);
}

static void pref_add_clicked(Widget *w)
{
	(void)w;
	hidden_network_open();
}

static void pref_picked(Widget *w)
{
	(void)w;
	wifi_prefs_fill();
}

static void view_clicked(Widget *w)
{
	(void)w;
	wifi_window_open();
}

void wifi_prefs_open(void)
{
	if (prefs) {
		XRaiseWindow(ui_display(), prefs->xwin);
		return;
	}
	int W = 380, H = 420;
	prefs = ui_window(_("Wireless Network Connection Properties"), W, H, 1);
	if (!prefs)
		return;
	ui_window_icon_named(prefs, "network-wireless");
	prefs->on_destroy = prefs_gone;
	Dev *d = wifi_dev();
	char t[200];
	snprintf(t, sizeof t, _("Adapter: %s (%s)"), d ? d->iface : "-", d && *d->hw ? d->hw : "-");
	ui_add(prefs, UI_LABEL, 12, 12, W - 24, 16, t);
	pref_wifi = ui_add(prefs, UI_CHECK, 12, 34, W - 24, 18, _("Use this adapter for wireless networks (Wi-Fi on)"));
	pref_wifi->on_change = wifi_toggled;
	ui_add(prefs, UI_GROUP, 12, 62, W - 24, 60, _("Available networks"));
	ui_add(prefs, UI_LABEL, 24, 82, W - 48 - 146, 30, _("To connect to an available network, click View Wireless Networks."));
	Widget *v = ui_add(prefs, UI_BUTTON, W - 24 - 140, 86, 140, 23, _("View Wireless Networks"));
	v->on_change = view_clicked;
	ui_add(prefs, UI_GROUP, 12, 132, W - 24, H - 132 - 48, _("Preferred networks"));
	ui_add(prefs, UI_LABEL, 24, 152, W - 48, 30, _("Automatically connect to available networks in the order listed "
	                                               "below:"));
	int ly = 186, lh = H - 186 - 48 - 46;
	pref_list = ui_add(prefs, UI_LIST, 24, ly, W - 48 - 80, lh, "");
	pref_list->view = UI_VIEW_DETAILS;
	pref_list->full_row = 1;
	pref_list->sort_col = -1;
	const char *const cols[] = {_("Network"), _("Connect")};
	const int widths[] = {150, W - 48 - 80 - 20 - 150}, right[] = {0, 0};
	ui_list_columns(pref_list, cols, widths, right, 2);
	pref_list->on_change = pref_picked;
	pref_list->on_activate = pref_props_clicked;
	pref_up = ui_add(prefs, UI_BUTTON, W - 24 - 74, ly, 74, 23, _("Move up"));
	pref_up->on_change = pref_up_clicked;
	pref_down = ui_add(prefs, UI_BUTTON, W - 24 - 74, ly + 28, 74, 23, _("Move down"));
	pref_down->on_change = pref_down_clicked;
	int by = ly + lh + 8;
	Widget *a = ui_add(prefs, UI_BUTTON, 24, by, 75, 23, _("Add..."));
	a->on_change = pref_add_clicked;
	pref_remove = ui_add(prefs, UI_BUTTON, 105, by, 75, 23, _("Remove"));
	pref_remove->on_change = pref_remove_clicked;
	pref_props = ui_add(prefs, UI_BUTTON, 186, by, 80, 23, _("Properties"));
	pref_props->on_change = pref_props_clicked;
	Widget *c = ui_add(prefs, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_cancel = c->is_default = 1;
	c->on_change = close_clicked;
	net_refresh();
	net_read_saved();
	wifi_prefs_fill();
	prefs->focus = pref_list;
	ui_show(prefs);
}

