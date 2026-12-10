/* Game controllers: see pads.h. The kernel gives a PlayStation controller three input devices (the gamepad,
 * its motion sensors, its touchpad), LEDs for the light bar (DualShock 4: inputN:red/green/blue/global;
 * DualSense: inputN:rgb:indicator, and inputN:white:player-1..5), and a battery. */
#define _GNU_SOURCE
#include "pads.h"
#include "config.h"

#include <dirent.h>
#include <glob.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static void read_line(const char *path, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen(path, "r");
	if (f && fgets(out, (int)n, f))
		out[strcspn(out, "\n")] = 0;
	if (f)
		fclose(f);
}

static int by_js(const void *a, const void *b)
{
	const Pad *x = a, *y = b;
	size_t lx = strlen(x->js), ly = strlen(y->js);
	return lx != ly ? (lx < ly ? -1 : 1) : strcmp(x->js, y->js);   /* (js2 before js10) */
}

/* the HID device a joystick belongs to: Sony's DualShock 4 (05c4, 09cc, 0ba0) or DualSense (0ce6, 0df2) */
static void playstation(Pad *p, const char *input_dir)
{
	char real[PATH_MAX];
	if (!realpath(input_dir, real))
		return;
	/* .../XXXX:054C:0CE6.000N/input/inputM: two folders up is the HID device */
	char hid[PATH_MAX];
	snprintf(hid, sizeof hid, "%s", real);
	for (int up = 0; up < 2; up++) {
		char *s = strrchr(hid, '/');
		if (s)
			*s = 0;
	}
	const char *base = strrchr(hid, '/');
	base = base ? base + 1 : hid;
	unsigned bus, vendor, product;
	if (sscanf(base, "%4x:%4x:%4x.", &bus, &vendor, &product) != 3 || vendor != 0x054c)
		return;
	if (product != 0x05c4 && product != 0x09cc && product != 0x0ba0 && product != 0x0ce6 && product != 0x0df2)
		return;
	char drv[PATH_MAX], link[PATH_MAX + 16];
	snprintf(link, sizeof link, "%s/driver", hid);
	if (!realpath(link, drv) || (!strstr(drv, "/playstation") && !strstr(drv, "/sony")))
		return;
	p->playstation = 1;
	p->dualsense = product == 0x0ce6 || product == 0x0df2;
	p->bluetooth = bus == 5;
	char pat[PATH_MAX + 32];
	glob_t g;
	const char *input = strrchr(real, '/');
	snprintf(pat, sizeof pat, "/sys/class/leds/%s:*", input ? input + 1 : real);
	if (glob(pat, 0, NULL, &g) == 0) {
		static const char *const colors[4] = {"red", "green", "blue", "global"};
		for (size_t i = 0; i < g.gl_pathc; i++) {
			const char *n = strchr(strrchr(g.gl_pathv[i], '/'), ':') + 1;
			for (int c = 0; c < 4; c++)
				if (!strcmp(n, colors[c]))
					snprintf(p->leds[c], sizeof p->leds[c], "%s", g.gl_pathv[i]);
			if (!strcmp(n, "rgb:indicator")) {
				snprintf(p->leds[0], sizeof p->leds[0], "%s", g.gl_pathv[i]);
				p->rgb = 1;
			}
			int k;
			if (sscanf(n, "white:player-%d", &k) == 1 && k >= 1 && k <= 5) {
				snprintf(p->players[k - 1], sizeof p->players[0], "%s", g.gl_pathv[i]);
				p->nplayers++;
			}
		}
		globfree(&g);
	}
	snprintf(pat, sizeof pat, "%s/power_supply/*", hid);
	if (glob(pat, 0, NULL, &g) == 0) {
		snprintf(p->battery, sizeof p->battery, "%s", g.gl_pathv[0]);
		globfree(&g);
	}
}

int pads_find(Pad *out, int max)
{
	int n = 0;
	DIR *d = opendir("/sys/class/input");
	struct dirent *de;
	while (d && (de = readdir(d)) && n < max) {
		if (strncmp(de->d_name, "js", 2))
			continue;
		Pad *p = &out[n];
		memset(p, 0, sizeof *p);
		char dir[300], path[400];
		snprintf(dir, sizeof dir, "/sys/class/input/%s/device", de->d_name);
		snprintf(path, sizeof path, "%s/name", dir);
		read_line(path, p->name, sizeof p->name);
		snprintf(p->js, sizeof p->js, "/dev/input/%.20s", de->d_name);
		snprintf(path, sizeof path, "%s/uniq", dir);
		read_line(path, p->key, sizeof p->key);
		if (!*p->key)
			snprintf(p->key, sizeof p->key, "%s", p->js);
		playstation(p, dir);
		n++;
	}
	if (d)
		closedir(d);
	qsort(out, (size_t)n, sizeof *out, by_js);
	return n;
}

int pads_battery(const Pad *p, char *status, int n)
{
	status[0] = 0;
	if (!*p->battery)
		return -1;
	char path[400], v[32];
	snprintf(path, sizeof path, "%s/status", p->battery);
	read_line(path, status, (size_t)n);
	snprintf(path, sizeof path, "%s/capacity", p->battery);
	read_line(path, v, sizeof v);
	return *v ? atoi(v) : -1;
}

static int led_files(const Pad *p, char files[][340], int max)
{
	int n = 0;
	if (p->rgb) {
		snprintf(files[n++], 340, "%s/multi_intensity", p->leds[0]);
		snprintf(files[n++], 340, "%s/brightness", p->leds[0]);
		return n;
	}
	for (int i = 0; i < 4 && n < max; i++)
		if (*p->leds[i])
			snprintf(files[n++], 340, "%s/brightness", p->leds[i]);
	return n;
}

int pads_lightbar_writable(const Pad *p)
{
	char files[4][340];
	int n = led_files(p, files, 4);
	for (int i = 0; i < n; i++)
		if (access(files[i], W_OK) != 0)
			return 0;
	return n > 0;
}

static int write_value(const char *path, const char *v)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;
	int ok = fputs(v, f) >= 0;
	return fclose(f) == 0 && ok ? 0 : -1;
}

int pads_set_lightbar(const Pad *p, const char *color, int brightness)
{
	unsigned r, g, b;
	if (!pads_lightbar_writable(p) || sscanf(color, "#%2x%2x%2x", &r, &g, &b) != 3)
		return -1;
	if (brightness < 0)
		brightness = 0;
	if (brightness > 100)
		brightness = 100;
	char v[48], path[340];
	if (p->rgb) {   /* (the DualSense: the color, then the whole LED's brightness) */
		snprintf(v, sizeof v, "%u %u %u", r, g, b);
		snprintf(path, sizeof path, "%s/multi_intensity", p->leds[0]);
		int bad = write_value(path, v);
		snprintf(v, sizeof v, "%d", (r || g || b) ? (255 * brightness + 50) / 100 : 0);
		snprintf(path, sizeof path, "%s/brightness", p->leds[0]);
		return bad | write_value(path, v);
	}
	unsigned c[3] = {r, g, b};
	int bad = 0;
	for (int i = 0; i < 3; i++) {
		snprintf(v, sizeof v, "%u", (c[i] * (unsigned)brightness + 50) / 100);
		snprintf(path, sizeof path, "%s/brightness", p->leds[i]);
		bad |= *p->leds[i] ? write_value(path, v) : 0;
	}
	if (*p->leds[3]) {
		snprintf(path, sizeof path, "%s/brightness", p->leds[3]);
		bad |= write_value(path, brightness > 0 && (r || g || b) ? "1" : "0");
	}
	return bad;
}

int pads_set_player(const Pad *p, int player)
{
	static const char patterns[5][5] = {{0, 0, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 1, 0, 1, 0}, {1, 0, 1, 0, 1}, {1, 1, 0, 1, 1}};
	if (p->nplayers != 5 || player < 0 || player > 4)
		return -1;
	int bad = 0;
	for (int i = 0; i < 5; i++) {
		char path[340];
		snprintf(path, sizeof path, "%s/brightness", p->players[i]);
		bad |= write_value(path, patterns[player][i] ? "1" : "0");
	}
	return bad;
}

void pads_apply_saved(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	const char *color = config_get(c, "controllers", "lightbar", NULL), *pl = config_get(c, "controllers", "player_lights", NULL);
	int bright = config_int(c, "controllers", "brightness", 60);
	Pad pads[PADS_MAX];
	int n = (color || pl) ? pads_find(pads, PADS_MAX) : 0, player = 0;
	for (int i = 0; i < n; i++) {
		if (!pads[i].playstation)
			continue;
		player++;
		if (color)
			pads_set_lightbar(&pads[i], color, bright);
		if (pl && pads[i].dualsense)
			pads_set_player(&pads[i], !strcmp(pl, "off") ? 0 : !strcmp(pl, "auto") ? (player > 4 ? 4 : player) : atoi(pl));
	}
	config_free(c);
}
