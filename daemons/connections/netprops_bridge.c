/* A connection's Properties: bridges and bonds (the interface, the adapters in it, their settings) and VLANs. */
#define _GNU_SOURCE
#include "netprops_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

void np_general_master(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("Interface name:")};
	int lw = np_widest(l, 2), y = py;
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 28;
	np_label(px, y, lw, l[1]);
	P->ifname = np_edit(px + lw, y, 120, nmc_str(c, "connection", "interface-name", ""));
	y += 34;
	np_label(px, y, pw, P->kind == K_BRIDGE ? _("Adapters joined by the bridge:") : _("Adapters in the bond:"));
	y += 20;
	np_read_ifaces("wired");
	net_read_saved();
	int rows = P->nifaces < 6 ? P->nifaces : 6;   /* (a tick for each wired adapter) */
	for (int i = 0; i < rows; i++)
		P->port[i] = np_check(px + 16, y + i * 20, pw - 16, P->ifaces[i], port_of(P->ifaces[i]) != NULL);
	if (!P->nifaces)
		np_label(px + 16, y, pw - 16, _("(no wired adapters)"));
	y += (rows ? rows : 1) * 20 + 8;
	np_label(px, y, pw, _("An adapter in it stops using its own connection while this one is on."))->h = 32;
	y += 38;
	np_general_common(px, &y, pw);
}

const char *np_ifname_check(const char *t)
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
	int np_on = P->br_stp->value;
	Widget *w[] = {P->br_prio, P->br_fwd, P->br_hello, P->br_age, P->l_br[0], P->l_br[1], P->l_br[2], P->l_br[3]};
	for (size_t i = 0; i < sizeof w / sizeof *w; i++)
		w[i]->disabled = !np_on;
	ui_redraw(P->sh->win);
}

static void stp_clicked(Widget *w)
{
	np_touched(w);
	bridge_state();
}

static Widget *number(int x, int y, long v)
{
	char t[24];
	snprintf(t, sizeof t, "%ld", v);
	return np_edit(x, y, 70, t);
}

void np_bridge_page(int px, int py, int pw)
{
	NmConn *c = P->c;
	int y = py;
	P->br_stp = np_check(px, y, pw, _("Spanning tree (STP): keeps network loops from forming"),
	                     (int)nmc_int(c, "bridge", "stp", 1));
	P->br_stp->h = 32;
	P->br_stp->on_change = stp_clicked;
	y += 40;
	const char *l[] = {_("Priority:"), _("Forward delay (seconds):"), _("Hello time (seconds):"), _("Maximum age (seconds):"),
	                   _("Address aging time (seconds):")};
	int lw = np_widest(l, 5);
	long v[4] = {(long)nmc_int(c, "bridge", "priority", 32768), (long)nmc_int(c, "bridge", "forward-delay", 15),
	             (long)nmc_int(c, "bridge", "hello-time", 2), (long)nmc_int(c, "bridge", "max-age", 20)};
	Widget **e[4] = {&P->br_prio, &P->br_fwd, &P->br_hello, &P->br_age};
	for (int i = 0; i < 4; i++) {
		P->l_br[i] = np_label(px + 16, y, lw, l[i]);
		*e[i] = number(px + 16 + lw, y, v[i]);
		y += 28;
	}
	y += 8;
	np_label(px, y, lw + 16, l[4]);
	P->br_ageing = number(px + 16 + lw, y, (long)nmc_int(c, "bridge", "ageing-time", 300));
	y += 34;
	P->br_snoop = np_check(px, y, pw, _("IGMP snooping: send multicast only where it's asked for"),
	                       (int)nmc_int(c, "bridge", "multicast-snooping", 1));
	y += 30;
	np_label(px, y, pw, _("The lowest priority becomes the root bridge. Leave the timers as they are unless the network's "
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

const char *np_bridge_write(void)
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
	int np_on[3] = {m == 1 || m == 5 || m == 6, m == 4, m == 2 || m == 4};
	Widget *row[3][2] = {{P->l_bd_primary, P->bd_primary}, {P->l_bd_lacp, P->bd_lacp}, {P->l_bd_hash, P->bd_hash}};
	for (int i = 0; i < 3; i++) {
		np_show(row[i][0], np_on[i]), np_show(row[i][1], np_on[i]);
		if (np_on[i]) {
			row[i][0]->y = y + 3, row[i][1]->y = y;
			y += 30;
		}
	}
	ui_redraw(P->sh->win);
}

static void bond_mode_changed(Widget *w)
{
	np_touched(w);
	bond_state();
}

void np_bond_page(int px, int py, int pw)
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
	int lw = np_widest(l, 5), y = py;
	np_label(px, y, pw, l[0]);
	y += 20;
	P->bd_mode = np_combo(px, y, pw, modes, 7, mv);
	P->bd_mode->on_change = bond_mode_changed;
	y += 34;
	np_label(px, y, lw, l[1]);
	P->bd_mii = np_edit(px + lw, y, 70, bond_opt("miimon", "100"));
	y += 34;
	P->bd_y = y;
	np_read_ifaces("wired");
	const char *prim[17];
	int np = 0, pv = 0;
	prim[np++] = _("(none)");
	for (int i = 0; i < P->nifaces; i++) {
		if (!strcmp(bond_opt("primary", ""), P->ifaces[i]))
			pv = np;
		prim[np++] = P->ifaces[i];
	}
	P->l_bd_primary = np_label(px, y, lw, l[2]);
	P->bd_primary = np_combo(px + lw, y, pw - lw, prim, np, pv);
	y += 30;
	const char *rates[] = {_("Slow (every 30 seconds)"), _("Fast (every second)")};
	const char *lr = bond_opt("lacp_rate", "slow");
	P->l_bd_lacp = np_label(px, y, lw, l[3]);
	P->bd_lacp = np_combo(px + lw, y, pw - lw, rates, 2, !strcmp(lr, "fast") || !strcmp(lr, "1"));
	y += 30;
	const char *hv = bond_opt("xmit_hash_policy", "layer2");
	int hi = 0;
	for (int i = 0; i < 5; i++)
		if (!strcmp(hv, bond_hashes[i]))
			hi = i;
	const char *hashes[] = {_("Layer 2 (MAC addresses)"), _("Layer 2+3 (MAC and IP addresses)"),
	                        _("Layer 3+4 (IP addresses and ports)"), _("Encapsulated 2+3"), _("Encapsulated 3+4")};
	P->l_bd_hash = np_label(px, y, lw, l[4]);
	P->bd_hash = np_combo(px + lw, y, pw - lw, hashes, 5, hi);
	y += 40;
	np_label(px, y, pw, _("Active backup works with any switch. The balancing modes need every adapter on the same switch; "
	                      "802.3ad needs it set up for LACP too."))->h = 48;
	bond_state();
}

const char *np_bond_write(void)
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
	np_touched(w);
	/* (the interface named after the adapter and the ID, as `ip link` names them, until it's typed over) */
	char want[40];
	snprintf(want, sizeof want, "%.15s.%.10s", np_iface_chosen(0), P->vl_id->text);
	if (strlen(want) <= 15 && (!*P->ifname->text || strchr(P->ifname->text, '.'))) {
		ui_set_text(P->ifname, want);
		ui_damage(P->ifname);
	}
}

void np_general_vlan(int px, int py, int pw)
{
	NmConn *c = P->c;
	const char *l[] = {_("Connection name:"), _("On the adapter:"), _("VLAN ID:"), _("Interface name:")};
	int lw = np_widest(l, 4), y = py;
	np_label(px, y, lw, l[0]);
	P->name = np_edit(px + lw, y, pw - lw, nmc_str(c, "connection", "id", ""));
	y += 34;
	np_label(px, y, lw, l[1]);
	np_read_ifaces("wired");
	np_iface_combo(px + lw, y, pw - lw, nmc_str(c, "vlan", "parent", ""), 0);
	P->iface->on_change = vlan_name_auto;
	y += 30;
	np_label(px, y, lw, l[2]);
	long id = (long)nmc_int(c, "vlan", "id", 0);
	char t[24] = "";
	if (id > 0)
		snprintf(t, sizeof t, "%ld", id);
	P->vl_id = np_edit(px + lw, y, 70, t);
	P->vl_id->on_change = vlan_name_auto;
	np_label(px + lw + 78, y, pw - lw - 78, _("(1 to 4094)"));
	y += 30;
	np_label(px, y, lw, l[3]);
	P->ifname = np_edit(px + lw, y, 120, nmc_str(c, "connection", "interface-name", ""));
	y += 36;
	np_general_common(px, &y, pw);
	np_label(px, y + 6, pw, _("The switch the adapter is plugged into must carry this VLAN to it (a tagged or trunk port)."))->h = 32;
}

const char *np_vlan_write(void)
{
	NmConn *c = P->c;
	long id;
	const char *err = num_in(P->vl_id, 1, 4094, &id, _("The VLAN ID"));
	if (err)
		return err;
	const char *parent = np_iface_chosen(0);
	if (!*parent)
		return _("Choose the adapter the VLAN is on.");
	nmc_set_str(c, "vlan", "parent", parent);
	nmc_set_u32(c, "vlan", "id", (uint32_t)id);
	return NULL;
}
