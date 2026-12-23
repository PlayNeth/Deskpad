/* Power Options Properties, as Windows 2000 laid them out (ported from XControl's Power page):
 *   Power Schemes: the power profile (power-profiles-daemon), and after how long idle the monitor turns
 *                  off, the computer stands by, or it hibernates (Deskpad does these: deskpad.conf [power]).
 *   Alarms:        when the battery warnings come up, for the computer's battery and for wireless devices
 *                  (deskpad-notify shows them).
 *   Advanced:      what keeps the computer awake, and what the power and sleep buttons and the lid do
 *                  (logind's settings, written by deskpad-power-helper through pkexec).
 *   Hibernate:     whether this computer can, and the room it needs.
 *   Power Meter:   the batteries (laptops: only shown when there's one). */
#define _GNU_SOURCE
#include "cpl.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef DESKPAD_LIBDIR
#define DESKPAD_LIBDIR "/usr/lib/deskpad"
#endif
#define HELPER DESKPAD_LIBDIR "/deskpad-power-helper"

static UiSheet *sheet;
/* the pages, in Windows' order (the Power Meter only with a battery): their tabs */
enum { P_SCHEMES, P_ALARMS, P_METER, P_ADVANCED, P_HIBERNATE, NPAGES };
static int tab_of[NPAGES];
static Widget *low_on, *low_t, *low_l, *crit_on, *crit_t, *crit_l, *dev_on, *charged_on;
static Widget *scheme, *monitor_c, *standby_c, *hibernate_c, *no_sound, *no_full, *tray_icon, *resume_pw, *lid_c, *power_c, *sleep_c, *meter;
static char profiles[8][32];
static int nprofiles = -1, have_lid, can_suspend, can_hibernate, has_battery;
static char active_profile[32];

/* ---------- idle times: Windows' list ---------- */

static const int minutes[] = {1, 2, 3, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 240, 300, 0};
static const char *const minute_names[] = {N_("After 1 min"), N_("After 2 mins"), N_("After 3 mins"), N_("After 5 mins"),
                                           N_("After 10 mins"), N_("After 15 mins"), N_("After 20 mins"), N_("After 25 mins"),
                                           N_("After 30 mins"), N_("After 45 mins"), N_("After 1 hour"), N_("After 2 hours"),
                                           N_("After 3 hours"), N_("After 4 hours"), N_("After 5 hours"), N_("Never")};
#define NTIMES ((int)(sizeof minutes / sizeof *minutes))

static int time_index(int m)   /* (a value not in the list: the nearest one above it) */
{
	if (m <= 0)
		return NTIMES - 1;
	for (int i = 0; i < NTIMES - 1; i++)
		if (minutes[i] >= m)
			return i;
	return NTIMES - 2;
}

/* ---------- the buttons: logind's actions ---------- */

typedef struct { const char *action, *name; } Action;
static Action power_actions[8], sleep_actions[8], lid_actions[8];
static int npower, nsleep, nlid;
static char was_power[32], was_sleep[32], was_lid[32];
static int was_ask;
static int no_logind;   /* (seatd's systems: nobody but Deskpad hears the buttons) */

static void actions_for(Action *a, int *n, int ask)
{
	*n = 0;
	a[(*n)++] = (Action){"ignore", _("Do nothing")};
	if (ask)
		a[(*n)++] = (Action){"ask", _("Ask me what to do")};
	if (no_logind)
		return;
	if (can_suspend)
		a[(*n)++] = (Action){"suspend", _("Stand by")};
	if (can_hibernate)
		a[(*n)++] = (Action){"hibernate", _("Hibernate")};
	a[(*n)++] = (Action){"poweroff", _("Shut down")};
	a[(*n)++] = (Action){"lock", _("Lock the session")};
}

/* (logind's setting, if it's none of ours (hybrid-sleep, say), is kept as a choice of its own: so
 * applying something else doesn't quietly change it) */
static void fill_combo(Widget *c, Action *a, int *np, const char *current)
{
	int n = *np, found = 0;
	for (int i = 0; i < n; i++)
		found |= !strcmp(a[i].action, current);
	if (!found && n < 8) {
		static char labels[3][64], own[3][32];   /* (three boxes, filled together) */
		static int next;
		char *l = labels[next], *o = own[next];
		next = (next + 1) % 3;
		snprintf(l, sizeof labels[0], _("As it is now (%s)"), current);
		snprintf(o, sizeof own[0], "%s", current);   /* (its own copy: current's buffer changes with what's applied) */
		a[n++] = (Action){o, l};
		*np = n;
	}
	const char *names[8] = {0};
	for (int i = 0; i < n && i < 8; i++)
		names[i] = a[i].name;
	ui_set_items(c, names, n);
	c->value = 0;
	for (int i = 0; i < n; i++)
		if (!strcmp(a[i].action, current))
			c->value = i;
}

/* the helper, run in the background (pkexec asks for the password: the window stays alive meanwhile) */
static int helper_running;

static void helper_done(int code, const char *out, void *arg)
{
	(void)arg;
	helper_running = 0;
	if (code == 126 || code == 127) {   /* (pkexec: the password dialog dismissed; or no pkexec) */
		was_power[0] = was_sleep[0] = was_lid[0] = 0;
		return;
	}
	if (code != 0) {
		was_power[0] = was_sleep[0] = was_lid[0] = 0;   /* (not changed after all: the next Apply tries again) */
		char msg[700];
		snprintf(msg, sizeof msg, _("The power button settings couldn't be changed.\n\n%s"), out);
		ui_message(_("Power Options"), msg);
	}
}

static void run_helper(const char *power, const char *sleep_, const char *lid)
{
	if (helper_running || access(HELPER, X_OK) != 0) {
		if (!helper_running)
			ui_message(_("Power Options"), _("The power button settings need deskpad-power-helper, which isn't installed."));
		return;
	}
	/* only what differs from logind's own defaults is written */
	char a[3][64];
	char *argv[8] = {"pkexec", HELPER, "logind", NULL};
	int n = 3;
	if (strcmp(power, "poweroff"))
		snprintf(a[0], sizeof a[0], "HandlePowerKey=%s", power), argv[n++] = a[0];
	if (strcmp(sleep_, "suspend"))
		snprintf(a[1], sizeof a[1], "HandleSuspendKey=%s", sleep_), argv[n++] = a[1];
	if (strcmp(lid, "suspend"))
		snprintf(a[2], sizeof a[2], "HandleLidSwitch=%s", lid), argv[n++] = a[2];
	argv[n] = NULL;
	if (sys_run_bg(argv, helper_done, NULL) == 0)
		helper_running = 1;
}

/* ---------- the meter ---------- */

typedef struct { char name[64], status[32]; int capacity; } Battery;

static int batteries(Battery *b, int max, int *on_ac)
{
	glob_t g;
	int n = 0;
	*on_ac = -1;
	if (glob("/sys/class/power_supply/*", 0, NULL, &g) != 0)
		return 0;
	for (size_t i = 0; i < g.gl_pathc; i++) {
		char p[600], type[32] = "", v[64];
		FILE *f;
		snprintf(p, sizeof p, "%s/type", g.gl_pathv[i]);
		if ((f = fopen(p, "r"))) {
			if (!fgets(type, sizeof type, f))
				type[0] = 0;
			fclose(f);
		}
		type[strcspn(type, "\n")] = 0;
		snprintf(p, sizeof p, "%s/scope", g.gl_pathv[i]);   /* (a mouse's or a controller's: not the computer's) */
		if ((f = fopen(p, "r"))) {
			int device = fgets(v, sizeof v, f) && !strncmp(v, "Device", 6);
			fclose(f);
			if (device)
				continue;
		}
		if (!strcmp(type, "Mains")) {
			snprintf(p, sizeof p, "%s/online", g.gl_pathv[i]);
			if ((f = fopen(p, "r"))) {
				if (fgets(v, sizeof v, f))
					*on_ac = atoi(v) || *on_ac == 1;
				fclose(f);
			}
		} else if (!strcmp(type, "Battery") && n < max) {
			Battery *x = &b[n];
			const char *base = strrchr(g.gl_pathv[i], '/');
			snprintf(x->name, sizeof x->name, "%s", base ? base + 1 : g.gl_pathv[i]);
			x->capacity = -1;
			snprintf(x->status, sizeof x->status, "Unknown");
			snprintf(p, sizeof p, "%s/capacity", g.gl_pathv[i]);
			if ((f = fopen(p, "r"))) {
				if (fgets(v, sizeof v, f))
					x->capacity = atoi(v);
				fclose(f);
			}
			snprintf(p, sizeof p, "%s/status", g.gl_pathv[i]);
			if ((f = fopen(p, "r"))) {
				if (fgets(v, sizeof v, f)) {
					v[strcspn(v, "\n")] = 0;
					snprintf(x->status, sizeof x->status, "%.31s", v);
				}
				fclose(f);
			}
			n++;
		}
	}
	globfree(&g);
	return n;
}

/* the kernel's word for what a battery is doing, said in the user's language: alone ("Discharging"), or
 * mid-sentence ("discharging"); one the kernel adds later is shown as it is */
static const char *battery_status(const char *st, int mid)
{
	static const struct { const char *kernel, *alone, *within; } words[] = {
	    {"Charging", N_("Charging"), N_("charging")},
	    {"Discharging", N_("Discharging"), N_("discharging")},
	    {"Full", N_("Full"), N_("full")},
	    {"Not charging", N_("Not charging"), N_("not charging")},
	    {"Unknown", N_("Unknown"), N_("status unknown")},
	};
	for (size_t i = 0; i < sizeof words / sizeof *words; i++)
		if (!strcmp(st, words[i].kernel))
			return _(mid ? words[i].within : words[i].alone);
	return st;
}

static void draw_meter(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	Battery b[4];
	int ac, n = batteries(b, 4, &ac);
	BFont *f = ui_font(0), *bold = ui_font(1);
	int y = wd->y;
	char t[160];
	snprintf(t, sizeof t, _("Power source: %s"), ac == 1 ? _("AC power") : ac == 0 ? _("Batteries") : _("Unknown"));
	font_draw(bold, s, wd->x, y + font_ascent(bold), C_TEXT, t, -1);
	y += 28;
	for (int i = 0; i < n; i++) {
		/* a battery: its outline, filled as far as it's charged (green; red below a fifth) */
		int bx = wd->x + 4, bw = 26, bh = 40;
		fill(s->pm, bx + 8, y, 10, 4, C_DKSHADOW);
		fill(s->pm, bx, y + 4, bw, bh, C_WINDOW);
		bevel(s->pm, bx, y + 4, bw, bh, BEVEL_THIN_IN);
		int c = b[i].capacity < 0 ? 0 : b[i].capacity > 100 ? 100 : b[i].capacity, fh = (bh - 4) * c / 100;
		fill(s->pm, bx + 2, y + 4 + bh - 2 - fh, bw - 4, fh, c < 20 ? (RGB){200, 30, 30} : (RGB){0, 160, 60});
		snprintf(t, sizeof t, _("Battery #%d (%.60s)"), i + 1, b[i].name);
		font_draw(bold, s, wd->x + 44, y + 10 + font_ascent(bold), C_TEXT, t, -1);
		if (b[i].capacity >= 0)
			snprintf(t, sizeof t, _("%d%% remaining, %s"), b[i].capacity, battery_status(b[i].status, 1));
		else
			snprintf(t, sizeof t, "%s", battery_status(b[i].status, 0));
		font_draw(f, s, wd->x + 44, y + 28 + font_ascent(f), C_TEXT, t, -1);
		y += 60;
	}
	if (!n)
		font_draw(f, s, wd->x, y + font_ascent(f), C_GRAYTEXT, _("No batteries were found."), -1);
}

/* ---------- kept up to date while it's open ---------- */

static int buttons_touched, scheme_touched;   /* (what the user has changed here isn't overwritten) */

static void fill_combo(Widget *c, Action *a, int *np, const char *current);
static void actions_for(Action *a, int *n, int ask);

/* the power buttons and the scheme, as the system has them now (changed elsewhere: logind's files, the
 * power profiles applet...): told by the power profiles service, and by logind's files changing */
static void refresh_buttons(void)
{
	if (!sheet || buttons_touched || helper_running)
		return;
	char p[32], sl[32], ld[32];
	if (logind_get("HandlePowerKey", p, sizeof p) != 0 || logind_get("HandleSuspendKey", sl, sizeof sl) != 0 ||
	    logind_get("HandleLidSwitch", ld, sizeof ld) != 0 ||
	    (!strcmp(p, was_power) && !strcmp(sl, was_sleep) && !strcmp(ld, was_lid)))
		return;
	snprintf(was_power, sizeof was_power, "%s", p);
	snprintf(was_sleep, sizeof was_sleep, "%s", sl);
	snprintf(was_lid, sizeof was_lid, "%s", ld);
	if (strcmp(was_power, "ignore"))
		was_ask = 0;
	actions_for(power_actions, &npower, deskpad_running());
	fill_combo(power_c, power_actions, &npower, was_ask ? "ask" : was_power);
	actions_for(sleep_actions, &nsleep, 0);
	fill_combo(sleep_c, sleep_actions, &nsleep, was_sleep);
	if (lid_c) {
		actions_for(lid_actions, &nlid, 0);
		fill_combo(lid_c, lid_actions, &nlid, was_lid);
		ui_damage(lid_c);
	}
	ui_damage(power_c), ui_damage(sleep_c);
}

static sd_bus_slot *ppd_slot;

static void refresh_scheme(void *arg)
{
	(void)arg;
	if (!sheet || scheme_touched || nprofiles <= 0)
		return;
	char now[32], names[8][32];
	if (ppd_get(now, sizeof now, names, 8) <= 0 || !strcmp(now, active_profile))
		return;
	snprintf(active_profile, sizeof active_profile, "%s", now);
	for (int i = 0; i < nprofiles; i++)
		if (!strcmp(profiles[i], now))
			scheme->value = i;
	ui_damage(scheme);
}

static void meter_tick(void *arg)   /* (the batteries: read from /sys, nothing tells when they change) */
{
	(void)arg;
	if (!meter)
		return;
	ui_damage(meter);
	ui_timer(5000, meter_tick, NULL);
}

/* ---------- Apply ---------- */

static void changed(Widget *wd)
{
	(void)wd;
	ui_sheet_changed(sheet);
}

static void buttons_changed(Widget *wd)
{
	buttons_touched = 1;
	changed(wd);
}

static void scheme_changed(Widget *wd)
{
	scheme_touched = 1;
	changed(wd);
}

static const char *action_of(Widget *c, const Action *a, int n)
{
	return c && c->value >= 0 && c->value < n ? a[c->value].action : "ignore";
}

static void apply(UiWindow *uw)
{
	(void)uw;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set_int(c, "power", "monitor_minutes", minutes[monitor_c->value]);
	config_set_int(c, "power", "standby_minutes", standby_c->disabled ? 0 : minutes[standby_c->value]);
	config_set_int(c, "power", "hibernate_minutes", hibernate_c->disabled ? 0 : minutes[hibernate_c->value]);
	config_set_bool(c, "power", "battery_icon", tray_icon->value);
	config_set_bool(c, "screensaver", "lock_on_sleep", resume_pw->value);
	config_set_bool(c, "power", "not_while_sound", no_sound->value);
	config_set_bool(c, "power", "not_while_fullscreen", no_full->value);
	config_set_bool(c, "power", "low_alarm", low_on->value);
	config_set_int(c, "power", "low_percent", low_t->value);
	config_set_bool(c, "power", "critical_alarm", crit_on->value);
	config_set_int(c, "power", "critical_percent", crit_t->value);
	config_set_bool(c, "power", "device_alarms", dev_on->value);
	config_set_bool(c, "power", "charged_notice", charged_on->value);
	const char *pw = action_of(power_c, power_actions, npower);
	int ask = !strcmp(pw, "ask");
	config_set_bool(c, "power", "power_button_ask", ask);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Power Options"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	ui_deskpad_command("reload");
	Display *d = ui_display();   /* (deskpad-notify: to look again at whether to show the battery's icon) */
	Atom me = XInternAtom(d, "_DESKPAD_NOTIFY", False);
	Window notify = XGetSelectionOwner(d, me);
	if (notify) {
		XClientMessageEvent m = {.type = ClientMessage, .window = notify, .message_type = me, .format = 32};
		XSendEvent(d, notify, False, NoEventMask, (XEvent *)&m);
		XFlush(d);
	}
	if (nprofiles > 0 && scheme->value >= 0 && strcmp(profiles[scheme->value], active_profile)) {
		if (ppd_set(profiles[scheme->value]) == 0)
			snprintf(active_profile, sizeof active_profile, "%s", profiles[scheme->value]);
		else
			ui_message(_("Power Options"), _("The power scheme couldn't be changed."));
	}
	was_ask = ask;
	buttons_touched = scheme_touched = 0;   /* (applied: what the system says is what's shown again) */
	if (no_logind)
		return;
	/* the buttons: logind's, through the helper (only when they changed: it asks for the password) */
	const char *logind_power = ask ? "ignore" : pw;   /* (asking: logind leaves the button to Deskpad) */
	const char *sl = action_of(sleep_c, sleep_actions, nsleep), *ld = have_lid ? action_of(lid_c, lid_actions, nlid) : was_lid;
	if (strcmp(logind_power, was_power) || strcmp(sl, was_sleep) || strcmp(ld, was_lid)) {
		run_helper(logind_power, sl, ld);
		snprintf(was_power, sizeof was_power, "%s", logind_power);
		snprintf(was_sleep, sizeof was_sleep, "%s", sl);
		snprintf(was_lid, sizeof was_lid, "%s", ld);
	}
}

static void forget(UiWindow *uw)
{
	(void)uw;
	sheet = NULL;
	meter = lid_c = NULL;
	ui_timer_cancel(meter_tick, NULL);
	logind_watch(NULL);
	ppd_slot = sd_bus_slot_unref(ppd_slot);
}

static void draw_glyph(Widget *wd, Surface *s)
{
	icons_show(s, "preferences-system-power", wd->x, wd->y, 32);
}

static const char *profile_name(const char *p)
{
	return !strcmp(p, "power-saver") ? _("Power saver") : !strcmp(p, "balanced") ? _("Balanced") :
	       !strcmp(p, "performance") ? _("High performance") : p;
}

static long meminfo_mb(const char *key)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[256];
	long kb = -1;
	size_t kl = strlen(key);
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, key, kl) && line[kl] == ':')
			kb = atol(line + kl + 1);
	if (f)
		fclose(f);
	return kb < 0 ? -1 : kb / 1024;
}

static Widget *page_add(UiWindow *uw, int page, Widget *w)
{
	ui_on_page(w, sheet->tabs, tab_of[page]);
	(void)uw;
	return w;
}

/* ---------- Alarms ---------- */

static void alarm_moved(Widget *wd)
{
	char t[16];
	snprintf(t, sizeof t, "%d%%", wd->value);
	ui_set_text(wd->data, t);
	ui_sheet_changed(sheet);
}

static void alarm_toggled(Widget *wd)
{
	Widget *t = wd->data;
	t->disabled = !wd->value;
	ui_damage(t);
	ui_sheet_changed(sheet);
}

/* (its height: its check box takes two lines where the words need them) */
static int alarm_group(UiWindow *uw, int px, int py, int pw, const char *title, const char *check, int on, int pct,
                       Widget **on_w, Widget **track, Widget **label)
{
	int more = ui_check_h(check, pw - 24) - 18;
	page_add(uw, P_ALARMS, ui_add(uw, UI_GROUP, px, py, pw, 86 + more, title));
	*on_w = page_add(uw, P_ALARMS, ui_add(uw, UI_CHECK, px + 12, py + 20, pw - 24, 18 + more, check));
	*track = page_add(uw, P_ALARMS, ui_add(uw, UI_TRACKBAR, px + 12, py + 46 + more, pw - 80, 28, ""));
	char t[16];
	snprintf(t, sizeof t, "%d%%", pct < 0 ? 0 : pct > 100 ? 100 : pct);
	*label = page_add(uw, P_ALARMS, ui_add(uw, UI_LABEL, px + pw - 60, py + 52 + more, 48, 16, t));
	(*track)->min = 0, (*track)->max = 100, (*track)->step = 5;
	(*track)->value = pct < 0 ? 0 : pct > 100 ? 100 : pct;
	(*track)->data = *label;
	(*track)->on_change = alarm_moved;
	(*track)->disabled = !on;
	(*on_w)->value = on;
	(*on_w)->data = *track;
	(*on_w)->on_change = alarm_toggled;
	return 86 + more;
}

/* what this computer can do and has: asked again each time the window opens */
static void look_at_computer(void)
{
	can_suspend = power_can("Suspend");
	can_hibernate = power_can("Hibernate");
	have_lid = access("/proc/acpi/button/lid", F_OK) == 0;
	{
		glob_t g;
		have_lid |= glob("/proc/acpi/button/lid/*", 0, NULL, &g) == 0;
		if (have_lid)
			globfree(&g);
	}
	Battery b[1];
	int ac;
	has_battery = batteries(b, 1, &ac) > 0;
	nprofiles = ppd_get(active_profile, sizeof active_profile, profiles, 8);
}

/* the tabs' names, and in tab_of which page has which (how many there are) */
static int name_tabs(const char **tabs)
{
	const char *const page_names[NPAGES] = {_("Power Schemes"), _("Alarms"), _("Power Meter"), _("Advanced"), _("Hibernate")};
	int ntabs = 0;
	for (int i = 0; i < NPAGES; i++) {
		tab_of[i] = i == P_METER && !has_battery ? -1 : ntabs;
		if (tab_of[i] >= 0)
			tabs[ntabs++] = page_names[i];
	}
	return ntabs;
}

/* ---------- the pages ---------- */

/* Power Schemes */
static void schemes_page(UiWindow *uw, const Config *c, int px, int py, int pw)
{
	Widget *g = page_add(uw, P_SCHEMES, ui_add(uw, UI_CUSTOM, px, py, 32, 32, ""));
	g->draw = draw_glyph;
	page_add(uw, P_SCHEMES, ui_add(uw, UI_LABEL, px + 46, py, pw - 46, 44,
	                       _("Select the power scheme that suits how you use this computer, and when the "
	                       "monitor and the computer go to sleep while it's not in use.")));
	page_add(uw, P_SCHEMES, ui_add(uw, UI_GROUP, px, py + 52, pw, 62, _("Power schemes")));
	scheme = page_add(uw, P_SCHEMES, ui_add(uw, UI_COMBO, px + 12, py + 76, pw - 24, 21, ""));
	if (nprofiles > 0) {
		const char *names[8];
		for (int i = 0; i < nprofiles; i++)
			names[i] = profile_name(profiles[i]);
		ui_set_items(scheme, names, nprofiles);
		scheme->value = 0;
		for (int i = 0; i < nprofiles; i++)
			if (!strcmp(profiles[i], active_profile))
				scheme->value = i;
	} else {
		const char *const none[] = {_("(Not available: power-profiles-daemon isn't running)")};
		ui_set_items(scheme, none, 1);
		scheme->value = 0;
		scheme->disabled = 1;
	}
	scheme->on_change = scheme_changed;
	page_add(uw, P_SCHEMES, ui_add(uw, UI_GROUP, px, py + 126, pw, 116, _("Settings")));
	const char *tl[3] = {_("Turn off monitor:"), _("System standby:"), _("System hibernates:")};
	int tw = 130;   /* (the combo boxes after the longest label, in this language) */
	for (int i = 0; i < 3; i++)
		tw = ui_text_w(tl[i], 0) + 4 > tw ? ui_text_w(tl[i], 0) + 4 : tw;
	for (int i = 0; i < 3; i++)
		page_add(uw, P_SCHEMES, ui_add(uw, UI_LABEL, px + 12, py + 152 + i * 28, tw, 16, tl[i]));
	monitor_c = page_add(uw, P_SCHEMES, ui_add(uw, UI_COMBO, px + 20 + tw, py + 148, pw - 32 - tw, 21, ""));
	standby_c = page_add(uw, P_SCHEMES, ui_add(uw, UI_COMBO, px + 20 + tw, py + 176, pw - 32 - tw, 21, ""));
	hibernate_c = page_add(uw, P_SCHEMES, ui_add(uw, UI_COMBO, px + 20 + tw, py + 204, pw - 32 - tw, 21, ""));
	Widget *times[3] = {monitor_c, standby_c, hibernate_c};
	static const char *const keys[3] = {"monitor_minutes", "standby_minutes", "hibernate_minutes"};
	const char *names[NTIMES];
	for (int i = 0; i < NTIMES; i++)
		names[i] = _(minute_names[i]);
	for (int i = 0; i < 3; i++) {
		ui_set_items(times[i], names, NTIMES);
		times[i]->value = time_index(config_int(c, "power", keys[i], i == 0 ? 10 : 0));
		times[i]->on_change = changed;
	}
	standby_c->disabled = !can_suspend;
	hibernate_c->disabled = !can_hibernate;
	if (standby_c->disabled)
		standby_c->value = NTIMES - 1;
	if (hibernate_c->disabled)
		hibernate_c->value = NTIMES - 1;
}

/* Alarms */
static void alarms_page(UiWindow *uw, const Config *c, int px, int py, int pw)
{
	int y = py + 10 + alarm_group(uw, px, py, pw, _("Low battery alarm"), _("Activate low battery alarm when power level reaches:"),
	                          config_bool(c, "power", "low_alarm", 1), config_int(c, "power", "low_percent", 20), &low_on,
	                          &low_t, &low_l);
	y += 10 + alarm_group(uw, px, y, pw, _("Critical battery alarm"),
	                      _("Activate critical battery alarm when power level reaches:"),
	                      config_bool(c, "power", "critical_alarm", 1), config_int(c, "power", "critical_percent", 10),
	                      &crit_on, &crit_t, &crit_l);
	const char *warn = _("Warn me when a controller, mouse, keyboard or headset runs low"),
	           *charged = _("Tell me when a controller has finished charging");
	int wh = ui_check_h(warn, pw - 24), ch = ui_check_h(charged, pw - 24);
	page_add(uw, P_ALARMS, ui_add(uw, UI_GROUP, px, y, pw, 34 + wh + ch, _("Wireless devices")));
	dev_on = page_add(uw, P_ALARMS, ui_add(uw, UI_CHECK, px + 12, y + 20, pw - 24, wh, warn));
	charged_on = page_add(uw, P_ALARMS, ui_add(uw, UI_CHECK, px + 12, y + 24 + wh, pw - 24, ch, charged));
	y += 34 + wh + ch;
	dev_on->value = config_bool(c, "power", "device_alarms", 1);
	charged_on->value = config_bool(c, "power", "charged_notice", 1);
	dev_on->on_change = charged_on->on_change = changed;
	page_add(uw, P_ALARMS, ui_add(uw, UI_LABEL, px, y + 12, pw, 30,
	                              _("The alarms come up as balloons by the clock, for the computer's battery and for "
	                                "the wireless devices above.")));
}

/* Advanced: what keeps the computer awake (the y below them) */
static int advanced_options(UiWindow *uw, const Config *c, int px, int py, int pw)
{
	const char *opts[4] = {_("Always show icon on the taskbar"), _("Prompt for password when computer resumes from standby"),
	                       _("Don't go to standby while sound is playing"),
	                       _("Don't go to standby while a full-screen program is in front")};
	Widget *opt[4], *og = page_add(uw, P_ADVANCED, ui_add(uw, UI_GROUP, px, py, pw, 114, _("Options")));
	int y = py + 20;
	for (int i = 0; i < 4; i++) {   /* (each a line, or two where its words need them) */
		int h = ui_check_h(opts[i], pw - 24);
		opt[i] = page_add(uw, P_ADVANCED, ui_add(uw, UI_CHECK, px + 12, y, pw - 24, h, opts[i]));
		y += h + 4;
	}
	og->h = y - py + 6;
	tray_icon = opt[0], resume_pw = opt[1], no_sound = opt[2], no_full = opt[3];
	/* (the same setting as Display Properties > Screen Saver's: locked before it sleeps, asked for on waking) */
	resume_pw->value = config_bool(c, "screensaver", "lock_on_sleep", 1);
	resume_pw->on_change = changed;
	tray_icon->value = config_bool(c, "power", "battery_icon", 1);
	tray_icon->disabled = !has_battery;   /* (the battery's icon: nothing to show without one) */
	no_sound->value = config_bool(c, "power", "not_while_sound", 1);
	no_full->value = config_bool(c, "power", "not_while_fullscreen", 1);
	tray_icon->on_change = no_sound->on_change = no_full->on_change = changed;
	return y;
}

/* what the buttons do now, as logind has it */
static void read_buttons(const Config *c)
{
	if (logind_get("HandlePowerKey", was_power, sizeof was_power) != 0)
		snprintf(was_power, sizeof was_power, "poweroff");
	if (logind_get("HandleSuspendKey", was_sleep, sizeof was_sleep) != 0)
		snprintf(was_sleep, sizeof was_sleep, "suspend");
	if (logind_get("HandleLidSwitch", was_lid, sizeof was_lid) != 0)
		snprintf(was_lid, sizeof was_lid, "suspend");
	no_logind = !logind_present();
	if (no_logind) {   /* (the power button: Deskpad's alone, to ask or not; the others nobody hears) */
		snprintf(was_power, sizeof was_power, "ignore");
		snprintf(was_sleep, sizeof was_sleep, "ignore");
		snprintf(was_lid, sizeof was_lid, "ignore");
	}
	was_ask = config_bool(c, "power", "power_button_ask", 0) && !strcmp(was_power, "ignore");
}

/* Advanced: the lid, the power button and the sleep button */
static void advanced_buttons(UiWindow *uw, const Config *c, int px, int gy, int pw)
{
	Widget *bg = page_add(uw, P_ADVANCED, ui_add(uw, UI_GROUP, px, gy, pw, 120, _("Power buttons")));
	int y = gy + 20;
	read_buttons(c);
	/* (each label a line, or two where its words need them) */
	const char *lid_t = _("When I close the lid of my portable computer:"),
	           *power_t = _("When I press the power button on my computer:"),
	           *sleep_t = _("When I press the sleep button on my computer:");
	int lh;
	if (have_lid) {
		lh = ui_label_h(lid_t, pw - 24);
		page_add(uw, P_ADVANCED, ui_add(uw, UI_LABEL, px + 12, y, pw - 24, lh, lid_t));
		y += lh - 16;
		lid_c = page_add(uw, P_ADVANCED, ui_add(uw, UI_COMBO, px + 12, y + 18, pw - 24, 21, ""));
		actions_for(lid_actions, &nlid, 0);
		fill_combo(lid_c, lid_actions, &nlid, was_lid);
		lid_c->on_change = buttons_changed;
		lid_c->disabled = no_logind;
		y += 48;
	}
	lh = ui_label_h(power_t, pw - 24);
	page_add(uw, P_ADVANCED, ui_add(uw, UI_LABEL, px + 12, y, pw - 24, lh, power_t));
	y += lh - 16;
	power_c = page_add(uw, P_ADVANCED, ui_add(uw, UI_COMBO, px + 12, y + 18, pw - 24, 21, ""));
	actions_for(power_actions, &npower, deskpad_running());
	fill_combo(power_c, power_actions, &npower, was_ask ? "ask" : was_power);
	power_c->on_change = buttons_changed;
	y += 48;
	lh = ui_label_h(sleep_t, pw - 24);
	page_add(uw, P_ADVANCED, ui_add(uw, UI_LABEL, px + 12, y, pw - 24, lh, sleep_t));
	y += lh - 16;
	sleep_c = page_add(uw, P_ADVANCED, ui_add(uw, UI_COMBO, px + 12, y + 18, pw - 24, 21, ""));
	actions_for(sleep_actions, &nsleep, 0);
	fill_combo(sleep_c, sleep_actions, &nsleep, was_sleep);
	sleep_c->on_change = buttons_changed;
	sleep_c->disabled = no_logind;
	bg->h = y + 52 - gy;
	const char *note = no_logind ? _("There's no login manager (logind or elogind) on this computer: only\n"
	                                 "Deskpad hears the power button, and nothing hears the others.")
	                             : _("Changing the buttons asks for an administrator's password\n(they're the system's "
	                                 "settings, kept by logind).");
	page_add(uw, P_ADVANCED, ui_add(uw, UI_LABEL, px, bg->y + bg->h + 8, pw, ui_label_h(note, pw), note));
}

/* Hibernate */
static void hibernate_page(UiWindow *uw, int px, int py, int pw)
{
	page_add(uw, P_HIBERNATE, ui_add(uw, UI_CUSTOM, px, py, 32, 32, ""))->draw = draw_glyph;
	page_add(uw, P_HIBERNATE, ui_add(uw, UI_LABEL, px + 46, py, pw - 46, 60,
	                       _("When your computer hibernates, it stores whatever it has in memory on the hard disk "
	                       "and then shuts down. When it comes out of hibernation, it returns to its previous "
	                       "state.")));
	const char *state = can_hibernate ? _("Hibernate support is set up on this computer.")
	                                  : _("Hibernate isn't set up: it needs swap space at least as big as the "
	                                      "memory, and the kernel told where to resume from.");
	int sh = ui_label_h(state, pw - 24) > 34 ? ui_label_h(state, pw - 24) : 34;   /* (taller where it takes three lines) */
	page_add(uw, P_HIBERNATE, ui_add(uw, UI_GROUP, px, py + 70, pw, 26 + sh, _("Hibernate")));
	page_add(uw, P_HIBERNATE, ui_add(uw, UI_LABEL, px + 12, py + 90, pw - 24, sh, state));
	int y = py + 108 + sh;
	Widget *dg = page_add(uw, P_HIBERNATE, ui_add(uw, UI_GROUP, px, y, pw, 84, _("Disk space for hibernation")));
	char t[128];
	long mem = meminfo_mb("MemTotal"), swap = meminfo_mb("SwapTotal");
	snprintf(t, sizeof t, _("Swap space:  %ld MB"), swap);
	page_add(uw, P_HIBERNATE, ui_add(uw, UI_LABEL, px + 12, y + 22, pw - 24, 16, t));
	snprintf(t, sizeof t, _("Space required to hibernate:  %ld MB"), mem);
	page_add(uw, P_HIBERNATE, ui_add(uw, UI_LABEL, px + 12, y + 42, pw - 24, 16, t));
	if (swap >= 0 && mem > 0 && swap < mem) {
		const char *less = _("(less swap than memory: hibernating may fail)");
		int h = ui_label_h(less, pw - 24);
		page_add(uw, P_HIBERNATE, ui_add(uw, UI_LABEL, px + 12, y + 62, pw - 24, h, less));
		dg->h += h - 16;
	}
}

void power_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	look_at_computer();
	const char *tabs[NPAGES];
	int ntabs = name_tabs(tabs);
	sheet = ui_sheet(_("Power Options Properties"), tabs, ntabs, 400, 430, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-system-power");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	schemes_page(uw, c, px, py, pw);
	alarms_page(uw, c, px, py, pw);
	int y = advanced_options(uw, c, px, py, pw);
	advanced_buttons(uw, c, px, y + 18, pw);
	hibernate_page(uw, px, py, pw);
	if (has_battery) {   /* Power Meter */
		meter = page_add(uw, P_METER, ui_add(uw, UI_CUSTOM, px, py, pw, ph, ""));
		meter->draw = draw_meter;
	}
	buttons_touched = scheme_touched = 0;
	if (meter)
		ui_timer(5000, meter_tick, NULL);
	logind_watch(refresh_buttons);
	if (nprofiles > 0)
		ppd_slot = ppd_watch(refresh_scheme, NULL);
	config_free(c);
	uw->focus = sheet->tabs;
	ui_show(uw);
}
