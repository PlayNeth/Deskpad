/* Keep Awake: while it's on, no screen saver comes up, the screen isn't turned off, and the computer doesn't stand by
 * or hibernate for being left alone. Turned on in the Action Center, until it's turned off or for some hours; a cup
 * of coffee by the clock shows it's on, and a click on that turns it off. What's asked for by hand (locking, standing
 * by) and what closing a laptop's lid does stay as they are.
 * Deskpad itself does the holding back (src/power.c): it's on for as long as this program owns the selection
 * _DESKPAD_KEEP_AWAKE (which it does too, without the cup, while a program asks for the screen to stay on: holds.c). So
 * it can't outlast this program, nor the session. */
#define _GNU_SOURCE
#include "notify.h"
#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "ui.h"

#include <stdio.h>
#include <time.h>

enum { M_ALWAYS = 1, M_HOURS, M_OFF = 100 };   /* (M_HOURS + n: for n hours) */

static int on, hours;    /* (hours: how long it was turned on for; 0: until it's turned off) */
static long long until;  /* (when it ends, on the clock below; 0: when it's turned off) */

static long long up_s(void)   /* (the time the computer's been on, asleep too: an hour is an hour, whatever the clock's set to) */
{
	struct timespec t;
	clock_gettime(CLOCK_BOOTTIME, &t);
	return t.tv_sec;
}

/* the selection held while it's on, or while some program asks for the same (holds.c) */
static int held;

static void hold(void)
{
	static int owned;
	Display *dpy = ui_display();
	if (owned == (on || held))
		return;
	owned = on || held;
	XSetSelectionOwner(dpy, XInternAtom(dpy, "_DESKPAD_KEEP_AWAKE", False), owned ? notify_owner()->xwin : None, CurrentTime);
	XFlush(dpy);
}

void keepawake_held(int want)
{
	held = want;
	hold();
}

static void draw(Surface *s)
{
	icons_show(s, "deskpad-awake", 0, 0, TRAYICON);
}

static void tip(char *t, size_t n)
{
	if (!until) {
		snprintf(t, n, "%s", _("Keep Awake is on. Click to turn it off."));
		return;
	}
	char path[1024], at[40];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	time_t end = time(NULL) + (time_t)(until - up_s());
	struct tm tm;
	localtime_r(&end, &tm);
	i18n_clock(at, sizeof at, &tm, config_bool(c, "taskbar", "clock_24h", 1));   /* (as the taskbar's clock has it) */
	config_free(c);
	/* TRANSLATORS: %s: the time it ends (15:07) */
	snprintf(t, n, _("Keep Awake is on until %s. Click to turn it off."), at);
}

static void chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id == M_OFF)
		keepawake_set(0, 0);
	else if (id == M_ALWAYS)
		keepawake_set(1, 0);
	else if (id > M_HOURS)
		keepawake_set(1, id - M_HOURS);
}

void keepawake_menu(int x_root, int y_root)
{
	static char label[3][64];
	static const int h[3] = {1, 2, 4};
	UiMenuItem m[6] = {{.label = _("Until I Turn It Off"), .id = M_ALWAYS, .radio = 1, .checked = on && !hours}};
	for (int i = 0; i < 3; i++) {
		snprintf(label[i], sizeof label[i], P_("For %d Hour", "For %d Hours", h[i]), h[i]);
		m[1 + i] = (UiMenuItem){.label = label[i], .id = M_HOURS + h[i], .radio = 1, .checked = on && hours == h[i]};
	}
	m[4] = (UiMenuItem){.separator = 1};
	m[5] = (UiMenuItem){.label = _("Turn Off"), .id = M_OFF, .disabled = !on};
	ui_menu(notify_owner(), m, 6, x_root, y_root, chosen);
}

static void press(XButtonEvent *b)
{
	if (b->button == 1)
		keepawake_set(0, 0);
	else if (b->button == 3)
		keepawake_menu(b->x_root, b->y_root);
}

static TrayIcon cup = {
	.name = "deskpad-awake", .draw = draw, .tip = tip, .press = press,
};

static void ends(void *arg)   /* (looked at once a minute at the least: this timer stands still while the computer sleeps) */
{
	(void)arg;
	long long left = until - up_s();
	if (left <= 0)
		keepawake_set(0, 0);
	else
		ui_timer(left > 60 ? 60000 : (int)left * 1000, ends, NULL);
}

void keepawake_set(int want, int for_hours)
{
	ui_timer_cancel(ends, NULL);
	on = want, hours = want ? for_hours : 0;
	until = hours ? up_s() + hours * 3600LL : 0;
	hold();
	cup.title = _("Keep Awake");
	trayicon_show(&cup, on);
	if (until)
		ends(NULL);
	center_awake_changed();
	XFlush(ui_display());
}

int keepawake_on(void)
{
	return on;
}

int keepawake_event(XEvent *e)
{
	return trayicon_event(&cup, e);
}
