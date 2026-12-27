/* The controller service's settings: see padcfg.h. */
#define _GNU_SOURCE
#include "padcfg.h"
#include "config.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

const char *const padcfg_sources[PS_NSOURCES] = {
    "cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2", "l3", "r3", "share", "options", "ps", "touchpad",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right", "paddle_left", "paddle_right", "fn_left", "fn_right",
    "touch_left", "touch_right", "touch_tl", "touch_tr", "touch_bl", "touch_br", "swipe_up", "swipe_down",
    "swipe_left", "swipe_right"};
const char *const padcfg_targets[XB_NTARGETS] = {
    "a", "b", "x", "y", "lb", "rb", "lt", "rt", "ls", "rs", "back", "start", "guide", "dpad_up", "dpad_down",
    "dpad_left", "dpad_right", "none"};

static const unsigned char default_map[PS_NSOURCES] = {
    XB_A, XB_B, XB_X, XB_Y, XB_LB, XB_RB, XB_LT, XB_RT, XB_LS, XB_RS, XB_BACK, XB_START, XB_GUIDE, XB_NONE,
    XB_DPAD_UP, XB_DPAD_DOWN, XB_DPAD_LEFT, XB_DPAD_RIGHT, XB_NONE, XB_NONE, XB_NONE, XB_NONE,
    XB_BACK, XB_START, XB_NONE, XB_NONE, XB_NONE, XB_NONE, XB_NONE, XB_NONE, XB_NONE, XB_NONE};

static const char *const outputs[] = {"off", "mouse", "stick"};
static const char *const modes[] = {"always", "hold", "toggle", "hold_off"};
static const char *const spaces[] = {"player", "yaw", "roll"};
static const char *const trig_modes[] = {"off", "resistance", "weapon", "vibration"};
static const char *const clicks[] = {"whole", "halves", "corners"};
static const char *const tsticks[] = {"off", "left", "right"};
#define N(a) ((int)(sizeof a / sizeof *a))

void padcfg_layout_defaults(PadLayout *l)
{
	memset(l, 0, sizeof *l);
	memcpy(l->map, default_map, sizeof l->map);
	l->gyro = (PadGyro){GYRO_OFF, GYRO_HOLD, PS_L2, SPACE_PLAYER, 12.0, 180, 15, 0, 0, 1};
	for (int i = 0; i < 2; i++)
		l->trig[i] = (PadTrigger){TRIG_OFF, 3, 6, 5, 30};
	l->touch = (PadTouch){CLICK_WHOLE, 0, TSTICK_OFF};
}

static int pick(const char *v, const char *const *names, int n, int fallback)
{
	for (int i = 0; v && i < n; i++)
		if (!strcmp(v, names[i]))
			return i;
	return fallback;
}

static void read_layout(const Config *cf, const char *sec, PadLayout *l)
{
	padcfg_layout_defaults(l);
	const char *m = config_get(cf, sec, "map", "");
	char item[64];
	for (const char *p = m; *p;) {   /* ("cross:a circle:b ...") */
		size_t n = strcspn(p, " ,");
		snprintf(item, sizeof item, "%.*s", (int)(n < sizeof item ? n : sizeof item - 1), p);
		char *colon = strchr(item, ':');
		if (colon) {
			*colon = 0;
			int s = pick(item, padcfg_sources, PS_NSOURCES, -1), t = pick(colon + 1, padcfg_targets, XB_NTARGETS, -1);
			if (s >= 0 && t >= 0)
				l->map[s] = (unsigned char)t;
		}
		p += n;
		p += strspn(p, " ,");
	}
	PadGyro *g = &l->gyro;
	g->output = pick(config_get(cf, sec, "gyro_output", NULL), outputs, N(outputs), g->output);
	g->mode = pick(config_get(cf, sec, "gyro_mode", NULL), modes, N(modes), g->mode);
	const char *b = config_get(cf, sec, "gyro_button", NULL);
	g->button = b && !strcmp(b, "touch") ? PS_TOUCH : pick(b, padcfg_sources, PS_NBUTTONS, g->button);
	g->space = pick(config_get(cf, sec, "gyro_space", NULL), spaces, N(spaces), g->space);
	const char *s = config_get(cf, sec, "gyro_sens", NULL);
	if (s) {
		double v = strtod(s, NULL);
		g->sens = v > 60 ? 60 : v >= 0.5 ? v : 0.5;   /* (what's no number at all too: "nan" is one to strtod) */
	}
	g->stick_speed = clampi(config_int(cf, sec, "gyro_stick_speed", g->stick_speed), 30, 720);
	g->stick_dz = clampi(config_int(cf, sec, "gyro_stick_dz", g->stick_dz), 0, 50);
	g->invert_x = config_bool(cf, sec, "gyro_invert_x", g->invert_x);
	g->invert_y = config_bool(cf, sec, "gyro_invert_y", g->invert_y);
	g->auto_cal = config_bool(cf, sec, "gyro_auto_cal", g->auto_cal);
	static const char *const tk[2] = {"l2", "r2"};
	for (int i = 0; i < 2; i++) {   /* ("resistance 3 6 5 30": the mode, from, to, strength, frequency) */
		const char *v = config_get(cf, sec, tk[i], NULL);
		char mode[32];
		PadTrigger *t = &l->trig[i];
		if (v && sscanf(v, "%31s %d %d %d %d", mode, &t->start, &t->end, &t->strength, &t->frequency) >= 1)
			t->mode = pick(mode, trig_modes, N(trig_modes), TRIG_OFF);
		t->start = clampi(t->start, 0, 9), t->end = clampi(t->end, 1, 9);
		t->strength = clampi(t->strength, 1, 8), t->frequency = clampi(t->frequency, 1, 255);
	}
	l->touch.click = pick(config_get(cf, sec, "touch_click", NULL), clicks, N(clicks), l->touch.click);
	l->touch.swipes = config_bool(cf, sec, "touch_swipes", l->touch.swipes);
	l->touch.stick = pick(config_get(cf, sec, "touch_stick", NULL), tsticks, N(tsticks), l->touch.stick);
	snprintf(l->match, sizeof l->match, "%s", config_get(cf, sec, "match", ""));
}

static void path(char *out, size_t n)
{
	config_path(out, n, "controllers.conf");
}

void padcfg_load(PadConfig *c)
{
	char p[1024];
	path(p, sizeof p);
	Config *cf = config_load(p);
	memset(c, 0, sizeof *c);
	c->enabled = config_bool(cf, "service", "enabled", 0);
	c->emulate = strcmp(config_get(cf, "service", "emulate", "xbox360"), "off") != 0;
	c->hide_real = config_bool(cf, "service", "hide_real", 1);
	c->touchpad_mouse = config_bool(cf, "service", "touchpad_mouse", 0);
	c->bt_poll_ms = clampi(config_int(cf, "service", "bt_poll_ms", 1), 0, 16);
	read_layout(cf, "layout", &c->def);
	const char *secs[128];
	int n = config_sections(cf, secs, 128);
	for (int i = 0; i < n && c->nlayouts < PADCFG_LAYOUTS; i++) {
		if (strncasecmp(secs[i], "layout ", 7) || !secs[i][7])
			continue;
		PadLayout *l = &c->layouts[c->nlayouts++];
		read_layout(cf, secs[i], l);
		snprintf(l->name, sizeof l->name, "%s", secs[i] + 7);
	}
	config_free(cf);
}

static void write_layout(Config *cf, const char *sec, const PadLayout *l, int named)
{
	char map[PS_NSOURCES * 24] = "";
	size_t n = 0;
	for (int i = 0; i < PS_NSOURCES; i++)
		n += (size_t)snprintf(map + n, sizeof map - n, "%s%s:%s", i ? " " : "", padcfg_sources[i],
		                      padcfg_targets[l->map[i] < XB_NTARGETS ? l->map[i] : XB_NONE]);
	if (named)
		config_set(cf, sec, "match", l->match);
	config_set(cf, sec, "map", map);
	const PadGyro *g = &l->gyro;
	config_set(cf, sec, "gyro_output", outputs[g->output]);
	config_set(cf, sec, "gyro_mode", modes[g->mode]);
	config_set(cf, sec, "gyro_button", g->button == PS_TOUCH ? "touch" : padcfg_sources[g->button]);
	config_set(cf, sec, "gyro_space", spaces[g->space]);
	char v[64];
	snprintf(v, sizeof v, "%g", g->sens);
	config_set(cf, sec, "gyro_sens", v);
	config_set_int(cf, sec, "gyro_stick_speed", g->stick_speed);
	config_set_int(cf, sec, "gyro_stick_dz", g->stick_dz);
	config_set_bool(cf, sec, "gyro_invert_x", g->invert_x);
	config_set_bool(cf, sec, "gyro_invert_y", g->invert_y);
	config_set_bool(cf, sec, "gyro_auto_cal", g->auto_cal);
	static const char *const tk[2] = {"l2", "r2"};
	for (int i = 0; i < 2; i++) {
		const PadTrigger *t = &l->trig[i];
		snprintf(v, sizeof v, "%s %d %d %d %d", trig_modes[t->mode], t->start, t->end, t->strength, t->frequency);
		config_set(cf, sec, tk[i], v);
	}
	config_set(cf, sec, "touch_click", clicks[l->touch.click]);
	config_set_bool(cf, sec, "touch_swipes", l->touch.swipes);
	config_set(cf, sec, "touch_stick", tsticks[l->touch.stick]);
}

int padcfg_save(const PadConfig *c)
{
	char p[1024];
	path(p, sizeof p);
	/* (written anew: layouts that were deleted go with the old file) */
	Config *cf = config_load("/dev/null");
	config_set_bool(cf, "service", "enabled", c->enabled);
	config_set(cf, "service", "emulate", c->emulate ? "xbox360" : "off");
	config_set_bool(cf, "service", "hide_real", c->hide_real);
	config_set_bool(cf, "service", "touchpad_mouse", c->touchpad_mouse);
	config_set_int(cf, "service", "bt_poll_ms", c->bt_poll_ms);
	write_layout(cf, "layout", &c->def, 0);
	for (int i = 0; i < c->nlayouts; i++) {
		char sec[96];
		snprintf(sec, sizeof sec, "layout %s", c->layouts[i].name);
		write_layout(cf, sec, &c->layouts[i], 1);
	}
	int r = config_save(cf, p);
	config_free(cf);
	return r;
}

const PadLayout *padcfg_layout(const PadConfig *c, int i)
{
	return i >= 0 && i < c->nlayouts ? &c->layouts[i] : &c->def;
}

int padcfg_matches(const char *patterns, char names[][128], int n)
{
	char pat[256];
	for (const char *p = patterns; p && *p;) {
		size_t len = strcspn(p, ",");
		const char *s = p, *e = p + len;
		while (s < e && *s == ' ')
			s++;
		while (e > s && e[-1] == ' ')
			e--;
		if (e - s >= 2 && (*s == '"' || *s == '\'') && e[-1] == *s)   /* (a name in quotes: the name) */
			s++, e--;
		snprintf(pat, sizeof pat, "%.*s", (int)(e - s), s);
		for (int i = 0; *pat && i < n; i++) {
			if (*names[i] && fnmatch(pat, names[i], FNM_CASEFOLD) == 0)
				return 1;
			/* (a Windows program by its name alone: "Risk of Rain 2" for "Risk of Rain 2.exe") */
			size_t l = strlen(names[i]);
			char bare[128];
			if (l > 4 && !strcasecmp(names[i] + l - 4, ".exe")) {
				snprintf(bare, sizeof bare, "%.*s", (int)(l - 4), names[i]);
				if (fnmatch(pat, bare, FNM_CASEFOLD) == 0)
					return 1;
			}
		}
		p += len + (p[len] == ',');
	}
	return 0;
}

int padcfg_choose(const PadConfig *c, char names[][128], int n)
{
	for (int i = 0; i < c->nlayouts; i++)
		if (*c->layouts[i].match && padcfg_matches(c->layouts[i].match, names, n))
			return i;
	return -1;
}

static void add_name(char out[][128], int max, int *n, const char *s, size_t len)
{
	while (len && (s[len - 1] == '\n' || s[len - 1] == ' '))
		len--;
	if (!len || *n >= max)
		return;
	char v[128];
	snprintf(v, sizeof v, "%.*s", (int)(len < sizeof v ? len : sizeof v - 1), s);
	for (char *c = v; *c; c++)   /* (a window picks its own names: a line break would start a line of its own
	                                 in the service's state file) */
		if ((unsigned char)*c < 0x20 || *c == 0x7f)
			*c = '?';
	for (int i = 0; i < *n; i++)
		if (!strcmp(out[i], v))
			return;
	snprintf(out[(*n)++], 128, "%s", v);
}

int padcfg_window_names(Display *dpy, Window w, char out[][128], int max)
{
	int n = 0;
	XClassHint ch = {0};
	if (w && XGetClassHint(dpy, w, &ch)) {
		if (ch.res_name)
			add_name(out, max, &n, ch.res_name, strlen(ch.res_name));
		if (ch.res_class)
			add_name(out, max, &n, ch.res_class, strlen(ch.res_class));
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	Atom a_pid = XInternAtom(dpy, "_NET_WM_PID", False), type;
	int fmt;
	unsigned long items, after;
	unsigned char *data = NULL;
	long pid = 0;
	if (w && XGetWindowProperty(dpy, w, a_pid, 0, 1, False, XA_CARDINAL, &type, &fmt, &items, &after, &data) == Success &&
	    data && fmt == 32 && items)
		pid = ((long *)data)[0];
	if (data)
		XFree(data);
	if (pid <= 0)
		return n;
	char p[64], buf[4096];
	snprintf(p, sizeof p, "/proc/%ld/comm", pid);
	FILE *f = fopen(p, "r");
	if (f && fgets(buf, sizeof buf, f))
		add_name(out, max, &n, buf, strlen(buf));
	if (f)
		fclose(f);
	snprintf(p, sizeof p, "/proc/%ld/exe", pid);
	ssize_t k = readlink(p, buf, sizeof buf - 1);
	if (k > 0) {
		buf[k] = 0;
		const char *b = strrchr(buf, '/');
		b = b ? b + 1 : buf;
		add_name(out, max, &n, b, strlen(b));
	}
	snprintf(p, sizeof p, "/proc/%ld/cmdline", pid);
	if ((f = fopen(p, "r"))) {   /* (its first argument: a Proton game's .exe, Windows path and all) */
		size_t got = fread(buf, 1, sizeof buf - 1, f);
		fclose(f);
		buf[got] = 0;
		for (char *c = buf; *c; c++)
			if (*c == '\\')
				*c = '/';
		const char *b = strrchr(buf, '/');
		b = b ? b + 1 : buf;
		add_name(out, max, &n, b, strlen(b));
	}
	/* (the process name is cut at 15 characters: "Risk of Rain 2." for "Risk of Rain 2.exe", no use when the whole
	   name is there too) */
	for (int i = 0; i < n; i++) {
		int cut = strlen(out[i]) == 15;
		for (int j = 0; j < n && cut; j++)
			if (j != i && strlen(out[j]) > 15 && !strncmp(out[j], out[i], 15)) {
				memmove(out[i], out[i + 1], sizeof out[0] * (size_t)(n - i - 1));
				n--, i--;
				break;
			}
	}
	return n;
}

/* the programs that run others: true of every game they start, so no use telling one game from another */
static int runner(const char *s)
{
	static const char *const r[] = {"wine", "wine64", "wine-preloader", "wine64-preloader", "wineserver", "proton",
	                                "python", "python3", "java", "mono", "reaper", "pressure-vessel-wrap", "sh", "bash"};
	for (size_t i = 0; i < sizeof r / sizeof *r; i++)
		if (!strcasecmp(s, r[i]))
			return 1;
	return 0;
}

static size_t add_text(char *out, size_t size, size_t k, const char *sep, const char *s)   /* (cut at the end) */
{
	if (k + 1 >= size)
		return k;
	int w = snprintf(out + k, size - k, "%s%s", sep, s);
	return w < 0 ? k : k + (size_t)w >= size ? size - 1 : k + (size_t)w;
}

int padcfg_names_text(char names[][128], int n, char *out, size_t size)
{
	size_t k = 0;
	int used = 0;
	out[0] = 0;
	for (int i = 0; i < n && used < 3; i++) {
		if (runner(names[i]))
			continue;
		int dup = 0;   /* (the same but for case: once) */
		for (int j = 0; j < i && !dup; j++)
			dup = !runner(names[j]) && !strcasecmp(names[j], names[i]);
		if (dup)
			continue;
		k = add_text(out, size, k, used ? ", " : "", names[i]);
		used++;
	}
	if (!used)   /* (nothing but a runner: that, then) */
		for (int i = 0; i < n && used < 3; i++, used++)
			k = add_text(out, size, k, used ? ", " : "", names[i]);
	return used;
}

void padcfg_state_path(char *out, size_t n)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	if (run && *run)
		snprintf(out, n, "%s/deskpad-pads.state", run);
	else
		snprintf(out, n, "/tmp/deskpad-pads-%u.state", (unsigned)getuid());
}

/* ---------- XControl ---------- */

void padcfg_xcontrol_path(char *out, size_t n)
{
	const char *run = getenv("XDG_RUNTIME_DIR");   /* (XControl's own fallback: /tmp) */
	snprintf(out, n, "%s/xcontrol-pads.json", run && *run ? run : "/tmp");
}

int padcfg_xcontrol_pid(void)
{
	char path[1100];
	padcfg_xcontrol_path(path, sizeof path);
	char *s = config_read_text(path, 65536), *k = s ? strstr(s, "\"pid\"") : NULL;
	long pid = 0;
	if (k && (k = strchr(k + 5, ':')))
		pid = strtol(k + 1, NULL, 10);
	free(s);
	if (pid <= 0 || pid > 0x3fffffff)
		return 0;
	snprintf(path, sizeof path, "/proc/%ld/cmdline", pid);   /* (still running, and still XControl's) */
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	char cmd[4096];
	size_t n = fread(cmd, 1, sizeof cmd - 1, f);
	fclose(f);
	for (size_t i = 0; i < n; i++)
		if (!cmd[i])
			cmd[i] = ' ';
	cmd[n] = 0;
	return strstr(cmd, "xcontrol") && strstr(cmd, "--pads") ? (int)pid : 0;
}

/* just enough JSON to find one member: a value skipped whole (strings, objects, arrays, the rest) */
static const char *json_ws(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
		p++;
	return p;
}

static const char *json_string_end(const char *p)   /* p at the opening quote: just past the closing one */
{
	for (p++; *p && *p != '"'; p++)
		if (*p == '\\' && p[1])
			p++;
	return *p ? p + 1 : p;
}

static const char *json_skip(const char *p)
{
	if (*p == '"')
		return json_string_end(p);
	if (*p == '{' || *p == '[') {
		int depth = 0;
		while (*p) {
			if (*p == '"') {
				p = json_string_end(p);
				continue;
			}
			if (*p == '{' || *p == '[')
				depth++;
			else if ((*p == '}' || *p == ']') && --depth == 0)
				return p + 1;
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']')
		p++;
	return p;
}

/* an object's member's value (p at the object), or NULL */
static const char *json_member(const char *p, const char *key)
{
	if (!p || *(p = json_ws(p)) != '{')
		return NULL;
	size_t kl = strlen(key);
	for (p = json_ws(p + 1); *p == '"'; p = json_ws(p)) {
		const char *end = json_string_end(p);
		int match = (size_t)(end - p) == kl + 2 && !strncmp(p + 1, key, kl);
		p = json_ws(end);
		if (*p != ':')
			return NULL;
		p = json_ws(p + 1);
		if (match)
			return p;
		p = json_ws(json_skip(p));
		if (*p != ',')
			return NULL;
		p++;
	}
	return NULL;
}

int padcfg_xcontrol_wanted(void)
{
	char path[1100];
	config_user_file(path, sizeof path, "autostart/xcontrol-desktop.desktop");
	char *s = config_read_text(path, 65536);
	int on = s && !strstr(s, "Hidden=true");
	free(s);
	if (!on)
		return 0;
	config_user_file(path, sizeof path, "xcontrol/profiles.json");
	s = config_read_text(path, 4 << 20);
	const char *v = json_member(json_member(s, "controllers"), "enabled");
	on = v && !strncmp(v, "true", 4);
	free(s);
	return on;
}
