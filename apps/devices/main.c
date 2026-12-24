/* deskpad-devices: Device Manager, as Windows' is: the computer's hardware as a tree by kind, each device's
 * Properties (General, Driver, Details: its firmware too); the ones without a driver marked. Read from /sys and /proc, named from
 * hwdata's lists; the tree is read again when the kernel tells of a device coming or going (its uevents). */
#define _GNU_SOURCE
#include "clip.h"
#include "config.h"
#include "firmware.h"
#include "hwinfo.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"
#include "version.h"

#include <X11/keysym.h>
#include <dirent.h>
#include <limits.h>
#include <linux/netlink.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

enum { K_AUDIO, K_BATTERY, K_BT, K_CAMERA, K_COMPUTER, K_DISK, K_DISPLAY, K_DVD, K_FIRMWARE, K_GAME, K_HID, K_KEYBOARD, K_MICE,
       K_MONITOR, K_NET, K_OTHER, K_PROC, K_STORAGE, K_SYSTEM, K_USB, NKINDS };

static const struct { const char *name, *icon; } kinds[NKINDS] = {
	[K_AUDIO] = {N_("Sound, video and game controllers"), "audio-card"},
	[K_BATTERY] = {N_("Batteries"), "battery"},
	[K_BT] = {N_("Bluetooth"), "bluetooth"},
	[K_CAMERA] = {N_("Cameras"), "camera-photo"},
	[K_COMPUTER] = {N_("Computer"), "computer"},
	[K_DISK] = {N_("Disk drives"), "drive-harddisk"},
	[K_DISPLAY] = {N_("Display adapters"), "video-card"},
	[K_DVD] = {N_("DVD/CD-ROM drives"), "drive-optical"},
	[K_FIRMWARE] = {N_("Firmware"), "deskpad-chip"},
	[K_GAME] = {N_("Game controllers"), "input-gaming"},
	[K_HID] = {N_("Human Interface Devices"), "preferences-desktop-peripherals"},
	[K_KEYBOARD] = {N_("Keyboards"), "input-keyboard"},
	[K_MICE] = {N_("Mice and other pointing devices"), "input-mouse"},
	[K_MONITOR] = {N_("Monitors"), "video-display"},
	[K_NET] = {N_("Network adapters"), "network-wired"},
	[K_OTHER] = {N_("Other devices"), "dialog-question"},
	[K_PROC] = {N_("Processors"), "cpu"},
	[K_STORAGE] = {N_("Storage controllers"), "cpu"},
	[K_SYSTEM] = {N_("System devices"), "computer"},
	[K_USB] = {N_("Universal Serial Bus controllers"), "usb"},
};

typedef struct {
	int kind;
	const char *icon;     /* (its own; NULL: its kind's) */
	char name[160], maker[128], location[128], driver[64], ids[160], cls[96];
	char sys[PATH_MAX];   /* (its folder in /sys: "" for none) */
	int nodriver;         /* (one that should have a driver, and hasn't) */
	int hidden;           /* (virtual: shown with View > Show hidden devices) */
} Dev;

static Dev *devs;
static int ndevs, cdevs;
static int show_hidden;
static int by_connection;     /* View > Devices by connection: each under what it's plugged into */
static char opened[NKINDS];   /* (the kinds opened in the tree) */
static char **shut;           /* (by connection: the devices closed by hand, by their /sys folders; the rest open) */
static int nshut;
static char host[256];

/* the tree's rows: the computer, its kinds, their devices */
typedef struct { int kind, dev; } Row;   /* (kind -1: the computer; dev -1: a kind's row) */
static int *parent_of;        /* (by connection: each device's parent among them, -1: the computer itself) */
static Row *rows;
static int nrows;
static char *levels, *expand;

static UiWindow *win;
static Widget *menubar, *tree, *status;

#define MENU_H 20
#define STATUS_H 20

static Dev *add_dev(int kind)
{
	if (ndevs == cdevs) {
		int c = cdevs ? cdevs * 2 : 64;
		Dev *n = realloc(devs, (size_t)c * sizeof *n);
		if (!n)
			return NULL;
		devs = n, cdevs = c;
	}
	Dev *d = &devs[ndevs++];
	memset(d, 0, sizeof *d);
	d->kind = kind;
	return d;
}

static void driver_of(const char *sys, char *out, size_t n)
{
	char p[PATH_MAX];
	setf(p, sizeof p, "%s/driver", sys);
	if (!hw_link_name(p, out, n))
		*out = 0;
}

/* ---------- reading what's there ---------- */

static void scan_computer(void)
{
	char vendor[128] = "", product[128] = "";
	hw_read("/sys/class/dmi/id/sys_vendor", vendor, sizeof vendor);
	hw_read("/sys/class/dmi/id/product_name", product, sizeof product);
	Dev *d = add_dev(K_COMPUTER);
	if (!d)
		return;
	if (*product && strcmp(product, "To Be Filled By O.E.M."))
		setf(d->name, sizeof d->name, "%s%s%s", vendor, *vendor ? " " : "", product);
	else
		setf(d->name, sizeof d->name, "%s", _("ACPI x64-based PC"));
	setf(d->maker, sizeof d->maker, "%s", vendor);
	setf(d->sys, sizeof d->sys, "/sys/class/dmi/id");
}

static int pci_kind(unsigned cls, int has_driver)
{
	unsigned base = cls >> 16, sub = cls >> 8 & 0xff;
	switch (base) {
	case 0x01: return K_STORAGE;
	case 0x02: return K_NET;
	case 0x03: return K_DISPLAY;
	case 0x04: return K_AUDIO;
	case 0x09: return K_HID;
	case 0x0c: return sub == 0x03 ? K_USB : K_SYSTEM;
	case 0x0d: return sub == 0x11 ? K_BT : K_NET;
	case 0x05: case 0x06: case 0x08: case 0x0b: case 0x11: case 0x07: case 0x10: case 0x12: case 0x13:
		return K_SYSTEM;
	default: return has_driver ? K_SYSTEM : K_OTHER;
	}
}

static void scan_pci(void)
{
	DIR *dir = opendir("/sys/bus/pci/devices");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (e->d_name[0] == '.')
			continue;
		char sys[PATH_MAX], p[PATH_MAX + 32], drv[64];
		setf(sys, sizeof sys, "/sys/bus/pci/devices/%s", e->d_name);
		setf(p, sizeof p, "%s/class", sys);
		unsigned cls = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "%s/vendor", sys);
		unsigned ven = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "%s/device", sys);
		unsigned dev = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "%s/subsystem_vendor", sys);
		unsigned sv = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "%s/subsystem_device", sys);
		unsigned sd = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "%s/revision", sys);
		unsigned rev = (unsigned)hw_number(p, 0);
		driver_of(sys, drv, sizeof drv);
		Dev *d = add_dev(pci_kind(cls, *drv != 0));
		if (!d)
			break;
		setf(d->sys, sizeof d->sys, "%s", sys);
		setf(d->driver, sizeof d->driver, "%s", drv);
		char cname[96] = "";
		hw_pci_class_name(cls >> 8, cname, sizeof cname);
		setf(d->cls, sizeof d->cls, "%s", cname);
		if (!hw_pci_name(ven, dev, d->maker, sizeof d->maker, d->name, sizeof d->name))
			setf(d->name, sizeof d->name, "%s", *cname ? cname : _("PCI Device"));
		unsigned bus = 0, slot = 0, fn = 0;
		sscanf(e->d_name, "%*x:%x:%x.%x", &bus, &slot, &fn);
		setf(d->location, sizeof d->location, _("PCI bus %u, device %u, function %u"), bus, slot, fn);
		setf(d->ids, sizeof d->ids, "PCI\\VEN_%04X&DEV_%04X&SUBSYS_%04X%04X&REV_%02X", ven, dev, sd, sv, rev);
		unsigned base = cls >> 16;   /* (bridges and the like work without one) */
		d->nodriver = !*drv && base != 0x06 && base != 0x05 && base != 0x08 && base != 0x0b && base != 0x11;
	}
	if (dir)
		closedir(dir);
}

/* the drivers of a USB device's interfaces ("btusb, uvcvideo"), and the kind they make it; -1: leave it out (it's
   listed as what it is elsewhere: an input device, a network adapter) */
static int usb_interfaces(const char *name, char *drivers, size_t n, int *nodriver)
{
	char pat[64];
	setf(pat, sizeof pat, "%s:", name);
	size_t pl = strlen(pat);
	DIR *dir = opendir("/sys/bus/usb/devices");
	struct dirent *e;
	int kind = K_USB, only_hid = 1, any = 0;
	size_t k = 0;
	*drivers = 0;
	*nodriver = 0;
	while (dir && (e = readdir(dir))) {
		if (strncmp(e->d_name, pat, pl))
			continue;
		char p[PATH_MAX], drv[64];
		setf(p, sizeof p, "/sys/bus/usb/devices/%s/bInterfaceClass", e->d_name);
		unsigned c = (unsigned)hw_number(p, 0xff);
		setf(p, sizeof p, "/sys/bus/usb/devices/%s/bInterfaceSubClass", e->d_name);
		unsigned sc = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "/sys/bus/usb/devices/%s", e->d_name);
		driver_of(p, drv, sizeof drv);
		any = 1;
		if (c != 0x03)
			only_hid = 0;
		if (c == 0x01 && kind == K_USB)
			kind = K_AUDIO;
		else if (c == 0x0e)
			kind = K_CAMERA;
		else if (c == 0xe0 && sc == 0x01)
			kind = K_BT;
		else if ((c == 0x02 || c == 0x0a) && *drv && kind == K_USB)
			kind = -2;   /* (a network adapter: its interface lists it) */
		if (!*drv)
			*nodriver = 1;
		else if (!strstr(drivers, drv) && k + strlen(drv) + 3 < n)
			k += (size_t)snprintf(drivers + k, n - k, "%s%s", k ? ", " : "", drv);
	}
	if (dir)
		closedir(dir);
	if (any && only_hid && !*nodriver)
		return -1;
	return kind == -2 ? -1 : kind;
}

static void scan_usb(void)
{
	DIR *dir = opendir("/sys/bus/usb/devices");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (e->d_name[0] == '.' || strchr(e->d_name, ':'))
			continue;
		char sys[PATH_MAX], p[PATH_MAX + 32], drivers[128];
		setf(sys, sizeof sys, "/sys/bus/usb/devices/%s", e->d_name);
		setf(p, sizeof p, "%s/bDeviceClass", sys);
		unsigned cls = (unsigned)hw_number(p, 0);
		setf(p, sizeof p, "%s/idVendor", sys);
		unsigned ven = (unsigned)strtoul(hw_readf(drivers, sizeof drivers, "%s", p) ? drivers : "0", NULL, 16);
		setf(p, sizeof p, "%s/idProduct", sys);
		unsigned prod = (unsigned)strtoul(hw_readf(drivers, sizeof drivers, "%s", p) ? drivers : "0", NULL, 16);
		setf(p, sizeof p, "%s/bcdDevice", sys);
		unsigned bcd = (unsigned)strtoul(hw_readf(drivers, sizeof drivers, "%s", p) ? drivers : "0", NULL, 16);
		int root = !strncmp(e->d_name, "usb", 3), nodrv = 0, kind = K_USB;
		if (cls == 0x09)
			*drivers = 0;
		else
			kind = usb_interfaces(e->d_name, drivers, sizeof drivers, &nodrv);
		if (kind < 0)
			continue;
		Dev *d = add_dev(kind);
		if (!d)
			break;
		setf(d->sys, sizeof d->sys, "%s", sys);
		char vname[128] = "", dname[160] = "", prodname[160] = "", maker[128] = "";
		hw_usb_name(ven, prod, vname, sizeof vname, dname, sizeof dname);
		setf(p, sizeof p, "%s/product", sys);
		hw_read(p, prodname, sizeof prodname);
		setf(p, sizeof p, "%s/manufacturer", sys);
		hw_read(p, maker, sizeof maker);
		if (root)
			setf(d->name, sizeof d->name, "%s", _("USB Root Hub"));
		else if (cls == 0x09)
			setf(d->name, sizeof d->name, "%s", _("Generic USB Hub"));
		else
			setf(d->name, sizeof d->name, "%s", *prodname ? prodname : *dname ? dname : _("USB Device"));
		setf(d->maker, sizeof d->maker, "%s", *vname ? vname : maker);
		if (cls == 0x09) {
			driver_of(sys, d->driver, sizeof d->driver);
			if (!*d->driver)
				setf(d->driver, sizeof d->driver, "hub");
		} else
			setf(d->driver, sizeof d->driver, "%s", drivers);
		d->nodriver = nodrv;
		unsigned bus = 0;
		const char *port = strchr(e->d_name, '-');
		sscanf(e->d_name, root ? "usb%u" : "%u", &bus);
		if (root)
			setf(d->location, sizeof d->location, _("USB bus %u"), bus);
		else
			setf(d->location, sizeof d->location, _("USB bus %u, port %s"), bus, port ? port + 1 : "?");
		setf(d->ids, sizeof d->ids, "USB\\VID_%04X&PID_%04X&REV_%04X", ven, prod, bcd);
		setf(d->cls, sizeof d->cls, "%02X", cls);
	}
	if (dir)
		closedir(dir);
}

/* an input device's capability bitmap (sysfs gives it as hex words, the highest first): is bit `b` set */
static int cap_bit(const char *bits, unsigned b)
{
	unsigned long words[16] = {0};
	int n = 0;
	char copy[512];
	setf(copy, sizeof copy, "%s", bits);
	for (char *t = strtok(copy, " "); t && n < 16; t = strtok(NULL, " "))
		words[n++] = strtoul(t, NULL, 16);
	unsigned w = b / (8 * sizeof(long)), k = b % (8 * sizeof(long));
	return (int)w < n && (words[n - 1 - w] >> k & 1);
}

static void scan_input(void)
{
	DIR *dir = opendir("/sys/class/input");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (strncmp(e->d_name, "input", 5))
			continue;
		char sys[PATH_MAX], key[512] = "", rel[64] = "", abs_[64] = "", ev[32] = "", sw[32] = "", real[PATH_MAX];
		setf(sys, sizeof sys, "/sys/class/input/%s", e->d_name);
		hw_readf(key, sizeof key, "%s/capabilities/key", sys);
		hw_readf(rel, sizeof rel, "%s/capabilities/rel", sys);
		hw_readf(abs_, sizeof abs_, "%s/capabilities/abs", sys);
		hw_readf(ev, sizeof ev, "%s/capabilities/ev", sys);
		hw_readf(sw, sizeof sw, "%s/capabilities/sw", sys);
		unsigned bus = (unsigned)strtoul(hw_readf(real, sizeof real, "%s/id/bustype", sys) ? real : "0", NULL, 16);
		int kind = K_HID;
		const char *icon = NULL;
		if (cap_bit(key, 0x130) || cap_bit(key, 0x120))   /* (BTN_GAMEPAD, BTN_JOYSTICK) */
			kind = K_GAME;
		else if (cap_bit(key, 30) && cap_bit(key, 44) && cap_bit(key, 16))   /* (A, Z, Q) */
			kind = K_KEYBOARD;
		else if ((cap_bit(rel, 0) && cap_bit(rel, 1)) || (cap_bit(abs_, 0) && cap_bit(abs_, 1) &&
		         (cap_bit(key, 0x14a) || cap_bit(key, 0x110))))   /* (REL_X Y; ABS_X Y with touch or a button) */
			kind = K_MICE;
		else if (cap_bit(sw, 2) || cap_bit(sw, 4) || cap_bit(sw, 6) || cap_bit(sw, 7) || cap_bit(sw, 8) || cap_bit(sw, 13))   /* (SW_HEADPHONE_INSERT and the like: a sound card's sockets) */
			kind = K_AUDIO, icon = cap_bit(sw, 8) ? "video-display" : cap_bit(sw, 2) ? "audio-headphones" : cap_bit(sw, 4) ? "audio-input-microphone" : cap_bit(sw, 6) ? "audio-speakers" : NULL;
		else if (cap_bit(ev, 18))   /* (EV_SND: the PC speaker) */
			kind = K_SYSTEM, icon = "audio-speakers";
		else if (bus == 0x19)   /* (BUS_HOST: the power button, the lid, the display's keys) */
			kind = K_SYSTEM, icon = cap_bit(key, 116) ? "system-shutdown" : NULL;
		else   /* (a keyboard's other keys: volume, sleep; or lights and such) */
			icon = cap_bit(key, 113) || cap_bit(key, 114) || cap_bit(key, 116) || cap_bit(key, 142) || cap_bit(key, 164) ? "input-keyboard" : "deskpad-chip";
		Dev *d = add_dev(kind);
		if (!d)
			break;
		d->icon = icon;
		setf(d->sys, sizeof d->sys, "%s", sys);
		if (!hw_readf(d->name, sizeof d->name, "%s/name", sys))
			setf(d->name, sizeof d->name, "%s", e->d_name);
		hw_readf(d->location, sizeof d->location, "%s/phys", sys);
		char p[PATH_MAX + 16];
		setf(p, sizeof p, "%s/device", sys);
		driver_of(p, d->driver, sizeof d->driver);
		unsigned ven = (unsigned)strtoul(hw_readf(key, sizeof key, "%s/id/vendor", sys) ? key : "0", NULL, 16);
		unsigned prod = (unsigned)strtoul(hw_readf(key, sizeof key, "%s/id/product", sys) ? key : "0", NULL, 16);
		if (bus == 0x03 || bus == 0x05)   /* (USB, Bluetooth: USB's numbers) */
			hw_usb_name(ven, prod, d->maker, sizeof d->maker, NULL, 0);
		setf(d->ids, sizeof d->ids, "INPUT\\BUS_%04X&VID_%04X&PID_%04X", bus, ven, prod);
		d->hidden = realpath(sys, real) && strstr(real, "/virtual/") != NULL;   /* (uinput's: made by programs) */
	}
	if (dir)
		closedir(dir);
}

static void scan_block(void)
{
	DIR *dir = opendir("/sys/block");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		const char *n = e->d_name;
		if (n[0] == '.')
			continue;
		int virt = !strncmp(n, "loop", 4) || !strncmp(n, "ram", 3) || !strncmp(n, "zram", 4) || !strncmp(n, "dm-", 3) ||
		           !strncmp(n, "md", 2) || !strncmp(n, "nbd", 3);
		Dev *d = add_dev(!strncmp(n, "sr", 2) ? K_DVD : K_DISK);
		if (!d)
			break;
		char sys[PATH_MAX], vendor[64] = "", model[128] = "", real[PATH_MAX] = "";
		setf(sys, sizeof sys, "/sys/block/%s", n);
		setf(d->sys, sizeof d->sys, "%s/device", sys);
		if (access(d->sys, F_OK) != 0)
			setf(d->sys, sizeof d->sys, "%s", sys);
		hw_readf(vendor, sizeof vendor, "%s/device/vendor", sys);
		if (!strncmp(vendor, "0x", 2))   /* (virtio's: a PCI number, not a name) */
			*vendor = 0;
		hw_readf(model, sizeof model, "%s/device/model", sys);
		int usb = realpath(sys, real) && strstr(real, "/usb");
		const char *how = strstr(real, "/nvme") ? "NVMe" : usb ? "USB" : strstr(real, "/virtio") ? "VirtIO" :
		                  strstr(real, "/ata") ? "SATA" : strstr(real, "/mmc") ? "SD/MMC" : "";
		if (*model)
			setf(d->name, sizeof d->name, "%s%s%s%s", strcmp(vendor, "ATA") && *vendor && !strstr(model, vendor) ? vendor : "",
			         strcmp(vendor, "ATA") && *vendor && !strstr(model, vendor) ? " " : "", model, usb ? " USB Device" : "");
		else if (virt)
			setf(d->name, sizeof d->name, "%s", n);
		else
			setf(d->name, sizeof d->name, _("%s Disk Device"), *how ? how : _("Generic"));
		setf(d->location, sizeof d->location, "%s%s/dev/%s", how, *how ? ", " : "", n);
		driver_of(d->sys, d->driver, sizeof d->driver);
		unsigned long long sectors = hw_number(strcat(strcpy(real, sys), "/size"), 0);
		char sz[32];
		setf(d->cls, sizeof d->cls, "%s", i18n_size(sz, sizeof sz, sectors * 512));
		setf(d->ids, sizeof d->ids, "%s", n);
		d->hidden = virt;
	}
	if (dir)
		closedir(dir);
}

static void scan_cpus(void)
{
	FILE *f = fopen("/proc/cpuinfo", "r");
	char line[512], model[160] = "", vendor[64] = "";
	int cpu = -1;
	while (f) {
		int more = fgets(line, sizeof line, f) != NULL;
		if (!more || !strncmp(line, "processor", 9)) {   /* (the one before is complete) */
			if (cpu >= 0) {
				Dev *d = add_dev(K_PROC);
				if (!d)
					break;
				setf(d->name, sizeof d->name, "%s", *model ? model : _("Processor"));
				setf(d->maker, sizeof d->maker, "%s", !strcmp(vendor, "GenuineIntel") ? "Intel" :
				         !strcmp(vendor, "AuthenticAMD") ? "AMD" : vendor);
				setf(d->sys, sizeof d->sys, "/sys/devices/system/cpu/cpu%d", cpu);
				setf(d->location, sizeof d->location, _("Processor %d"), cpu);
				hw_readf(d->driver, sizeof d->driver, "%s/cpufreq/scaling_driver", d->sys);
				setf(d->ids, sizeof d->ids, "CPU%d", cpu);
			}
			if (!more)
				break;
			cpu = atoi(strchr(line, ':') ? strchr(line, ':') + 1 : "0");
			continue;
		}
		char *colon = strchr(line, ':');
		if (!colon)
			continue;
		char *v = colon + 1;
		while (*v == ' ')
			v++;
		v[strcspn(v, "\n")] = 0;
		if (!strncmp(line, "model name", 10))
			setf(model, sizeof model, "%s", v);
		else if (!strncmp(line, "vendor_id", 9))
			setf(vendor, sizeof vendor, "%s", v);
	}
	if (f)
		fclose(f);
}

static void scan_monitors(void)
{
	DIR *dir = opendir("/sys/class/drm");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (strncmp(e->d_name, "card", 4) || !strchr(e->d_name, '-'))
			continue;
		char sys[PATH_MAX], st[32] = "", p[PATH_MAX + 16];
		setf(sys, sizeof sys, "/sys/class/drm/%s", e->d_name);
		if (!hw_readf(st, sizeof st, "%s/status", sys) || strcmp(st, "connected"))
			continue;
		Dev *d = add_dev(K_MONITOR);
		if (!d)
			break;
		setf(d->sys, sizeof d->sys, "%s", sys);
		unsigned char edid[256];
		size_t n = 0;
		setf(p, sizeof p, "%s/edid", sys);
		FILE *f = fopen(p, "rb");
		if (f) {
			n = fread(edid, 1, sizeof edid, f);
			fclose(f);
		}
		if (!hw_edid_name(edid, n, d->name, sizeof d->name))
			setf(d->name, sizeof d->name, "%s", _("Generic PnP Monitor"));
		else if (n >= 12) {
			unsigned m = (unsigned)edid[8] << 8 | edid[9];
			setf(d->ids, sizeof d->ids, "MONITOR\\%c%c%c%04X", '@' + (m >> 10 & 31), '@' + (m >> 5 & 31),
			         '@' + (m & 31), (unsigned)(edid[10] | edid[11] << 8));
		}
		setf(d->location, sizeof d->location, "%s", strchr(e->d_name, '-') + 1);
		setf(p, sizeof p, "%s/device", sys);
		driver_of(p, d->driver, sizeof d->driver);
	}
	if (dir)
		closedir(dir);
}

static void scan_net(void)
{
	DIR *dir = opendir("/sys/class/net");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (e->d_name[0] == '.')
			continue;
		char sys[PATH_MAX], dev[PATH_MAX + 16], real[PATH_MAX];
		setf(sys, sizeof sys, "/sys/class/net/%s", e->d_name);
		setf(dev, sizeof dev, "%s/device", sys);
		int has = realpath(dev, real) != NULL;
		if (has && (strstr(real, "/pci") && !strstr(real, "/usb")))
			continue;   /* (the PCI device is listed as the adapter itself) */
		Dev *d = add_dev(K_NET);
		if (!d)
			break;
		setf(d->sys, sizeof d->sys, "%s", has ? dev : sys);
		if (has && strstr(real, "/usb")) {   /* (a USB adapter: the USB device's name; its folder is the interface's
		                                       parent) */
			char up[PATH_MAX];
			setf(up, sizeof up, "%s", real);
			char *slash = strrchr(up, '/');
			if (slash)
				*slash = 0;
			unsigned ven = (unsigned)strtoul(hw_readf(dev, sizeof dev, "%s/idVendor", up) ? dev : "0", NULL, 16);
			unsigned prod = (unsigned)strtoul(hw_readf(dev, sizeof dev, "%s/idProduct", up) ? dev : "0", NULL, 16);
			if (!hw_readf(d->name, sizeof d->name, "%s/product", up))
				hw_usb_name(ven, prod, NULL, 0, d->name, sizeof d->name);
			hw_usb_name(ven, prod, d->maker, sizeof d->maker, NULL, 0);
			setf(d->ids, sizeof d->ids, "USB\\VID_%04X&PID_%04X", ven, prod);
		}
		if (!*d->name)
			setf(d->name, sizeof d->name, "%s", e->d_name);
		setf(d->location, sizeof d->location, _("Interface %s"), e->d_name);
		driver_of(d->sys, d->driver, sizeof d->driver);
		d->hidden = !has;   /* (the loopback, bridges, tunnels: no hardware) */
	}
	if (dir)
		closedir(dir);
}

static void scan_power(void)
{
	DIR *dir = opendir("/sys/class/power_supply");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (e->d_name[0] == '.')
			continue;
		char sys[PATH_MAX], type[32] = "", scope[32] = "", maker[64] = "", model[96] = "";
		setf(sys, sizeof sys, "/sys/class/power_supply/%s", e->d_name);
		hw_readf(type, sizeof type, "%s/type", sys);
		hw_readf(scope, sizeof scope, "%s/scope", sys);
		if ((strcmp(type, "Battery") && strcmp(type, "Mains")) || !strcmp(scope, "Device"))
			continue;   /* (a mouse's or a controller's battery: theirs) */
		Dev *d = add_dev(K_BATTERY);
		if (!d)
			break;
		setf(d->sys, sizeof d->sys, "%s", sys);
		hw_readf(maker, sizeof maker, "%s/manufacturer", sys);
		hw_readf(model, sizeof model, "%s/model_name", sys);
		if (!strcmp(type, "Mains"))
			setf(d->name, sizeof d->name, "%s", _("AC Adapter"));
		else if (*model)
			setf(d->name, sizeof d->name, "%s%s%s", maker, *maker ? " " : "", model);
		else
			setf(d->name, sizeof d->name, "%s", _("Battery"));
		setf(d->maker, sizeof d->maker, "%s", maker);
		setf(d->location, sizeof d->location, "%s", e->d_name);
		char p[PATH_MAX + 16];
		setf(p, sizeof p, "%s/device", sys);
		driver_of(p, d->driver, sizeof d->driver);
	}
	if (dir)
		closedir(dir);
}

static void scan_bluetooth(void)   /* (radios that aren't USB's: those are listed as USB devices) */
{
	DIR *dir = opendir("/sys/class/bluetooth");
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		if (strncmp(e->d_name, "hci", 3) || strchr(e->d_name, ':'))
			continue;
		char sys[PATH_MAX], real[PATH_MAX];
		setf(sys, sizeof sys, "/sys/class/bluetooth/%s", e->d_name);
		if (realpath(sys, real) && strstr(real, "/usb"))
			continue;
		Dev *d = add_dev(K_BT);
		if (!d)
			break;
		setf(d->sys, sizeof d->sys, "%s", sys);
		setf(d->name, sizeof d->name, _("Bluetooth Radio (%s)"), e->d_name);
		setf(d->location, sizeof d->location, "%s", e->d_name);
		char p[PATH_MAX + 16];
		setf(p, sizeof p, "%s/device", sys);
		driver_of(p, d->driver, sizeof d->driver);
	}
	if (dir)
		closedir(dir);
}

/* the firmware that's no device's here, as Windows lists it: the computer's own, and that of the chips that work by
   themselves (the others' is in their Properties) */
static void scan_firmware(void)
{
	char v[128];
	if (hw_read("/sys/class/dmi/id/bios_version", v, sizeof v)) {
		Dev *d = add_dev(K_FIRMWARE);
		if (!d)
			return;
		setf(d->name, sizeof d->name, "%s", _("System Firmware"));
		setf(d->sys, sizeof d->sys, "/sys/class/dmi/id");
		hw_read("/sys/class/dmi/id/bios_vendor", d->maker, sizeof d->maker);
		setf(d->cls, sizeof d->cls, "%s", access("/sys/firmware/efi", F_OK) == 0 ? "UEFI" : _("Legacy"));
	}
	static const char *const in[] = {"/sys/class/mei", "/sys/bus/thunderbolt/devices"};
	static const char *const has[] = {"fw_ver", "nvm_version"};
	for (int k = 0; k < 2; k++) {
		DIR *dir = opendir(in[k]);
		struct dirent *e;
		while (dir && (e = readdir(dir))) {
			if (e->d_name[0] == '.' || !hw_readf(v, sizeof v, "%s/%s/%s", in[k], e->d_name, has[k]))
				continue;
			Dev *d = add_dev(K_FIRMWARE);
			if (!d)
				break;
			setf(d->sys, sizeof d->sys, "%s/%s", in[k], e->d_name);
			setf(d->location, sizeof d->location, "%s", e->d_name);
			if (k == 0) {
				setf(d->name, sizeof d->name, "Intel Management Engine");
				setf(d->maker, sizeof d->maker, "Intel");
				continue;
			}
			hw_readf(d->maker, sizeof d->maker, "%s/vendor_name", d->sys);
			if (!hw_readf(d->name, sizeof d->name, "%s/device_name", d->sys))
				setf(d->name, sizeof d->name, "Thunderbolt");
		}
		if (dir)
			closedir(dir);
	}
}

static void scan(void)
{
	ndevs = 0;
	scan_computer();
	scan_firmware();
	scan_pci();
	scan_usb();
	scan_input();
	scan_block();
	scan_cpus();
	scan_monitors();
	scan_net();
	scan_power();
	scan_bluetooth();
}

/* ---------- the tree ---------- */

static int visible(const Dev *d)
{
	return show_hidden || !d->hidden;
}

/* an icon with Windows' yellow mark on it: a device without its driver */
static const char *warn_icon(int kind)
{
	static char names[NKINDS][80];   /* (one a kind: the tree's icons are taken all at once, after) */
	const char *base = kinds[kind].icon;
	char *name = names[kind];
	setf(name, sizeof names[0], "#nodriver/%s", base);
	if (icons_lookup(name, 16))
		return name;
	uint32_t px[16 * 16], mark[9 * 9];
	if (!icons_pixels(base, 16, px))
		memset(px, 0, sizeof px);
	if (icons_pixels("dialog-warning", 9, mark))
		for (int y = 0; y < 9; y++)
			for (int x = 0; x < 9; x++) {
				uint32_t m = mark[y * 9 + x], a = m >> 24;
				uint32_t *o = &px[(7 + y) * 16 + 7 + x];
				if (a == 255 || !(*o >> 24))
					*o = a ? m : *o;
				else if (a) {   /* (over what's there: blended, straight alpha both) */
					uint32_t r = ((m >> 16 & 255) * a + (*o >> 16 & 255) * (255 - a)) / 255;
					uint32_t g = ((m >> 8 & 255) * a + (*o >> 8 & 255) * (255 - a)) / 255;
					uint32_t b = ((m & 255) * a + (*o & 255) * (255 - a)) / 255;
					*o = 0xff000000u | r << 16 | g << 8 | b;
				}
			}
	icons_register(name, 16, px, 16, 16);
	return name;
}

static const char *icon_of(const Dev *d) { return d->nodriver ? warn_icon(d->kind) : d->icon ? d->icon : kinds[d->kind].icon; }

static int by_name(const void *a, const void *b)
{
	const Dev *x = &devs[*(const int *)a], *y = &devs[*(const int *)b];
	return i18n_natural(x->name, y->name);
}

static int by_kind(const void *a, const void *b)
{
	return i18n_collate(_(kinds[*(const int *)a].name), _(kinds[*(const int *)b].name));
}

static char sel_sys[PATH_MAX];   /* (what was chosen, kept through reading it all again) */
static int sel_kind = -2;

/* ---------- by connection: each device under the one it's plugged into ---------- */

static int is_shut(const char *sys)
{
	for (int i = 0; i < nshut; i++)
		if (!strcmp(shut[i], sys))
			return 1;
	return 0;
}

static void set_shut(const char *sys, int on)
{
	for (int i = 0; i < nshut; i++)
		if (!strcmp(shut[i], sys)) {
			if (on)
				return;
			free(shut[i]);
			shut[i] = shut[--nshut];
			return;
		}
	char **n = on ? realloc(shut, (size_t)(nshut + 1) * sizeof *n) : NULL;
	if (n && (shut = n, (shut[nshut] = strdup(sys))))
		nshut++;
}

/* each device's parent: the device whose place in /sys (the real one, links followed) is the longest that
   leads to its own. /sys/devices is laid out by connection: a mouse's input device lies in its USB device's
   folder, that in its hub's, that in the USB controller's on the PCI bus. What has no place there, or none
   above it, hangs from the computer */
static void find_parents(void)
{
	char (*real)[PATH_MAX] = malloc((size_t)(ndevs ? ndevs : 1) * sizeof *real);
	int *np = realloc(parent_of, (size_t)(ndevs ? ndevs : 1) * sizeof *np);
	if (np)
		parent_of = np;
	if (!real || !np) {
		free(real);
		return;
	}
	for (int i = 0; i < ndevs; i++)
		if (!*devs[i].sys || !realpath(devs[i].sys, real[i]))
			real[i][0] = 0;
	for (int i = 0; i < ndevs; i++) {
		size_t best = 0;
		parent_of[i] = -1;
		for (int j = 0; *real[i] && j < ndevs; j++) {
			size_t l = strlen(real[j]);
			if (j != i && l > best && visible(&devs[j]) && !strncmp(real[i], real[j], l) && real[i][l] == '/')
				best = l, parent_of[i] = j;
		}
	}
	/* (as Windows has it: the PC itself first, the rest under it) */
	int pc = -1;
	for (int i = 0; i < ndevs && pc < 0; i++)
		if (devs[i].kind == K_COMPUTER && visible(&devs[i]))
			pc = i;
	for (int i = 0; i < ndevs && pc >= 0; i++)
		if (parent_of[i] < 0 && i != pc)
			parent_of[i] = pc;
	free(real);
}

/* dev's children (parent -1: the computer's), by name, each followed by its own */
static void add_children(int parent, int level, char **items, const char **icons, int *want)
{
	int n = 0, *idx = malloc((size_t)(ndevs ? ndevs : 1) * sizeof *idx);
	if (!idx)
		return;
	for (int i = 0; i < ndevs; i++)
		if (parent_of[i] == parent && visible(&devs[i]))
			idx[n++] = i;
	qsort(idx, (size_t)n, sizeof *idx, by_name);
	for (int j = 0; j < n && level < 100; j++) {
		const Dev *d = &devs[idx[j]];
		int kids = 0, open = !is_shut(d->sys);
		for (int i = 0; i < ndevs && !kids; i++)
			kids = parent_of[i] == idx[j] && visible(&devs[i]);
		if (*sel_sys && !strcmp(sel_sys, d->sys) && sel_kind == d->kind)
			*want = nrows;
		rows[nrows] = (Row){d->kind, idx[j]}, levels[nrows] = (char)level, expand[nrows] = !kids ? 0 : open ? 2 : 1;
		items[nrows] = strdup(d->name);
		icons[nrows++] = icon_of(d);
		if (kids && open)
			add_children(idx[j], level + 1, items, icons, want);
	}
	free(idx);
}

static void fill_tree(void)
{
	int order[NKINDS], *idx = malloc((size_t)(ndevs ? ndevs : 1) * sizeof *idx);
	Row *nr = realloc(rows, (size_t)(ndevs + NKINDS + 1) * sizeof *nr);
	char *nl = realloc(levels, (size_t)(ndevs + NKINDS + 1)), *ne = realloc(expand, (size_t)(ndevs + NKINDS + 1));
	if (nr)
		rows = nr;
	if (nl)
		levels = nl;
	if (ne)
		expand = ne;
	tree->levels = levels;   /* (the old ones may be gone, even when the rest couldn't be had) */
	tree->expand = expand;
	char **items = calloc((size_t)(ndevs + NKINDS + 1), sizeof *items);
	const char **icons = calloc((size_t)(ndevs + NKINDS + 1), sizeof *icons);
	if (!idx || !nr || !nl || !ne || !items || !icons) {
		free(idx), free(items), free(icons);
		nrows = 0;   /* (the rows kept may be fewer than were shown) */
		ui_set_items(tree, NULL, 0);
		return;
	}
	for (int k = 0; k < NKINDS; k++)
		order[k] = k;
	qsort(order, NKINDS, sizeof *order, by_kind);
	nrows = 0;
	int want = -1;
	rows[nrows] = (Row){-1, -1}, levels[nrows] = 0, expand[nrows] = 2;
	items[nrows] = strdup(host), icons[nrows++] = "computer";
	if (by_connection) {
		find_parents();
		if (parent_of)
			add_children(-1, 1, items, icons, &want);
	}
	for (int o = 0; o < NKINDS && !by_connection; o++) {
		int k = order[o], n = 0, bad = 0;
		for (int i = 0; i < ndevs; i++)
			if (devs[i].kind == k && visible(&devs[i])) {
				idx[n++] = i;
				bad |= devs[i].nodriver;
			}
		if (!n)
			continue;
		if (bad && opened[k] == 0)   /* (one with a problem: shown open, as Windows does) */
			opened[k] = 1;
		qsort(idx, (size_t)n, sizeof *idx, by_name);
		if (sel_kind == k && !*sel_sys)
			want = nrows;
		rows[nrows] = (Row){k, -1}, levels[nrows] = 1, expand[nrows] = opened[k] ? 2 : 1;
		items[nrows] = strdup(_(kinds[k].name)), icons[nrows++] = kinds[k].icon;
		if (!opened[k])
			continue;
		for (int j = 0; j < n; j++) {
			const Dev *d = &devs[idx[j]];
			if (*sel_sys && !strcmp(sel_sys, d->sys) && sel_kind == k)
				want = nrows;
			rows[nrows] = (Row){k, idx[j]}, levels[nrows] = 2, expand[nrows] = 0;
			items[nrows] = strdup(d->name);
			icons[nrows++] = icon_of(d);
		}
	}
	int keep = tree->scroll;
	ui_set_items(tree, (const char *const *)items, nrows);
	ui_set_item_icons(tree, icons, nrows);
	tree->scroll = keep;
	tree->value = want >= 0 ? want : tree->value < nrows ? tree->value : 0;
	for (int i = 0; i < nrows; i++)
		free(items[i]);
	free(items), free(icons), free(idx);
	ui_redraw(win);
}

static void remember(void)
{
	int v = tree->value;
	*sel_sys = 0;
	sel_kind = -2;
	if (v >= 0 && v < nrows) {
		sel_kind = rows[v].kind;
		if (rows[v].dev >= 0)
			setf(sel_sys, sizeof sel_sys, "%s", devs[rows[v].dev].sys);
	}
}

static void refresh(void)
{
	remember();
	scan();
	fill_tree();
}

static void toggled(Widget *wd, int i)
{
	(void)wd;
	if (i < 0 || i >= nrows || rows[i].kind < 0)
		return;
	int k = rows[i].kind;
	if (by_connection) {
		if (expand[i])
			set_shut(devs[rows[i].dev].sys, expand[i] == 2);
	} else
		opened[k] = opened[k] ? 0 : 2;   /* (2: opened or closed by hand; not opened again for a problem) */
	tree->value = i;
	remember();
	fill_tree();
}

/* ---------- Properties ---------- */

static void run_capture(char *const argv[], char *out, size_t n)   /* (a short answer from a program) */
{
	*out = 0;
	int p[2];
	if (pipe(p) != 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 1);
		close(p[0]), close(p[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	size_t k = 0;
	ssize_t r;
	while (pid > 0 && k + 1 < n && (r = read(p[0], out + k, n - 1 - k)) > 0)
		k += (size_t)r;
	out[k] = 0;
	close(p[0]);
	if (pid > 0)
		waitpid(pid, NULL, 0);
	while (k && (out[k - 1] == '\n' || out[k - 1] == ' '))
		out[--k] = 0;
}

typedef struct { Dev d; Widget *tabs, *detail_c, *detail_l, *copy_b; } Props;

enum { M_DETAIL_COPY = 1, M_DETAIL_COPY_ALL };

static int detail_has_value(const Widget *l)
{
	return l && l->nitems > 0 && !(l->nitems == 1 && l->items[0] && !strcmp(l->items[0], "-"));
}

static void detail_copy(const Props *pp, int all)
{
	Widget *l = pp ? pp->detail_l : NULL;
	if (!detail_has_value(l))
		return;
	if (!all && l->value >= 0 && l->value < l->nitems && l->items[l->value]) {
		clip_set_text(l->items[l->value]);
		return;
	}
	char *s = NULL;
	size_t n = 0;
	FILE *f = open_memstream(&s, &n);
	if (!f)
		return;
	for (int i = 0; i < l->nitems; i++)
		if (l->items[i])
			fprintf(f, "%s%s", i ? "\n" : "", l->items[i]);
	fclose(f);
	if (s) {
		clip_set_text(s);
		free(s);
	}
}

static void detail_menu_chosen(UiWindow *uw, int id)
{
	Props *pp = uw ? uw->data : NULL;
	if (!pp)
		return;
	if (id == M_DETAIL_COPY)
		detail_copy(pp, 0);
	else if (id == M_DETAIL_COPY_ALL)
		detail_copy(pp, 1);
}

static void detail_context(Widget *w, int item, int x, int y)
{
	Props *pp = w->win ? w->win->data : NULL;
	if (!pp)
		return;
	if (item >= 0 && item < w->nitems) {
		w->value = item;
		ui_damage(w);
	}
	int ok = detail_has_value(w);
	UiMenuItem m[] = {
		{.label = _("Copy"), .id = M_DETAIL_COPY, .disabled = !ok || w->value < 0 || w->value >= w->nitems},
		{.label = _("Copy all"), .id = M_DETAIL_COPY_ALL, .disabled = !ok},
	};
	ui_menu(w->win, m, 2, x, y, detail_menu_chosen);
}

static void detail_copy_clicked(Widget *w)
{
	Props *pp = w->win ? w->win->data : NULL;
	if (pp)
		detail_copy(pp, 0);
}

static int props_key(UiWindow *uw, KeySym sym, unsigned state)
{
	Props *pp = uw ? uw->data : NULL;
	if (!pp || !pp->tabs || pp->tabs->value != 2)
		return 0;
	if ((state & ControlMask) && (sym == XK_c || sym == XK_C || sym == XK_Insert)) {
		detail_copy(pp, (state & ShiftMask) != 0);
		return 1;
	}
	return 0;
}

static void detail_chosen(Widget *w)
{
	Props *pp = w->win->data;
	const Dev *d = &pp->d;
	char v[2048] = "", t[PATH_MAX + 32];
	switch (w->value) {
	case 0:
		setf(v, sizeof v, "%s", *d->sys ? d->sys : "-");
		break;
	case 1:
		setf(v, sizeof v, "%s", *d->ids ? d->ids : "-");
		break;
	case 2:
		if (!hw_readf(v, sizeof v, "%s/modalias", d->sys))
			setf(v, sizeof v, "-");
		break;
	case 3: {   /* (the modules that would drive it: modprobe's, from its modalias) */
		char alias[512];
		if (hw_readf(alias, sizeof alias, "%s/modalias", d->sys)) {
			char *argv[] = {"modprobe", "-R", alias, NULL};
			run_capture(argv, v, sizeof v);
		}
		if (!*v)
			setf(v, sizeof v, "-");
		break;
	}
	case 4:
		setf(t, sizeof t, "%s/power/runtime_status", d->sys);
		if (!hw_read(t, v, sizeof v))
			setf(v, sizeof v, "-");
		break;
	case 5:
		setf(v, sizeof v, "%s", *d->cls ? d->cls : "-");
		break;
	case 6: {
		char fw[FW_MAX][FW_LINE];
		int k = firmware_read(d->sys, fw, FW_MAX);
		size_t at = 0;
		for (int i = 0; i < k && at < sizeof v; i++)
			at += (size_t)snprintf(v + at, sizeof v - at, "%s%s", i ? "\n" : "", fw[i]);
		if (!k)
			setf(v, sizeof v, "-");
		break;
	}
	}
	const char *lines[64] = {0};
	int n = 0;
	for (char *s = v, *nl; s && *s && n < 64; s = nl) {   /* (one a line, as Windows' Value list) */
		nl = strchr(s, '\n');
		if (nl)
			*nl++ = 0;
		lines[n++] = s;
	}
	ui_set_items(pp->detail_l, lines, n);
	pp->detail_l->value = n > 0 ? 0 : -1;
	if (pp->copy_b) {
		pp->copy_b->disabled = !detail_has_value(pp->detail_l);
		ui_damage(pp->copy_b);
	}
	ui_damage(pp->detail_l);
}

static void props_gone(UiWindow *uw)
{
	free(uw->data);
	uw->data = NULL;
}

static void row_label(UiWindow *uw, Widget *tabs, int page, int x, int y, int w, const char *k, const char *v)
{
	ui_on_page(ui_add(uw, UI_LABEL, x, y, 110, 16, k), tabs, page);
	ui_on_page(ui_add(uw, UI_LABEL, x + 114, y, w - 114, 16, *v ? v : _("Unknown")), tabs, page);
}

static void properties(const Dev *dev)
{
	Props *pp = calloc(1, sizeof *pp);
	if (!pp)
		return;
	pp->d = *dev;
	const Dev *d = &pp->d;
	char title[220];
	setf(title, sizeof title, _("%s Properties"), d->name);
	const char *const tabs[] = {_("General"), _("Driver"), _("Details")};
	UiSheet *sh = ui_sheet(title, tabs, 3, 400, 440, NULL);
	if (!sh) {
		free(pp);
		return;
	}
	UiWindow *uw = sh->win;
	uw->data = pp;
	uw->on_destroy = props_gone;
	uw->on_key = props_key;
	int px, py, pw, ph;
	ui_sheet_page_rect(sh, &px, &py, &pw, &ph);
	Widget *t = sh->tabs;
	pp->tabs = t;
	for (int page = 0; page < 3; page++) {   /* (the device, at the top of each) */
		Widget *ic = ui_add(uw, UI_ICON, px, py, 32, 32, "");
		setf(ic->icon_name, sizeof ic->icon_name, "%s", icon_of(d));
		ic->icon_size = 32;
		ui_on_page(ic, t, page);
		ui_on_page(ui_add(uw, UI_LABEL, px + 48, py + 8, pw - 48, 16, d->name), t, page);
	}
	int y = py + 48;
	/* General */
	row_label(uw, t, 0, px, y, pw, _("Device type:"), _(kinds[d->kind].name));
	row_label(uw, t, 0, px, y + 22, pw, _("Manufacturer:"), d->maker);
	row_label(uw, t, 0, px, y + 44, pw, _("Location:"), d->location);
	ui_on_page(ui_add(uw, UI_GROUP, px, y + 76, pw, 120, _("Device status")), t, 0);
	Widget *st = ui_add(uw, UI_LIST, px + 12, y + 98, pw - 24, 84, "");
	st->view = UI_VIEW_PLAIN;
	const char *msg = d->nodriver ? _("The drivers for this device are not installed.\n(Code 28)\n\nThe kernel has no driver for it,\nor its "
	                                  "module isn't loaded.")
	                              : _("This device is working properly.");
	char mcopy[400];
	setf(mcopy, sizeof mcopy, "%s", msg);
	const char *ml[8];
	int mn = 0;
	for (char *s = mcopy, *nl; s && mn < 8; s = nl) {
		nl = strchr(s, '\n');
		if (nl)
			*nl++ = 0;
		ml[mn++] = s;
	}
	ui_set_items(st, ml, mn);
	st->value = -1;
	ui_on_page(st, t, 0);
	/* Driver */
	char module[64] = "", version[64] = "", p[PATH_MAX + 64];
	if (*d->driver && !strchr(d->driver, ',')) {   /* (its module: the driver's link to it; none: built in) */
		static const char *const buses[] = {"pci", "usb", "hid", "input", "platform", "scsi", "virtio", "acpi", "serio",
		                                    "nvme", "i2c", "spi", "mmc", "sdio"};
		for (size_t b = 0; b < sizeof buses / sizeof *buses && !*module; b++) {
			setf(p, sizeof p, "/sys/bus/%s/drivers/%s/module", buses[b], d->driver);
			hw_link_name(p, module, sizeof module);
		}
	}
	if (*d->driver && (!*module || !hw_readf(version, sizeof version, "/sys/module/%s/version", module))) {
		struct utsname u;   /* (a module of the kernel's own: the kernel's version) */
		if (uname(&u) == 0)
			setf(version, sizeof version, "%s", u.release);
	}
	y = py + 48;
	row_label(uw, t, 1, px, y, pw, _("Driver Provider:"), *d->driver ? _("The Linux kernel") : "");
	row_label(uw, t, 1, px, y + 22, pw, _("Driver:"), *d->driver ? d->driver : _("(None)"));
	row_label(uw, t, 1, px, y + 44, pw, _("Module:"), *module ? module : strchr(d->driver, ',') ? d->driver :
	          *d->driver ? _("Built into the kernel") : "");
	row_label(uw, t, 1, px, y + 66, pw, _("Driver Version:"), version);
	char fw[1][FW_LINE];   /* (the main one: Details has every part's) */
	row_label(uw, t, 1, px, y + 88, pw, _("Firmware Version:"), firmware_read(d->sys, fw, 1) ? fw[0] : _("The device doesn't say"));
	if (!*d->driver)
		ui_on_page(ui_add(uw, UI_LABEL, px, y + 122, pw, 48, _("No driver is using this device.")), t, 1);
	/* Details */
	y = py + 48;
	ui_on_page(ui_add(uw, UI_LABEL, px, y, pw, 16, _("Property")), t, 2);
	pp->detail_c = ui_add(uw, UI_COMBO, px, y + 18, pw, 21, "");
	const char *const props[] = {_("Device instance path"), _("Hardware Ids"), _("Modalias"), _("Kernel modules"),
	                             _("Power state"), _("Class"), _("Firmware versions")};
	ui_set_items(pp->detail_c, props, 7);
	pp->detail_c->value = 0;
	pp->detail_c->on_change = detail_chosen;
	ui_on_page(pp->detail_c, t, 2);
	ui_on_page(ui_add(uw, UI_LABEL, px, y + 50, pw, 16, _("Value")), t, 2);
	pp->detail_l = ui_add(uw, UI_LIST, px, y + 68, pw, ph - (y + 68 - py) - 29, "");
	pp->detail_l->view = UI_VIEW_PLAIN;
	pp->detail_l->on_context = detail_context;
	ui_on_page(pp->detail_l, t, 2);
	pp->copy_b = ui_add(uw, UI_BUTTON, px + pw - 75, py + ph - 23, 75, 23, _("Copy"));
	pp->copy_b->on_change = detail_copy_clicked;
	ui_on_page(pp->copy_b, t, 2);
	detail_chosen(pp->detail_c);
	ui_show(uw);
}

/* ---------- the window ---------- */

enum { M_PROPS = 1, M_SCAN, M_EXIT, M_HIDDEN, M_ABOUT, M_BY_TYPE, M_BY_CONNECTION };

static void set_view(int connection)
{
	by_connection = connection;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "devices", "by_connection", by_connection);
	config_save(c, path);
	config_free(c);
	remember();
	tree->scroll = 0;
	fill_tree();
}

static const Dev *chosen(void)
{
	int v = tree->value;
	return v >= 0 && v < nrows && rows[v].dev >= 0 ? &devs[rows[v].dev] : NULL;
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_PROPS:
		if (chosen())
			properties(chosen());
		break;
	case M_SCAN:
		refresh();
		break;
	case M_EXIT:
		ui_quit();
		break;
	case M_HIDDEN:
		show_hidden = !show_hidden;
		refresh();
		break;
	case M_BY_TYPE:
	case M_BY_CONNECTION:
		set_view(id == M_BY_CONNECTION);
		break;
	case M_ABOUT: {
		char t[300];
		setf(t, sizeof t, _("Device Manager\nDeskpad %s\n\nShows the computer's hardware and the drivers it uses."),
		         DESKPAD_VERSION);
		ui_message(_("About Device Manager"), t);
		break;
	}
	}
}

static void menubar_clicked(Widget *w)
{
	if (w->value == 0) {
		UiMenuItem m[] = {{.label = _("Exit"), .id = M_EXIT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	} else if (w->value == 1) {
		UiMenuItem m[] = {{.label = _("Scan for hardware changes"), .id = M_SCAN}, {.separator = 1},
		                  {.label = _("Properties"), .id = M_PROPS, .disabled = !chosen(), .bold = 1}};
		ui_menubar_open(w, m, 3, menu_chosen);
	} else if (w->value == 2) {
		UiMenuItem m[] = {{.label = _("Devices by type"), .id = M_BY_TYPE, .checked = !by_connection, .radio = 1},
		                  {.label = _("Devices by connection"), .id = M_BY_CONNECTION, .checked = by_connection, .radio = 1},
		                  {.separator = 1},
		                  {.label = _("Show hidden devices"), .id = M_HIDDEN, .checked = show_hidden}};
		ui_menubar_open(w, m, 4, menu_chosen);
	} else {
		UiMenuItem m[] = {{.label = _("About Device Manager"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
}

static void activated(Widget *w)
{
	int v = w->value;
	if (v < 0 || v >= nrows)
		return;
	if (rows[v].dev >= 0)   /* (a device's Properties, with others under it or not: its box opens and closes it) */
		properties(&devs[rows[v].dev]);
	else if (rows[v].kind >= 0)
		toggled(w, v);
}

static void context(Widget *w, int item, int x, int y)
{
	if (item < 0 || item >= nrows)
		return;
	UiMenuItem m[] = {{.label = _("Scan for hardware changes"), .id = M_SCAN}, {.separator = 1},
	                  {.label = _("Properties"), .id = M_PROPS, .disabled = rows[item].dev < 0, .bold = 1}};
	ui_menu(w->win, m, 3, x, y, menu_chosen);
}

static void draw_status(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 3, BEVEL_THIN_IN);
	int n = 0, bad = 0;
	for (int i = 0; i < ndevs; i++)
		if (visible(&devs[i]) && devs[i].kind != K_COMPUTER) {
			n++;
			bad += devs[i].nodriver;
		}
	char t[200];
	if (bad)
		setf(t, sizeof t, P_("%d device, %d without a driver", "%d devices, %d without a driver", n), n, bad);
	else
		setf(t, sizeof t, P_("%d device", "%d devices", n), n);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, w->x + 8, w->y + (w->h - font_height(f)) / 2 + font_ascent(f), w->w - 16, C_TEXT, t);
}

static void layout(UiWindow *uw)
{
	menubar->x = 0, menubar->y = 0, menubar->w = uw->w, menubar->h = MENU_H;
	tree->x = 0, tree->y = MENU_H, tree->w = uw->w, tree->h = uw->h - MENU_H - STATUS_H;
	status->x = 0, status->y = uw->h - STATUS_H, status->w = uw->w, status->h = STATUS_H;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (sym == XK_F5) {
		refresh();
		return 1;
	}
	if (sym == XK_Escape)   /* (a window, not a dialog: Escape doesn't close it) */
		return 1;
	if ((sym == XK_Return || sym == XK_KP_Enter) && (state & Mod1Mask) && chosen()) {
		properties(chosen());
		return 1;
	}
	return 0;
}

/* the kernel's word of devices coming and going: read again a little after the last (several come at once) */
static int uev = -1;

static void uevent_settled(void *arg)
{
	(void)arg;
	refresh();
}

static void uevent_readable(void *arg)
{
	(void)arg;
	char buf[8192];
	while (recv(uev, buf, sizeof buf, MSG_DONTWAIT) > 0)
		;
	ui_timer_cancel(uevent_settled, NULL);
	ui_timer(600, uevent_settled, NULL);
}

static void watch_uevents(void)
{
	uev = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	struct sockaddr_nl a = {.nl_family = AF_NETLINK, .nl_groups = 1};
	if (uev >= 0 && bind(uev, (struct sockaddr *)&a, sizeof a) == 0)
		ui_watch(uev, uevent_readable, NULL);
	else if (uev >= 0) {
		close(uev);
		uev = -1;
	}
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-devices");
	if (ui_init()) {
		fprintf(stderr, "deskpad-devices: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(clip_event);
	if (gethostname(host, sizeof host - 1) != 0 || !*host)
		setf(host, sizeof host, "%s", _("Computer"));
	win = ui_window(_("Device Manager"), 520, 480, 0);
	if (!win)
		return 1;
	ui_main_window(win);
	ui_window_icon_named(win, "deskpad-devices");
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Action"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	tree = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	tree->view = UI_VIEW_DETAILS;
	tree->full_row = 1;
	tree->on_expand = toggled;
	tree->on_activate = activated;
	tree->on_context = context;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	char conf[1024];
	config_path(conf, sizeof conf, "deskpad.conf");
	Config *c = config_load(conf);
	by_connection = config_bool(c, "devices", "by_connection", 0);
	config_free(c);
	scan();
	fill_tree();
	win->focus = tree;
	ui_show(win);
	watch_uevents();
	ui_run();
	clip_keep();
	return 0;
}
