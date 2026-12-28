/* Date/Time Properties, as Windows 2000 laid them out (and XP's Internet Time):
 *   Date & Time:    a month's calendar to pick the day, and a clock with the time to set
 *   Time Zone:      the zone (by its distance from UTC, as Windows listed them), and whether the computer's
 *                   hardware clock keeps local time (as Windows does: for computers that start Windows too)
 *   Additional Clocks:  the time in one or two other places, by the taskbar's clock (as Windows 7 had them)
 *   Internet Time:  setting the clock from the Internet (systemd-timesyncd, chrony...)
 * All but the clocks, which are Deskpad's own, through timedated (org.freedesktop.timedate1, on D-Bus); polkit asks for a
 * password when it wants one. */
#define _GNU_SOURCE
#include "clockface.h"
#include "cpl.h"
#include "util.h"
#include "zone.h"

#include <langinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TD "org.freedesktop.timedate1", "/org/freedesktop/timedate1", "org.freedesktop.timedate1"
enum { P_DATE, P_ZONE, P_CLOCKS, P_NET };

static UiSheet *sheet;
static Widget *month_c, *year_c, *cal, *clock_w, *time_e, *zone_label, *date_note;
static Widget *zone_c, *rtc_check, *ntp_check, *ntp_status;
static int sel_y, sel_m, sel_d;            /* the day picked (month 0..11) */
static int date_dirty, time_dirty, zone_dirty, rtc_dirty, ntp_dirty;
static int ntp_on, can_ntp, local_rtc, synced, have_td;
static char tz_now[128];
static sd_bus_slot *watch;
static Widget *more_show[2], *more_zone[2], *more_name[2], *more_label[2][2];
static char more_kept[2][64];   /* (the additional clocks' zones, as they're saved: one may be gone from the list) */
static int more_dirty;
#define NAME_MOST 20            /* (letters) */

/* ---------- the zones ---------- */

typedef struct { char name[64]; long off; } Zone;   /* (off: seconds from UTC now) */
static Zone *zones;
static int nzones;

static int by_offset(const void *a, const void *b)
{
	const Zone *x = a, *y = b;
	return x->off != y->off ? (x->off < y->off ? -1 : 1) : i18n_collate(x->name, y->name);
}

static void add_zone(const char *name, time_t now)
{
	ZoneFile *f = strlen(name) < sizeof zones[0].name ? zone_open(name) : NULL;
	if (!f)
		return;
	setf(zones[nzones].name, sizeof zones[0].name, "%s", name);
	zones[nzones++].off = zone_offset(f, now, NULL);
	zone_free(f);
}

/* without timedated: the list it would have read */
static char **listed_zones(void)
{
	FILE *f = fopen("/usr/share/zoneinfo/zone1970.tab", "r");
	char line[512], name[64], **out = calloc(1001, sizeof *out);
	int n = 0;
	if (out && f && (out[n] = strdup("UTC")))
		n++;
	while (out && f && n < 1000 && fgets(line, sizeof line, f))
		if (*line != '#' && sscanf(line, "%*s %*s %63s", name) == 1 && (out[n] = strdup(name)))
			n++;
	if (f)
		fclose(f);
	return out;
}

static void load_zones(void)
{
	free(zones);
	zones = NULL;
	nzones = 0;
	sd_bus *b = bus_system();
	sd_bus_message *reply = NULL;
	char **names = NULL;
	if (b && sd_bus_call_method(b, TD, "ListTimezones", NULL, &reply, "") >= 0)
		sd_bus_message_read_strv(reply, &names);
	sd_bus_message_unref(reply);
	bus_kick();
	if (!names)
		names = listed_zones();
	int n = 0;
	for (char **p = names; p && *p; p++)
		n++;
	zones = calloc((size_t)n + 2, sizeof *zones);
	time_t now = time(NULL);
	for (int i = 0; zones && i < n; i++)
		add_zone(names[i], now);
	for (int k = 0; zones && k < 2; k++) {   /* (an additional clock's that isn't listed: another name for one) */
		int i = 0;
		while (i < nzones && strcmp(zones[i].name, more_kept[k]))
			i++;
		if (i == nzones)
			add_zone(more_kept[k], now);
	}
	for (char **p = names; p && *p; p++)
		free(*p);
	free(names);
	if (nzones > 1)
		qsort(zones, (size_t)nzones, sizeof *zones, by_offset);
}

static void zone_text(const Zone *z, char *out, size_t n)
{
	long a = labs(z->off);
	char name[64];
	snprintf(name, sizeof name, "%s", z->name);
	for (char *p = name; *p; p++)   /* ("America/Sao_Paulo": with spaces) */
		if (*p == '_')
			*p = ' ';
	snprintf(out, n, "(UTC%c%02ld:%02ld) %s", z->off < 0 ? '-' : '+', a / 3600, a % 3600 / 60, name);
}

/* ---------- Date & Time ---------- */

static int days_in(int y, int m)
{
	static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return d[m] + (m == 1 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
}

static int first_weekday(void)   /* (0 Sunday, 1 Monday: the locale's) */
{
#ifdef _NL_TIME_FIRST_WEEKDAY
	int f = *nl_langinfo(_NL_TIME_FIRST_WEEKDAY);
	return f >= 1 && f <= 7 ? (f - 1) % 7 : 0;
#else
	return 0;
#endif
}

#define CELL_W 28
#define CELL_H 17

static void draw_calendar(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	BFont *f = ui_font(0), *b = ui_font(1);
	int fw = first_weekday(), x0 = wd->x + (wd->w - 7 * CELL_W) / 2, y0 = wd->y + 4;
	fill(s->pm, x0, y0, 7 * CELL_W, CELL_H, C_SHADOW);   /* (the days' names on a band, as Windows had) */
	static const nl_item abday[] = {ABDAY_1, ABDAY_2, ABDAY_3, ABDAY_4, ABDAY_5, ABDAY_6, ABDAY_7};
	for (int c = 0; c < 7; c++) {
		const char *name = nl_langinfo(abday[(c + fw) % 7]);
		char one[8];
		snprintf(one, sizeof one, "%.*s", (unsigned char)name[0] >= 0xc0 ? 2 : 1, name);   /* (its first letter) */
		int tw = font_width(f, one, -1);
		font_draw(f, s, x0 + c * CELL_W + (CELL_W - tw) / 2, y0 + (CELL_H - font_height(f)) / 2 + font_ascent(f),
		          C_WINDOW, one, -1);
	}
	struct tm first = {.tm_year = sel_y - 1900, .tm_mon = sel_m, .tm_mday = 1, .tm_hour = 12};
	mktime(&first);
	int col = (first.tm_wday - fw + 7) % 7, row = 0, n = days_in(sel_y, sel_m);
	for (int d = 1; d <= n; d++) {
		int cx = x0 + col * CELL_W, cy = y0 + CELL_H + 2 + row * CELL_H;
		char num[12];
		snprintf(num, sizeof num, "%d", d);
		int tw = font_width(f, num, -1);
		int sel = d == sel_d;
		if (sel)
			fill(s->pm, cx + 1, cy, CELL_W - 2, CELL_H, C_SELECT);
		font_draw(sel ? b : f, s, cx + (CELL_W - tw) / 2, cy + (CELL_H - font_height(f)) / 2 + font_ascent(f),
		          wd->disabled ? C_GRAYTEXT : sel ? C_SELTEXT : C_TEXT, num, -1);
		if (++col == 7) {
			col = 0;
			row++;
		}
	}
}

static int calendar_event(Widget *wd, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1 || wd->disabled)
		return 0;
	int fw = first_weekday(), x0 = wd->x + (wd->w - 7 * CELL_W) / 2, y0 = wd->y + 4 + CELL_H + 2;
	int c = (e->xbutton.x - x0) / CELL_W, r = (e->xbutton.y - y0) / CELL_H;
	if (e->xbutton.x < x0 || e->xbutton.y < y0 || c > 6)
		return 1;
	struct tm first = {.tm_year = sel_y - 1900, .tm_mon = sel_m, .tm_mday = 1, .tm_hour = 12};
	mktime(&first);
	int d = r * 7 + c - (first.tm_wday - fw + 7) % 7 + 1;
	if (d >= 1 && d <= days_in(sel_y, sel_m) && d != sel_d) {
		sel_d = d;
		date_dirty = 1;
		ui_damage(wd);
		ui_sheet_changed(sheet);
	}
	return 1;
}

static void month_chosen(Widget *wd)
{
	(void)wd;
	sel_m = month_c->value;
	sel_y = 1970 + year_c->value;
	if (sel_d > days_in(sel_y, sel_m))
		sel_d = days_in(sel_y, sel_m);
	date_dirty = 1;
	ui_damage(cal);
	ui_sheet_changed(sheet);
}

/* the clock's time (the one being set, once it's edited) */
static int shown_h, shown_m, shown_s;

static void draw_clock(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	clockface_draw(s, wd->x + wd->w / 2, wd->y + wd->h / 2, (wd->w < wd->h ? wd->w : wd->h) / 2 - 2, shown_h, shown_m, shown_s);
}

/* what the time box says, read back ("14:05:00", "2:05:00 PM", "14:05") */
static int parse_time(const char *t, struct tm *out)
{
	static const char *const fmts[] = {"%X", "%H:%M:%S", "%I:%M:%S %p", "%H:%M", "%I:%M %p"};
	for (size_t i = 0; i < sizeof fmts / sizeof *fmts; i++) {
		struct tm tm = {0};
		const char *end = strptime(t, fmts[i], &tm);
		if (end) {
			while (*end == ' ')
				end++;
			if (!*end) {
				out->tm_hour = tm.tm_hour;
				out->tm_min = tm.tm_min;
				out->tm_sec = tm.tm_sec;
				return 0;
			}
		}
	}
	return -1;
}

static void time_edited(Widget *wd)
{
	struct tm tm;
	time_dirty = 1;
	if (parse_time(wd->text, &tm) == 0) {
		shown_h = tm.tm_hour;
		shown_m = tm.tm_min;
		shown_s = tm.tm_sec;
		ui_damage(clock_w);
	}
	ui_sheet_changed(sheet);
}

static void show_day(const struct tm *tm)   /* (today, until another day is picked) */
{
	if (tm->tm_mday == sel_d && tm->tm_mon == sel_m && tm->tm_year + 1900 == sel_y)
		return;
	sel_y = tm->tm_year + 1900, sel_m = tm->tm_mon, sel_d = tm->tm_mday;
	month_c->value = sel_m, year_c->value = sel_y - 1970;
	ui_damage(month_c), ui_damage(year_c), ui_damage(cal);
}

static void tick(void *arg)   /* (the clock goes on, until the time is being set) */
{
	(void)arg;
	if (!sheet)
		return;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	if (!date_dirty)
		show_day(&tm);
	if (!time_dirty) {
		shown_h = tm.tm_hour;
		shown_m = tm.tm_min;
		shown_s = tm.tm_sec;
		char t[64];
		strftime(t, sizeof t, "%X", &tm);
		ui_set_text(time_e, t);
		ui_damage(time_e);
		ui_damage(clock_w);
	}
	ui_timer(1000, tick, NULL);
}

/* ---------- reading timedated ---------- */

static void read_state(void)
{
	have_td = bus_get_string(TD, "Timezone", tz_now, sizeof tz_now) == 0;
	ntp_on = can_ntp = local_rtc = synced = 0;
	bus_get_bool(TD, "NTP", &ntp_on);
	bus_get_bool(TD, "CanNTP", &can_ntp);
	bus_get_bool(TD, "LocalRTC", &local_rtc);
	bus_get_bool(TD, "NTPSynchronized", &synced);
}

static void show_state(void)
{
	char t[300], z[128];
	snprintf(z, sizeof z, "%s", tz_now);
	for (char *p = z; *p; p++)
		if (*p == '_')
			*p = ' ';
	snprintf(t, sizeof t, _("Current time zone: %s"), have_td ? z : _("(unknown)"));
	ui_set_text(zone_label, t);
	int locked = !have_td || (ntp_on && !(ntp_dirty && !ntp_check->value));
	month_c->disabled = year_c->disabled = cal->disabled = time_e->disabled = locked;
	ui_set_text(date_note, !have_td ? _("The date and time can't be set here: timedated (systemd) isn't answering.") :
	                       locked ? _("Set from the Internet: turn that off on the Internet Time tab to set them here.") :
	                       "");
	if (!ntp_dirty)
		ntp_check->value = ntp_on;
	ntp_check->disabled = !can_ntp;
	ui_set_text(ntp_status, !can_ntp ? _("No time service (systemd-timesyncd, chrony) is installed or enabled.") :
	                        !ntp_on ? _("The clock isn't set from the Internet.") :
	                        synced ? _("The clock was set from the Internet, and is kept right.") :
	                        _("Waiting to reach a time server..."));
	if (!rtc_dirty)
		rtc_check->value = local_rtc;
	if (!zone_dirty) {
		zone_c->value = -1;   /* (one that isn't listed: none, rather than the first) */
		for (int i = 0; i < nzones; i++)
			if (!strcmp(zones[i].name, tz_now))
				zone_c->value = i;
	}
	zone_c->disabled = rtc_check->disabled = !have_td;   /* (nobody to set them: the list's for the clocks alone) */
	ui_redraw(sheet->win);
}

static void td_changed(void *arg)
{
	(void)arg;
	if (!sheet)
		return;
	tzset();   /* (another zone: localtime_r goes on in the one it knew without this) */
	read_state();
	show_state();
}

/* ---------- applying: one call after another (the time last: it's refused while the Internet sets it) ---------- */

static int step;
static int64_t new_usec;

static void next_step(const char *error, void *arg);

static void apply_failed(const char *error)
{
	char msg[600];
	snprintf(msg, sizeof msg, _("The change couldn't be made:\n%s"), error);
	ui_message(_("Date/Time Properties"), msg);
}

static void next_step(const char *error, void *arg)
{
	(void)arg;
	if (error) {
		apply_failed(error);
		step = 0;
		td_changed(NULL);
		return;
	}
	for (;;) {
		int s = step++;
		if (s == 0 && zone_dirty && zone_c->value >= 0 && zone_c->value < nzones) {
			zone_dirty = 0;
			if (bus_call_async(TD, "SetTimezone", next_step, NULL, "sb", zones[zone_c->value].name, 1) == 0)
				return;
		} else if (s == 1 && rtc_dirty) {
			rtc_dirty = 0;
			if (bus_call_async(TD, "SetLocalRTC", next_step, NULL, "bbb", rtc_check->value, 0, 1) == 0)
				return;
		} else if (s == 2 && ntp_dirty) {
			ntp_dirty = 0;
			if (bus_call_async(TD, "SetNTP", next_step, NULL, "bb", ntp_check->value, 1) == 0)
				return;
		} else if (s == 3 && new_usec) {
			int64_t u = new_usec;
			new_usec = 0;
			if (bus_call_async(TD, "SetTime", next_step, NULL, "xbb", u, 0, 1) == 0)
				return;
		} else if (s > 3) {
			step = 0;
			td_changed(NULL);
			return;
		}
	}
}

/* ---------- the additional clocks: Deskpad's own ([clocks] in deskpad.conf) ---------- */

static void more_state(void)
{
	for (int i = 0; i < 2; i++) {
		more_show[i]->disabled = !nzones && !*more_kept[i];
		more_zone[i]->disabled = more_name[i]->disabled = more_label[i][0]->disabled = more_label[i][1]->disabled = !more_show[i]->value;
	}
	ui_redraw(sheet->win);
}

static void more_changed(Widget *wd)
{
	if (wd->type == UI_EDIT) {   /* (as long as there's room for by the clock) */
		char *p = wd->text;
		for (int n = 0; *p && n < NAME_MOST; n++)
			for (p++; (*p & 0xc0) == 0x80; p++)
				;
		if (*p) {
			char t[sizeof wd->text];
			snprintf(t, sizeof t, "%.*s", (int)(p - wd->text), wd->text);
			ui_set_text(wd, t);
			wd->caret = imin(wd->caret, (int)strlen(t));
		}
	}
	more_dirty = 1;
	more_state();
	ui_sheet_changed(sheet);
}

static int more_save(void)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	for (int i = 0; i < 2; i++) {
		char show[16], zone[16], name[16], *t = trimmed(more_name[i]->text);
		snprintf(show, sizeof show, "show%d", i + 1), snprintf(zone, sizeof zone, "zone%d", i + 1), snprintf(name, sizeof name, "name%d", i + 1);
		int v = more_zone[i]->value;
		if (v >= 0 && v < nzones)
			setf(more_kept[i], sizeof more_kept[i], "%s", zones[v].name);
		config_set_bool(c, "clocks", show, more_show[i]->value);
		config_set(c, "clocks", zone, more_kept[i]);
		config_set(c, "clocks", name, t);
	}
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (ok)
		ui_deskpad_command("reload");
	else
		ui_message(_("Date/Time Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	return ok;
}

static void apply(UiWindow *uw)
{
	(void)uw;
	if (more_dirty && more_save())
		more_dirty = 0;
	if (step)   /* (the last Apply is still going) */
		return;
	new_usec = 0;
	if (date_dirty || time_dirty) {
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		if (time_dirty && parse_time(time_e->text, &tm) != 0) {
			ui_message(_("Date/Time Properties"), _("That isn't a time: type it as the box showed it (14:05:00)."));
			return;
		}
		tm.tm_year = sel_y - 1900;
		tm.tm_mon = sel_m;
		tm.tm_mday = sel_d;
		tm.tm_isdst = -1;
		/* (a new zone too: the time typed is that zone's) */
		ZoneFile *z = zone_dirty && zone_c->value >= 0 && zone_c->value < nzones ? zone_open(zones[zone_c->value].name) : NULL;
		time_t t = z ? zone_when(z, &tm) : mktime(&tm);
		zone_free(z);
		if (t != (time_t)-1)
			new_usec = (int64_t)t * 1000000;
		date_dirty = time_dirty = 0;
	}
	step = 0;
	next_step(NULL, NULL);
}

static void zone_chosen(Widget *wd)
{
	(void)wd;
	zone_dirty = 1;
	ui_sheet_changed(sheet);
}

static void rtc_toggled(Widget *wd)
{
	(void)wd;
	rtc_dirty = 1;
	ui_sheet_changed(sheet);
}

static void ntp_toggled(Widget *wd)
{
	(void)wd;
	ntp_dirty = 1;
	show_state();   /* (the date and time can be set once it's to be off) */
	ui_sheet_changed(sheet);
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

static void forget(UiWindow *uw)
{
	(void)uw;
	ui_timer_cancel(tick, NULL);
	watch = sd_bus_slot_unref(watch);
	sheet = NULL;
}

void datetime_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Date & Time"), _("Time Zone"), _("Additional Clocks"), _("Internet Time")};
	sheet = ui_sheet(_("Date/Time Properties"), tabs, 4, 420, 380, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-system-time");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	date_dirty = time_dirty = zone_dirty = rtc_dirty = ntp_dirty = step = 0;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	sel_y = tm.tm_year + 1900;
	sel_m = tm.tm_mon;
	sel_d = tm.tm_mday;

	/* Date & Time */
	int gw = 7 * CELL_W + 24;
	on(ui_add(uw, UI_GROUP, px, py, gw, 200, _("Date")), P_DATE);
	month_c = on(ui_add(uw, UI_COMBO, px + 10, py + 20, gw - 92, 21, ""), P_DATE);
	static const nl_item mon[] = {MON_1, MON_2, MON_3, MON_4, MON_5, MON_6, MON_7, MON_8, MON_9, MON_10, MON_11, MON_12};
	const char *months[12];
	for (int i = 0; i < 12; i++)
		months[i] = nl_langinfo(mon[i]);
	ui_set_items(month_c, months, 12);
	month_c->value = sel_m;
	year_c = on(ui_add(uw, UI_COMBO, px + gw - 78, py + 20, 68, 21, ""), P_DATE);
	char years[131][8];
	const char *yp[131];
	for (int i = 0; i < 131; i++) {
		snprintf(years[i], sizeof years[i], "%d", 1970 + i);
		yp[i] = years[i];
	}
	ui_set_items(year_c, yp, 131);
	year_c->value = sel_y - 1970;
	month_c->on_change = year_c->on_change = month_chosen;
	cal = on(ui_add(uw, UI_CUSTOM, px + 10, py + 50, gw - 20, CELL_H * 7 + 12, ""), P_DATE);
	cal->draw = draw_calendar;
	cal->event = calendar_event;
	on(ui_add(uw, UI_GROUP, px + gw + 8, py, pw - gw - 8, 200, _("Time")), P_DATE);
	clock_w = on(ui_add(uw, UI_CUSTOM, px + gw + 18, py + 20, pw - gw - 28, 140, ""), P_DATE);
	clock_w->draw = draw_clock;
	clock_w->keep_ltr = 1;   /* (its hands go round clockwise, in a window laid out right to left too) */
	time_e = on(ui_add(uw, UI_EDIT, px + gw + 28, py + 168, pw - gw - 48, 21, ""), P_DATE);
	time_e->on_change = time_edited;
	date_note = on(ui_add(uw, UI_LABEL, px, py + 208, pw, 30, ""), P_DATE);
	zone_label = on(ui_add(uw, UI_LABEL, px, py + ph - 18, pw, 16, ""), P_DATE);

	char path[1024];
	Config *conf = cpl_deskpad_config(path, sizeof path);
	setf(more_kept[0], sizeof more_kept[0], "%s", config_get(conf, "clocks", "zone1", ""));
	setf(more_kept[1], sizeof more_kept[1], "%s", config_get(conf, "clocks", "zone2", ""));

	/* Time Zone */
	load_zones();
	zone_c = on(ui_add(uw, UI_COMBO, px, py + 4, pw, 21, ""), P_ZONE);
	char **texts = calloc((size_t)(nzones ? nzones : 1), sizeof *texts);
	for (int i = 0; texts && i < nzones; i++)
		if ((texts[i] = malloc(96)))
			zone_text(&zones[i], texts[i], 96);
	int ok = texts != NULL;
	for (int i = 0; ok && i < nzones; i++)
		ok = texts[i] != NULL;
	if (ok)
		ui_set_items(zone_c, (const char *const *)texts, nzones);

	/* Additional Clocks */
	const char *more_t = _("Additional clocks can show the time in other time zones. To see them, click the taskbar's clock or point to it.");
	int my = py + 4 + ui_label_h(more_t, pw) + 10;
	on(ui_add(uw, UI_LABEL, px, py + 4, pw, my - py - 14, more_t), P_CLOCKS);
	more_dirty = 0;
	const char *lz = _("Time zone:"), *ln = _("Name:");
	int lw = imin(imax(ui_text_w(lz, 0), ui_text_w(ln, 0)) + 8, pw / 2);
	for (int i = 0; i < 2; i++, my += 96) {
		char show[16], name[16];
		snprintf(show, sizeof show, "show%d", i + 1), snprintf(name, sizeof name, "name%d", i + 1);
		more_show[i] = on(ui_add(uw, UI_CHECK, px, my, pw, 18, _("Show this clock")), P_CLOCKS);
		more_show[i]->value = config_bool(conf, "clocks", show, 0) && *more_kept[i];
		more_label[i][0] = on(ui_add(uw, UI_LABEL, px + 20, my + 27, lw, 16, lz), P_CLOCKS);
		more_zone[i] = on(ui_add(uw, UI_COMBO, px + 20 + lw, my + 24, pw - 20 - lw, 21, ""), P_CLOCKS);
		if (ok)
			ui_set_items(more_zone[i], (const char *const *)texts, nzones);
		more_label[i][1] = on(ui_add(uw, UI_LABEL, px + 20, my + 54, lw, 16, ln), P_CLOCKS);
		more_name[i] = on(ui_add(uw, UI_EDIT, px + 20 + lw, my + 51, pw - 20 - lw, 21, config_get(conf, "clocks", name, "")), P_CLOCKS);
		more_show[i]->on_change = more_zone[i]->on_change = more_name[i]->on_change = more_changed;
	}
	config_free(conf);
	for (int i = 0; texts && i < nzones; i++)
		free(texts[i]);
	free(texts);
	zone_c->on_change = zone_chosen;
	on(ui_add(uw, UI_LABEL, px, py + 36, pw, 30, _("Daylight saving time follows the zone's own rules: the clock changes "
	                                              "by itself.")), P_ZONE);
	rtc_check = on(ui_add(uw, UI_CHECK, px, py + 80, pw, 18, _("The hardware clock keeps local time")), P_ZONE);
	rtc_check->on_change = rtc_toggled;
	const char *rtc_t = _("Turn this on if this computer also starts Windows, which keeps its hardware clock in local "
	                      "time; otherwise the clock is off by the zone's hours after starting the other system.");
	on(ui_add(uw, UI_LABEL, px + 20, py + 100, pw - 20, ui_label_h(rtc_t, pw - 20) > 46 ? ui_label_h(rtc_t, pw - 20) : 46,
	          rtc_t), P_ZONE);

	/* Internet Time */
	ntp_check = on(ui_add(uw, UI_CHECK, px, py + 4, pw, 18, _("Automatically synchronize with an Internet time server")),
	               P_NET);
	ntp_check->on_change = ntp_toggled;
	ntp_status = on(ui_add(uw, UI_LABEL, px + 20, py + 30, pw - 20, 30, ""), P_NET);
	on(ui_add(uw, UI_LABEL, px, py + 76, pw, 46,
	          _("Synchronization can occur only when your computer is connected to the Internet. The servers are "
	            "the time service's own (timesyncd.conf, chrony.conf).")), P_NET);

	read_state();
	show_state();
	for (int i = 0; i < 2; i++) {   /* (none chosen yet: this place's) */
		more_zone[i]->value = -1;
		for (int k = 0; k < nzones; k++)
			if (!strcmp(zones[k].name, *more_kept[i] ? more_kept[i] : tz_now))
				more_zone[i]->value = k;
		if (more_zone[i]->value < 0 && !*more_kept[i] && nzones)
			more_zone[i]->value = 0;
	}
	more_state();
	watch = bus_on_changed("org.freedesktop.timedate1", "/org/freedesktop/timedate1", "org.freedesktop.timedate1",
	                       td_changed, NULL);
	tick(NULL);
	uw->focus = sheet->tabs;
	ui_show(uw);
}
