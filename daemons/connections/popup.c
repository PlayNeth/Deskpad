/* What a click on an icon by the clock shows. The network's: what the computer's connected with, the wireless networks in range
 * (a click chooses one; its key's typed right there), a tick for each VPN, Wi-Fi and airplane mode on and off. Bluetooth's: the
 * paired devices, with how much battery they have, to connect and disconnect. Both are filled again as things change, and
 * Network Connections and Bluetooth Devices, with all the rest, are a button away. */
#define _GNU_SOURCE
#include "net.h"
#include "icons.h"
#include "rows.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define EDGE 11
#define GAP 9
#define ROW 18
#define SEEN 5        /* rows seen at once */
#define LIST_H (SEEN * ROW + 4)
#define LEAST_W 288
#define MOST_W 400
#define VPNS 6        /* (more are in Network Connections) */

typedef struct {
	char id[BT_PATH + 8], name[SSID_SHOWN], note[80];
	const char *icon;
	int bold, locked;
} Item;

static UiWindow *pop;
static int which;
static Rows *list;
static Item items[MAX_APS];
static int nitems;
static char chosen[sizeof items->id];      /* (it stays chosen as the others come and go) */

/* the head: what's said of it all */
static char head_icon[64], title[SSID_SHOWN], sub[160];
static Widget *head, *head_b, *list_l, *act_b, *grooves[2], *more_b;
/* the network's */
static Widget *key_l, *key_e, *auto_c, *vpn_c[VPNS], *vpn_l[VPNS], *wifi_c, *air_c;
static char vpn_path[VPNS][128];
static int nvpn;
/* Bluetooth's */
static Widget *power_c, *add_b;
static char busy[BT_PATH];                 /* (the device being connected) */

int popup_shows(int w)
{
	return pop && which == w;
}

/* ---------- drawing ---------- */

static void draw_head(Widget *wd, Surface *s)
{
	BFont *f = ui_font(0), *b = ui_font(1);
	int x = wd->x + 40, w = wd->w - 40;
	icons_show(s, head_icon, wd->x, wd->y, 32);
	font_draw_fit(b, s, x, wd->y + 1 + font_ascent(b), w, C_TEXT, title);
	font_draw_fit(f, s, x, wd->y + 17 + font_ascent(f), w, C_TEXT, sub);
}

static int row_count(void) { return nitems; }

static int row_height(int i, int selected)
{
	(void)i, (void)selected;
	return ROW;
}

static void row_draw(Surface *s, int i, int selected, int x, int y, int w, int h)
{
	const Item *it = &items[i];
	BFont *f = ui_font(it->bold), *n = ui_font(0);
	RGB c = selected ? C_SELTEXT : C_TEXT;
	int right = x + w - 4;
	icons_show(s, it->icon, x + 4, y + (h - 16) / 2, 16);
	if (it->locked)
		icons_show(s, "channel-secure", right -= 16, y + (h - 16) / 2, 16), right -= 4;
	if (*it->note) {
		right -= font_width(n, it->note, -1);
		font_draw(n, s, right, y + (h - font_height(n)) / 2 + font_ascent(n), c, it->note, -1);
		right -= 8;
	}
	font_draw_fit(f, s, x + 25, y + (h - font_height(f)) / 2 + font_ascent(f), right - x - 25, c, it->name);
}

/* ---------- the list ---------- */

static Item *item_add(const char *id, const char *name, const char *icon)
{
	Item *it = &items[nitems++];
	*it = (Item){.icon = icon};
	snprintf(it->id, sizeof it->id, "%s", id);
	snprintf(it->name, sizeof it->name, "%s", name);
	return it;
}

/* the one that was chosen, wherever it is now (none, while it's gone: what's typed for it isn't another's); at first, the first */
static void items_done(void)
{
	int at = -1;
	if (!*chosen && nitems) {
		snprintf(chosen, sizeof chosen, "%s", items[0].id);
		rows_mark(list, 0);
	}
	for (int i = 0; i < nitems; i++)
		if (!strcmp(items[i].id, chosen))
			at = i;
	rows_moved(list, at);
}

static const char *row_name(int i) { return items[i].name; }

static const Net *chosen_net(void)
{
	Dev *d = wifi_dev();
	for (int i = 0; d && i < d->nnets; i++)
		if (!strcmp(d->nets[i].name, chosen))
			return &d->nets[i];
	return NULL;
}

/* ---------- the network ---------- */

static void net_layout(void);

static void key_forget(void)
{
	explicit_bzero(key_e->text, sizeof key_e->text);
	key_e->caret = key_e->scroll = key_e->all_selected = key_e->sel_on = 0;
}

/* the line under the list, as the network chosen asks for */
static void net_buttons(void)
{
	const Net *t = chosen_net();
	const Saved *s = t && have_nm ? saved_for_ssid(&t->ssid) : NULL;
	int key = t && !t->active && wifi_needs_key(t);
	key_l->hidden = key_e->hidden = !wifi_on || !key;
	auto_c->hidden = !wifi_on || !s;
	auto_c->value = s && s->autoconnect;
	int leave = t && t->active && head_b->hidden;   /* (over the list, there's a button that does it) */
	ui_set_text(act_b, leave ? _("Disconnect") : _("Connect"));
	act_b->hidden = !wifi_on;
	act_b->disabled = !t || (t->active && !leave) || (key && !wifi_key_ok(t, key_e->text)) || (pending_name() && !strcmp(pending_name(), t->name));
	if (key_e->hidden && pop->focus == key_e)
		pop->focus = rows_widget(list);
}

/* what the computer's connected with, a wire first; else what it's connecting to */
static const Dev *in_use(void)
{
	const Dev *use = NULL;
	for (int i = 0; i < ndevs; i++)
		if (devs[i].state == ST_ACTIVATED && (!use || (use->type == DT_WIFI && devs[i].type != DT_WIFI)))
			use = &devs[i];
	for (int i = 0; !use && i < ndevs; i++)
		if (devs[i].state >= ST_PREPARE && devs[i].state < ST_ACTIVATED)
			use = &devs[i];
	return use;
}

static void net_head(void)
{
	const Dev *d = in_use();
	const Dev *w = wifi_dev();
	int up = d && d->state == ST_ACTIVATED, wifi = d ? d->type == DT_WIFI : w != NULL;
	snprintf(head_icon, sizeof head_icon, "%s", d && wifi ? "network-wireless" : network_icon(wifi ? NK_WIFI : NK_WIRED, 0, !up));
	if (!d) {
		snprintf(title, sizeof title, "%s", w && !wifi_on ? _("Wi-Fi is off") : _("Not connected"));
		snprintf(sub, sizeof sub, "%s", airplane_mode() ? _("Airplane mode is on") : w && wifi_on ? _("Choose a network") : "");
		return;
	}
	const char *name = !wifi ? d->type == DT_WIRED ? _("Wired Connection") : d->conn_id
	                   : *d->active_ssid ? d->active_ssid : pending_name() ? pending_name() : d->conn_id;
	snprintf(title, sizeof title, "%s", *name ? name : _("Wireless Network Connection"));
	char more[64] = "";
	if (d->type == DT_WIRED && d->speed)
		snprintf(more, sizeof more, ", %u Mbps", d->speed);
	else if (*d->ip4)
		snprintf(more, sizeof more, ", %.*s", (int)strcspn(d->ip4, "/"), d->ip4);
	snprintf(sub, sizeof sub, "%s%s", up ? _("Connected") : _("Connecting..."), up ? more : "");
}

static void net_fill(void)
{
	const Dev *d = wifi_dev();
	net_head();
	nitems = 0;
	for (int i = 0; d && wifi_on && i < d->nnets; i++) {
		const Net *t = &d->nets[i];
		Item *it = item_add(t->name, t->name, NULL);
		it->icon = t->strength >= 75 ? "network-wireless-signal-excellent" : t->strength >= 50 ? "network-wireless-signal-good"
		           : t->strength >= 25 ? "network-wireless-signal-ok" : "network-wireless-signal-weak";
		int going = (pending_name() && !strcmp(pending_name(), t->name)) || (t->active && d->state != ST_ACTIVATED);
		it->bold = t->active, it->locked = t->secure;
		snprintf(it->note, sizeof it->note, "%s", going ? _("Connecting...") : t->active ? _("Connected")
		                                          : saved_for_ssid(&t->ssid) ? _("Saved") : "");
	}
	items_done();
	nvpn = 0;
	for (int i = 0; i < nsaved && nvpn < VPNS; i++) {
		if (!saved_is_vpn(&saved[i]))
			continue;
		const Active *a = active_of(saved[i].path);
		char t[160];
		snprintf(vpn_path[nvpn], sizeof vpn_path[0], "%.127s", saved[i].path);
		snprintf(t, sizeof t, _("VPN: %s"), saved[i].id);
		ui_set_text(vpn_c[nvpn], t);
		vpn_c[nvpn]->value = a && a->state != 3;
		snprintf(t, sizeof t, "%.*s", a ? (int)strcspn(a->ip4, "/") : 0, a ? a->ip4 : "");
		ui_set_text(vpn_l[nvpn++], a && a->state == 1 ? _("Connecting...") : t);
	}
	wifi_c->value = wifi_on, wifi_c->hidden = !d;
	air_c->value = airplane_mode(), air_c->hidden = !airplane_possible();
	ui_set_text(more_b, have_iwd ? _("Wireless Networks...") : _("Network Connections..."));
	head_b->hidden = !(d && d->state == ST_ACTIVATED && in_use() == d);
	net_buttons();
	net_layout();
	ui_redraw(pop);
}

static void leave_clicked(Widget *w)
{
	(void)w;
	const Dev *d = wifi_dev();
	if (d)
		wifi_leave(d);
}

static void join_clicked(Widget *w)
{
	(void)w;
	Dev *d = wifi_dev();
	const Net *t = chosen_net();
	if (!d || !t || act_b->disabled)
		return;
	if (t->active) {
		wifi_leave(d);
		return;
	}
	char key[sizeof key_e->text];
	int typed = wifi_needs_key(t);
	snprintf(key, sizeof key, "%s", key_e->text);
	key_forget();
	wifi_join(t, d, typed ? key : NULL);   /* (it may have closed this: another window asks for the rest) */
	explicit_bzero(key, sizeof key);
	popup_fill(TRAY_NET);
}

static void net_chosen(int i)
{
	snprintf(chosen, sizeof chosen, "%s", items[i].id);
	key_forget();
	net_buttons();
	ui_redraw(pop);
}

static void net_activated(int i)   /* (Enter, a double-click) */
{
	(void)i;
	const Net *t = chosen_net();
	if (t && t->active)
		return;
	if (!key_e->hidden && act_b->disabled) {   /* (its key's still to be typed) */
		pop->focus = key_e;
		ui_redraw(pop);
	} else
		join_clicked(act_b);
}

static void key_typed(Widget *w)
{
	(void)w;
	net_buttons();
	ui_redraw(pop);
}

static void auto_saved(const char *error, const char *path, void *arg)
{
	(void)path, (void)arg;
	if (error)
		done_msg(error, (void *)_("Wireless Networks"));
	net_refresh();
}

static void auto_toggled(Widget *w)
{
	const Net *t = chosen_net();
	const Saved *s = t ? saved_for_ssid(&t->ssid) : NULL;
	NmConn *c = s ? nmc_load_light(s->path) : NULL;   /* (Update keeps the secrets it isn't given) */
	if (!c)
		return;
	nmc_set_bool(c, "connection", "autoconnect", w->value);
	nmc_save(c, auto_saved, NULL);
	nmc_free(c);
}

static void vpn_toggled(Widget *w)
{
	const char *path = vpn_path[(intptr_t)w->data];
	for (int i = 0; i < nsaved; i++)
		if (!strcmp(saved[i].path, path)) {
			saved_toggle(&saved[i]);
			return;
		}
}

static void wifi_toggled(Widget *w) { net_set_wifi(w->value); }
static void air_toggled(Widget *w) { airplane_set(w->value); }

static void more_clicked(Widget *w)
{
	(void)w;
	int bt = which == TRAY_BT;
	traypop_close();
	if (bt)
		bt_window_open();
	else
		net_window_open();
}

/* ---------- Bluetooth ---------- */

static void bt_layout(void);
static BtShown shown[MAX_APS];

static const BtShown *chosen_dev(void)
{
	for (int i = 0; i < nitems; i++)
		if (!strcmp(shown[i].path, chosen))
			return &shown[i];
	return NULL;
}

static void bt_buttons(void)
{
	const BtShown *d = chosen_dev();
	ui_set_text(act_b, d && d->connected ? _("Disconnect") : _("Connect"));
	act_b->disabled = !d || *busy;
}

static void bt_fill(void)
{
	const BtSummary *b = bt_summary();
	int n = bt_paired(shown, MAX_APS);
	snprintf(head_icon, sizeof head_icon, "%s", b->powered ? "bluetooth" : "bluetooth-disabled");
	snprintf(title, sizeof title, "%s", _("Bluetooth"));
	if (!b->powered)
		snprintf(sub, sizeof sub, "%s", airplane_mode() ? _("Airplane mode is on") : _("Bluetooth is off"));
	else if (b->connected)
		snprintf(sub, sizeof sub, P_("%d device connected", "%d devices connected", b->connected), b->connected);
	else
		snprintf(sub, sizeof sub, "%s", _("No device connected"));
	nitems = 0;
	for (int i = 0; b->powered && i < n; i++) {
		const BtShown *d = &shown[i];
		Item *it = item_add(d->path, d->name, *d->icon && icons_lookup(d->icon, 16) ? d->icon : "bluetooth");
		it->bold = d->connected;
		if (!strcmp(busy, d->path))
			snprintf(it->note, sizeof it->note, "%s", _("Connecting..."));
		else if (d->connected && d->battery >= 0)
			snprintf(it->note, sizeof it->note, _("Battery %d%%"), d->battery);
		else if (d->connected)
			snprintf(it->note, sizeof it->note, "%s", _("Connected"));
	}
	items_done();
	power_c->value = b->powered;
	list_l->hidden = act_b->hidden = add_b->hidden = !b->powered;
	bt_buttons();
	bt_layout();
	ui_redraw(pop);
}

void popup_answered(const char *path)
{
	if (!strcmp(busy, path))
		*busy = 0;
}

static void bt_clicked(Widget *w)
{
	(void)w;
	const BtShown *d = chosen_dev();
	if (!d || *busy)
		return;
	if (!d->connected)
		snprintf(busy, sizeof busy, "%s", d->path);
	bt_connect(d->path, !d->connected);
	popup_fill(TRAY_BT);   /* (if it's still there) */
}

static void bt_chosen(int i)
{
	snprintf(chosen, sizeof chosen, "%s", items[i].id);
	bt_buttons();
	ui_redraw(pop);
}

static void bt_activated(int i)
{
	(void)i;
	const BtShown *d = chosen_dev();
	if (d && !d->connected)
		bt_clicked(act_b);
}

static void power_toggled(Widget *w) { bt_set_power(w->value); }

static void add_clicked(Widget *w)
{
	(void)w;
	traypop_close();
	bt_add_open();
}

/* ---------- where it all goes ---------- */

static int button_w(const char *text)
{
	int w = ui_text_w(text, 0) + 24;
	return w > 75 ? w : 75;
}

static int check_w(const Widget *wd)
{
	return wd->hidden ? 0 : ui_text_w(wd->text, 0) + 20;
}

static int max2(int a, int b) { return a > b ? a : b; }

static void place(Widget *wd, int x, int y, int w, int h)
{
	wd->x = x, wd->y = y, wd->w = w, wd->h = h;
}

/* the head, and the list with the line under it when it's shown: how far down that comes */
static int top_layout(int w, int with_list)
{
	int y = EDGE, x = EDGE, iw = w - 2 * EDGE;
	int bw = head_b && !head_b->hidden ? button_w(head_b->text) : 0;
	place(head, x, y, iw - (bw ? bw + 8 : 0), 34);
	if (bw)
		place(head_b, x + iw - bw, y + 5, bw, 23);
	y += 34 + GAP;
	list_l->hidden = rows_widget(list)->hidden = !with_list;
	if (with_list) {
		place(list_l, x, y, iw, 16);
		place(rows_widget(list), x, y + 18, iw, LIST_H);
		y += 18 + LIST_H + 7 + 23 + GAP;
	}
	return y;
}

static void net_layout(void)
{
	const Dev *d = wifi_dev();
	int with = d && wifi_on, join = max2(button_w(_("Connect")), button_w(_("Disconnect")));
	int more = button_w(more_b->text), checks = max2(check_w(wifi_c), check_w(air_c)), kw = ui_text_w(key_l->text, 0) + 6;
	int w = max2(LEAST_W, 2 * EDGE + checks + 12 + more);
	w = max2(w, 2 * EDGE + ui_text_w(auto_c->text, 0) + 20 + 8 + join);
	w = max2(w, 2 * EDGE + kw + 90 + 8 + join);
	w = max2(w, 2 * EDGE + 40 + max2(ui_text_w(title, 1), ui_text_w(sub, 0)) + (head_b->hidden ? 0 : 8 + button_w(head_b->text)));
	for (int i = 0; i < nvpn; i++)
		w = max2(w, 2 * EDGE + check_w(vpn_c[i]) + 8 + ui_text_w(vpn_l[i]->text, 0));
	w = w > MOST_W ? MOST_W : w;
	int x = EDGE, iw = w - 2 * EDGE, y = top_layout(w, with), ly = y - GAP - 23;
	place(act_b, x + iw - join, ly, join, 23);
	place(key_l, x, ly + 4, kw, 16);
	place(key_e, x + kw, ly + 1, iw - kw - join - 8, 21);
	place(auto_c, x, ly + 3, iw - join - 8, 18);
	place(grooves[0], x, y, iw, 2);
	y += 2 + GAP - 2;
	for (int i = 0; i < VPNS; i++) {
		vpn_c[i]->hidden = vpn_l[i]->hidden = i >= nvpn;
		if (i >= nvpn)
			continue;
		int nw = ui_text_w(vpn_l[i]->text, 0) + 2;
		place(vpn_c[i], x, y, iw - nw - 8, 18);
		place(vpn_l[i], x + iw - nw, y + 2, nw, 16);
		y += 18;
	}
	grooves[1]->hidden = !nvpn;
	if (nvpn) {
		place(grooves[1], x, y + GAP - 2, iw, 2);
		y += 2 * GAP - 2;
	}
	int n = !wifi_c->hidden + !air_c->hidden, h = max2(23, n * 18), cy = y + (h - n * 18) / 2;
	place(wifi_c, x, cy, checks, 18);
	place(air_c, x, cy + (wifi_c->hidden ? 0 : 18), checks, 18);
	place(more_b, x + iw - more, y + (h - 23) / 2, more, 23);
	traypop_fit(w, y + h + EDGE);
}

static void bt_layout(void)
{
	int join = max2(button_w(_("Connect")), button_w(_("Disconnect"))), add = button_w(add_b->text), more = button_w(more_b->text);
	int w = max2(LEAST_W, 2 * EDGE + add + 8 + join);
	w = max2(w, 2 * EDGE + check_w(power_c) + 12 + more);
	w = w > MOST_W ? MOST_W : w;
	int x = EDGE, iw = w - 2 * EDGE, y = top_layout(w, bt_summary()->powered), ly = y - GAP - 23;
	place(add_b, x, ly, add, 23);
	place(act_b, x + iw - join, ly, join, 23);
	place(grooves[0], x, y, iw, 2);
	y += 2 + GAP - 2;
	place(power_c, x, y + 3, check_w(power_c), 18);
	place(more_b, x + iw - more, y, more, 23);
	traypop_fit(w, y + 23 + EDGE);
}

/* ---------- there, or not ---------- */

static void gone(void)
{
	if (which == TRAY_NET)
		key_forget();
	pop = NULL;
}

void popup_fill(int w)
{
	if (!popup_shows(w))
		return;
	if (w == TRAY_NET ? !have_nm && !have_iwd : !bt_summary()->available)
		traypop_close();   /* (its daemon's gone, and its icon with it) */
	else if (w == TRAY_NET)
		net_fill();
	else
		bt_fill();
}

static Widget *custom(void (*draw)(Widget *, Surface *))
{
	Widget *wd = ui_add(pop, UI_CUSTOM, 0, 0, 0, 0, "");
	wd->draw = draw;
	return wd;
}

static Widget *add(UiType type, const char *text, UiCallback done)
{
	Widget *wd = ui_add(pop, type, 0, 0, 0, 0, text);
	wd->on_change = done;
	return wd;
}

void popup_open(int w, const TrayIcon *from)
{
	static const RowsKind nets = {.count = row_count, .height = row_height, .draw = row_draw, .changed = net_chosen, .activate = net_activated, .name = row_name},
	                      devices = {.count = row_count, .height = row_height, .draw = row_draw, .changed = bt_chosen, .activate = bt_activated, .name = row_name};
	int net = w == TRAY_NET;
	pop = traypop_open(net ? _("Network") : _("Bluetooth"), net ? "network-wireless" : "bluetooth", from, gone);
	if (!pop)
		return;
	which = w, nitems = 0;
	*chosen = 0;
	head = custom(draw_head);
	head_b = net ? add(UI_BUTTON, _("Disconnect"), leave_clicked) : NULL;
	list_l = add(UI_LABEL, net ? _("Wireless networks:") : _("Your devices:"), NULL);
	list = rows_add(pop, 0, 0, 0, 0, net ? &nets : &devices);
	rows_set_empty(list, net ? _("Looking for networks...") : _("No paired devices."));
	if (net) {
		key_l = add(UI_LABEL, _("Network key:"), NULL);
		key_e = add(UI_EDIT, "", key_typed);
		key_e->password = 1;
		key_e->on_activate = join_clicked;
		auto_c = add(UI_CHECK, _("Connect automatically"), auto_toggled);
	} else
		add_b = add(UI_BUTTON, _("Add a Device..."), add_clicked);
	act_b = add(UI_BUTTON, _("Connect"), net ? join_clicked : bt_clicked);
	grooves[0] = custom(ui_draw_etched);
	if (net) {
		for (int i = 0; i < VPNS; i++) {
			vpn_c[i] = add(UI_CHECK, "", vpn_toggled);
			vpn_c[i]->data = (void *)(intptr_t)i;
			vpn_l[i] = add(UI_LABEL, "", NULL);
		}
		grooves[1] = custom(ui_draw_etched);
		wifi_c = add(UI_CHECK, _("Wi-Fi on"), wifi_toggled);
		air_c = add(UI_CHECK, _("Airplane Mode"), air_toggled);
	} else
		power_c = add(UI_CHECK, _("Bluetooth on"), power_toggled);
	more_b = add(UI_BUTTON, net ? _("Network Connections...") : _("Settings..."), more_clicked);
	pop->focus = rows_widget(list);
	if (net) {
		net_read_now();   /* (every network, and the VPNs: the tray had read only what's in use) */
		wifi_scan();
	} else
		bt_fill();
	if (pop)
		traypop_show();
}
