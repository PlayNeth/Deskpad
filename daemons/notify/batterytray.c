/* The battery's tray icon (Windows' power meter by the clock): how full the computer's batteries are, a bolt
 * while they charge; its tooltip says how much is left, and a click opens Power Options. Shown while the
 * computer has a battery, unless Power Options > Advanced turns it off (deskpad.conf [power] battery_icon). */
#define _GNU_SOURCE
#include "notify.h"
#include "config.h"
#include "i18n.h"
#include "ui.h"
#include "sys.h"

#include <stdio.h>

static Atom a_me;
static int present, percent, charging, full, enabled = -1;

static int wanted(void)
{
	if (enabled < 0) {
		char path[1024];
		config_path(path, sizeof path, "deskpad.conf");
		Config *c = config_load(path);
		enabled = config_bool(c, "power", "battery_icon", 1);
		config_free(c);
	}
	return enabled && present;
}

static void draw(Surface *s)
{
	Display *dpy = ui_display();
	Pixmap d = s->pm;
	GC gc = draw_gc();
	/* an upright battery: its body, the cap on top, filled from the bottom (red when low) */
	const RGB green = {0, 160, 0}, red = {210, 0, 0}, yellow = {255, 220, 0};
	int bx = 4, by = 3, bw = 8, bh = 12;
	fill(d, bx + 2, by - 2, bw - 4, 2, C_DKSHADOW);
	fill(d, bx + 1, by + 1, bw - 2, bh - 2, C_WINDOW);
	int level = (bh - 2) * (percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100;
	if (percent > 0 && level < 1)
		level = 1;
	fill(d, bx + 1, by + bh - 1 - level, bw - 2, level, percent <= 10 && !charging ? red : green);
	XSetForeground(dpy, gc, pixel(C_DKSHADOW));
	drect(d, gc, bx, by, bw - 1, bh - 1);
	if (charging) {   /* (a bolt across it) */
		XPoint bolt[] = {{10, 2}, {5, 9}, {8, 9}, {6, 15}, {12, 7}, {9, 7}, {12, 2}, {10, 2}};
		XSetForeground(dpy, gc, pixel(yellow));
		dpoly(d, gc, bolt, 7, 1);
		XSetForeground(dpy, gc, pixel(C_TEXT));
		dpoly(d, gc, bolt, 8, 0);
	}
}

static void tip(char *t, size_t n)
{
	if (full)
		snprintf(t, n, _("Fully charged (%d%%)"), percent);
	else if (charging)
		snprintf(t, n, _("Charging (%d%%)"), percent);
	else
		snprintf(t, n, _("%d%% remaining"), percent);
}

static void press(XButtonEvent *b)
{
	if (b->button == 1 || b->button == 3)   /* (Power Options) */
		sys_spawn((char *const[]){"deskpad-control", "power", NULL});
}

static TrayIcon meter = {
	.name = "deskpad-battery", .draw = draw, .tip = tip, .press = press,
};

static void update(void)
{
	meter.title = _("Power Meter");
	trayicon_show(&meter, wanted());
}

void battery_tray_set(int has, int pct, int is_charging, int is_full)
{
	if (!a_me)
		a_me = XInternAtom(ui_display(), "_DESKPAD_NOTIFY", False);
	if (has == present && pct == percent && is_charging == charging && is_full == full)
		return;
	present = has, percent = pct, charging = is_charging, full = is_full;
	update();
}

int battery_tray_event(XEvent *e)
{
	if (a_me && e->type == ClientMessage && e->xclient.message_type == a_me) {
		enabled = -1;   /* (Power Options changed: whether to show it) */
		update();
		return 0;   /* (the others in this program want to know of it too) */
	}
	return trayicon_event(&meter, e);
}
