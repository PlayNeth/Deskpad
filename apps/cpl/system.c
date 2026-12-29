/* System Properties, as Windows 2000 laid them out (ported from XControl's System overview):
 *   General:                 the system (distribution, Deskpad, kernel, X server, since when it's on) and the
 *                            computer (its name, processor, memory, graphics, disk), all of it to be copied
 *   Network Identification:  the computer's name on the network (hostnamed)
 *   Hardware:                Device Manager and System Information, opened from here
 *   Startup:                 the programs started with the session (XDG autostart), on or off */
#define _GNU_SOURCE
#include "cpl.h"
#include "autostart.h"
#include "hwinfo.h"
#include "icons.h"
#include "version.h"
#include "sys.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define HN "org.freedesktop.hostname1", "/org/freedesktop/hostname1", "org.freedesktop.hostname1"
enum { P_GENERAL, P_NETWORK, P_HARDWARE, P_STARTUP };

static UiSheet *sheet;
static Widget *name_label, *start_list, *start_note;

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

#define MAX_FACTS 16
static struct { char name[80], value[300]; } facts[MAX_FACTS];   /* (no name: a part begins, with that heading) */
static int nfacts;
static char os[128];
static BFont *title;

static void fact(const char *name, const char *value)
{
	if (nfacts == MAX_FACTS || !*value)
		return;
	snprintf(facts[nfacts].name, sizeof facts[0].name, "%s", name);
	snprintf(facts[nfacts++].value, sizeof facts[0].value, "%s", value);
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
		fact(_("Graphics card"), t);
	}
	if (dir)
		closedir(dir);
}

static void find_facts(void)
{
	char t[400], cpu[200], num[32], total[32], left[32];
	struct utsname un;
	nfacts = 0;
	uname(&un);
	os_name(os, sizeof os);
	fact("", _("System"));
	snprintf(t, sizeof t, "%s %s", un.sysname, un.release);
	fact(_("Kernel"), t);
	x_server(t, sizeof t);
	fact(_("X server"), t);
	on_since(t, sizeof t);
	fact(_("On since"), t);
	fact("", _("Computer"));
	gethostname(t, sizeof t - 1);
	t[sizeof t - 1] = 0;
	fact(_("Computer name"), t);
	int cores;
	cpu_name(cpu, sizeof cpu, &cores);
	int l = snprintf(t, sizeof t, "%s%s", cpu, *cpu ? ", " : "");
	snprintf(t + l, sizeof t - (size_t)l, P_("%d processor", "%d processors", cores), cores);
	fact(_("Processor"), t);
	long long kib = mem_kib();
	snprintf(t, sizeof t, _("%s GB of RAM"), i18n_number(num, sizeof num, kib / 1048576.0, kib >= 10 * 1048576LL ? 0 : 1));
	fact(_("Memory"), t);
	graphics_cards();
	struct statvfs fs;
	if (!statvfs("/", &fs) && fs.f_blocks) {
		snprintf(t, sizeof t, _("%s free of %s"), i18n_size(left, sizeof left, (unsigned long long)fs.f_bavail * fs.f_frsize),
		         i18n_size(total, sizeof total, (unsigned long long)fs.f_blocks * fs.f_frsize));
		fact(_("Disk"), t);
	}
}

static void draw_general(Widget *wd, Surface *s)
{
	BFont *f = ui_font(0), *b = ui_font(1);
	int x = wd->x, y = wd->y, w = wd->w, lh = font_height(f) + 3, nw = 0;
	char t[80];
	icons_show(s, "computer", x + 4, y, 48);
	font_draw_fit(title, s, x + 66, y + 6 + font_ascent(title), w - 66, C_TEXT, os);
	snprintf(t, sizeof t, "Deskpad %s", DESKPAD_VERSION);
	font_draw(f, s, x + 66, y + 10 + font_height(title) + font_ascent(f), C_TEXT, t, -1);
	y += 60;
	for (int i = 0; i < nfacts; i++) {
		int fw = font_width(f, facts[i].name, -1);
		nw = fw > nw ? fw : nw;
	}
	for (int i = 0; i < nfacts; i++) {
		if (!*facts[i].name) {   /* (the heading, and a groove on to the edge) */
			int hw = font_width(b, facts[i].value, -1), my = y + font_height(b) / 2;
			font_draw(b, s, x, y + font_ascent(b), C_TEXT, facts[i].value, -1);
			line(s->pm, x + hw + 6, my, x + w - 1, my, C_SHADOW);
			line(s->pm, x + hw + 6, my + 1, x + w - 1, my + 1, C_HILIGHT);
			y += lh + 4;
			continue;
		}
		font_draw(f, s, x + 12, y + font_ascent(f), C_TEXT, facts[i].name, -1);
		char buf[400];
		const char *lines[4];
		int vx = x + 12 + nw + 16, n = font_words(f, facts[i].value, x + w - vx, buf, sizeof buf, lines, 4);
		for (int k = 0; k < n; k++, y += lh)
			font_draw(f, s, vx, y + font_ascent(f), C_TEXT, lines[k], -1);
		if (i + 1 < nfacts && !*facts[i + 1].name)
			y += 10;
		else
			y += 2;
	}
}

static void copy_facts(Widget *w)   /* (to be pasted where help's asked for) */
{
	(void)w;
	char t[MAX_FACTS * 400];
	size_t l = (size_t)snprintf(t, sizeof t, "%s\nDeskpad %s\n", os, DESKPAD_VERSION);
	for (int i = 0; i < nfacts; i++)
		if (*facts[i].name)
			l += (size_t)snprintf(t + l, sizeof t - l, "%s: %s\n", facts[i].name, facts[i].value);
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

/* ---------- Network Identification ---------- */

static UiWindow *rename_w;
static Widget *rename_e;

static void show_name(void)
{
	char host[256] = "", t[400];
	if (bus_get_string(HN, "StaticHostname", host, sizeof host) != 0 || !*host)
		gethostname(host, sizeof host - 1);
	snprintf(t, sizeof t, _("Full computer name:  %s"), host);
	ui_set_text(name_label, t);
	ui_redraw(sheet->win);
}

static void renamed(const char *error, void *arg)
{
	(void)arg;
	if (error) {
		char msg[600];
		snprintf(msg, sizeof msg, _("The computer couldn't be renamed:\n%s"), error);
		ui_message(_("System Properties"), msg);
	}
	if (sheet)
		show_name();
}

static void rename_ok(Widget *wd)
{
	(void)wd;
	const char *n = rename_e->text;
	int ok = *n && strlen(n) <= 63 && *n != '-';
	for (const char *p = n; *p && ok; p++)
		ok = isalnum((unsigned char)*p) || *p == '-';
	if (!ok) {
		ui_message(_("System Properties"), _("A computer name is letters, digits and hyphens (-), 63 at most, not "
		                                     "starting with a hyphen."));
		return;
	}
	char lower[64];
	snprintf(lower, sizeof lower, "%.63s", n);   /* (63 at most: checked above) */
	for (char *p = lower; *p; p++)
		*p = (char)tolower((unsigned char)*p);
	if (bus_call_async(HN, "SetStaticHostname", renamed, NULL, "sb", lower, 1) != 0)
		ui_message(_("System Properties"), _("The computer can't be renamed here: hostnamed (systemd) isn't answering."));
	ui_close(rename_w);
}

static void rename_cancel(Widget *wd)
{
	(void)wd;
	ui_close(rename_w);
}

static void rename_gone(UiWindow *uw)
{
	(void)uw;
	rename_w = NULL;
}

static void open_rename(Widget *wd)
{
	(void)wd;
	if (rename_w) {
		XRaiseWindow(ui_display(), rename_w->xwin);
		return;
	}
	rename_w = ui_window(_("Identification Changes"), 340, 140, 1);
	if (!rename_w)
		return;
	rename_w->on_destroy = rename_gone;
	ui_add(rename_w, UI_LABEL, 12, 12, 316, 30, _("You can change the name of this computer. It's how other computers "
	                                             "on the network see it."));
	ui_add(rename_w, UI_LABEL, 12, 56, 110, 16, _("Computer name:"));
	char host[256] = "";
	gethostname(host, sizeof host - 1);
	rename_e = ui_add(rename_w, UI_EDIT, 124, 52, 204, 21, host);
	Widget *b = ui_add(rename_w, UI_BUTTON, 340 - 12 - 75 * 2 - 6, 104, 75, 23, _("OK"));
	b->is_default = 1;
	b->on_change = rename_ok;
	b = ui_add(rename_w, UI_BUTTON, 340 - 12 - 75, 104, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = rename_cancel;
	rename_w->focus = rename_e;
	ui_show(rename_w);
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
	if (rename_w)
		ui_close(rename_w);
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

	ui_on_page(ui_add(uw, UI_LABEL, px, py + 4, pw, 30, _("Deskpad uses the following information to identify your "
	                                                    "computer on the network.")), sheet->tabs, P_NETWORK);
	name_label = ui_add(uw, UI_LABEL, px, py + 50, pw, 16, "");
	ui_on_page(name_label, sheet->tabs, P_NETWORK);
	Widget *b = ui_add(uw, UI_BUTTON, px + pw - 86, py + 90, 86, 23, _("Change..."));
	b->on_change = open_rename;
	ui_on_page(b, sheet->tabs, P_NETWORK);
	ui_on_page(ui_add(uw, UI_LABEL, px, py + 92, pw - 100, 30, _("To rename this computer, click Change.")), sheet->tabs,
	           P_NETWORK);
	show_name();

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
	b = ui_add(uw, UI_BUTTON, px + pw - 110, py + ph - 58, 110, 23, _("Turn On / Off"));
	b->on_change = toggle_startup;
	ui_on_page(b, sheet->tabs, P_STARTUP);
	start_note = ui_add(uw, UI_LABEL, px, py + ph - 28, pw, 30, _("Turned off here, they stay off for you only "
	                                                            "(~/.config/autostart)."));
	ui_on_page(start_note, sheet->tabs, P_STARTUP);
	fill_startup(-1);
	uw->focus = sheet->tabs;
	ui_show(uw);
}
