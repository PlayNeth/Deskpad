/* The screens, as Display Properties left them (deskpad.conf [display], [night]):
 *   - at login, the custom resolutions added again (xrandr --newmode, --addmode) and each display's chosen
 *     resolution and refresh rate set again (the X server forgets them when it ends);
 *   - night light (ported from XControl's): warmer colors at night, through each display's gamma ramps
 *     (RandR), following the sun at the time zone's city (or a place of your own), or fixed hours, with a
 *     gradual change. */
#include "deskpad.h"
#include "util.h"

#include <X11/extensions/Xrandr.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ---------- the resolutions ---------- */

/* a line added to the command, when it fits (else it's left out whole) */
static void append(char *cmd, size_t n, size_t *k, const char *line)
{
	size_t l = strlen(line);
	if (*k + l < n) {
		memcpy(cmd + *k, line, l + 1);
		*k += l;
	}
}

/* a word that's safe in a shell line: letters, digits and . _ - + x @ : */
static int safe(const char *s)
{
	if (!*s)
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("._-+x@:", *s))
			return 0;
	return 1;
}

void display_restore(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	char cmd[8192];
	size_t k = 0;
	cmd[0] = 0;
	for (int i = 1; i <= 32; i++) {   /* custom.N = OUTPUT NAME CLOCK H HSS HSE HT V VSS VSE VT ±hsync ±vsync */
		char key[24], v[512], *w[16];
		snprintf(key, sizeof key, "custom.%d", i);
		snprintf(v, sizeof v, "%s", config_get(c, "display", key, ""));
		int n = 0;
		for (char *save = NULL, *t = strtok_r(v, " ", &save); t && n < 16; t = strtok_r(NULL, " ", &save))
			w[n++] = t;
		int ok = n == 13;
		for (int j = 0; j < n && ok; j++)
			ok = safe(w[j]);
		if (!ok)
			continue;
		char line[1400];
		snprintf(line, sizeof line,
		         "xrandr --newmode %s %s %s %s %s %s %s %s %s %s %s %s 2>/dev/null; xrandr --addmode %s %s 2>/dev/null; ",
		         w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[12], w[0], w[1]);
		append(cmd, sizeof cmd, &k, line);
	}
	/* mode.OUTPUT = WxH@RATE */
	char outs[16][64];
	int nouts = config_keys(c, "display", "mode.", outs, 16);
	for (int i = 0; i < nouts; i++) {
		char key[80], v[64];
		snprintf(key, sizeof key, "mode.%.63s", outs[i]);
		snprintf(v, sizeof v, "%.63s", config_get(c, "display", key, ""));
		char *at = strchr(v, '@');
		if (at)
			*at = 0;
		if (!safe(outs[i]) || !safe(v) || (at && !safe(at + 1)))
			continue;
		char line[1400];
		snprintf(line, sizeof line, "xrandr --output %s --mode %s%s%s 2>/dev/null; ", outs[i], v, at ? " --rate " : "",
		         at ? at + 1 : "");
		append(cmd, sizeof cmd, &k, line);
	}
	const char *mainly = config_get(c, "display", "main", "");   /* (the taskbar's) */
	if (safe(mainly)) {
		char line[1400];
		snprintf(line, sizeof line, "xrandr --output %.200s --primary 2>/dev/null; ", mainly);
		append(cmd, sizeof cmd, &k, line);
	}
	config_free(c);
	if (k)
		spawn(cmd);
}

/* ---------- night light ---------- */

static int night_last = -1;   /* (the temperature last set; -1: to be set again) */
static int night_touched;     /* (the gamma's been set by Deskpad: from then on, 6500 K when it's off) */
static long night_next;
static int night_off;         /* (not set: nothing to look at, till the settings are read again) */

void night_changed(void)
{
	night_last = -1, night_next = 0, night_off = 0;
}

/* (r, g, b) multipliers for a color temperature, 6500 K = (1, 1, 1): Tanner Helland's fit of the blackbody
   colors, normalized to D65 */
static void raw_white(double k, double *rgb)
{
	double t = k / 100.0;
	rgb[0] = t <= 66 ? 255.0 : 329.698727446 * pow(t - 60, -0.1332047592);
	rgb[1] = t <= 66 ? 99.4708025861 * log(t) - 161.1195681661 : 288.1221695283 * pow(t - 60, -0.0755148492);
	rgb[2] = t >= 66 ? 255.0 : t <= 19 ? 0.0 : 138.5177312231 * log(t - 10) - 305.0447927307;
	for (int i = 0; i < 3; i++)
		rgb[i] = fmax(0.0, fmin(255.0, rgb[i])) / 255.0;
}

static void whitepoint(int kelvin, double *mult)
{
	double ref[3], v[3];
	raw_white(6500, ref);
	raw_white(kelvin, v);
	for (int i = 0; i < 3; i++)
		mult[i] = fmin(1.0, v[i] / ref[i]);
}

static void apply_gamma(int kelvin)
{
	int ev, err;
	if (!XRRQueryExtension(dpy, &ev, &err))
		return;
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, root);
	if (!res)
		return;
	double mult[3];
	whitepoint(kelvin, mult);
	for (int i = 0; i < res->ncrtc; i++) {
		XRRCrtcInfo *info = XRRGetCrtcInfo(dpy, res, res->crtcs[i]);
		int on = info && info->mode;
		if (info)
			XRRFreeCrtcInfo(info);
		int size = on ? XRRGetCrtcGammaSize(dpy, res->crtcs[i]) : 0;
		if (size < 2)
			continue;
		XRRCrtcGamma *g = XRRAllocGamma(size);
		if (!g)
			continue;
		for (int j = 0; j < size; j++) {
			double v = (double)j / (size - 1) * 65535.0;
			g->red[j] = (unsigned short)lround(fmin(65535, v * mult[0]));
			g->green[j] = (unsigned short)lround(fmin(65535, v * mult[1]));
			g->blue[j] = (unsigned short)lround(fmin(65535, v * mult[2]));
		}
		XRRSetCrtcGamma(dpy, res->crtcs[i], g);
		XRRFreeGamma(g);
	}
	XRRFreeScreenResources(res);
	XFlush(dpy);
}

/* the time zone's city: zone1970.tab's "+DDMM[SS]+DDDMM[SS]" for TZ (or /etc/localtime's zone) */
static double dms(const char *s, int deg_digits, int len)
{
	int sign = s[0] == '-' ? -1 : 1, deg = 0, min = 0, sec = 0;
	for (int i = 1; i <= deg_digits; i++)
		deg = deg * 10 + (s[i] - '0');
	min = (s[deg_digits + 1] - '0') * 10 + (s[deg_digits + 2] - '0');
	if (len > deg_digits + 3)
		sec = (s[deg_digits + 3] - '0') * 10 + (s[deg_digits + 4] - '0');
	return sign * (deg + min / 60.0 + sec / 3600.0);
}

static int zone_location(double *lat, double *lon)
{
	static int known = -1;
	static double la, lo;
	if (known >= 0) {
		*lat = la, *lon = lo;
		return known;
	}
	known = 0;
	char tz[256] = "";
	const char *env = getenv("TZ");
	if (env && strchr(env, '/'))
		snprintf(tz, sizeof tz, "%s", env + (*env == ':'));
	else {
		char link[512];
		ssize_t n = readlink("/etc/localtime", link, sizeof link - 1);
		if (n > 0) {
			link[n] = 0;
			const char *z = strstr(link, "zoneinfo/");
			if (z)
				snprintf(tz, sizeof tz, "%s", z + 9);
		}
	}
	if (!*tz)
		return 0;
	static const char *const tabs[] = {"/usr/share/zoneinfo/zone1970.tab", "/usr/share/zoneinfo/zone.tab"};
	for (int t = 0; t < 2 && !known; t++) {
		FILE *f = fopen(tabs[t], "r");
		char line[512];
		while (f && !known && fgets(line, sizeof line, f)) {
			if (line[0] == '#')
				continue;
			char codes[64], coords[32], name[256];
			if (sscanf(line, "%63[^\t]\t%31[^\t]\t%255[^\t\n]", codes, coords, name) != 3 || strcmp(name, tz))
				continue;
			size_t len = strlen(coords);
			const char *second = coords + 1 + strcspn(coords + 1, "+-");
			int l1 = (int)(second - coords), l2 = (int)(len - (size_t)l1);
			if ((l1 == 5 || l1 == 7) && (l2 == 6 || l2 == 8)) {
				la = dms(coords, 2, l1), lo = dms(second, 3, l2);
				known = 1;
			}
		}
		if (f)
			fclose(f);
	}
	*lat = la, *lon = lo;
	return known;
}

/* the sun's elevation in degrees (NOAA's approximation) */
static double sun_elevation(time_t when, double lat, double lon)
{
	struct tm u;
	gmtime_r(&when, &u);
	double hour = u.tm_hour + u.tm_min / 60.0 + u.tm_sec / 3600.0;
	double g = 2 * M_PI / 365 * (u.tm_yday + (hour - 12) / 24);
	double eqtime = 229.18 * (0.000075 + 0.001868 * cos(g) - 0.032077 * sin(g) - 0.014615 * cos(2 * g) -
	                          0.040849 * sin(2 * g));
	double decl = 0.006918 - 0.399912 * cos(g) + 0.070257 * sin(g) - 0.006758 * cos(2 * g) + 0.000907 * sin(2 * g) -
	              0.002697 * cos(3 * g) + 0.00148 * sin(3 * g);
	double tst = hour * 60 + eqtime + 4 * lon, ha = (tst / 4 - 180) * M_PI / 180, la = lat * M_PI / 180;
	double cz = sin(la) * sin(decl) + cos(la) * cos(decl) * cos(ha);
	return 90 - acos(fmax(-1.0, fmin(1.0, cz))) * 180 / M_PI;
}

static int minutes_of(const char *hhmm, int fallback)
{
	int h, m;
	return sscanf(hhmm, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m : fallback;
}

/* 0 (day) .. 1 (night) by the schedule */
static double night_amount(const Config *c, time_t now)
{
	const char *mode = config_get(c, "night", "mode", "sun");
	if (!strcmp(mode, "always"))
		return 1.0;
	if (!strcmp(mode, "sun")) {
		double lat, lon;
		const char *a = config_get(c, "night", "latitude", ""), *o = config_get(c, "night", "longitude", "");
		if (*a && *o)
			lat = atof(a), lon = atof(o);
		else if (!zone_location(&lat, &lon))
			return 0.0;
		double e = sun_elevation(now, lat, lon);
		return fmax(0.0, fmin(1.0, (3.0 - e) / 9.0));   /* (as redshift: day above 3°, night below -6°) */
	}
	struct tm lt;
	localtime_r(&now, &lt);
	double t = lt.tm_hour * 60 + lt.tm_min + lt.tm_sec / 60.0;
	int start = minutes_of(config_get(c, "night", "start", "20:00"), 1200);
	int end = minutes_of(config_get(c, "night", "end", "07:00"), 420);
	int fade_m = config_int(c, "night", "fade_minutes", 30);
	double fade = fade_m > 0 ? fade_m : 0.001, len = fmod(end - start + 1440, 1440);
	double s = fmod(t - start + 1440, 1440);
	if (s < len)   /* (night: fading in during its first minutes) */
		return fade_m ? fmin(1.0, s / fade) : 1.0;
	double e = fmod(t - end + 1440, 1440);
	if (fade_m && e < fade)   /* (fading out after its end) */
		return fmax(0.0, fmin(1.0, len / fade) - e / fade);
	return 0.0;
}

int night_tick(void)
{
	if (night_off)
		return -1;
	long now = now_ms();
	if (now < night_next)
		return (int)(night_next - now);
	night_next = now + 30000;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int kelvin = 6500;
	night_off = !config_bool(c, "night", "enabled", 0);
	if (!night_off) {
		int night = config_int(c, "night", "night_temp", 3600), day = config_int(c, "night", "day_temp", 6500);
		night = night < 1500 ? 1500 : night > 6500 ? 6500 : night;
		day = day < 1500 ? 1500 : day > 6500 ? 6500 : day;
		kelvin = (int)lround(day + (night - day) * night_amount(c, time(NULL)));
	}
	config_free(c);
	/* (never touched: left as it is, for whatever else sets the gamma; once used, 6500 K when off) */
	if (kelvin != night_last && (night_touched || kelvin != 6500)) {
		apply_gamma(kelvin);
		night_touched = 1;
	}
	night_last = kelvin;
	return night_off ? -1 : 30000;
}
