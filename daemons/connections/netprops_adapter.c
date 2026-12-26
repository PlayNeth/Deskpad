/* A connection's Properties: the Advanced page, the adapter's own settings as a driver's Advanced page shows them. */
#define _GNU_SOURCE
#include "netprops_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
static int adv_known(int id, const char **out)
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

/* those, and the one it has when it's none of them, as it is */
static int adv_choices(const Adv *a, const char **out)
{
	int n = adv_known(a->id, out);
	if (*a->odd)
		out[n++] = a->odd;
	return n;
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
	a->choice = 0, a->text[0] = a->odd[0] = 0;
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
		if (sp && !a->choice)
			snprintf(a->odd, sizeof a->odd, "%d Mbps%s%s", sp, *dup ? ", " : "", dup), a->choice = 9;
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
		if (*b && !a->choice)   /* ("6GHz") */
			snprintf(a->odd, sizeof a->odd, "%s", b), a->choice = 3;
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

const char *np_adv_write(const Adv *a)
{
	NmConn *c = P->c;
	const char *S = P->section;
	unsigned char mac[6];
	if (!a->changed)   /* (as it came: there may be more in it than the page shows) */
		return NULL;
	switch (a->id) {
	case A_SPEED:
		if (a->choice == 9) {   /* (its own again) */
			int sp = atoi(a->odd);
			const char *dup = strchr(a->odd, ',');
			nmc_set_bool(c, S, "auto-negotiate", 0);
			nmc_set_u32(c, S, "speed", (uint32_t)sp);
			if (dup)
				nmc_set_str(c, S, "duplex", dup + 2);
			else
				nmc_unset(c, S, "duplex");
		} else if (a->choice == 0) {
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
			nmc_set_str(c, S, "band", a->choice == 1 ? "bg" : a->choice == 2 ? "a" : a->odd);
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
	int n = adv_choices(a, ch);
	np_show(P->adv_combo, n > 0);
	ui_set_items(P->adv_combo, ch, n);
	P->adv_combo->value = a->choice;
	int text = !n || (a->id == A_CLONE && a->choice == 5);
	np_show(P->adv_edit, text);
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
		snprintf(a->text, sizeof a->text, "%s", w->text);
	a->changed = 1;
	if (a->id == A_BAND)   /* (a channel is the band's: looked at again with it) */
		for (int k = 0; k < P->nadv; k++)
			P->adv[k].changed |= P->adv[k].id == A_CHANNEL;
	np_touched(w);
	if (w == P->adv_combo && a->id == A_CLONE)
		adv_show();
}

void np_advanced_page(int px, int py, int pw, int ph)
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
	np_label(px, py, pw, _("The following properties are available for this connection. Click the property you want "
	                       "to change on the left, and then choose its value on the right."))->h = 44;
	int y = py + 50, lw = pw * 55 / 100;
	np_label(px, y, lw, _("Property:"));
	np_label(px + lw + 10, y, pw - lw - 10, _("Value:"));
	P->adv_list = np_on(ui_add(uw, UI_LIST, px, y + 20, lw, ph - (y + 20 - py), ""));
	ui_set_items(P->adv_list, rows, P->nadv);
	P->adv_list->view = UI_VIEW_DETAILS;
	P->adv_list->full_row = 1;
	P->adv_list->sort_col = -1;
	const char *cols[] = {_("Property")};
	ui_list_columns(P->adv_list, cols, (const int[]){lw - 22}, (const int[]){0}, 1);
	P->adv_list->value = 0;
	P->adv_list->on_change = adv_picked;
	int vx = px + lw + 10, vw = pw - lw - 10;
	P->adv_combo = np_combo(vx, y + 20, vw, NULL, 0, 0);
	P->adv_combo->on_change = adv_value;
	P->adv_edit = np_edit(vx, y + 48, vw, "");
	P->adv_edit->on_change = adv_value;
	P->adv_note = np_label(vx, y + 76, vw, "");
	P->adv_note->h = 60;
	adv_show();
}
