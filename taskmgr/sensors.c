/* The Sensors tab: every reading the kernel's hardware monitors give (/sys/class/hwmon: temperatures, fans,
 * voltages, currents, power, humidity, clocks), and NVIDIA cards' through NVML, by chip, with the lowest and highest
 * seen since Task Manager opened and the hardware's own limits. The one picked is graphed underneath. */
#define _GNU_SOURCE
#include "taskmgr.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { S_TEMP, S_FAN, S_IN, S_CURR, S_POWER, S_HUMIDITY, S_FREQ, S_NKIND };
static const struct { const char *prefix; double scale; } kinds[S_NKIND] = {
	{"temp", 1000}, {"fan", 1}, {"in", 1000}, {"curr", 1000}, {"power", 1e6}, {"humidity", 1000}, {"freq", 1e6},
};

typedef struct {
	int header;                 /* a chip's row (the sensors under it follow) */
	char name[96];              /* the chip's name, or the sensor's label */
	char desc[128];             /* (headers: what the chip is) */
	char icon[40];
	int kind, ok;
	char input[512];            /* (hwmon's file; "" for NVML's) */
	int gpu, field;             /* (NVML's: which card, which of its numbers) */
	double val, lo, hi;         /* now, the lowest and highest seen */
	double lim_min, lim_max, lim_crit;   /* (NAN: none) */
	Hist h;
} Sensor;

static Sensor *sens;
static int nsens, cpu_temp_at = -1, cpu_temp_rank;
static Widget *list, *graph, *graph_label;
static int scanned_at = -1;

/* ---------- finding them ---------- */

static Sensor *add(void)
{
	Sensor *n = realloc(sens, (size_t)(nsens + 1) * sizeof *sens);
	if (!n)
		return NULL;
	sens = n;
	Sensor *s = &sens[nsens++];
	memset(s, 0, sizeof *s);
	s->lim_min = s->lim_max = s->lim_crit = __builtin_nan("");
	s->gpu = -1;
	return s;
}

static double read_scaled(const char *dir, const char *file, double scale)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%.3000s/%s", dir, file);
	long long v = read_ll(p, LLONG_MIN);
	return v == LLONG_MIN ? __builtin_nan("") : v / scale;
}

/* what a chip is, from its driver's name and the device behind it */
static void describe(const char *dir, const char *name, char *desc, size_t dn, char *icon, size_t in)
{
	char p[PATH_MAX], t[160];
	static const char *const cpu[] = {"k10temp", "coretemp", "zenpower", "cpu_thermal", "fam15h_power", "via_cputemp"};
	static const char *const gpu[] = {"amdgpu", "radeon", "nouveau", "i915", "xe"};
	static const char *const board[] = {"nct", "it87", "it86", "w83", "f71", "asus", "gigabyte_wmi", "sch5"};
	static const char *const laptop[] = {"thinkpad", "dell_smm", "hp", "applesmc", "acer", "asus-ec"};
	*desc = 0;
	snprintf(icon, in, "computer");
	for (size_t i = 0; i < sizeof cpu / sizeof *cpu; i++)
		if (!strcmp(name, cpu[i])) {
			snprintf(desc, dn, "%s", *st.cpu.model ? st.cpu.model : _("Processor"));
			return;
		}
	for (size_t i = 0; i < sizeof gpu / sizeof *gpu; i++)
		if (!strcmp(name, gpu[i])) {
			/* (the card: the one whose device this is) */
			char real[PATH_MAX], gp[PATH_MAX], greal[PATH_MAX];
			snprintf(p, sizeof p, "%.3000s/device", dir);
			snprintf(desc, dn, "%s", _("Graphics card"));
			if (realpath(p, real))
				for (int g = 0; g < st.ngpu; g++)
					if (*st.gpu[g].card && realpath(sys_path(gp, sizeof gp, "/sys/class/drm/%s/device", st.gpu[g].card), greal) &&
					    !strcmp(real, greal))
						snprintf(desc, dn, "%s", st.gpu[g].name);
			snprintf(icon, in, "video-display");
			return;
		}
	if (!strcmp(name, "nvme") || !strcmp(name, "drivetemp")) {
		snprintf(p, sizeof p, "%.3000s/device/model", dir);
		if (read_text(p, t, sizeof t) == 0)
			snprintf(desc, dn, "%.127s", t);
		else
			snprintf(desc, dn, "%s", _("Disk"));
		snprintf(icon, in, "drive-harddisk");
		return;
	}
	if (!strcmp(name, "acpitz")) {
		snprintf(desc, dn, "%s", _("ACPI thermal zone"));
		return;
	}
	if (!strncmp(name, "BAT", 3) || !strcmp(name, "battery")) {
		snprintf(desc, dn, "%s", _("Battery"));
		snprintf(icon, in, "battery");
		return;
	}
	if (!strncmp(name, "spd", 3) || !strcmp(name, "jc42")) {
		snprintf(desc, dn, "%s", _("Memory module"));
		return;
	}
	for (size_t i = 0; i < sizeof board / sizeof *board; i++)
		if (!strncmp(name, board[i], strlen(board[i]))) {
			snprintf(desc, dn, "%s", _("Motherboard"));
			return;
		}
	for (size_t i = 0; i < sizeof laptop / sizeof *laptop; i++)
		if (!strncmp(name, laptop[i], strlen(laptop[i]))) {
			snprintf(desc, dn, "%s", _("System"));
			return;
		}
	snprintf(p, sizeof p, "%.3000s/device/net", dir);   /* (a network adapter's: iwlwifi, r8169...) */
	if (strstr(name, "wifi") || strstr(name, "phy") || access(p, F_OK) == 0) {
		snprintf(desc, dn, "%s", strstr(name, "wifi") || strstr(name, "phy") ? _("Wi-Fi adapter") : _("Network adapter"));
		snprintf(icon, in, "network-wired");
	}
}

static int by_number(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	return atoi(x + 5) - atoi(y + 5);
}

/* one chip's sensors: each kind's numbered inputs, in order */
static void scan_chip(const char *dir)
{
	char p[PATH_MAX], name[64] = "";
	snprintf(p, sizeof p, "%.3000s/name", dir);
	if (read_text(p, name, sizeof name))
		return;
	DIR *dd = opendir(dir);
	if (!dd)
		return;
	Sensor *h = add();
	if (!h) {
		closedir(dd);
		return;
	}
	int hi = nsens - 1;
	h->header = 1;
	snprintf(h->name, sizeof h->name, "%s", name);
	describe(dir, name, h->desc, sizeof h->desc, h->icon, sizeof h->icon);
	int is_cpu = !strcmp(name, "k10temp") || !strcmp(name, "coretemp") || !strcmp(name, "zenpower") ||
	             !strcmp(name, "cpu_thermal");
	/* its inputs: "temp1_input", "fan2_input"... (power's often only "power1_average"), by kind, then number */
	int found[S_NKIND][64] = {{0}};   /* (1: an input, 2: an average only) */
	struct dirent *de;
	while ((de = readdir(dd)))
		for (int k = 0; k < S_NKIND; k++) {
			size_t pl = strlen(kinds[k].prefix);
			const char *nm = de->d_name;
			if (strncmp(nm, kinds[k].prefix, pl) || nm[pl] < '0' || nm[pl] > '9')
				continue;
			char *end;
			long i = strtol(nm + pl, &end, 10);
			if (i < 0 || i >= 64)
				continue;
			if (!strcmp(end, "_input"))
				found[k][i] = 1;
			else if (k == S_POWER && !strcmp(end, "_average") && !found[k][i])
				found[k][i] = 2;
		}
	closedir(dd);
	for (int k = 0; k < S_NKIND; k++)
		for (int i = 0; i < 64; i++) {
			if (!found[k][i])
				continue;
			int avg = found[k][i] == 2;
			char in[PATH_MAX];
			snprintf(in, sizeof in, "%.3000s/%s%d_%s", dir, kinds[k].prefix, i, avg ? "average" : "input");
			Sensor *s = add();
			if (!s)
				return;
			s->kind = k;
			snprintf(s->input, sizeof s->input, "%.511s", in);
			char f[64], label[64];
			snprintf(f, sizeof f, "%s%d_label", kinds[k].prefix, i);
			snprintf(p, sizeof p, "%.3000s/%s", dir, f);
			if (read_text(p, label, sizeof label) || !*label) {
				static const char *const what[S_NKIND] = {N_("Temperature"), N_("Fan"), N_("Voltage"), N_("Current"),
				                                          N_("Power"), N_("Humidity"), N_("Clock")};
				snprintf(label, sizeof label, "%s %d", _(what[k]), i);
			}
			snprintf(s->name, sizeof s->name, "%s%s", label, avg ? _(" (average)") : "");
			double sc = kinds[k].scale;
			snprintf(f, sizeof f, "%s%d_min", kinds[k].prefix, i);
			s->lim_min = k == S_TEMP ? __builtin_nan("") : read_scaled(dir, f, sc);   /* (temperatures': seldom set) */
			snprintf(f, sizeof f, "%s%d_max", kinds[k].prefix, i);
			s->lim_max = read_scaled(dir, f, sc);
			snprintf(f, sizeof f, "%s%d_crit", kinds[k].prefix, i);
			s->lim_crit = read_scaled(dir, f, sc);
			if (k == S_POWER && __builtin_isnan(s->lim_max)) {
				snprintf(f, sizeof f, "power%d_cap", i);
				s->lim_max = read_scaled(dir, f, sc);
			}
			/* the processor's temperature, for the Performance tab: the die's or the package's, else the first */
			if (is_cpu && k == S_TEMP) {
				int rank = !strcmp(label, "Tdie") || !strncmp(label, "Package", 7) ? 3 : !strcmp(label, "Tctl") ? 2 : 1;
				if (rank > cpu_temp_rank)
					cpu_temp_at = nsens - 1, cpu_temp_rank = rank;
			}
		}
	if (nsens - 1 == hi)   /* (nothing under it) */
		nsens--;
}

/* NVIDIA's cards: NVML's numbers (the samples stats.c takes), as a chip of their own */
static void scan_nvml(void)
{
	for (int g = 0; g < st.ngpu; g++) {
		if (!st.gpu[g].nvml)
			continue;
		Sensor *h = add();
		if (!h)
			return;
		h->header = 1;
		snprintf(h->name, sizeof h->name, "nvidia");
		snprintf(h->desc, sizeof h->desc, "%s", st.gpu[g].name);
		snprintf(h->icon, sizeof h->icon, "video-display");
		static const struct { int kind; const char *label; } f[] = {
			{S_TEMP, N_("GPU")}, {S_FAN, N_("Fan")}, {S_POWER, N_("Power")}, {S_FREQ, N_("Graphics clock")}};
		for (int i = 0; i < 4; i++) {
			Sensor *s = add();
			if (!s)
				return;
			s->kind = f[i].kind;
			s->gpu = g;
			s->field = i;
			snprintf(s->name, sizeof s->name, "%s", _(f[i].label));
		}
	}
}

static void scan(void)
{
	free(sens);
	sens = NULL;
	nsens = 0;
	cpu_temp_at = -1;
	cpu_temp_rank = 0;
	char p[PATH_MAX];
	DIR *dir = opendir(sys_path(p, sizeof p, "/sys/class/hwmon"));
	if (dir) {
		char *names[256];
		int n = 0;
		struct dirent *de;
		while ((de = readdir(dir)) && n < 256)
			if (!strncmp(de->d_name, "hwmon", 5)) {
				char *dup = strdup(de->d_name);
				if (dup)
					names[n++] = dup;
			}
		closedir(dir);
		qsort(names, (size_t)n, sizeof *names, by_number);
		for (int i = 0; i < n; i++) {
			if (names[i]) {
				char d[PATH_MAX];
				snprintf(d, sizeof d, "%.3000s/%s", p, names[i]);
				scan_chip(d);
			}
			free(names[i]);
		}
	}
	scan_nvml();
}

/* ---------- reading them ---------- */

void sensors_sample(void)
{
	static int ticks;
	if (scanned_at < 0 || ticks - scanned_at >= 30) {   /* (now and then: a card or drive plugged in) */
		char keep[700] = "";
		int sel = list && list->value >= 0 && list->value < nsens ? list->value : -1;
		if (sel >= 0)
			snprintf(keep, sizeof keep, "%.3000s/%s", sens[sel].input, sens[sel].name);
		Sensor *old = sens;
		int nold = nsens;
		sens = NULL;
		scan();
		/* (what was seen so far carries over: the lowest, the highest, the graph) */
		for (int i = 0; i < nsens; i++)
			for (int k = 0; k < nold; k++)
				if (!sens[i].header && !old[k].header && sens[i].gpu == old[k].gpu && sens[i].field == old[k].field &&
				    !strcmp(sens[i].input, old[k].input) && !strcmp(sens[i].name, old[k].name)) {
					sens[i].ok = old[k].ok, sens[i].lo = old[k].lo, sens[i].hi = old[k].hi, sens[i].h = old[k].h;
					break;
				}
		if (list && sel >= 0) {
			list->value = -1;   /* (gone: nothing picked) */
			for (int i = 0; i < nsens; i++) {
				char me[700];
				snprintf(me, sizeof me, "%.3000s/%s", sens[i].input, sens[i].name);
				if (!strcmp(me, keep))
					list->value = i;
			}
		}
		free(old);
		scanned_at = ticks;
	}
	ticks++;
	for (int i = 0; i < nsens; i++) {
		Sensor *s = &sens[i];
		if (s->header)
			continue;
		double v = __builtin_nan("");
		if (s->gpu >= 0) {
			const Gpu *g = s->gpu < st.ngpu ? &st.gpu[s->gpu] : NULL;
			if (g && s->field == 0 && g->temp_mc != INT32_MIN)
				v = g->temp_mc / 1000.0;
			else if (g && s->field == 1 && g->fan_pct >= 0)
				v = g->fan_pct;
			else if (g && s->field == 2 && g->power_w >= 0)
				v = g->power_w;
			else if (g && s->field == 3 && g->freq_mhz > 0)
				v = g->freq_mhz;
		} else {
			long long r = read_ll(s->input, LLONG_MIN);
			if (r != LLONG_MIN)
				v = r / kinds[s->kind].scale;
		}
		if (__builtin_isnan(v)) {
			s->ok = s->ok ? -1 : 0;   /* (-1: it was read before; the last value kept, shown as gone) */
			continue;
		}
		if (s->ok <= 0 && !s->h.n)
			s->lo = s->hi = v;
		s->ok = 1;
		s->val = v;
		if (v < s->lo)
			s->lo = v;
		if (v > s->hi)
			s->hi = v;
		hist_push(&s->h, (float)v);
	}
}

int sensors_cpu_temp(void)
{
	if (cpu_temp_at < 0 || cpu_temp_at >= nsens || sens[cpu_temp_at].ok != 1)
		return INT32_MIN;
	return (int)(sens[cpu_temp_at].val * 1000);
}

/* ---------- the tab ---------- */

/* a value with its unit, as the kind has it (fans: in % for NVML's) */
static void value_text(const Sensor *s, double v, char *out, size_t n)
{
	char num[32];
	switch (s->kind) {
	case S_TEMP: snprintf(out, n, "%s °C", i18n_number(num, sizeof num, v, 1)); break;
	case S_FAN:
		if (s->gpu >= 0)
			snprintf(out, n, "%.0f %%", v);
		else
			snprintf(out, n, _("%.0f RPM"), v);
		break;
	case S_IN: snprintf(out, n, "%s V", i18n_number(num, sizeof num, v, 3)); break;
	case S_CURR: snprintf(out, n, "%s A", i18n_number(num, sizeof num, v, 2)); break;
	case S_POWER: snprintf(out, n, "%s W", i18n_number(num, sizeof num, v, 1)); break;
	case S_HUMIDITY: snprintf(out, n, "%.0f %%", v); break;
	default: snprintf(out, n, "%.0f MHz", v); break;
	}
}

static void limits_text(const Sensor *s, char *out, size_t n)
{
	char a[48], b[48], c[48];
	*out = 0;
	size_t u = 0;
	if (!__builtin_isnan(s->lim_min) && s->lim_min > 0) {
		value_text(s, s->lim_min, a, sizeof a);
		u += (size_t)snprintf(out + u, n - u, _("Low %s"), a);
	}
	if (!__builtin_isnan(s->lim_max) && s->lim_max > 0 && u < n) {
		value_text(s, s->lim_max, b, sizeof b);
		u += (size_t)snprintf(out + u, n - u, "%s", u ? ", " : "");
		if (u < n)
			u += (size_t)snprintf(out + u, n - u, _("High %s"), b);
	}
	if (!__builtin_isnan(s->lim_crit) && s->lim_crit > 0 && u < n) {
		value_text(s, s->lim_crit, c, sizeof c);
		u += (size_t)snprintf(out + u, n - u, "%s", u ? ", " : "");
		if (u < n)
			snprintf(out + u, n - u, _("Critical %s"), c);
	}
}

static void draw_graph(Widget *w, Surface *s)
{
	int sel = list->value;
	if (sel < 0 || sel >= nsens || sens[sel].header) {
		fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
		bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
		fill(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 4, (RGB){0, 0, 0});
		return;
	}
	const Sensor *sn = &sens[sel];
	float top = hist_max(&sn->h);
	if (!__builtin_isnan(sn->lim_max) && sn->lim_max > top && sn->lim_max < top * 1.6)
		top = (float)sn->lim_max;   /* (the limit in view when it's near) */
	top = top > 0 ? top * 1.15f : 1;
	graph_draw(s, w->x, w->y, w->w, w->h, &sn->h, NULL, top, 1);
	char t[64];   /* (the scale's top, in its corner) */
	value_text(sn, top, t, sizeof t);
	font_draw(ui_font(0), s, w->x + 5, w->y + 3 + font_ascent(ui_font(0)), (RGB){0, 200, 0}, t, -1);
}

static void picked(Widget *w)
{
	(void)w;
	sensors_refresh();
}

void sensors_page(Widget *t, int page)
{
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->value = -1;
	list->sort_col = -1;
	ui_on_page(list, t, page);
	const char *cols[] = {_("Sensor"), _("Value"), _("Min"), _("Max"), _("Limits")};
	const int widths[] = {250, 75, 75, 75, 200}, right[] = {0, 1, 1, 1, 0};
	ui_list_columns(list, cols, widths, right, 5);
	list->on_change = picked;
	graph_label = ui_add(win, UI_LABEL, 0, 0, 10, 16, "");
	ui_on_page(graph_label, t, page);
	graph = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	graph->draw = draw_graph;
	ui_on_page(graph, t, page);
}

void sensors_layout(int x, int y, int w, int h)
{
	int gh = h >= 320 ? 110 : h / 3;
	list->x = x, list->y = y, list->w = w, list->h = h - gh - 22;
	graph_label->x = x, graph_label->y = y + h - gh - 18, graph_label->w = w, graph_label->h = 16;
	graph->x = x, graph->y = y + h - gh, graph->w = w, graph->h = gh;
}

void sensors_refresh(void)
{
	if (!list)
		return;
	char **items = calloc((size_t)(nsens ? nsens : 1), sizeof *items);
	const char **icons = calloc((size_t)(nsens ? nsens : 1), sizeof *icons);
	if (!items || !icons) {
		free(items);
		free(icons);
		return;
	}
	int n = 0;
	for (int i = 0; i < nsens; i++) {
		const Sensor *s = &sens[i];
		char t[512];
		if (s->header) {
			snprintf(t, sizeof t, "%s%s%s", s->name, *s->desc ? " - " : "", s->desc);
			icons[n] = s->icon;
		} else if (s->ok == 0)
			snprintf(t, sizeof t, "    %s\t-\t-\t-\t", s->name);
		else {
			char v[48], lo[48], hi[48], lim[160];
			value_text(s, s->val, v, sizeof v);
			value_text(s, s->lo, lo, sizeof lo);
			value_text(s, s->hi, hi, sizeof hi);
			limits_text(s, lim, sizeof lim);
			snprintf(t, sizeof t, "    %s\t%s\t%s\t%s\t%s", s->name, s->ok < 0 ? "-" : v, lo, hi, lim);
		}
		items[n++] = strdup(t);
	}
	int keep = list->value, scroll = list->scroll;
	ui_set_items(list, (const char *const *)items, n);
	ui_set_item_icons(list, icons, n);
	list->value = keep < n ? keep : -1;
	list->scroll = scroll;
	for (int i = 0; i < n; i++)
		free(items[i]);
	free(items);
	free(icons);
	if (list->value >= 0 && !sens[list->value].header) {
		char t[256];
		int g = list->value;
		while (g > 0 && !sens[g].header)
			g--;
		snprintf(t, sizeof t, "%s: %s", sens[g].header ? sens[g].name : "", sens[list->value].name);
		ui_set_text(graph_label, t);
	} else
		ui_set_text(graph_label, nsens ? _("Pick a sensor to see its history.") :
		                                 _("No sensors were found. Loading your motherboard's sensor driver (see "
		                                   "sensors-detect, from lm_sensors) may make some appear."));
	ui_damage(list);
	ui_damage(graph);
	ui_damage(graph_label);
}
