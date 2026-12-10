/* deskpad-clock: Alarms & Clock, as Windows 10's is: alarms (a time, a name, the days they repeat on, snoozed or
 * dismissed when they ring), a timer and a stopwatch with laps. What goes off rings in a window of its own, with
 * the sound played again until it's answered, and is told in a notification too. While an alarm is on or the timer
 * is running, closing the window leaves the Clock running without it (and it comes back with the session, for the
 * alarms); started again, it shows the window. Alarms are kept in ~/.config/deskpad/alarms.conf. */
#define _GNU_SOURCE
#include "../common/config.h"
#include "../common/evsound.h"
#include "../common/i18n.h"
#include "../common/sdbus.h"
#include "../common/ui.h"

#include <X11/keysym.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 440
#define H 420
#define MAX_ALARMS 32
enum { P_ALARM, P_TIMER, P_STOPWATCH };

typedef struct {
	int id;
	int hour, minute, days;   /* (days: bit 0 Sunday...; none: once) */
	int on, snooze;           /* (snooze: minutes) */
	char name[64];
	long fired;               /* (the minute it last rang: not again in the same one) */
} Alarm;

static Alarm alarms[MAX_ALARMS];
static int nalarms, next_alarm_id = 1, snoozed_count;

static int find_alarm(int id)
{
	for (int i = 0; i < nalarms; i++)
		if (alarms[i].id == id)
			return i;
	return -1;
}
static char checks[MAX_ALARMS];
static UiWindow *win;
static int shown;   /* (the window's mapped: closed with things still to do, it's only hidden) */
static Widget *tabs, *a_list, *a_edit, *a_del, *t_disp, *t_h, *t_m, *t_s, *t_start, *t_reset, *s_disp, *s_start,
              *s_lap, *s_list;
static BFont *big;
static Display *dpy;
static Atom a_me, a_show;

static void setf(char *out, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void setf(char *out, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(out, n, fmt, ap);
	va_end(ap);
}

static double now_mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, tabs, page);
	return w;
}

/* ---------- telling: a notification, and the window that rings ---------- */

static void notify(const char *title, const char *body)
{
	sd_bus *bus = NULL;
	if (sd_bus_open_user(&bus) < 0)
		return;
	sd_bus_set_method_call_timeout(bus, 2000000);
	sd_bus_call_method(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
	                   "org.freedesktop.Notifications", "Notify", NULL, NULL, "susssasa{sv}i", _("Alarms & Clock"),
	                   (uint32_t)0, "deskpad-clock", title, body, 0, 0, 0);
	sd_bus_flush_close_unref(bus);
}

typedef struct { UiWindow *uw; int alarm; double since; } Ring;   /* (alarm -1: the timer) */
static Ring rings[8];

static void ring_sound(void *arg)
{
	Ring *r = arg;
	if (!r->uw)
		return;
	char f[PATH_MAX];
	if (sound_find("alarm-clock-elapsed", f, sizeof f) || sound_find("complete", f, sizeof f) ||
	    sound_find("bell", f, sizeof f))
		sound_play_file(f);
	if (now_mono() - r->since < 5 * 60)   /* (five minutes of it, at most: then it's missed, and stops) */
		ui_timer(3200, ring_sound, r);
}

static void save_alarms(void);
static void fill_alarms(void);
static void snoozed(void *arg);

static void ring_close(Ring *r)
{
	ui_timer_cancel(ring_sound, r);
	if (r->uw)
		ui_close(r->uw);
}

static void ring_gone(UiWindow *uw)
{
	for (int i = 0; i < 8; i++)
		if (rings[i].uw == uw) {
			ui_timer_cancel(ring_sound, &rings[i]);
			rings[i].uw = NULL;
		}
}

static void dismiss_clicked(Widget *w)
{
	for (int i = 0; i < 8; i++)
		if (rings[i].uw == w->win)
			ring_close(&rings[i]);
}

/* snoozed: rung again in its minutes (the alarm's id, kept as the timer's argument) */
static void snooze_clicked(Widget *w)
{
	for (int i = 0; i < 8; i++)
		if (rings[i].uw == w->win) {
			int idx = find_alarm(rings[i].alarm);
			if (idx >= 0) {
				snoozed_count++;
				ui_timer(alarms[idx].snooze * 60000, snoozed, (void *)(intptr_t)alarms[idx].id);
			}
			ring_close(&rings[i]);
		}
}

static void ring(int alarm, const char *title, const char *text)
{
	Ring *r = NULL;
	for (int i = 0; i < 8 && !r; i++)
		if (!rings[i].uw)
			r = &rings[i];
	notify(title, text);
	if (!r)
		return;
	int w = 300, h = 150;
	r->uw = ui_window(title, w, h, 1);
	if (!r->uw)
		return;
	r->alarm = alarm;
	r->since = now_mono();
	ui_window_icon_named(r->uw, "deskpad-clock");
	r->uw->on_destroy = ring_gone;
	Widget *ic = ui_add(r->uw, UI_ICON, 14, 16, 48, 48, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "deskpad-clock");
	ic->icon_size = 48;
	Widget *t = ui_add(r->uw, UI_LABEL, 76, 18, w - 90, 18, title);
	t->value = 1;
	ui_add(r->uw, UI_LABEL, 76, 40, w - 90, 40, text);
	int bx = w - 12 - 90;
	Widget *d = ui_add(r->uw, UI_BUTTON, bx, h - 35, 90, 23, _("Dismiss"));
	d->on_change = dismiss_clicked;
	d->is_default = d->is_cancel = 1;
	int aidx = alarm > 0 ? find_alarm(alarm) : -1;
	if (aidx >= 0) {
		char sn[64];
		setf(sn, sizeof sn, _("Snooze (%d min)"), alarms[aidx].snooze);
		Widget *s = ui_add(r->uw, UI_BUTTON, bx - 6 - 120, h - 35, 120, 23, sn);
		s->on_change = snooze_clicked;
	}
	r->uw->focus = d;
	ui_show(r->uw);
	XRaiseWindow(dpy, r->uw->xwin);
	ring_sound(r);
}

static void alarm_text(const Alarm *a, char *out, size_t n)   /* (its time: the name's the title) */
{
	struct tm tm = {.tm_hour = a->hour, .tm_min = a->minute};
	i18n_clock(out, n, &tm, 1);
}

static void snoozed(void *arg)
{
	if (snoozed_count > 0)
		snoozed_count--;
	int id = (int)(intptr_t)arg;
	int a = find_alarm(id);
	if (a < 0)
		return;
	char t[128];
	alarm_text(&alarms[a], t, sizeof t);
	ring(alarms[a].id, *alarms[a].name ? alarms[a].name : _("Alarm"), t);
}

/* ---------- alarms ---------- */

static void config_file(char *out, size_t n)
{
	config_path(out, n, "alarms.conf");
}

static void load_alarms(void)
{
	char path[PATH_MAX];
	config_file(path, sizeof path);
	Config *c = config_load(path);
	const char *secs[MAX_ALARMS];
	int ns = config_sections(c, secs, MAX_ALARMS);
	nalarms = 0;
	for (int i = 0; i < ns && nalarms < MAX_ALARMS; i++) {
		if (strncmp(secs[i], "alarm", 5))
			continue;
		Alarm *a = &alarms[nalarms++];
		memset(a, 0, sizeof *a);
		a->id = next_alarm_id++;
		sscanf(config_get(c, secs[i], "time", "7:00"), "%d:%d", &a->hour, &a->minute);
		a->hour = a->hour < 0 || a->hour > 23 ? 7 : a->hour;
		a->minute = a->minute < 0 || a->minute > 59 ? 0 : a->minute;
		a->days = config_int(c, secs[i], "days", 0) & 127;
		a->on = config_bool(c, secs[i], "on", 1);
		a->snooze = config_int(c, secs[i], "snooze", 10);
		if (a->snooze < 1 || a->snooze > 60)
			a->snooze = 10;
		setf(a->name, sizeof a->name, "%s", config_get(c, secs[i], "name", ""));
	}
	config_free(c);
}

/* the session's autostart: there while an alarm is on (they only ring while the Clock runs) */
static void autostart(int want)
{
	char path[PATH_MAX];
	config_user_file(path, sizeof path, "autostart/deskpad-clock.desktop");
	if (!want) {
		unlink(path);
		return;
	}
	char d[PATH_MAX];
	setf(d, sizeof d, "%s", path);
	*strrchr(d, '/') = 0;
	for (char *s = d + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(d, 0755);
			*s = '/';
		}
	mkdir(d, 0755);
	FILE *f = fopen(path, "w");
	if (f) {
		fprintf(f, "[Desktop Entry]\nType=Application\nName=Alarms & Clock\nExec=deskpad-clock --background\n"
		           "NoDisplay=true\n");
		fclose(f);
	}
}

static int any_on(void)
{
	for (int i = 0; i < nalarms; i++)
		if (alarms[i].on)
			return 1;
	return 0;
}

static void save_alarms(void)
{
	char *lines[MAX_ALARMS * 7];
	int n = 0;
	for (int i = 0; i < nalarms; i++) {
		const Alarm *a = &alarms[i];
		if (asprintf(&lines[n], "[alarm%d]", i + 1) >= 0)
			n++;
		if (asprintf(&lines[n], "time=%d:%02d", a->hour, a->minute) >= 0)
			n++;
		if (asprintf(&lines[n], "name=%s", a->name) >= 0)
			n++;
		if (asprintf(&lines[n], "days=%d", a->days) >= 0)
			n++;
		if (asprintf(&lines[n], "on=%s", a->on ? "true" : "false") >= 0)
			n++;
		if (asprintf(&lines[n], "snooze=%d", a->snooze) >= 0)
			n++;
		if (asprintf(&lines[n], "%s", "") >= 0)
			n++;
	}
	char path[PATH_MAX];
	config_file(path, sizeof path);
	config_save_lines(path, lines, n);
	for (int i = 0; i < n; i++)
		free(lines[i]);
	autostart(any_on());
}

static void days_text(int days, char *out, size_t n)
{
	if (!days) {
		setf(out, n, "%s", _("Only once"));
		return;
	}
	if (days == 127) {
		setf(out, n, "%s", _("Every day"));
		return;
	}
	if (days == 62) {
		setf(out, n, "%s", _("Weekdays"));
		return;
	}
	size_t k = 0;
	*out = 0;
	for (int d = 0; d < 7; d++)
		if (days >> d & 1) {
			struct tm tm = {.tm_wday = d};
			char ab[16];
			strftime(ab, sizeof ab, "%a", &tm);
			k += (size_t)snprintf(out + k, n > k ? n - k : 0, "%s%s", k ? ", " : "", ab);
			if (k >= n)
				break;
		}
}

static void fill_alarms(void)
{
	char rows[MAX_ALARMS][200];
	const char *items[MAX_ALARMS], *icons[MAX_ALARMS];
	for (int i = 0; i < nalarms; i++) {
		char t[32], d[96];
		struct tm tm = {.tm_hour = alarms[i].hour, .tm_min = alarms[i].minute};
		i18n_clock(t, sizeof t, &tm, 1);
		days_text(alarms[i].days, d, sizeof d);
		setf(rows[i], sizeof rows[i], "%s\t%s\t%s", t, *alarms[i].name ? alarms[i].name : _("Alarm"), d);
		items[i] = rows[i];
		icons[i] = "deskpad-clock";
		checks[i] = (char)alarms[i].on;
	}
	int v = a_list->value;
	ui_set_items(a_list, items, nalarms);
	ui_set_item_icons(a_list, icons, nalarms);
	a_list->value = v < nalarms ? v : nalarms - 1;
	a_edit->disabled = a_del->disabled = a_list->value < 0;
	ui_redraw(win);
}

static void alarm_ticked(Widget *w, int i)
{
	(void)w;
	if (i >= 0 && i < nalarms) {
		alarms[i].on = !alarms[i].on;
		save_alarms();
		fill_alarms();
	}
}

static void alarm_chosen(Widget *w)
{
	a_edit->disabled = a_del->disabled = w->value < 0;
	ui_redraw(win);
}

/* New / Edit */
static UiWindow *dlg;
static Widget *d_h, *d_m, *d_name, *d_days[7], *d_snooze;
static int d_which;   /* (-1: a new one) */

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static void dlg_ok(Widget *w)
{
	(void)w;
	Alarm a = {0};
	if (d_which >= 0)
		a = alarms[d_which];
	else if (nalarms == MAX_ALARMS) {
		ui_message(_("Alarms & Clock"), _("No more alarms can be made. Delete one first."));
		return;
	}
	a.hour = d_h->value, a.minute = d_m->value;
	setf(a.name, sizeof a.name, "%s", d_name->text);
	a.days = 0;
	for (int i = 0; i < 7; i++)
		a.days |= d_days[i]->value << i;
	static const int sn[] = {5, 10, 15, 20, 30};
	a.snooze = sn[d_snooze->value >= 0 && d_snooze->value < 5 ? d_snooze->value : 1];
	a.on = 1;
	a.fired = 0;
	if (d_which >= 0) {
		a.id = alarms[d_which].id;
		alarms[d_which] = a;
	} else {
		a.id = next_alarm_id++;
		alarms[nalarms] = a;
		a_list->value = nalarms++;
	}
	save_alarms();
	fill_alarms();
	ui_close(dlg);
}

static void dlg_cancel(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

static void alarm_dialog(int which)
{
	if (dlg) {
		XRaiseWindow(dpy, dlg->xwin);
		return;
	}
	d_which = which;
	const Alarm *a = which >= 0 ? &alarms[which] : NULL;
	int w = 370, h = 250;
	dlg = ui_window(which >= 0 ? _("Edit Alarm") : _("New Alarm"), w, h, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 16, 110, 16, _("Time:"));
	d_h = ui_add(dlg, UI_COMBO, 124, 12, 60, 21, "");
	char hs[24][4], ms[60][4];
	const char *hi[24], *mi[60];
	for (int i = 0; i < 24; i++)
		setf(hs[i], sizeof hs[i], "%02d", i), hi[i] = hs[i];
	for (int i = 0; i < 60; i++)
		setf(ms[i], sizeof ms[i], "%02d", i), mi[i] = ms[i];
	ui_set_items(d_h, hi, 24);
	ui_add(dlg, UI_LABEL, 188, 16, 8, 16, ":");
	d_m = ui_add(dlg, UI_COMBO, 196, 12, 60, 21, "");
	ui_set_items(d_m, mi, 60);
	d_h->value = a ? a->hour : 7;
	d_m->value = a ? a->minute : 0;
	ui_add(dlg, UI_LABEL, 12, 46, 110, 16, _("Name:"));
	d_name = ui_add(dlg, UI_EDIT, 124, 42, w - 136, 21, a ? a->name : _("Good morning"));
	ui_add(dlg, UI_LABEL, 12, 76, 110, 16, _("Repeats:"));
	for (int i = 0; i < 7; i++) {   /* (the days in the week's order for the language: Monday first or Sunday) */
		struct tm dt = {.tm_wday = i};
		char ab[16];
		strftime(ab, sizeof ab, "%a", &dt);
		d_days[i] = ui_add(dlg, UI_CHECK, 124 + (i % 4) * 56, 74 + (i / 4) * 22, 56, 18, ab);
		d_days[i]->value = a ? a->days >> i & 1 : 0;
	}
	ui_add(dlg, UI_LABEL, 12, 132, 110, 16, _("Snooze time:"));
	d_snooze = ui_add(dlg, UI_COMBO, 124, 128, 120, 21, "");
	char sn[5][32];
	const char *si[5];
	static const int mins[] = {5, 10, 15, 20, 30};
	d_snooze->value = 1;
	for (int i = 0; i < 5; i++) {
		setf(sn[i], sizeof sn[i], P_("%d minute", "%d minutes", mins[i]), mins[i]);
		si[i] = sn[i];
		if (a && a->snooze == mins[i])
			d_snooze->value = i;
	}
	ui_set_items(d_snooze, si, 5);
	ui_add(dlg, UI_LABEL, 12, 164, w - 24, 32, _("Alarms only ring while Alarms & Clock is running; it starts with the "
	                                            "session while one is on."));
	Widget *ok = ui_add(dlg, UI_BUTTON, w - 12 - 75 - 6 - 75, h - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = dlg_ok;
	Widget *c = ui_add(dlg, UI_BUTTON, w - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = dlg_cancel;
	dlg->focus = d_h;
	ui_show(dlg);
}

static void new_clicked(Widget *w)
{
	(void)w;
	alarm_dialog(-1);
}

static void edit_clicked(Widget *w)
{
	(void)w;
	if (a_list->value >= 0 && a_list->value < nalarms)
		alarm_dialog(a_list->value);
}

static void del_answer(int yes, void *arg)
{
	int id = (int)(intptr_t)arg;
	int i = find_alarm(id);
	if (!yes || i < 0)
		return;
	memmove(&alarms[i], &alarms[i + 1], (size_t)(nalarms - i - 1) * sizeof *alarms);
	nalarms--;
	save_alarms();
	fill_alarms();
}

static void del_clicked(Widget *w)
{
	(void)w;
	if (a_list->value >= 0 && a_list->value < nalarms)
		ui_confirm(_("Alarms & Clock"), _("Delete this alarm?"), "dialog-question", _("Yes"), _("No"), del_answer,
		           (void *)(intptr_t)alarms[a_list->value].id);
}

/* each second: an alarm whose minute it is rings (once a minute), on its days */
static void check_alarms(void *arg)
{
	(void)arg;
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	long minute = (long)(t / 60);
	int changed = 0;
	for (int i = 0; i < nalarms; i++) {
		Alarm *a = &alarms[i];
		if (!a->on || a->fired == minute || a->hour != tm.tm_hour || a->minute != tm.tm_min)
			continue;
		if (a->days && !(a->days >> tm.tm_wday & 1))
			continue;
		a->fired = minute;
		if (!a->days) {   /* (once: turned off once it's rung, as Windows does) */
			a->on = 0;
			changed = 1;
		}
		char text[128];
		alarm_text(a, text, sizeof text);
		ring(a->id, *a->name ? a->name : _("Alarm"), text);
	}
	if (changed) {
		save_alarms();
		fill_alarms();
	}
	int ms_mod = (int)((long long)(now_mono() * 1000.0) % 1000);
	ui_timer(1000 - ms_mod + 5, check_alarms, NULL);
}

/* ---------- the timer ---------- */

static double t_end, t_left;   /* (running: when it ends, by the monotonic clock; paused: what's left) */
static int t_running;

static void draw_digits(Widget *w, Surface *s, const char *text)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	BFont *f = big ? big : ui_font(1);
	int tw = font_width(f, text, -1);
	font_draw(f, s, w->x + (w->w - tw) / 2, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), C_TEXT, text, -1);
}

static double t_remaining(void)
{
	double r = t_running ? t_end - now_mono() : t_left;
	return r < 0 ? 0 : r;
}

static void draw_timer(Widget *w, Surface *s)
{
	double r = t_remaining();
	long sec = (long)(r + 0.999);
	char t[32];
	setf(t, sizeof t, "%02ld:%02ld:%02ld", sec / 3600, sec / 60 % 60, sec % 60);
	draw_digits(w, s, t);
}

static double t_set(void)
{
	return t_h->value * 3600.0 + t_m->value * 60.0 + t_s->value;
}

static void t_buttons(void)
{
	ui_set_text(t_start, t_running ? _("Pause") : _("Start"));
	t_h->disabled = t_m->disabled = t_s->disabled = t_running || t_left != t_set();
	ui_redraw(win);
}

static void t_tick(void *arg)
{
	(void)arg;
	if (!t_running)
		return;
	if (t_remaining() <= 0) {
		t_running = 0;
		t_left = t_set();
		t_buttons();
		ui_damage(t_disp);
		char t[64];
		long sec = (long)t_set();
		setf(t, sizeof t, _("%02ld:%02ld:%02ld have passed."), sec / 3600, sec / 60 % 60, sec % 60);
		ring(-1, _("Timer"), t);
		return;
	}
	ui_damage(t_disp);
	ui_timer(200, t_tick, NULL);
}

static void t_start_clicked(Widget *w)
{
	(void)w;
	if (t_running) {
		t_left = t_remaining();
		t_running = 0;
		ui_timer_cancel(t_tick, NULL);
	} else {
		if (t_left <= 0)
			t_left = t_set();
		if (t_left <= 0)
			return;
		t_end = now_mono() + t_left;
		t_running = 1;
		ui_timer_cancel(t_tick, NULL);
		ui_timer(200, t_tick, NULL);
	}
	t_buttons();
}

static void t_reset_clicked(Widget *w)
{
	(void)w;
	t_running = 0;
	ui_timer_cancel(t_tick, NULL);
	t_left = t_set();
	t_buttons();
	ui_damage(t_disp);
}

static void t_changed(Widget *w)
{
	(void)w;
	if (!t_running) {
		t_left = t_set();
		ui_damage(t_disp);
	}
}

/* ---------- the stopwatch ---------- */

static double s_start_at, s_before;   /* (running since; what ran before it was stopped) */
static int s_running, s_nlaps;
static double s_last_lap;

static double s_elapsed(void)
{
	return s_before + (s_running ? now_mono() - s_start_at : 0);
}

static void time_text(double t, char *out, size_t n)
{
	long cs = (long)(t * 100);
	setf(out, n, "%02ld:%02ld:%02ld%s%02ld", cs / 360000, cs / 6000 % 60, cs / 100 % 60, i18n_radix(), cs % 100);
}

static void draw_stopwatch(Widget *w, Surface *s)
{
	char t[48];
	time_text(s_elapsed(), t, sizeof t);
	draw_digits(w, s, t);
}

static void s_tick(void *arg)
{
	(void)arg;
	if (!s_running)
		return;
	if (shown && tabs->value == P_STOPWATCH)
		ui_damage(s_disp);
	ui_timer(40, s_tick, NULL);
}

static void s_buttons(void)
{
	ui_set_text(s_start, s_running ? _("Stop") : _("Start"));
	ui_set_text(s_lap, s_running ? _("Lap") : _("Reset"));
	s_lap->disabled = !s_running && s_elapsed() == 0;
	ui_redraw(win);
}

static void s_start_clicked(Widget *w)
{
	(void)w;
	if (s_running) {
		s_before = s_elapsed();
		s_running = 0;
		ui_timer_cancel(s_tick, NULL);
	} else {
		s_start_at = now_mono();
		s_running = 1;
		ui_timer_cancel(s_tick, NULL);
		ui_timer(40, s_tick, NULL);
	}
	s_buttons();
	ui_damage(s_disp);
}

static char **laps;

static void s_lap_clicked(Widget *w)
{
	(void)w;
	if (s_running) {   /* (a lap: its own time, and the total, newest at the top) */
		double tot = s_elapsed();
		char a[48], b[48], *row = NULL;
		time_text(tot - s_last_lap, a, sizeof a);
		time_text(tot, b, sizeof b);
		s_last_lap = tot;
		char **nl = realloc(laps, (size_t)(s_nlaps + 1) * sizeof *nl);
		if (!nl)
			return;
		laps = nl;
		if (asprintf(&row, "%d\t%s\t%s", s_nlaps + 1, a, b) < 0)
			return;
		memmove(laps + 1, laps, (size_t)s_nlaps * sizeof *laps);
		laps[0] = row;
		s_nlaps++;
	} else {   /* (Reset) */
		for (int i = 0; i < s_nlaps; i++)
			free(laps[i]);
		s_nlaps = 0;
		s_before = s_last_lap = 0;
	}
	ui_set_items(s_list, (const char *const *)laps, s_nlaps);
	s_list->value = -1;
	s_buttons();
	ui_damage(s_disp);
}

/* ---------- the window ---------- */

static int busy(void)   /* (something that needs it running: an alarm on, snoozed, ringing, or the timer going) */
{
	if (any_on() || t_running || snoozed_count > 0)
		return 1;
	for (int i = 0; i < 8; i++)
		if (rings[i].uw)
			return 1;
	return 0;
}

static void closing(UiWindow *uw)
{
	(void)uw;
	if (busy()) {   /* (hidden, still keeping time) */
		XUnmapWindow(dpy, win->xwin);
		shown = 0;
	} else
		ui_quit();
}

static void show_window(void)
{
	XMapRaised(dpy, win->xwin);
	shown = 1;
	ui_redraw(win);
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)state;
	if (sym == XK_Escape) {
		closing(uw);
		return 1;
	}
	return 0;
}

static int hook(XEvent *e)
{
	if (e->type == ClientMessage && e->xclient.message_type == a_show) {
		show_window();
		return 1;
	}
	return 0;
}

static void page_changed(Widget *w)
{
	(void)w;
	ui_redraw(win);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);   /* (the sound players: nothing to reap) */
	int background = argc > 1 && !strcmp(argv[1], "--background");
	ui_set_class("deskpad-clock");
	if (ui_init()) {
		fprintf(stderr, "deskpad-clock: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	a_me = XInternAtom(dpy, "_DESKPAD_CLOCK", False);
	a_show = XInternAtom(dpy, "_DESKPAD_CLOCK_SHOW", False);
	Window running = XGetSelectionOwner(dpy, a_me);
	if (running != None) {   /* (one's running: it shows itself) */
		if (!background) {
			XEvent e = {0};
			e.xclient.type = ClientMessage;
			e.xclient.window = running;
			e.xclient.message_type = a_show;
			e.xclient.format = 32;
			XSendEvent(dpy, running, False, NoEventMask, &e);
			XSync(dpy, False);
		}
		return 0;
	}
	load_alarms();
	if (background && !any_on())
		return 0;
	big = font_open(dpy, "Tahoma,DejaVu Sans,sans:pixelsize=40");
	win = ui_window(_("Alarms & Clock"), W, H, 1);
	if (!win)
		return 1;
	XSetSelectionOwner(dpy, a_me, win->xwin, CurrentTime);
	ui_event_hook(hook);
	ui_window_icon_named(win, "deskpad-clock");
	win->on_close = closing;
	win->on_key = on_key;
	tabs = ui_add(win, UI_TABS, 8, 8, W - 16, H - 16, "");
	const char *const names[] = {_("Alarm"), _("Timer"), _("Stopwatch")};
	ui_set_items(tabs, names, 3);
	tabs->on_change = page_changed;
	int px = 22, py = 42, pw = W - 44, ph = H - 16 - 42 - 14;
	/* Alarm */
	a_list = on(ui_add(win, UI_LIST, px, py, pw, ph - 36, ""), P_ALARM);
	a_list->view = UI_VIEW_DETAILS;
	a_list->full_row = 1;
	a_list->sort_col = -1;
	const char *const cols[] = {_("Time"), _("Name"), _("Repeats")};
	const int widths[] = {90, 140, 160}, right[] = {0, 0, 0};
	ui_list_columns(a_list, cols, widths, right, 3);
	a_list->checks = checks;
	a_list->on_check = alarm_ticked;
	a_list->on_change = alarm_chosen;
	a_list->on_activate = edit_clicked;
	a_list->value = -1;
	Widget *b = on(ui_add(win, UI_BUTTON, px, py + ph - 28, 90, 23, _("New...")), P_ALARM);
	b->on_change = new_clicked;
	a_edit = on(ui_add(win, UI_BUTTON, px + 96, py + ph - 28, 90, 23, _("Edit...")), P_ALARM);
	a_edit->on_change = edit_clicked;
	a_del = on(ui_add(win, UI_BUTTON, px + pw - 90, py + ph - 28, 90, 23, _("Delete")), P_ALARM);
	a_del->on_change = del_clicked;
	/* Timer */
	t_disp = on(ui_add(win, UI_CUSTOM, px, py, pw, 90, ""), P_TIMER);
	t_disp->draw = draw_timer;
	char hs[24][4], ms[60][4];
	const char *hi[24], *mi[60];
	for (int i = 0; i < 24; i++)
		setf(hs[i], sizeof hs[i], "%02d", i), hi[i] = hs[i];
	for (int i = 0; i < 60; i++)
		setf(ms[i], sizeof ms[i], "%02d", i), mi[i] = ms[i];
	const char *tl[3] = {_("Hours"), _("Minutes"), _("Seconds")};
	Widget **tc[3] = {&t_h, &t_m, &t_s};
	for (int i = 0; i < 3; i++) {
		int x = px + i * (pw / 3);
		on(ui_add(win, UI_LABEL, x, py + 104, pw / 3 - 10, 16, tl[i]), P_TIMER);
		*tc[i] = on(ui_add(win, UI_COMBO, x, py + 122, pw / 3 - 10, 21, ""), P_TIMER);
		ui_set_items(*tc[i], i ? mi : hi, i ? 60 : 24);
		(*tc[i])->on_change = t_changed;
	}
	t_h->value = 0, t_m->value = 5, t_s->value = 0;
	t_left = t_set();
	t_start = on(ui_add(win, UI_BUTTON, px, py + 162, 100, 25, _("Start")), P_TIMER);
	t_start->on_change = t_start_clicked;
	t_reset = on(ui_add(win, UI_BUTTON, px + 106, py + 162, 100, 25, _("Reset")), P_TIMER);
	t_reset->on_change = t_reset_clicked;
	/* Stopwatch */
	s_disp = on(ui_add(win, UI_CUSTOM, px, py, pw, 90, ""), P_STOPWATCH);
	s_disp->draw = draw_stopwatch;
	s_start = on(ui_add(win, UI_BUTTON, px, py + 102, 100, 25, _("Start")), P_STOPWATCH);
	s_start->on_change = s_start_clicked;
	s_lap = on(ui_add(win, UI_BUTTON, px + 106, py + 102, 100, 25, _("Reset")), P_STOPWATCH);
	s_lap->on_change = s_lap_clicked;
	s_list = on(ui_add(win, UI_LIST, px, py + 138, pw, ph - 138, ""), P_STOPWATCH);
	s_list->view = UI_VIEW_DETAILS;
	s_list->full_row = 1;
	s_list->sort_col = -1;
	const char *const lc[] = {_("Lap"), _("Time"), _("Total")};
	const int lw[] = {60, 150, 150}, lr[] = {1, 1, 1};
	ui_list_columns(s_list, lc, lw, lr, 3);
	fill_alarms();
	t_buttons();
	s_buttons();
	if (argc > 1 && !strcmp(argv[1], "--timer"))
		tabs->value = P_TIMER;
	else if (argc > 1 && !strcmp(argv[1], "--stopwatch"))
		tabs->value = P_STOPWATCH;
	win->focus = a_list;
	if (!background) {
		ui_show(win);
		shown = 1;
	}
	check_alarms(NULL);
	autostart(any_on());
	ui_run();
	return 0;
}
