/* The battery alarms (Power Options > Alarms): the computer's battery, and the batteries of wireless
 * controllers, mice, keyboards and headsets. A balloon when one runs low while it's in use, another when it's
 * critically low; for controllers, another when one has finished charging. Plugging it in takes the warning
 * away, and warns again the next time.
 *
 * The devices are UPower's (it tells when a level changes); without UPower, the kernel's batteries
 * (/sys/class/power_supply), looked at every minute. Settings: deskpad.conf [power] low_alarm, low_percent,
 * critical_alarm, critical_percent, device_alarms, charged_notice. */
#define _GNU_SOURCE
#include "evsound.h"
#include "notify.h"
#include "bus.h"
#include "config.h"
#include "i18n.h"
#include "pads.h"
#include "ui.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define UP "org.freedesktop.UPower"
#define UP_PATH "/org/freedesktop/UPower"
#define UP_DEV "org.freedesktop.UPower.Device"
#define MAX_DEVS 32
#define POLL_MS 60000

enum { K_SYSTEM, K_PAD, K_MOUSE, K_KEYBOARD, K_HEADSET, K_OTHER };
enum { S_UNKNOWN, S_CHARGING, S_DISCHARGING, S_FULL };

typedef struct {
	char id[256];        /* UPower's object path, or the power_supply folder */
	char name[128];
	int kind, percent, state;
	int warned;          /* 0, 1 low, 2 critical: what it's been warned of since it last charged */
	int charging;        /* (it was charging: when it's full, that's said once) */
	int seen;            /* (the kernel's: still there at the last look) */
} Dev;

static Dev devs[MAX_DEVS];
static int ndevs, use_upower;

/* ---------- the settings (read again when deskpad.conf changes) ---------- */

static struct { int low_on, low, crit_on, crit, devices, charged; } cfg;

static void settings(void)
{
	static struct timespec was;
	static int loaded;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	struct stat st;
	int have = stat(path, &st) == 0;
	if (loaded && have && st.st_mtim.tv_sec == was.tv_sec && st.st_mtim.tv_nsec == was.tv_nsec)
		return;
	loaded = 1;
	if (have)
		was = st.st_mtim;
	Config *c = config_load(path);
	cfg.low_on = config_bool(c, "power", "low_alarm", 1);
	cfg.low = config_int(c, "power", "low_percent", 20);
	cfg.crit_on = config_bool(c, "power", "critical_alarm", 1);
	cfg.crit = config_int(c, "power", "critical_percent", 10);
	cfg.devices = config_bool(c, "power", "device_alarms", 1);
	cfg.charged = config_bool(c, "power", "charged_notice", 1);
	config_free(c);
}

/* ---------- the alarms ---------- */

static const char *kind_icon(int kind, int level)
{
	switch (kind) {
	case K_SYSTEM: return level == 2 ? "battery-caution" : "battery-low";
	case K_PAD: return "input-gaming";
	case K_MOUSE: return "input-mouse";
	case K_KEYBOARD: return "input-keyboard";
	case K_HEADSET: return "audio-headset";
	}
	return "battery-low";
}

static const char *kind_name(int kind)
{
	switch (kind) {
	case K_PAD: return _("Your controller");
	case K_MOUSE: return _("Your mouse");
	case K_KEYBOARD: return _("Your keyboard");
	case K_HEADSET: return _("Your headset");
	}
	return _("A wireless device");
}

static void warn(Dev *d, int level)
{
	char title[160], body[512];
	const char *name = *d->name ? d->name : kind_name(d->kind);
	if (d->kind == K_SYSTEM) {
		snprintf(title, sizeof title, "%s", level == 2 ? _("Critical Battery Alarm") : _("Low Battery Alarm"));
		snprintf(body, sizeof body,
		         level == 2 ? _("The battery is critically low (%d%% remaining). Connect the computer to power "
		                        "now, or save your work.")
		                    : _("The battery is running low (%d%% remaining). Connect the computer to power "
		                        "soon."),
		         d->percent);
	} else {
		snprintf(title, sizeof title, "%s", level == 2 ? _("Battery very low") : _("Low battery"));
		snprintf(body, sizeof body,
		         level == 2 ? _("%s has %d%% battery left and will turn off soon. Charge it now.")
		                    : _("%s has %d%% battery left. Charge it soon."),
		         name, d->percent);
	}
	sound_event(level == 2 ? "battery_critical" : "battery_low");
	notify_send(title, body, kind_icon(d->kind, level), level == 2 ? URGENCY_CRITICAL : URGENCY_NORMAL, d->id);
}

static void check(Dev *d)
{
	settings();
	if (d->kind != K_SYSTEM && !cfg.devices) {
		d->warned = 0;
		return;
	}
	if (d->state == S_CHARGING || d->state == S_FULL) {
		if (d->warned)
			notify_withdraw(d->id);   /* (plugged in: the warning's done with) */
		d->warned = 0;
		if (d->state == S_FULL && d->charging && cfg.charged && d->kind == K_PAD) {
			char body[256];
			snprintf(body, sizeof body, _("%s is fully charged."), *d->name ? d->name : kind_name(d->kind));
			notify_send(_("Fully charged"), body, "input-gaming", URGENCY_LOW, d->id);
		}
		d->charging = d->state == S_CHARGING;
		return;
	}
	d->charging = 0;
	/* (in use: discharging, or a device that doesn't say; a level of 0 with nothing said is no level at all) */
	if (d->percent <= 0 && d->state == S_UNKNOWN)
		return;
	if (d->state == S_UNKNOWN && d->kind == K_SYSTEM)
		return;
	int level = cfg.crit_on && d->percent <= cfg.crit ? 2 : cfg.low_on && d->percent <= cfg.low ? 1 : 0;
	if (level > d->warned) {
		warn(d, level);
		d->warned = level;
	} else if (d->warned && d->percent > cfg.low + 5)
		d->warned = 0;   /* (new batteries in it) */
}

/* the tray icon: the computer's batteries together (laptops with two: their average) */
static void tray_update(void)
{
	int n = 0, sum = 0, chg = 0, all_full = 1;
	for (int i = 0; i < ndevs; i++)
		if (devs[i].kind == K_SYSTEM) {
			n++;
			sum += devs[i].percent;
			chg |= devs[i].state == S_CHARGING;
			all_full &= devs[i].state == S_FULL;
		}
	battery_tray_set(n > 0, n ? (sum + n / 2) / n : 0, chg, n && all_full);
}

static Dev *dev_get(const char *id)
{
	for (int i = 0; i < ndevs; i++)
		if (!strcmp(devs[i].id, id))
			return &devs[i];
	if (ndevs == MAX_DEVS)
		return NULL;
	Dev *d = &devs[ndevs++];
	memset(d, 0, sizeof *d);
	snprintf(d->id, sizeof d->id, "%s", id);
	return d;
}

static void dev_drop(const char *id)
{
	for (int i = 0; i < ndevs; i++)
		if (!strcmp(devs[i].id, id)) {   /* (its balloon stays: a controller that went flat says why) */
			devs[i] = devs[--ndevs];
			tray_update();
			return;
		}
}

/* ---------- UPower ---------- */

static int up_got(sd_bus_message *reply, void *ud, sd_bus_error *err)
{
	(void)err;
	char *path = ud;
	if (sd_bus_message_is_method_error(reply, NULL)) {
		free(path);
		return 1;
	}
	uint32_t type = 0, state = 0;
	double pct = 0;
	int supply = 0, present = 1;
	char model[128] = "";
	if (sd_bus_message_enter_container(reply, 'a', "{sv}") > 0) {
		while (sd_bus_message_enter_container(reply, 'e', "sv") > 0) {
			const char *key, *contents, *s;
			char t;
			if (sd_bus_message_read(reply, "s", &key) < 0 || sd_bus_message_peek_type(reply, &t, &contents) < 0)
				break;
			if (!strcmp(key, "Type") && !strcmp(contents, "u"))
				sd_bus_message_read(reply, "v", "u", &type);
			else if (!strcmp(key, "State") && !strcmp(contents, "u"))
				sd_bus_message_read(reply, "v", "u", &state);
			else if (!strcmp(key, "Percentage") && !strcmp(contents, "d"))
				sd_bus_message_read(reply, "v", "d", &pct);
			else if (!strcmp(key, "PowerSupply") && !strcmp(contents, "b"))
				sd_bus_message_read(reply, "v", "b", &supply);
			else if (!strcmp(key, "IsPresent") && !strcmp(contents, "b"))
				sd_bus_message_read(reply, "v", "b", &present);
			else if (!strcmp(key, "Model") && !strcmp(contents, "s") && sd_bus_message_read(reply, "v", "s", &s) > 0)
				snprintf(model, sizeof model, "%s", s);
			else
				sd_bus_message_skip(reply, "v");
			sd_bus_message_exit_container(reply);
		}
	}
	/* UPower's types: 2 battery, 5 mouse, 6 keyboard, 12 gaming input, 17 headset, 19 headphones; and line power,
	   UPSs, monitors... (no battery of their own to warn of) */
	int kind = type == 2 ? (supply ? K_SYSTEM : K_OTHER) : type == 12 ? K_PAD : type == 5 ? K_MOUSE : type == 6 ? K_KEYBOARD :
	           type == 17 || type == 19 ? K_HEADSET : K_OTHER;
	Dev *d = NULL;
	if (type == 0 || type == 1 || type == 3 || type == 4 || !present)
		dev_drop(path);
	else if ((d = dev_get(path))) {
		d->kind = kind;
		snprintf(d->name, sizeof d->name, "%s", model);
		d->percent = (int)(pct + 0.5);
		/* (1 charging, 2 discharging, 3 empty, 4 fully charged, 5 pending charge, 6 pending discharge) */
		d->state = state == 1 || state == 5 ? S_CHARGING : state == 2 || state == 3 || state == 6 ? S_DISCHARGING :
		           state == 4 ? S_FULL : S_UNKNOWN;
		check(d);
		tray_update();
	}
	free(path);
	return 1;
}

/* a device's properties, asked for without waiting (UPower that hangs would hang the balloons) */
static void up_device(const char *path)
{
	sd_bus *b = bus_system();
	char *p = b ? strdup(path) : NULL;
	if (!p)
		return;
	if (sd_bus_call_method_async(b, NULL, UP, path, "org.freedesktop.DBus.Properties", "GetAll", up_got, p, "s",
	                             UP_DEV) < 0)
		free(p);
	else
		bus_kick();
}

static int up_added(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *path;
	if (sd_bus_message_read(m, "o", &path) > 0)
		up_device(path);
	return 0;
}

static int up_removed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *path;
	if (sd_bus_message_read(m, "o", &path) > 0)
		dev_drop(path);
	return 0;
}

static int up_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *iface, *path = sd_bus_message_get_path(m);
	if (path && sd_bus_message_read(m, "s", &iface) > 0 && !strcmp(iface, UP_DEV) &&
	    strcmp(path, UP_PATH "/devices/DisplayDevice"))
		up_device(path);
	return 0;
}

static int upower_start(void)
{
	sd_bus *b = bus_system();
	sd_bus_message *reply = NULL;
	if (!b || sd_bus_call_method(b, UP, UP_PATH, UP, "EnumerateDevices", NULL, &reply, "") < 0)
		return 0;
	sd_bus_match_signal(b, NULL, UP, UP_PATH, UP, "DeviceAdded", up_added, NULL);
	sd_bus_match_signal(b, NULL, UP, UP_PATH, UP, "DeviceRemoved", up_removed, NULL);
	sd_bus_match_signal(b, NULL, UP, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged", up_changed, NULL);
	char **paths = NULL;
	if (sd_bus_message_read_strv(reply, &paths) >= 0)
		for (char **p = paths; p && *p; p++) {
			up_device(*p);
			free(*p);
		}
	free(paths);
	sd_bus_message_unref(reply);
	bus_kick();
	return 1;
}

/* ---------- the kernel's batteries (no UPower) ---------- */

static void read_line(const char *dir, const char *file, char *out, size_t n)
{
	char path[PATH_MAX];
	out[0] = 0;
	snprintf(path, sizeof path, "%s/%s", dir, file);
	FILE *f = fopen(path, "r");
	if (f && fgets(out, (int)n, f))
		out[strcspn(out, "\n")] = 0;
	if (f)
		fclose(f);
}

static void poll_sysfs(void *arg)
{
	(void)arg;
	Pad pads[PADS_MAX];
	int npads = -1;
	for (int i = 0; i < ndevs; i++)
		devs[i].seen = 0;
	DIR *dir = opendir("/sys/class/power_supply");
	struct dirent *de;
	while (dir && (de = readdir(dir))) {
		if (de->d_name[0] == '.')
			continue;
		char p[PATH_MAX], v[128];
		snprintf(p, sizeof p, "/sys/class/power_supply/%s", de->d_name);
		read_line(p, "type", v, sizeof v);
		if (strcmp(v, "Battery"))
			continue;
		read_line(p, "present", v, sizeof v);
		if (!strcmp(v, "0"))
			continue;
		Dev *d = dev_get(p);
		if (!d)
			continue;
		d->seen = 1;
		read_line(p, "scope", v, sizeof v);
		int device = !strcmp(v, "Device");
		read_line(p, "model_name", d->name, sizeof d->name);
		d->kind = device ? K_OTHER : K_SYSTEM;
		if (device) {   /* (a controller's: its name as the joystick has it) */
			char real[PATH_MAX], pr[PATH_MAX];
			if (npads < 0)
				npads = pads_find(pads, PADS_MAX);
			if (realpath(p, real)) {
				for (int i = 0; i < npads; i++)
					if (*pads[i].battery && realpath(pads[i].battery, pr) && !strcmp(pr, real)) {
						d->kind = K_PAD;
						snprintf(d->name, sizeof d->name, "%.127s", pads[i].name);
						break;
					}
			}
			if (d->kind == K_OTHER)
				d->kind = strcasestr(d->name, "mouse") ? K_MOUSE : strcasestr(d->name, "keyboard") ? K_KEYBOARD :
				          strcasestr(d->name, "head") ? K_HEADSET : strcasestr(d->name, "controller") ? K_PAD : K_OTHER;
		}
		read_line(p, "capacity", v, sizeof v);
		if (*v)
			d->percent = atoi(v);
		else {   /* (some say only roughly) */
			read_line(p, "capacity_level", v, sizeof v);
			d->percent = !strcmp(v, "Critical") ? 5 : !strcmp(v, "Low") ? 15 : !strcmp(v, "Normal") ? 50 :
			             !strcmp(v, "High") ? 80 : !strcmp(v, "Full") ? 100 : 0;
		}
		read_line(p, "status", v, sizeof v);
		d->state = !strcmp(v, "Charging") ? S_CHARGING : !strcmp(v, "Discharging") ? S_DISCHARGING :
		           !strcmp(v, "Full") ? S_FULL : S_UNKNOWN;
		check(d);
	}
	if (dir)
		closedir(dir);
	for (int i = 0; i < ndevs; i++)
		if (!devs[i].seen)   /* (disconnected) */
			devs[i--] = devs[--ndevs];
	tray_update();
	ui_timer(POLL_MS, poll_sysfs, NULL);
}

void battery_start(void)
{
	settings();
	use_upower = upower_start();
	if (!use_upower)
		poll_sysfs(NULL);
}
