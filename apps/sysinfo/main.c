/* deskpad-sysinfo: System Information, as Windows' msinfo32 is: the computer described in full, a category at a
 * time (System Summary; Components: display, sound, storage, network, input, USB, processor, memory; Software
 * Environment: the kernel's modules, the environment), each an Item and its Value; all of it saved as a text
 * report, copied, or searched with Find. Read from /proc, /sys and the X server; nothing needs root. */
#define _GNU_SOURCE
#include "browse.h"
#include "clip.h"
#include "hwinfo.h"
#include "i18n.h"
#include "spd.h"
#include "ui.h"
#include "util.h"
#include "version.h"

#include <X11/keysym.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define MENU_H 20
#define FIND_H 34
#define TREE_W 210

extern char **environ;

/* the categories: a tree two levels deep */
enum { C_SUMMARY, C_COMPONENTS, C_DISPLAY, C_SOUND, C_STORAGE, C_NETWORK, C_INPUT, C_USB, C_CPU, C_MEMORY, C_SOFTWARE,
       C_MODULES, C_ENV, NCATS };
static const struct { const char *name, *icon; int level, parent; } cats[NCATS] = {
	[C_SUMMARY] = {N_("System Summary"), "deskpad-sysinfo", 0, -1},
	[C_COMPONENTS] = {N_("Components"), "folder", 0, -1},
	[C_DISPLAY] = {N_("Display"), "video-display", 1, C_COMPONENTS},
	[C_SOUND] = {N_("Sound Device"), "audio-card", 1, C_COMPONENTS},
	[C_STORAGE] = {N_("Storage"), "drive-harddisk", 1, C_COMPONENTS},
	[C_NETWORK] = {N_("Network"), "network-wired", 1, C_COMPONENTS},
	[C_INPUT] = {N_("Input"), "input-keyboard", 1, C_COMPONENTS},
	[C_USB] = {N_("USB"), "usb", 1, C_COMPONENTS},
	[C_CPU] = {N_("Processor"), "cpu", 1, C_COMPONENTS},
	[C_MEMORY] = {N_("Memory"), "deskpad-chip", 1, C_COMPONENTS},
	[C_SOFTWARE] = {N_("Software Environment"), "folder", 0, -1},
	[C_MODULES] = {N_("System Drivers"), "application-x-sharedlib", 1, C_SOFTWARE},
	[C_ENV] = {N_("Environment Variables"), "text-x-generic", 1, C_SOFTWARE},
};

/* a category's rows: "Item\tValue" (an empty Item: a heading of its own, for the next device) */
typedef struct { char **rows; int n, cap; } Table;
static Table tables[NCATS];

static UiWindow *win;
static Widget *menubar, *tree, *list, *find_l, *find_e, *find_b, *find_close, *find_cat;
static char tree_levels[NCATS], tree_expand[NCATS];
static int tree_cat[NCATS], ntree, open_[NCATS] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
static int cur_cat;
static int find_shown, find_at_cat, find_at_row = -1;

static void row(int c, const char *item, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void row(int c, const char *item, const char *fmt, ...)
{
	Table *t = &tables[c];
	char v[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(v, sizeof v, fmt, ap);
	va_end(ap);
	for (char *p = v; *p; p++)   /* (one line: a tab or a newline would break the columns) */
		if (*p == '\t' || *p == '\n')
			*p = ' ';
	if (*item && !*v)
		setf(v, sizeof v, "%s", _("Not Available"));
	if (t->n == t->cap) {
		int nc = t->cap ? t->cap * 2 : 32;
		char **nr = realloc(t->rows, (size_t)nc * sizeof *nr);
		if (!nr)
			return;
		t->rows = nr, t->cap = nc;
	}
	if (asprintf(&t->rows[t->n], "%s\t%s", item, v) >= 0)
		t->n++;
}

static void size_text(unsigned long long b, char *out, size_t n)
{
	i18n_size(out, (int)n, b);
}

/* ---------- System Summary ---------- */

static unsigned long long meminfo(const char *key)   /* (in bytes) */
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[256];
	unsigned long long v = 0;
	size_t kl = strlen(key);
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, key, kl) && line[kl] == ':') {
			v = strtoull(line + kl + 1, NULL, 10) * 1024;
			break;
		}
	if (f)
		fclose(f);
	return v;
}

static void os_release(const char *key, char *out, size_t n)
{
	*out = 0;
	FILE *f = fopen("/etc/os-release", "r");
	if (!f)
		f = fopen("/usr/lib/os-release", "r");
	char line[512];
	size_t kl = strlen(key);
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, key, kl) && line[kl] == '=') {
			char *v = line + kl + 1;
			v[strcspn(v, "\n")] = 0;
			size_t l = strlen(v);
			if (l >= 2 && (v[0] == '"' || v[0] == '\'') && v[l - 1] == v[0])
				v[l - 1] = 0, v++;
			setf(out, n, "%s", v);
			break;
		}
	if (f)
		fclose(f);
}

static void cpu_model(char *out, size_t n, int *threads, double *mhz)
{
	*out = 0;
	*threads = 0;
	*mhz = 0;
	FILE *f = fopen("/proc/cpuinfo", "r");
	char line[512];
	while (f && fgets(line, sizeof line, f)) {
		char *v = strchr(line, ':');
		if (!v)
			continue;
		v++;
		while (*v == ' ')
			v++;
		v[strcspn(v, "\n")] = 0;
		if (!strncmp(line, "processor", 9))
			(*threads)++;
		else if (!*out && !strncmp(line, "model name", 10))
			setf(out, n, "%s", v);
		else if (*mhz == 0 && !strncmp(line, "cpu MHz", 7))
			*mhz = atof(v);
	}
	if (f)
		fclose(f);
	unsigned long khz = hw_number("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", 0);
	if (khz)   /* (its top speed, not the one it's at now) */
		*mhz = khz / 1000.0;
}

static int cores(void)   /* (physical ones: the different core ids of each package) */
{
	char seen[1024] = "";
	int n = 0;
	for (int c = 0; c < 1024; c++) {
		char p[128], pk[16], co[16], key[40];
		snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/core_id", c);
		if (!hw_read(p, co, sizeof co))
			break;
		snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", c);
		hw_read(p, pk, sizeof pk);
		snprintf(key, sizeof key, "|%s:%s|", pk, co);
		if (!strstr(seen, key) && strlen(seen) + strlen(key) < sizeof seen) {
			strcat(seen, key);
			n++;
		}
	}
	return n;
}

static void summary(void)
{
	int c = C_SUMMARY;
	char t[512], u[512];
	struct utsname un;
	uname(&un);
	os_release("PRETTY_NAME", t, sizeof t);
	row(c, _("OS Name"), "%s", *t ? t : "Linux");
	row(c, _("Version"), "Linux %s (%s)", un.release, un.version);
	os_release("BUILD_ID", t, sizeof t);
	if (*t)
		row(c, _("OS Build"), "%s", t);
	row(c, _("Desktop"), "Deskpad %s", DESKPAD_VERSION);
	Display *d = ui_display();
	int rel = VendorRelease(d);
	int ours = strstr(ServerVendor(d), "X.Org") || strcasestr(ServerVendor(d), "XLibre");   /* (they number it alike) */
	if (ours && rel >= 12100000)   /* (X.Org's version in one number, as xdpyinfo reads
	                                                             it: 12101011 is 21.1.11) */
		row(c, _("Display Server"), "%s %d.%d.%d", ServerVendor(d), rel / 100000 % 100, rel / 1000 % 100, rel % 1000);
	else if (ours)
		row(c, _("Display Server"), "%s %d.%d.%d", ServerVendor(d), rel / 10000000, rel / 100000 % 100, rel / 1000 % 100);
	else
		row(c, _("Display Server"), "%s %d", ServerVendor(d), rel);
	t[0] = 0;
	if (gethostname(t, sizeof t - 1) == 0)
		t[sizeof t - 1] = 0;
	row(c, _("System Name"), "%s", t);
	hw_read("/sys/class/dmi/id/sys_vendor", t, sizeof t);
	row(c, _("System Manufacturer"), "%s", t);
	hw_read("/sys/class/dmi/id/product_name", t, sizeof t);
	hw_read("/sys/class/dmi/id/product_version", u, sizeof u);
	row(c, _("System Model"), "%s%s%s", t, *u && strcmp(u, "None") && strcmp(u, "To Be Filled By O.E.M.") ? " " : "",
	    *u && strcmp(u, "None") && strcmp(u, "To Be Filled By O.E.M.") ? u : "");
	row(c, _("System Type"), _("%s-based PC"), un.machine);
	unsigned long chassis = hw_number("/sys/class/dmi/id/chassis_type", 0);
	const char *role = chassis == 8 || chassis == 9 || chassis == 10 || chassis == 14 || chassis == 31 || chassis == 32
	                   ? _("Mobile")
	                   : chassis == 30 || chassis == 11 ? _("Tablet") : chassis == 17 || chassis == 23 ? _("Server") : _("Desktop");
	row(c, _("Platform Role"), "%s", role);
	int threads;
	double mhz;
	cpu_model(t, sizeof t, &threads, &mhz);
	char num[32];
	int nc = cores();
	row(c, _("Processor"), _("%s, %s MHz, %d Core(s), %d Logical Processor(s)"), t, i18n_number(num, sizeof num, mhz, 0),
	    nc ? nc : threads, threads);
	char bv[128] = "", bver[128] = "", bdate[64] = "";
	hw_read("/sys/class/dmi/id/bios_vendor", bv, sizeof bv);
	hw_read("/sys/class/dmi/id/bios_version", bver, sizeof bver);
	hw_bios_date("/sys/class/dmi/id", bdate, sizeof bdate);
	if (*bv || *bver)
		row(c, _("BIOS Version/Date"), "%s %s%s%s", bv, bver, *bdate ? ", " : "", bdate);
	int efi = access("/sys/firmware/efi", F_OK) == 0;
	row(c, _("BIOS Mode"), "%s", efi ? "UEFI" : _("Legacy"));
	if (efi) {   /* (SecureBoot's EFI variable: four bytes of attributes, then 1 or 0) */
		const char *sb = _("Unsupported");
		DIR *dir = opendir("/sys/firmware/efi/efivars");
		struct dirent *e;
		while (dir && (e = readdir(dir)))
			if (!strncmp(e->d_name, "SecureBoot-", 11)) {
				char p[PATH_MAX];
				snprintf(p, sizeof p, "/sys/firmware/efi/efivars/%s", e->d_name);
				FILE *f = fopen(p, "rb");
				unsigned char b[5];
				if (f && fread(b, 1, 5, f) == 5)
					sb = b[4] ? _("On") : _("Off");
				if (f)
					fclose(f);
			}
		if (dir)
			closedir(dir);
		row(c, _("Secure Boot State"), "%s", sb);
	}
	hw_read("/sys/class/dmi/id/board_vendor", t, sizeof t);
	row(c, _("BaseBoard Manufacturer"), "%s", t);
	hw_read("/sys/class/dmi/id/board_name", t, sizeof t);
	row(c, _("BaseBoard Product"), "%s", t);
	const char *lang = getenv("LC_ALL");
	if (!lang || !*lang)
		lang = getenv("LANG");
	row(c, _("Locale"), "%s", lang ? lang : "C");
	ssize_t l = readlink("/etc/localtime", t, sizeof t - 1);
	if (l > 0) {
		t[l] = 0;
		const char *z = strstr(t, "zoneinfo/");
		row(c, _("Time Zone"), "%s", z ? z + 9 : t);
	}
	char sz[48];
	unsigned long long installed = 0;
	DIR *dir = opendir("/sys/devices/system/memory");   /* (what's installed: every block of it, not what's left
	                                                       after the firmware's and the kernel's) */
	struct dirent *e;
	unsigned long long block = 0;
	if (dir) {
		block = strtoull(hw_readf(t, sizeof t, "/sys/devices/system/memory/block_size_bytes") ? t : "0", NULL, 16);
		while ((e = readdir(dir)))
			if (!strncmp(e->d_name, "memory", 6) && e->d_name[6] >= '0' && e->d_name[6] <= '9')
				installed += block;
		closedir(dir);
	}
	if (installed) {
		size_text(installed, sz, sizeof sz);
		row(c, _("Installed Physical Memory (RAM)"), "%s", sz);
	}
	size_text(meminfo("MemTotal"), sz, sizeof sz);
	row(c, _("Total Physical Memory"), "%s", sz);
	size_text(meminfo("MemAvailable"), sz, sizeof sz);
	row(c, _("Available Physical Memory"), "%s", sz);
	size_text(meminfo("SwapTotal"), sz, sizeof sz);
	row(c, _("Swap Space"), "%s", sz);
	size_text(meminfo("SwapFree"), sz, sizeof sz);
	row(c, _("Available Swap Space"), "%s", sz);
	struct sysinfo si;
	if (sysinfo(&si) == 0) {
		long up = si.uptime;
		row(c, _("Up Time"), _("%ld day(s), %ld hour(s), %ld minute(s)"), up / 86400, up / 3600 % 24, up / 60 % 60);
	}
	hw_read("/proc/cmdline", t, sizeof t);
	row(c, _("Kernel Command Line"), "%s", t);
}

/* ---------- Components ---------- */

static void pci_of_class(int c, unsigned base, unsigned sub, int any_sub)
{
	DIR *dir = opendir("/sys/bus/pci/devices");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (e->d_name[0] == '.')
			continue;
		char p[PATH_MAX], name[200] = "", maker[160] = "", drv[64] = "";
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/class", e->d_name);
		unsigned cls = (unsigned)hw_number(p, 0);
		if (cls >> 16 != base || (!any_sub && (cls >> 8 & 0xff) != sub))
			continue;
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/vendor", e->d_name);
		unsigned v = (unsigned)hw_number(p, 0);
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/device", e->d_name);
		unsigned dv = (unsigned)hw_number(p, 0);
		if (!hw_pci_name(v, dv, maker, sizeof maker, name, sizeof name))
			hw_pci_class_name(cls >> 8, name, sizeof name);
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/driver", e->d_name);
		hw_link_name(p, drv, sizeof drv);
		row(c, _("Name"), "%s", name);
		row(c, _("Manufacturer"), "%s", maker);
		row(c, _("PNP Device ID"), "PCI\\VEN_%04X&DEV_%04X", v, dv);
		row(c, _("Driver"), "%s", *drv ? drv : _("None"));
		row(c, _("Location"), "%s", e->d_name);
		if (base == 0x03) {   /* (a graphics card's memory, where its driver tells) */
			unsigned long long vram = 0;
			snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/mem_info_vram_total", e->d_name);
			vram = hw_number(p, 0);
			if (vram) {
				char sz[48];
				size_text(vram, sz, sizeof sz);
				row(c, _("Adapter RAM"), "%s", sz);
			}
		}
		row(c, "", "%s", "");
	}
	if (dir)
		closedir(dir);
}

static void display(void)
{
	int c = C_DISPLAY;
	pci_of_class(c, 0x03, 0, 1);
	DIR *dir = opendir("/sys/class/drm");   /* (the screens: each connector with one, and its mode) */
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (strncmp(e->d_name, "card", 4) || !strchr(e->d_name, '-'))
			continue;
		char st[32], mode[64] = "", name[64] = "", p[PATH_MAX];
		if (!hw_readf(st, sizeof st, "/sys/class/drm/%s/status", e->d_name) || strcmp(st, "connected"))
			continue;
		hw_readf(mode, sizeof mode, "/sys/class/drm/%s/modes", e->d_name);
		snprintf(p, sizeof p, "/sys/class/drm/%s/edid", e->d_name);
		unsigned char edid[256];
		size_t n = 0;
		FILE *f = fopen(p, "rb");
		if (f) {
			n = fread(edid, 1, sizeof edid, f);
			fclose(f);
		}
		hw_edid_name(edid, n, name, sizeof name);
		row(c, _("Monitor"), "%s", *name ? name : _("Generic PnP Monitor"));
		row(c, _("Connector"), "%s", strchr(e->d_name, '-') + 1);
		row(c, _("Best Resolution"), "%s", *mode ? mode : "-");
		row(c, "", "%s", "");
	}
	if (dir)
		closedir(dir);
	Display *d = ui_display();
	row(c, _("Screen"), "%d x %d, %d bits", DisplayWidth(d, DefaultScreen(d)), DisplayHeight(d, DefaultScreen(d)),
	    DefaultDepth(d, DefaultScreen(d)));
}

static void sound(void)
{
	int c = C_SOUND;
	FILE *f = fopen("/proc/asound/cards", "r");
	char line[512];
	while (f && fgets(line, sizeof line, f)) {   /* (" 0 [PCH ]: HDA-Intel - HDA Intel PCH" then its longer name) */
		int n;
		char id[64], rest[400];
		if (sscanf(line, " %d [%63[^]]]: %399[^\n]", &n, id, rest) == 3) {
			char *dash = strstr(rest, " - ");
			row(c, _("Name"), "%s", dash ? dash + 3 : rest);
			row(c, _("Driver"), "%.*s", dash ? (int)(dash - rest) : (int)strlen(rest), rest);
			row(c, _("Card"), "%d (%s)", n, id);
			row(c, "", "%s", "");
		}
	}
	if (f)
		fclose(f);
	if (!tables[c].n)
		row(c, _("Sound"), "%s", _("No sound card was found."));
}

static void storage(void)
{
	int c = C_STORAGE;
	DIR *dir = opendir("/sys/block");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		const char *n = e->d_name;
		if (n[0] == '.' || !strncmp(n, "loop", 4) || !strncmp(n, "ram", 3) || !strncmp(n, "zram", 4) ||
		    !strncmp(n, "dm-", 3))
			continue;
		char model[128] = "", vendor[64] = "", serial[96] = "", fw[64] = "", real[PATH_MAX], p[PATH_MAX], sz[48];
		hw_readf(model, sizeof model, "/sys/block/%s/device/model", n);
		hw_readf(vendor, sizeof vendor, "/sys/block/%s/device/vendor", n);
		if (!strncmp(vendor, "0x", 2))   /* (virtio's: a PCI number, not a name) */
			*vendor = 0;
		hw_readf(serial, sizeof serial, "/sys/block/%s/device/serial", n);
		snprintf(p, sizeof p, "/sys/block/%s/device", n);
		hw_disk_firmware(p, fw, sizeof fw);
		snprintf(p, sizeof p, "/sys/block/%s/size", n);
		size_text(hw_number(p, 0) * 512, sz, sizeof sz);
		snprintf(p, sizeof p, "/sys/block/%s/queue/rotational", n);
		int rot = (int)hw_number(p, 1);
		snprintf(p, sizeof p, "/sys/block/%s", n);
		const char *how = !realpath(p, real) ? "" : strstr(real, "/nvme") ? "NVMe" : strstr(real, "/usb") ? "USB" :
		                  strstr(real, "/virtio") ? "VirtIO" : strstr(real, "/ata") ? "SATA" : strstr(real, "/mmc") ? "SD/MMC" : "";
		int parts = 0;
		DIR *pd = opendir(p);
		struct dirent *pe;
		size_t nl = strlen(n);
		while (pd && (pe = readdir(pd)))
			parts += !strncmp(pe->d_name, n, nl) && pe->d_name[nl];
		if (pd)
			closedir(pd);
		row(c, _("Model"), "%s%s%s", strcmp(vendor, "ATA") && *vendor ? vendor : "", strcmp(vendor, "ATA") && *vendor ? " " : "",
		    *model ? model : n);
		row(c, _("Device"), "/dev/%s", n);
		row(c, _("Media Type"), "%s", !strncmp(n, "sr", 2) ? _("CD/DVD drive") : rot ? _("Hard disk drive (HDD)")
		                                                                              : _("Solid state drive (SSD)"));
		row(c, _("Interface Type"), "%s", *how ? how : "-");
		row(c, _("Size"), "%s", sz);
		row(c, _("Partitions"), "%d", parts);
		if (*serial)
			row(c, _("Serial Number"), "%s", serial);
		if (*fw)
			row(c, _("Firmware Revision"), "%s", fw);
		row(c, "", "%s", "");
	}
	if (dir)
		closedir(dir);
}

static void network(void)
{
	int c = C_NETWORK;
	DIR *dir = opendir("/sys/class/net");
	struct dirent *e;
	struct ifaddrs *ifa = NULL;
	getifaddrs(&ifa);
	while (dir && (e = readdir(dir))) {
		const char *n = e->d_name;
		if (n[0] == '.' || !strcmp(n, "lo"))
			continue;
		char mac[32] = "", oper[32] = "", p[PATH_MAX], drv[64] = "", name[200] = "", real[PATH_MAX];
		hw_readf(mac, sizeof mac, "/sys/class/net/%s/address", n);
		hw_readf(oper, sizeof oper, "/sys/class/net/%s/operstate", n);
		snprintf(p, sizeof p, "/sys/class/net/%s/device/driver", n);
		hw_link_name(p, drv, sizeof drv);
		snprintf(p, sizeof p, "/sys/class/net/%s/device", n);
		if (realpath(p, real) && strstr(real, "/pci") && !strstr(real, "/usb")) {
			unsigned v = (unsigned)strtoul(hw_readf(name, sizeof name, "%s/vendor", real) ? name : "0", NULL, 16);
			unsigned dv = (unsigned)strtoul(hw_readf(name, sizeof name, "%s/device", real) ? name : "0", NULL, 16);
			*name = 0;
			hw_pci_name(v, dv, NULL, 0, name, sizeof name);
		}
		snprintf(p, sizeof p, "/sys/class/net/%s/wireless", n);
		int wifi = access(p, F_OK) == 0;
		row(c, _("Name"), "%s", *name ? name : n);
		row(c, _("Adapter Type"), "%s", wifi ? _("Wireless") : *drv ? "Ethernet" : _("Virtual"));
		row(c, _("Interface"), "%s", n);
		row(c, _("MAC Address"), "%s", mac);
		row(c, _("State"), "%s", oper);
		snprintf(p, sizeof p, "/sys/class/net/%s/speed", n);
		long speed = (long)hw_number(p, 0);
		if (speed > 0 && speed < 1000000)
			row(c, _("Speed"), "%ld Mbps", speed);
		if (*drv)
			row(c, _("Driver"), "%s", drv);
		for (struct ifaddrs *a = ifa; a; a = a->ifa_next) {
			if (!a->ifa_addr || strcmp(a->ifa_name, n))
				continue;
			char ip[INET6_ADDRSTRLEN];
			if (a->ifa_addr->sa_family == AF_INET &&
			    inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, ip, sizeof ip))
				row(c, _("IP Address"), "%s", ip);
			else if (a->ifa_addr->sa_family == AF_INET6 &&
			         inet_ntop(AF_INET6, &((struct sockaddr_in6 *)a->ifa_addr)->sin6_addr, ip, sizeof ip))
				row(c, _("IP Address"), "%s", ip);
		}
		row(c, "", "%s", "");
	}
	if (ifa)
		freeifaddrs(ifa);
	if (dir)
		closedir(dir);
}

static void input(void)
{
	int c = C_INPUT;
	DIR *dir = opendir("/sys/class/input");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (strncmp(e->d_name, "input", 5))
			continue;
		char name[200] = "", phys[128] = "";
		hw_readf(name, sizeof name, "/sys/class/input/%s/name", e->d_name);
		hw_readf(phys, sizeof phys, "/sys/class/input/%s/phys", e->d_name);
		row(c, _("Name"), "%s", name);
		if (*phys)
			row(c, _("Location"), "%s", phys);
		row(c, "", "%s", "");
	}
	if (dir)
		closedir(dir);
}

static void usb(void)
{
	int c = C_USB;
	DIR *dir = opendir("/sys/bus/usb/devices");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (e->d_name[0] == '.' || strchr(e->d_name, ':') || !strncmp(e->d_name, "usb", 3))
			continue;
		char prod[160] = "", maker[128] = "", t[32] = "", speed[32] = "";
		unsigned v = (unsigned)strtoul(hw_readf(t, sizeof t, "/sys/bus/usb/devices/%s/idVendor", e->d_name) ? t : "0", NULL, 16);
		unsigned p = (unsigned)strtoul(hw_readf(t, sizeof t, "/sys/bus/usb/devices/%s/idProduct", e->d_name) ? t : "0", NULL, 16);
		char vname[128] = "", dname[160] = "";
		hw_usb_name(v, p, vname, sizeof vname, dname, sizeof dname);
		hw_readf(prod, sizeof prod, "/sys/bus/usb/devices/%s/product", e->d_name);
		hw_readf(maker, sizeof maker, "/sys/bus/usb/devices/%s/manufacturer", e->d_name);
		hw_readf(speed, sizeof speed, "/sys/bus/usb/devices/%s/speed", e->d_name);
		row(c, _("Name"), "%s", *prod ? prod : *dname ? dname : _("USB Device"));
		row(c, _("Manufacturer"), "%s", *maker ? maker : vname);
		row(c, _("PNP Device ID"), "USB\\VID_%04X&PID_%04X", v, p);
		if (*speed)
			row(c, _("Speed"), "%s Mbps", speed);
		row(c, _("Location"), "%s", e->d_name);
		row(c, "", "%s", "");
	}
	if (dir)
		closedir(dir);
}

static void processor(void)
{
	int c = C_CPU, threads;
	char t[256], num[32];
	double mhz;
	cpu_model(t, sizeof t, &threads, &mhz);
	row(c, _("Name"), "%s", t);
	row(c, _("Cores"), "%d", cores());
	row(c, _("Logical Processors"), "%d", threads);
	row(c, _("Maximum Speed"), "%s MHz", i18n_number(num, sizeof num, mhz, 0));
	for (int i = 0; i < 8; i++) {   /* (its caches: level, kind, size) */
		char lvl[8], type[32], sz[32];
		if (!hw_readf(lvl, sizeof lvl, "/sys/devices/system/cpu/cpu0/cache/index%d/level", i))
			break;
		hw_readf(type, sizeof type, "/sys/devices/system/cpu/cpu0/cache/index%d/type", i);
		hw_readf(sz, sizeof sz, "/sys/devices/system/cpu/cpu0/cache/index%d/size", i);
		char item[64];
		setf(item, sizeof item, _("L%s Cache (%s)"), lvl, !strcmp(type, "Data") ? _("data") : !strcmp(type, "Instruction")
		                                                    ? _("instructions") : _("unified"));
		row(c, item, _("%s per core"), sz);
	}
	FILE *f = fopen("/proc/cpuinfo", "r");   /* (what it can do, of what programs ask about most) */
	char line[8192];
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, "flags", 5)) {
			static const char *const want[] = {"sse2", "sse4_2", "avx", "avx2", "avx512f", "aes", "sha_ni", "vmx", "svm",
			                                   "ht"};
			static const char *const shown[] = {"SSE2", "SSE4.2", "AVX", "AVX2", "AVX-512", "AES-NI", "SHA", "VT-x",
			                                    "AMD-V", "Hyper-Threading"};
			char out[256] = "", w[32];
			size_t k = 0;
			size_t ll = strlen(line);
			if (ll && line[ll - 1] == '\n')
				line[ll - 1] = ' ';
			else if (ll + 1 < sizeof line)
				line[ll] = ' ', line[ll + 1] = 0;
			for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
				snprintf(w, sizeof w, " %s ", want[i]);
				if (strstr(line, w) && k + 20 < sizeof out)
					k += (size_t)snprintf(out + k, sizeof out - k, "%s%s", k ? ", " : "", shown[i]);
			}
			row(c, _("Instruction Sets"), "%s", out);
			break;
		}
	if (f)
		fclose(f);
	hw_read("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver", t, sizeof t);
	if (*t)
		row(c, _("Frequency Driver"), "%s", t);
	hw_read("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", t, sizeof t);
	if (*t)
		row(c, _("Power Plan (Governor)"), "%s", t);
}

/* ---------- Memory ---------- */

/* a memory slot as the firmware describes it (SMBIOS, which udev keeps in its database: readable by anyone) */
typedef struct {
	int present, spd;   /* (spd: which of the modules read is the one in it; -1) */
	unsigned long long bytes;
	int speed, running;
	int millivolts;
	char where[64], type[24], form[24], maker[64], part[64], serial[48];
} MemSlot;

/* a module's own chip, read (a "5-0052": the bus it's on and its address there) */
typedef struct { char at[32]; SpdInfo info; int used; } MemSpd;

static int by_place(const void *a, const void *b)
{
	return strcmp(((const MemSpd *)a)->at, ((const MemSpd *)b)->at);
}

/* the modules whose chip the kernel has a driver on (ee1004: DDR4, spd5118: DDR5), in the order they're on the bus */
static int read_spds(MemSpd *out, int max)
{
	const char *root = getenv("DESKPAD_SYSFS");
	static const char *const drivers[] = {"ee1004", "spd5118"};
	int n = 0;
	for (int d = 0; d < 2; d++) {
		char p[PATH_MAX];
		snprintf(p, sizeof p, "%s/bus/i2c/drivers/%s", root && *root ? root : "/sys", drivers[d]);
		DIR *dir = opendir(p);
		struct dirent *e;
		while (dir && (e = readdir(dir)) && n < max) {
			char f[PATH_MAX + 300];
			unsigned char b[2048];
			if (e->d_name[0] < '0' || e->d_name[0] > '9')
				continue;
			snprintf(f, sizeof f, "%s/%s/eeprom", p, e->d_name);
			FILE *fp = fopen(f, "rb");
			if (!fp)
				continue;
			size_t len = fread(b, 1, sizeof b, fp);
			fclose(fp);
			if (spd_decode(b, len, &out[n].info)) {
				out[n].used = 0;
				setf(out[n].at, sizeof out[n].at, "%s", e->d_name);
				n++;
			}
		}
		if (dir)
			closedir(dir);
	}
	qsort(out, (size_t)n, sizeof *out, by_place);
	return n;
}

/* the same serial number, as the firmware may write it: the four bytes in order, or turned around */
static int same_serial(const char *dmi, const char *spd)
{
	char back[12];
	if (strlen(spd) != 8)
		return 0;
	setf(back, sizeof back, "%.2s%.2s%.2s%.2s", spd + 6, spd + 4, spd + 2, spd);
	return !strcasecmp(dmi, spd) || !strcasecmp(dmi, back);
}

static void volts_text(int mv, char *out, size_t n)
{
	char num[32];
	setf(out, n, _("%s V"), i18n_number(num, sizeof num, mv / 1000.0, 2));
}

/* the memory's voltage as the board measures it, in millivolts: an input of one of its monitoring chips that the
 * driver names for the memory ("DIMM", "DRAM"); 0 when none is */
static int measured_volts(void)
{
	const char *root = getenv("DESKPAD_SYSFS");
	char p[PATH_MAX], label[64];
	for (int h = 0; h < 32; h++)
		for (int i = 0; i < 32; i++) {
			if (!hw_readf(label, sizeof label, "%s/class/hwmon/hwmon%d/in%d_label", root && *root ? root : "/sys", h, i))
				continue;
			if (!strcasestr(label, "dimm") && !strcasestr(label, "dram"))
				continue;
			snprintf(p, sizeof p, "%s/class/hwmon/hwmon%d/in%d_input", root && *root ? root : "/sys", h, i);
			unsigned long mv = hw_number(p, 0);
			if (mv >= 500 && mv <= 3000)
				return (int)mv;
		}
	return 0;
}

/* The firmware's word on the voltage is often not the truth: many leave the kind's usual one there whatever was
 * set, or nothing sensible ("1"). It's shown only when it could be right: not under what the kind of memory runs
 * at, and not just the usual one on memory run faster than its own profile says. */
static int believable_volts(const MemSlot *s, const SpdInfo *d)
{
	int usual = d && d->nprof ? d->prof[0].millivolts : !strcmp(s->type, "DDR4") ? 1200 : !strcmp(s->type, "DDR5") ? 1100
	            : !strcmp(s->type, "DDR3") ? 1350 : 0;
	int rated = d && d->nprof ? d->prof[0].mts : s->speed;
	if (!s->millivolts || !usual || s->millivolts < usual || s->millivolts > 2000)
		return 0;
	return !(s->millivolts == usual && s->running > rated);
}

/* a module's rated profiles: what its maker says it runs at, each with its timings in clock cycles */
static void spd_rows(int c, const SpdInfo *s)
{
	for (int i = 0; i < s->nprof; i++) {
		const SpdProfile *p = &s->prof[i];
		char v[32] = "", t[256];
		size_t k = 0;
		if (p->millivolts)
			volts_text(p->millivolts, v, sizeof v);
		row(c, _("Rated Profile"), "%s: DDR%d-%d%s%s", p->name, s->ddr, p->mts, *v ? ", " : "", v);
		row(c, _("Primary Timings"), "CL %d, tRCD %d, tRP %d, tRAS %d", p->cl, p->trcd, p->trp, p->tras);
		const struct { const char *name; int a, b, c3; } more[] = {
			{"tRC", p->trc, 0, 0},          {"tRFC", p->trfc1, p->trfc2, p->trfc4}, {"tRRD_S", p->trrd_s, 0, 0},
			{"tRRD_L", p->trrd_l, 0, 0},    {"tFAW", p->tfaw, 0, 0},                {"tWR", p->twr, 0, 0},
			{"tWTR_S", p->twtr_s, 0, 0},    {"tWTR_L", p->twtr_l, 0, 0},            {"tCCD_L", p->tccd_l, 0, 0},
			{"tRTP", p->trtp, 0, 0},
		};
		*t = 0;
		int shown = 0, rows = 0;
		for (size_t m = 0; m < sizeof more / sizeof *more; m++) {
			if (!more[m].a)
				continue;
			if (shown == 5) {   /* (five to a row: more than that doesn't fit the column) */
				row(c, rows++ ? "" : _("Secondary Timings"), "%s", t);
				*t = 0, k = 0, shown = 0;
			}
			k += (size_t)snprintf(t + k, sizeof t - k, "%s%s %d", k ? ", " : "", more[m].name, more[m].a);
			if (more[m].b)   /* (tRFC: for each of the refresh rates) */
				k += (size_t)snprintf(t + k, sizeof t - k, "/%d", more[m].b);
			if (more[m].c3)
				k += (size_t)snprintf(t + k, sizeof t - k, "/%d", more[m].c3);
			shown++;
		}
		if (*t)
			row(c, rows ? "" : _("Secondary Timings"), "%s", t);
	}
}

enum { MAXSLOT = 64, MAXSPD = 16 };

/* "1.2", "1.35", in millivolts: read here, whatever the language's decimal mark */
static int read_volts(const char *v)
{
	int whole = 0, frac = 0, digits = 0;
	const char *q = v;
	for (; *q >= '0' && *q <= '9' && whole < 100; q++)
		whole = whole * 10 + (*q - '0');
	if (*q == '.')
		for (q++; *q >= '0' && *q <= '9' && digits < 3; q++, digits++)
			frac = frac * 10 + (*q - '0');
	for (; digits < 3; digits++)
		frac *= 10;
	return whole * 1000 + frac;
}

/* one of the things the firmware says of a slot: k (kl long) is v */
static void read_slot(MemSlot *s, const char *k, size_t kl, const char *v)
{
#define IS(name) (kl == sizeof name - 1 && !strncmp(k, name, kl))
	if (IS("SIZE"))
		s->bytes = strtoull(v, NULL, 10), s->present = s->bytes > 0;
	else if (IS("LOCATOR"))
		setf(s->where, sizeof s->where, "%s", v);
	else if (IS("TYPE"))
		setf(s->type, sizeof s->type, "%s", strcmp(v, "Unknown") && strcmp(v, "Other") ? v : "");
	else if (IS("FORM_FACTOR"))
		setf(s->form, sizeof s->form, "%s", strcmp(v, "Unknown") && strcmp(v, "Other") ? v : "");
	else if (IS("MANUFACTURER"))
		setf(s->maker, sizeof s->maker, "%s", v);
	else if (IS("PART_NUMBER"))
		setf(s->part, sizeof s->part, "%s", v);
	else if (IS("SERIAL_NUMBER"))
		setf(s->serial, sizeof s->serial, "%s", v);
	else if (IS("SPEED_MTS"))
		s->speed = atoi(v);
	else if (IS("CONFIGURED_SPEED_MTS"))
		s->running = atoi(v);
	else if (IS("CONFIGURED_VOLTAGE"))
		s->millivolts = read_volts(v);
#undef IS
}

/* the slots as the firmware tells of them; slots: how many it says there are */
static void read_slots(MemSlot *slot, int *slots)
{
	const char *dir = getenv("DESKPAD_UDEV_DATA");
	char p[PATH_MAX], line[512];
	snprintf(p, sizeof p, "%s/+dmi:id", dir && *dir ? dir : "/run/udev/data");
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) {
		unsigned i;
		int at = 0;
		line[strcspn(line, "\n")] = 0;
		sscanf(line, "E:MEMORY_ARRAY_NUM_DEVICES=%d", slots);
		if (sscanf(line, "E:MEMORY_DEVICE_%u_%n", &i, &at) < 1 || !at || i >= MAXSLOT)
			continue;
		const char *k = line + at, *v = strchr(k, '=');
		if (!v++)
			continue;
		read_slot(&slot[i], k, (size_t)(v - 1 - k), v);
	}
	if (f)
		fclose(f);
}

/* the modules whose serial numbers the firmware left out: as many as chips left, taken in order */
static void match_loose(MemSlot *slot, MemSpd *spd, int nspd)
{
	int loose = 0;
	for (int k = 0; k < nspd; k++)
		loose += !spd[k].used;
	if (loose) {
		int unmatched = 0;
		for (int i = 0; i < MAXSLOT; i++)
			unmatched += slot[i].present && slot[i].spd < 0;
		for (int i = 0, k = 0; unmatched == loose && i < MAXSLOT; i++) {
			if (!slot[i].present || slot[i].spd >= 0)
				continue;
			while (spd[k].used)
				k++;
			slot[i].spd = k, spd[k].used = 1;
		}
	}
}

/* a slot, and the module in it (d: what its own chip says, or NULL) */
static void slot_rows(int c, const MemSlot *s, const SpdInfo *d, int measured)
{
	char type[64], sz[48];
	if (d)
		setf(type, sizeof type, "DDR%d%s%s", d->ddr, *d->kind ? " " : "", d->kind);
	else
		setf(type, sizeof type, "%s%s%s", s->type, *s->type && *s->form ? " " : "", s->form);
	row(c, _("Slot"), "%s", *s->where ? s->where : "-");
	size_text(s->bytes, sz, sizeof sz);
	row(c, _("Size"), "%s", sz);
	if (*type)
		row(c, _("Type"), "%s", type);
	if ((d && *d->maker) || *s->maker)
		row(c, _("Manufacturer"), "%s", d && *d->maker ? d->maker : s->maker);
	if ((d && *d->part) || *s->part)
		row(c, _("Part Number"), "%s", d && *d->part ? d->part : s->part);
	if (d || *s->serial)
		row(c, _("Serial Number"), "%s", d ? d->serial : s->serial);
	if (d && *d->chips)
		row(c, _("Memory Chips"), "%s", d->chips);
	if (d && d->year)
		row(c, _("Manufactured"), _("Week %d of %d"), d->week, d->year);
	if (d)
		row(c, _("Ranks"), "%d", d->ranks);
	if (s->running || s->speed) {
		char run[64], v[32];
		setf(run, sizeof run, _("%d MT/s"), s->running ? s->running : s->speed);
		if (!measured && believable_volts(s, d)) {
			volts_text(s->millivolts, v, sizeof v);
			row(c, _("Running At"), "%s, %s", run, v);
		} else
			row(c, _("Running At"), "%s", run);
	}
	if (d)
		spd_rows(c, d);
	row(c, "", "%s", "");
}

/* a module the firmware didn't tell of, or that couldn't be matched to what it told */
static void module_rows(int c, const MemSpd *m)
{
	const SpdInfo *d = &m->info;
	char sz[48];
	row(c, _("Slot"), "SPD %s", m->at);
	if (d->bytes) {
		size_text(d->bytes, sz, sizeof sz);
		row(c, _("Size"), "%s", sz);
	}
	row(c, _("Type"), "DDR%d%s%s", d->ddr, *d->kind ? " " : "", d->kind);
	if (*d->maker)
		row(c, _("Manufacturer"), "%s", d->maker);
	if (*d->part)
		row(c, _("Part Number"), "%s", d->part);
	row(c, _("Serial Number"), "%s", d->serial);
	if (*d->chips)
		row(c, _("Memory Chips"), "%s", d->chips);
	if (d->year)
		row(c, _("Manufactured"), _("Week %d of %d"), d->week, d->year);
	row(c, _("Ranks"), "%d", d->ranks);
	spd_rows(c, d);
	row(c, "", "%s", "");
}

static void memory(void)
{
	int c = C_MEMORY;
	static MemSlot slot[MAXSLOT];
	static MemSpd spd[MAXSPD];
	memset(slot, 0, sizeof slot);
	char sz[48];
	int slots = 0, filled = 0, running = 0;
	unsigned long long total = 0;
	read_slots(slot, &slots);
	int nspd = read_spds(spd, MAXSPD);
	for (int i = 0; i < MAXSLOT; i++) {
		MemSlot *s = &slot[i];
		s->spd = -1;
		if (!s->present)
			continue;
		filled++;
		total += s->bytes;
		int r = s->running ? s->running : s->speed;
		if (r && (!running || r < running))
			running = r;
		for (int k = 0; k < nspd && s->spd < 0; k++)   /* (its chip: the one with its serial number) */
			if (!spd[k].used && same_serial(s->serial, spd[k].info.serial))
				s->spd = k, spd[k].used = 1;
	}
	match_loose(slot, spd, nspd);
	if (!filled && !nspd) {
		row(c, _("Memory Modules"), "%s", "");
		return;
	}
	if (total) {
		size_text(total, sz, sizeof sz);
		row(c, _("Installed Physical Memory (RAM)"), "%s", sz);
	}
	if (slots > 0 && filled)
		row(c, _("Slots Used"), _("%d of %d"), filled, slots);
	if (running)
		row(c, _("Running At"), _("%d MT/s"), running);
	int measured = measured_volts();
	if (measured) {
		char v[32];
		volts_text(measured, v, sizeof v);
		row(c, _("Measured Voltage"), "%s", v);
	}
	if (tables[c].n)
		row(c, "", "%s", "");
	for (int i = 0; i < MAXSLOT; i++)
		if (slot[i].present)
			slot_rows(c, &slot[i], slot[i].spd >= 0 ? &spd[slot[i].spd].info : NULL, measured);
	for (int k = 0; k < nspd; k++)
		if (!spd[k].used)
			module_rows(c, &spd[k]);
}

/* ---------- Software Environment ---------- */

static void modules(void)
{
	int c = C_MODULES;
	FILE *f = fopen("/proc/modules", "r");
	char line[1024];
	while (f && fgets(line, sizeof line, f)) {   /* ("name size uses users state address") */
		char name[64], users[512];
		unsigned long size;
		int uses;
		if (sscanf(line, "%63s %lu %d %511s", name, &size, &uses, users) == 4) {
			char sz[48];
			size_text(size, sz, sizeof sz);
			if (!strcmp(users, "-"))
				row(c, name, "%s", sz);
			else {
				users[strlen(users) - (users[strlen(users) - 1] == ',')] = 0;
				row(c, name, _("%s, used by %s"), sz, users);
			}
		}
	}
	if (f)
		fclose(f);
}

static int by_text(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void env(void)
{
	int c = C_ENV;
	for (char **e = environ; *e; e++) {
		const char *eq = strchr(*e, '=');
		if (!eq)
			continue;
		char k[256];
		setf(k, sizeof k, "%.*s", (int)(eq - *e), *e);
		row(c, k, "%s", eq + 1);
	}
	qsort(tables[c].rows, (size_t)tables[c].n, sizeof *tables[c].rows, by_text);
}

static void gather(void)
{
	for (int i = 0; i < NCATS; i++) {
		for (int k = 0; k < tables[i].n; k++)
			free(tables[i].rows[k]);
		tables[i].n = 0;
	}
	summary();
	display();
	sound();
	storage();
	network();
	input();
	usb();
	processor();
	memory();
	modules();
	env();
	for (int i = 0; i < NCATS; i++)   /* (no blank row at the end) */
		if (tables[i].n && tables[i].rows[tables[i].n - 1][0] == '\t')
			free(tables[i].rows[--tables[i].n]);
}

/* ---------- the window ---------- */

static void show_cat(int c)
{
	cur_cat = c;
	const Table *t = &tables[c];
	if (!t->n && (c == C_COMPONENTS || c == C_SOFTWARE)) {
		const char *none[] = {_("\tChoose one of the categories under this one.")};
		ui_set_items(list, none, 1);
	} else
		ui_set_items(list, (const char *const *)t->rows, t->n);
	list->value = -1;
	list->scroll = 0;
	ui_redraw(win);
}

static void fill_tree(void)
{
	const char *items[NCATS], *icons[NCATS];
	ntree = 0;
	int sel = 0;
	for (int i = 0; i < NCATS; i++) {
		if (cats[i].parent >= 0 && !open_[cats[i].parent])
			continue;
		if (i == cur_cat)
			sel = ntree;
		tree_cat[ntree] = i;
		tree_levels[ntree] = (char)cats[i].level;
		tree_expand[ntree] = i == C_COMPONENTS || i == C_SOFTWARE ? (open_[i] ? 2 : 1) : 0;
		icons[ntree] = cats[i].icon;
		items[ntree++] = _(cats[i].name);
	}
	tree->levels = tree_levels;
	tree->expand = tree_expand;
	ui_set_items(tree, items, ntree);
	ui_set_item_icons(tree, icons, ntree);
	tree->value = sel;
}

static void tree_toggled(Widget *w, int i)
{
	(void)w;
	int c = tree_cat[i];
	open_[c] = !open_[c];
	if (!open_[c] && cats[cur_cat].parent == c)
		cur_cat = c;
	fill_tree();
	show_cat(cur_cat);
}

static void tree_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < ntree && tree_cat[w->value] != cur_cat)
		show_cat(tree_cat[w->value]);
}

static int chars(const char *s, int n)
{
	int k = 0;
	for (int i = 0; i < n; i++)
		k += ((unsigned char)s[i] & 0xc0) != 0x80;
	return k;
}

/* the report: every category, as "[name]" then "Item\tValue" lines */
static int write_report(FILE *f)
{
	time_t now = time(NULL);
	char when[64];
	strftime(when, sizeof when, "%c", localtime(&now));
	fprintf(f, "%s\n%s\n\n", _("System Information report"), when);
	for (int c = 0; c < NCATS; c++) {
		if (!tables[c].n)
			continue;
		fprintf(f, "[%s]\n\n", _(cats[c].name));
		int w = 0;   /* (the Items' width, in characters: UTF-8's continuation bytes don't count) */
		for (int i = 0; i < tables[c].n; i++) {
			int l = chars(tables[c].rows[i], (int)strcspn(tables[c].rows[i], "\t"));
			if (l > w && l < 40)
				w = l;
		}
		for (int i = 0; i < tables[c].n; i++) {
			const char *r = tables[c].rows[i], *tab = strchr(r, '\t');
			int l = tab ? (int)(tab - r) : (int)strlen(r);
			if (!l && !(tab && tab[1]))   /* (no Item and no Value: a blank line; a Value alone goes on from the row above) */
				fprintf(f, "\n");
			else
				fprintf(f, "%.*s%*s  %s\n", l, r, w > chars(r, l) ? w - chars(r, l) : 0, "", tab ? tab + 1 : "");
		}
		fprintf(f, "\n");
	}
	return fflush(f);
}

static void saved(const char *path, int type)
{
	(void)type;
	FILE *f = fopen(path, "w");
	int ok = f && write_report(f) == 0;
	if (f && fclose(f) != 0)
		ok = 0;
	if (!ok) {
		char t[PATH_MAX + 100];
		setf(t, sizeof t, _("The report couldn't be saved to %s."), path);
		ui_message(_("System Information"), t);
	}
}

static void save_report(void)
{
	const char *home = getenv("HOME");
	const char *const types[] = {_("Text Files (*.txt)")}, *const exts[] = {".txt"};
	char name[64];
	char host[64] = "";
	gethostname(host, sizeof host - 1);
	setf(name, sizeof name, "%s.txt", *host ? host : "System Information");
	file_save_as(win, home, name, types, exts, 1, 0, saved);
}

static void copy_rows(void)
{
	int sel[1];
	int n = ui_list_selected(list, sel, 1);
	char *s = NULL;
	size_t len = 0;
	FILE *f = open_memstream(&s, &len);
	if (!f)
		return;
	const Table *t = &tables[cur_cat];
	for (int i = 0; i < t->n; i++)
		if (!n || i == list->value)   /* (the row chosen; none: the whole category) */
			fprintf(f, "%s\n", t->rows[i]);
	fclose(f);
	clip_set_text(s);
	free(s);
}

/* Find: the next row, from the one after the last found, through every category */
static void find_next(Widget *w)
{
	(void)w;
	char want[256], low[2048];
	i18n_fold(find_e->text, want, sizeof want);
	if (!*want)
		return;
	int only = find_cat->value;
	int c0 = only ? cur_cat : find_at_cat;
	for (int step = 0; step <= (only ? 1 : NCATS); step++) {
		int c = only ? cur_cat : (c0 + step) % NCATS;
		int from = step == 0 && c == find_at_cat ? find_at_row + 1 : 0;
		for (int i = from; i < tables[c].n; i++) {
			i18n_fold(tables[c].rows[i], low, sizeof low);
			if (strstr(low, want)) {
				find_at_cat = c, find_at_row = i;
				if (c != cur_cat) {
					for (int p = cats[c].parent; p >= 0; p = cats[p].parent)
						open_[p] = 1;
					cur_cat = c;
					fill_tree();
					show_cat(c);
				}
				list->value = i;
				ui_list_show(list, i);
				ui_redraw(win);
				return;
			}
		}
		if (only)
			break;
	}
	find_at_row = -1;
	ui_message(_("System Information"), _("Search complete: nothing more was found."));
}

static void layout(UiWindow *uw);

static void show_find(int on)
{
	find_shown = on;
	find_l->hidden = find_e->hidden = find_b->hidden = find_close->hidden = find_cat->hidden = !on;
	layout(win);
	if (on)
		win->focus = find_e;
	ui_redraw(win);
}

static void find_close_clicked(Widget *w)
{
	(void)w;
	show_find(0);
}

static void find_typed(Widget *w)
{
	(void)w;
	find_at_row = -1;
	find_at_cat = cur_cat;
}

enum { M_SAVE = 1, M_EXIT, M_COPY, M_FIND, M_REFRESH, M_ABOUT };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_SAVE: save_report(); break;
	case M_EXIT: ui_quit(); break;
	case M_COPY: copy_rows(); break;
	case M_FIND: show_find(!find_shown); break;
	case M_REFRESH:
		gather();
		show_cat(cur_cat);
		break;
	case M_ABOUT: {
		char t[300];
		setf(t, sizeof t, _("System Information\nDeskpad %s\n\nDescribes the computer: its hardware and its software."),
		     DESKPAD_VERSION);
		ui_message(_("About System Information"), t);
		break;
	}
	}
}

static void menubar_clicked(Widget *w)
{
	UiMenuItem m[4];
	if (w->value == 0) {
		m[0] = (UiMenuItem){.label = _("Save Report...\tCtrl+S"), .id = M_SAVE};
		m[1] = (UiMenuItem){.separator = 1};
		m[2] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
		ui_menubar_open(w, m, 3, menu_chosen);
	} else if (w->value == 1) {
		m[0] = (UiMenuItem){.label = _("Copy\tCtrl+C"), .id = M_COPY};
		m[1] = (UiMenuItem){.separator = 1};
		m[2] = (UiMenuItem){.label = _("Find\tCtrl+F"), .id = M_FIND, .checked = find_shown};
		ui_menubar_open(w, m, 3, menu_chosen);
	} else if (w->value == 2) {
		m[0] = (UiMenuItem){.label = _("Refresh\tF5"), .id = M_REFRESH};
		ui_menubar_open(w, m, 1, menu_chosen);
	} else {
		m[0] = (UiMenuItem){.label = _("About System Information"), .id = M_ABOUT};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
}

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h, bottom = H - (find_shown ? FIND_H : 0);
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	tree->x = 0, tree->y = MENU_H, tree->w = TREE_W, tree->h = bottom - MENU_H;
	list->x = TREE_W + 2, list->y = MENU_H, list->w = W - TREE_W - 2, list->h = bottom - MENU_H;
	list->col_w[1] = list->w - list->col_w[0] - 4 - 16;
	int y = bottom + 7, x = 8;
	BFont *f = ui_font(0);
	int lw = font_width(f, find_l->text, -1) + 2;
	find_l->x = x, find_l->y = y + 3, find_l->w = lw, find_l->h = 16;
	x += lw + 6;
	find_e->x = x, find_e->y = y, find_e->w = 220, find_e->h = 21;
	x += 220 + 10;
	int cw = font_width(f, find_cat->text, -1) + 24;
	find_cat->x = x, find_cat->y = y + 2, find_cat->w = cw, find_cat->h = 18;
	x += cw + 10;
	int bw = font_width(f, find_b->text, -1) + 20, cw2 = font_width(f, find_close->text, -1) + 20;
	find_b->x = x, find_b->y = y - 1, find_b->w = bw > 90 ? bw : 90, find_b->h = 23;
	find_close->x = x + find_b->w + 6, find_close->y = y - 1, find_close->w = cw2 > 90 ? cw2 : 90, find_close->h = 23;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int ctrl = state & ControlMask;
	if (sym == XK_F5) {
		menu_chosen(win, M_REFRESH);
		return 1;
	}
	if (ctrl && (sym == XK_f || sym == XK_F)) {
		show_find(1);
		return 1;
	}
	if (ctrl && (sym == XK_s || sym == XK_S)) {
		save_report();
		return 1;
	}
	if (ctrl && (sym == XK_c || sym == XK_C) && win->focus == list) {
		copy_rows();
		return 1;
	}
	if (sym == XK_Escape && find_shown) {
		show_find(0);
		return 1;
	}
	return sym == XK_Escape;   /* (a window, not a dialog: Escape doesn't close it) */
}

static void report_to(const char *path)   /* (deskpad-sysinfo --report FILE: no window) */
{
	gather();
	FILE *f = !strcmp(path, "-") ? stdout : fopen(path, "w");
	if (!f || write_report(f) != 0 || (f != stdout && fclose(f) != 0)) {
		fprintf(stderr, "deskpad-sysinfo: %s couldn't be written\n", path);
		exit(1);
	}
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-sysinfo");
	if (ui_init()) {
		fprintf(stderr, "deskpad-sysinfo: can't open the display\n");
		return 1;
	}
	if (argc > 2 && !strcmp(argv[1], "--report")) {
		report_to(argv[2]);
		return 0;
	}
	clip_init(ui_display());
	ui_event_hook(clip_event);
	win = ui_window(_("System Information"), 820, 540, 0);
	if (!win)
		return 1;
	ui_main_window(win);
	ui_window_icon_named(win, "deskpad-sysinfo");
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	tree = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	tree->view = UI_VIEW_DETAILS;
	tree->full_row = 1;
	tree->on_expand = tree_toggled;
	tree->on_change = tree_chosen;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("Item"), _("Value")};
	const int widths[] = {220, 360}, right[] = {0, 0};
	ui_list_columns(list, cols, widths, right, 2);
	find_l = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Find what:"));
	find_e = ui_add(win, UI_EDIT, 0, 0, 10, 10, "");
	find_e->on_activate = find_next;
	find_e->on_change = find_typed;
	find_cat = ui_add(win, UI_CHECK, 0, 0, 10, 10, _("Search selected category only"));
	find_b = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Find Next"));
	find_b->on_change = find_next;
	find_close = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Close Find"));
	find_close->on_change = find_close_clicked;
	find_l->hidden = find_e->hidden = find_b->hidden = find_close->hidden = find_cat->hidden = 1;
	gather();
	fill_tree();
	show_cat(C_SUMMARY);
	layout(win);
	win->focus = tree;
	ui_show(win);
	ui_run();
	clip_keep();
	return 0;
}
