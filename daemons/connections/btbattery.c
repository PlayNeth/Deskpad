/* How much battery a Bluetooth device has when BlueZ doesn't say: a controller tells it to the kernel, not to BlueZ. It's
 * UPower's word, which says when it changes too; when that has none (it isn't there), the kernel's own
 * (/sys/class/power_supply), looked at when it's asked for. Which device a battery is of is known by its Bluetooth address, that both have. */
#define _GNU_SOURCE
#include "conn.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define UP "org.freedesktop.UPower"
#define UP_PATH "/org/freedesktop/UPower"
#define UP_DEV UP ".Device"
#define MAX_LEVELS 32

static struct Level { char path[256], address[24]; int percent; } levels[MAX_LEVELS];   /* (percent: -1 while it isn't known) */
static int nlevels;
static void (*changed)(void);

/* a Bluetooth address, wherever it is in a text ("ps-controller-battery-a4:53:85:00:11:22") */
static int address_in(const char *s, char out[24])
{
	for (; strlen(s) >= 17; s++) {
		int k = 0;
		while (k < 17 && (k % 3 == 2 ? s[k] == ':' : isxdigit((unsigned char)s[k])))
			k++;
		if (k == 17) {
			snprintf(out, 24, "%.17s", s);
			return 1;
		}
	}
	return 0;
}

/* ---------- UPower ---------- */

static struct Level *level_of(const char *path)
{
	for (int i = 0; i < nlevels; i++)
		if (!strcmp(levels[i].path, path))
			return &levels[i];
	return NULL;
}

static void level_drop(const char *path)
{
	struct Level *l = level_of(path);
	if (l) {
		*l = levels[--nlevels];
		changed();
	}
}

static int up_got(sd_bus_message *r, void *ud, sd_bus_error *err)
{
	(void)err;
	char *path = ud, address[24] = "";
	double percent = 0;
	uint32_t state = 0;
	int present = 1, bad = sd_bus_message_is_method_error(r, NULL);
	if (!bad && sd_bus_message_enter_container(r, 'a', "{sv}") > 0)
		while (sd_bus_message_enter_container(r, 'e', "sv") > 0) {
			const char *key, *contents, *s;
			char t;
			if (sd_bus_message_read(r, "s", &key) < 0 || sd_bus_message_peek_type(r, &t, &contents) < 0)
				break;
			if ((!strcmp(key, "Serial") || !strcmp(key, "NativePath")) && !strcmp(contents, "s")) {
				if (sd_bus_message_read(r, "v", "s", &s) > 0)
					address_in(s, address);
			} else if (!strcmp(key, "Percentage") && !strcmp(contents, "d"))
				sd_bus_message_read(r, "v", "d", &percent);
			else if (!strcmp(key, "State") && !strcmp(contents, "u"))
				sd_bus_message_read(r, "v", "u", &state);
			else if (!strcmp(key, "IsPresent") && !strcmp(contents, "b"))
				sd_bus_message_read(r, "v", "b", &present);
			else
				sd_bus_message_skip(r, "v");
			sd_bus_message_exit_container(r);
		}
	int now = (int)(percent + 0.5);
	if (!present || (now <= 0 && !state))   /* (0 with nothing said of it is no level at all) */
		now = -1;
	if (bad || !*address)
		level_drop(path);
	else {
		struct Level *l = level_of(path);
		if (!l && nlevels < MAX_LEVELS) {
			l = &levels[nlevels++];
			snprintf(l->path, sizeof l->path, "%s", path);
			*l->address = 0;
		}
		if (l && (l->percent != now || strcmp(l->address, address))) {
			snprintf(l->address, sizeof l->address, "%s", address);
			l->percent = now;
			changed();
		}
	}
	free(path);
	return 1;
}

static void up_device(const char *path)
{
	sd_bus *b = bus_system();
	char *p = b ? strdup(path) : NULL;
	if (!p)
		return;
	if (sd_bus_call_method_async(b, NULL, UP, path, "org.freedesktop.DBus.Properties", "GetAll", up_got, p, "s", UP_DEV) < 0)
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
		level_drop(path);
	return 0;
}

static int up_changed(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *path = sd_bus_message_get_path(m);
	if (path && level_of(path))   /* (a laptop's own battery, always changing, isn't asked about) */
		up_device(path);
	return 0;
}

static int up_listed(sd_bus_message *r, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *path;
	if (sd_bus_message_is_method_error(r, NULL) || sd_bus_message_enter_container(r, 'a', "o") < 0)
		return 1;
	while (sd_bus_message_read(r, "o", &path) > 0)
		up_device(path);
	return 1;
}

static void up_owner(int here, void *arg)
{
	(void)arg;
	nlevels = 0;
	if (here && sd_bus_call_method_async(bus_system(), NULL, UP, UP_PATH, UP, "EnumerateDevices", up_listed, NULL, "") >= 0)
		bus_kick();
	changed();
}

void btbattery_start(void (*cb)(void))
{
	sd_bus *b = bus_system();
	if (changed || !b)
		return;
	changed = cb;
	sd_bus_match_signal(b, NULL, UP, UP_PATH, UP, "DeviceAdded", up_added, NULL);
	sd_bus_match_signal(b, NULL, UP, UP_PATH, UP, "DeviceRemoved", up_removed, NULL);
	sd_bus_match_signal(b, NULL, UP, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged", up_changed, NULL);
	bus_on_owner(UP, up_owner, NULL);
	up_owner(1, NULL);   /* (asked even if it isn't running: that starts it) */
}

/* ---------- the kernel's ---------- */

static int kernel_level(const char *address)
{
	const char *root = getenv("DESKPAD_SYSFS");
	char dir[PATH_MAX - 300], p[PATH_MAX], v[128], a[24];
	snprintf(dir, sizeof dir, "%s/sys/class/power_supply", root ? root : "");
	DIR *d = opendir(dir);
	struct dirent *de;
	int level = -1;
	while (d && level < 0 && (de = readdir(d))) {
		if (de->d_name[0] == '.')
			continue;
		int its = address_in(de->d_name, a) && !strcasecmp(a, address);
		snprintf(p, sizeof p, "%s/%s/device/uevent", dir, de->d_name);
		FILE *f = its ? NULL : fopen(p, "r");
		while (f && !its && fgets(v, sizeof v, f))
			its = !strncmp(v, "HID_UNIQ=", 9) && address_in(v + 9, a) && !strcasecmp(a, address);
		if (f)
			fclose(f);
		if (!its)
			continue;
		snprintf(p, sizeof p, "%s/%s/capacity", dir, de->d_name);
		first_line(p, v, sizeof v);
		if (isdigit((unsigned char)*v))
			level = atoi(v);
	}
	if (d)
		closedir(d);
	return level;
}

int btbattery_of(const char *address)
{
	for (int i = 0; i < nlevels; i++)
		if (levels[i].percent >= 0 && !strcasecmp(levels[i].address, address))
			return levels[i].percent;
	return kernel_level(address);
}
