/* System Properties, as Windows 2000 laid them out (ported from XControl's System overview):
 *   General:                 the system (distribution, Deskpad, kernel, X server, since when it's on) and the
 *                            computer (its name, processor, memory, graphics, disk), all of it to be copied
 *   Network Identification:  the computer's name on the network, and how it's connected (netid.c)
 *   Hardware:                Device Manager and System Information, opened from here
 *   Startup:                 the programs started with the session (XDG autostart), on or off */
#define _GNU_SOURCE
#include "cpl.h"
#include "autostart.h"
#include "hwinfo.h"
#include "icons.h"
#include "version.h"
#include "sys.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

enum { P_GENERAL, P_NETWORK, P_HARDWARE, P_STARTUP };

static UiSheet *sheet;
static Widget *start_list, *start_note;

/* ---------- small readers ---------- */

static void os_name(char *out, size_t n)
{
	snprintf(out, n, "Linux");
	FILE *f = fopen("/etc/os-release", "r");
	if (!f)
		f = fopen("/usr/lib/os-release", "r");
	char line[256];
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, "PRETTY_NAME=", 12)) {
			char *v = line + 12;
			v[strcspn(v, "\n")] = 0;
			size_t l = strlen(v);
			if (l >= 2 && v[0] == '"' && v[l - 1] == '"') {
				v[l - 1] = 0;
				v++;
			}
			snprintf(out, n, "%.127s", v);
		}
	if (f)
		fclose(f);
}

static void cpu_name(char *out, size_t n, int *cores)
{
	out[0] = 0;
	*cores = (int)sysconf(_SC_NPROCESSORS_ONLN);
	FILE *f = fopen("/proc/cpuinfo", "r");
	char line[512];
	while (f && fgets(line, sizeof line, f) && !*out)
		if (!strncmp(line, "model name", 10) && strchr(line, ':')) {
			char *v = strchr(line, ':') + 1;
			while (*v == ' ')
				v++;
			v[strcspn(v, "\n")] = 0;
			char clean[256];   /* (runs of spaces, "(R)" and "(TM)": as Windows showed it) */
			size_t o = 0;
			for (const char *p = v; *p && o + 1 < sizeof clean; p++) {
				if (!strncmp(p, "(R)", 3) || !strncmp(p, "(TM)", 4)) {
					p += p[1] == 'R' ? 2 : 3;
					continue;
				}
				if (*p == ' ' && o && clean[o - 1] == ' ')
					continue;
				clean[o++] = *p;
			}
			clean[o] = 0;
			snprintf(out, n, "%.199s", clean);
		}
	if (f)
		fclose(f);
}

static long long mem_kib(void)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[128];
	long long kib = 0;
	while (f && fgets(line, sizeof line, f) && !kib)
		sscanf(line, "MemTotal: %lld kB", &kib);
	if (f)
		fclose(f);
	return kib;
}

/* ---------- Hardware: the programs that tell of it ---------- */

static void open_devices(Widget *w)
{
	(void)w;
	sys_spawn((char *const[]){"deskpad-devices", NULL});
}

static void open_sysinfo(Widget *w)
{
	(void)w;
	sys_spawn((char *const[]){"deskpad-sysinfo", NULL});
}

/* ---------- General ---------- */

static Facts general;
static char os[128];
static BFont *title;

void facts_add(Facts *f, const char *name, const char *value)
{
	if (f->n == MAX_FACTS || !*value)
		return;
	snprintf(f->v[f->n].name, sizeof f->v->name, "%s", name);
	snprintf(f->v[f->n++].value, sizeof f->v->value, "%s", value);
}

int facts_names_w(const Facts *f)
{
	int w = 0;
	for (int i = 0; i < f->n; i++) {
		int fw = ui_text_w(f->v[i].name, 0);
		w = fw > w ? fw : w;
	}
	return w;
}

void facts_draw(const Facts *fs, Surface *s, int x, int y, int w, int names_w)
{
	BFont *f = ui_font(0), *b = ui_font(1);
	int lh = font_height(f) + 3, vx = x + 12 + names_w + 16;
	for (int i = 0; i < fs->n; i++) {
		if (!*fs->v[i].name) {   /* (the heading, and a groove on to the edge) */
			int hw = font_width(b, fs->v[i].value, -1), my = y + font_height(b) / 2;
			font_draw(b, s, x, y + font_ascent(b), C_TEXT, fs->v[i].value, -1);
			line(s->pm, x + hw + 6, my, x + w - 1, my, C_SHADOW);
			line(s->pm, x + hw + 6, my + 1, x + w - 1, my + 1, C_HILIGHT);
			y += lh + 4;
			continue;
		}
		font_draw(f, s, x + 12, y + font_ascent(f), C_TEXT, fs->v[i].name, -1);
		char buf[400];
		const char *lines[4];
		int n = font_words(f, fs->v[i].value, x + w - vx, buf, sizeof buf, lines, 4);
		for (int k = 0; k < n; k++, y += lh)
			font_draw(f, s, vx, y + font_ascent(f), C_TEXT, lines[k], -1);
		y += i + 1 < fs->n && !*fs->v[i + 1].name ? 10 : 2;
	}
}

size_t facts_text(const Facts *f, char *out, size_t n)
{
	size_t l = 0;
	*out = 0;
	for (int i = 0; i < f->n && l < n; i++)
		if (*f->v[i].name)
			l += (size_t)snprintf(out + l, n - l, "%s: %s\n", f->v[i].name, f->v[i].value);
	return l;
}

static void x_server(char *out, size_t n)
{
	Display *d = ui_display();
	const char *v = ServerVendor(d), *name = strstr(v, "XLibre") ? "XLibre" : strstr(v, "X.Org") ? "X.Org" : NULL;
	int rel = VendorRelease(d);
	if (!name)
		snprintf(out, n, "%s %d", v, rel);
	else if (rel >= 12100000)   /* (21.1.11 is 12101011, as xdpyinfo reads it) */
		snprintf(out, n, "%s %d.%d.%d", name, rel / 100000 % 100, rel / 1000 % 100, rel % 1000);
	else
		snprintf(out, n, "%s %d.%d.%d", name, rel / 10000000, rel / 100000 % 100, rel / 1000 % 100);
}

static void on_since(char *out, size_t n)
{
	FILE *f = fopen("/proc/uptime", "r");
	double up = 0;
	*out = 0;
	if (f && fscanf(f, "%lf", &up) == 1) {
		time_t t = time(NULL) - (time_t)up;
		struct tm tm;
		strftime(out, n, "%x %R", localtime_r(&t, &tm));
	}
	if (f)
		fclose(f);
}

static void graphics_cards(void)
{
	DIR *dir = opendir("/sys/bus/pci/devices");
	struct dirent *de;
	while (dir && (de = readdir(dir))) {
		char path[600], name[256] = "", t[300];
		snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/class", de->d_name);
		if (de->d_name[0] == '.' || hw_number(path, 0) >> 16 != 0x03)
			continue;
		snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/vendor", de->d_name);
		unsigned v = (unsigned)hw_number(path, 0);
		snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/device", de->d_name);
		unsigned dv = (unsigned)hw_number(path, 0);
		char *in = NULL;
		if (!hw_pci_name(v, dv, NULL, 0, name, sizeof name))
			snprintf(t, sizeof t, "PCI %04x:%04x", v, dv);
		else if ((in = strstr(name, " [")) && name[strlen(name) - 1] == ']') {   /* ("Cezanne [Radeon Vega]": the name it's sold by first) */
			name[strlen(name) - 1] = 0, *in = 0;
			snprintf(t, sizeof t, "%s (%s)", in + 2, name);
		} else
			snprintf(t, sizeof t, "%s", name);
		facts_add(&general, _("Graphics card"), t);
	}
	if (dir)
		closedir(dir);
}

static void find_facts(void)
{
	char t[400], cpu[200], num[32], total[32], left[32];
	struct utsname un;
	general.n = 0;
	uname(&un);
	os_name(os, sizeof os);
	facts_add(&general, "", _("System"));
	snprintf(t, sizeof t, "%s %s", un.sysname, un.release);
	facts_add(&general, _("Kernel"), t);
	x_server(t, sizeof t);
	facts_add(&general, _("X server"), t);
	on_since(t, sizeof t);
	facts_add(&general, _("On since"), t);
	facts_add(&general, "", _("Computer"));
	gethostname(t, sizeof t - 1);
	t[sizeof t - 1] = 0;
	facts_add(&general, _("Computer name"), t);
	int cores;
	cpu_name(cpu, sizeof cpu, &cores);
	int l = snprintf(t, sizeof t, "%s%s", cpu, *cpu ? ", " : "");
	snprintf(t + l, sizeof t - (size_t)l, P_("%d processor", "%d processors", cores), cores);
	facts_add(&general, _("Processor"), t);
	long long kib = mem_kib();
	snprintf(t, sizeof t, _("%s GB of RAM"), i18n_number(num, sizeof num, kib / 1048576.0, kib >= 10 * 1048576LL ? 0 : 1));
	facts_add(&general, _("Memory"), t);
	graphics_cards();
	struct statvfs fs;
	if (!statvfs("/", &fs) && fs.f_blocks) {
		snprintf(t, sizeof t, _("%s free of %s"), i18n_size(left, sizeof left, (unsigned long long)fs.f_bavail * fs.f_frsize),
		         i18n_size(total, sizeof total, (unsigned long long)fs.f_blocks * fs.f_frsize));
		facts_add(&general, _("Disk"), t);
	}
}

static void draw_general(Widget *wd, Surface *s)
{
	BFont *f = ui_font(0);
	int x = wd->x, y = wd->y, w = wd->w;
	char t[80];
	icons_show(s, "computer", x + 4, y, 48);
	font_draw_fit(title, s, x + 66, y + 6 + font_ascent(title), w - 66, C_TEXT, os);
	snprintf(t, sizeof t, "Deskpad %s", DESKPAD_VERSION);
	font_draw(f, s, x + 66, y + 10 + font_height(title) + font_ascent(f), C_TEXT, t, -1);
	facts_draw(&general, s, x, y + 60, w, facts_names_w(&general));
}

static void copy_facts(Widget *w)   /* (to be pasted where help's asked for) */
{
	(void)w;
	char t[MAX_FACTS * 400];
	size_t l = (size_t)snprintf(t, sizeof t, "%s\nDeskpad %s\n", os, DESKPAD_VERSION);
	facts_text(&general, t + l, sizeof t - l);
	ui_clip_copy_text(t);
}

static void general_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	if (!title)
		title = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	if (!title)
		title = ui_font(1);
	find_facts();
	Widget *g = ui_add(uw, UI_CUSTOM, px, py + 6, pw, ph - 40, "");
	g->draw = draw_general;
	ui_on_page(g, sheet->tabs, P_GENERAL);
	int bw = ui_text_w(_("Copy"), 0) + 24;
	bw = bw < 75 ? 75 : bw;
	Widget *b = ui_add(uw, UI_BUTTON, px + pw - bw, py + ph - 25, bw, 23, _("Copy"));
	b->on_change = copy_facts;
	ui_on_page(b, sheet->tabs, P_GENERAL);
}

/* ---------- Startup ---------- */

static Autostart *starts;
static int nstarts;

static void fill_startup(int keep)
{
	free(starts);
	starts = calloc(128, sizeof *starts);
	nstarts = starts ? autostart_list(starts, 128) : 0;
	char **rows = calloc((size_t)(nstarts ? nstarts : 1), sizeof *rows);
	const char **icons = calloc((size_t)(nstarts ? nstarts : 1), sizeof *icons);
	for (int i = 0; rows && i < nstarts; i++) {
		const Autostart *a = &starts[i];
		const char *state = a->other_desktop ? _("For another desktop") : a->missing ? _("Not installed") :
		                    a->enabled ? _("On") : _("Off");
		if ((rows[i] = malloc(400)))
			snprintf(rows[i], 400, "%.120s\t%s\t%.200s", a->name, state, a->comment);
		if (icons)
			icons[i] = *a->icon ? a->icon : "application-x-executable";
	}
	int ok = rows != NULL;
	for (int i = 0; ok && i < nstarts; i++)
		ok = rows[i] != NULL;
	if (ok)
		ui_list_refill(start_list, (const char *const *)rows, nstarts);
	if (icons)
		ui_set_item_icons(start_list, icons, nstarts);
	for (int i = 0; rows && i < nstarts; i++)
		free(rows[i]);
	free(rows);
	free(icons);
	start_list->value = keep < nstarts ? keep : -1;
	if (start_list->value >= 0)
		ui_list_select(start_list, start_list->value, 1);
	ui_redraw(sheet->win);
}

static void toggle_startup(Widget *wd)
{
	(void)wd;
	int i = start_list->value;
	if (i < 0 || i >= nstarts)
		return;
	if (autostart_set(&starts[i], !starts[i].enabled) != 0)
		ui_message(_("System Properties"), _("The change couldn't be saved in ~/.config/autostart."));
	fill_startup(i);
}

static void forget(UiWindow *uw)
{
	(void)uw;
	netid_page_gone();
	free(starts);
	starts = NULL;
	sheet = NULL;
}

void system_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("General"), _("Network Identification"), _("Hardware"), _("Startup")};
	sheet = ui_sheet(_("System Properties"), tabs, 4, 420, 460, NULL);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "computer");
	uw->on_destroy = forget;
	sheet->apply->hidden = 1;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	general_page(px, py, pw, ph);

	netid_page_add(sheet, P_NETWORK);

	/* (Windows 2000's: what each program is for, and a button that opens it) */
	static const struct { const char *title, *text, *button, *icon; void (*open)(Widget *); } hw[] = {
	    {N_("Device Manager"), N_("The Device Manager lists all the hardware devices installed on your computer. Use it to "
	                              "see the properties of any device, and the driver it uses."), N_("Device Manager"),
	     "deskpad-devices", open_devices},
	    {N_("System Information"), N_("System Information describes the computer in full: its hardware, its drivers and "
	                                  "its software, and saves it all as a report."), N_("System Information"),
	     "deskpad-sysinfo", open_sysinfo},
	};
	for (int i = 0, gy = py; i < 2; i++) {
		/* (each text as many lines as its words take, its button and the next box lower by as much) */
		int th = ui_label_h(_(hw[i].text), pw - 68) > 48 ? ui_label_h(_(hw[i].text), pw - 68) : 48;
		ui_on_page(ui_add(uw, UI_GROUP, px, gy, pw, 116 + th - 48, _(hw[i].title)), sheet->tabs, P_HARDWARE);
		Widget *ic = ui_add(uw, UI_ICON, px + 12, gy + 24, 32, 32, "");
		snprintf(ic->icon_name, sizeof ic->icon_name, "%s", hw[i].icon);
		ic->icon_size = 32;
		ui_on_page(ic, sheet->tabs, P_HARDWARE);
		ui_on_page(ui_add(uw, UI_LABEL, px + 56, gy + 24, pw - 68, th, _(hw[i].text)), sheet->tabs, P_HARDWARE);
		int bw = font_width(ui_font(0), _(hw[i].button), -1) + 24;
		Widget *b = ui_add(uw, UI_BUTTON, px + pw - 12 - (bw > 120 ? bw : 120), gy + 80 + th - 48, bw > 120 ? bw : 120, 23,
		                   _(hw[i].button));
		b->on_change = hw[i].open;
		ui_on_page(b, sheet->tabs, P_HARDWARE);
		gy += 128 + th - 48;
	}

	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 30, _("The programs started when you log in. Select one and click "
	                                                "Turn On / Off, or double-click it.")), sheet->tabs, P_STARTUP);
	start_list = ui_add(uw, UI_LIST, px, py + 34, pw, ph - 100, "");
	start_list->view = UI_VIEW_DETAILS;
	start_list->full_row = 1;
	start_list->sort_col = -1;
	const char *const scols[] = {_("Program"), _("Status"), _("Description")};
	const int swidths[] = {150, 80, 200}, sright[] = {0, 0, 0};
	ui_list_columns(start_list, scols, swidths, sright, 3);
	start_list->on_activate = toggle_startup;
	ui_on_page(start_list, sheet->tabs, P_STARTUP);
	Widget *b = ui_add(uw, UI_BUTTON, px + pw - 110, py + ph - 58, 110, 23, _("Turn On / Off"));
	b->on_change = toggle_startup;
	ui_on_page(b, sheet->tabs, P_STARTUP);
	start_note = ui_add(uw, UI_LABEL, px, py + ph - 28, pw, 30, _("Turned off here, they stay off for you only "
	                                                            "(~/.config/autostart)."));
	ui_on_page(start_note, sheet->tabs, P_STARTUP);
	fill_startup(-1);
	uw->focus = sheet->tabs;
	ui_show(uw);
}
