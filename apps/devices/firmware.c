/* The firmware a device runs, as far as the kernel lets anyone read it: from what its folder in /sys holds, whatever kind it
 * is (a computer's BIOS, a processor's microcode, a disk's, an AMD card's many parts, a controller's), a network card's from
 * its driver, and an NVIDIA card's from its driver's folder in /proc. */
#define _GNU_SOURCE
#include "firmware.h"
#include "hwinfo.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct { char (*line)[FW_LINE]; int n, max; } List;

/* "What: version" (or the version alone): not one that says nothing, nor one that's there already */
static void put(List *l, const char *what, const char *v)
{
	if (!*v || !strcasecmp(v, "N/A") || !strcasecmp(v, "unknown") || l->n >= l->max)
		return;
	if (v[strspn(v, "0x. ")] == 0)   /* (0x00000000: a part the card hasn't got) */
		return;
	char t[FW_LINE];
	setf(t, sizeof t, "%s%s%s%s", what, *what ? ": " : "", *what && ui_language_rtl() ? "\xe2\x80\x8e" : "", v);   /* (from right to left, a mark keeps "113-ABC" in its order) */
	for (int i = 0; i < l->n; i++)
		if (!strcmp(l->line[i], t))
			return;
	snprintf(l->line[l->n++], FW_LINE, "%s", t);
}

static void put_file(List *l, const char *what, const char *sys, const char *file)
{
	char v[128];
	if (hw_readf(v, sizeof v, "%s/%s", sys, file))
		put(l, what, v);
}

/* amdgpu's fw_version folder: a file for each processor in the card (smc_fw_version, vcn_fw_version) */
static int by_name(const void *a, const void *b) { return strcmp(a, b); }
static void amd_parts(List *l, const char *sys)
{
	char p[PATH_MAX], name[64][40];
	int n = 0;
	setf(p, sizeof p, "%s/fw_version", sys);
	DIR *dir = opendir(p);
	struct dirent *e;
	while (dir && n < 64 && (e = readdir(dir))) {
		char *end = strstr(e->d_name, "_fw_version");
		if (end && end != e->d_name && !end[11] && end - e->d_name < 40)
			setf(name[n++], sizeof name[0], "%.*s", (int)(end - e->d_name), e->d_name);
	}
	if (dir)
		closedir(dir);
	qsort(name, (size_t)n, sizeof name[0], by_name);
	for (int i = 0; i < n; i++) {
		char v[64];
		hw_readf(v, sizeof v, "%s/%s_fw_version", p, name[i]);
		for (char *c = name[i]; *c; c++)
			*c = *c == '_' ? ' ' : (char)toupper((unsigned char)*c);
		put(l, name[i], v);
	}
}

/* NVIDIA's own driver: "Video BIOS: 94.02.71.40.c1", "GPU Firmware: 580.95.05" ("??" when it isn't known) */
static void nvidia(List *l, const char *sys)
{
	char p[PATH_MAX], line[256];
	static const char pci[] = "/sys/bus/pci/devices/";
	if (strncmp(sys, pci, sizeof pci - 1))
		return;
	setf(p, sizeof p, "/proc/driver/nvidia/gpus/%s/information", sys + sizeof pci - 1);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) {
		char *v = strchr(line, ':');
		if (!v)
			continue;
		*v++ = 0, v = trimmed(v);
		if (strchr(v, '?'))
			continue;
		if (!strncmp(line, "Video BIOS", 10))
			put(l, _("Video BIOS"), v);
		else if (!strncmp(line, "GPU Firmware", 12))
			put(l, "GPU", v);
	}
	if (f)
		fclose(f);
}

/* the network interfaces of the device (a Wi-Fi card's or a cable's): their driver knows */
static void network(List *l, const char *sys)
{
	char p[PATH_MAX + 8];
	setf(p, sizeof p, "%s/net", sys);
	DIR *dir = opendir(p);
	struct dirent *e;
	int s = dir ? socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0) : -1;
	while (s >= 0 && (e = readdir(dir))) {
		if (e->d_name[0] == '.')
			continue;
		struct ethtool_drvinfo info = {.cmd = ETHTOOL_GDRVINFO};
		struct ifreq r = {0};
		setf(r.ifr_name, sizeof r.ifr_name, "%s", e->d_name);
		r.ifr_data = (char *)&info;
		if (ioctl(s, SIOCETHTOOL, &r) == 0) {
			char v[sizeof info.fw_version + 1];
			setf(v, sizeof v, "%.*s", (int)sizeof info.fw_version, info.fw_version);
			put(l, "", trimmed(v));
		}
	}
	if (s >= 0)
		close(s);
	if (dir)
		closedir(dir);
}

/* an NVMe drive's controller: the drive's firmware */
static void nvme(List *l, const char *sys)
{
	char p[PATH_MAX + 8];
	setf(p, sizeof p, "%s/nvme", sys);
	DIR *dir = opendir(p);
	struct dirent *e;
	while (dir && (e = readdir(dir)))
		if (e->d_name[0] != '.') {
			char v[64];
			if (hw_readf(v, sizeof v, "%s/%s/firmware_rev", p, e->d_name))
				put(l, "", v);
		}
	if (dir)
		closedir(dir);
}

/* the release a USB or Bluetooth device gives itself: 0x0123 is 1.23, as makers number their firmware (a root hub's is the
   kernel's version: no) */
static void release(List *l, const char *sys)
{
	static const char *const at[] = {"", "/.."};   /* (the device itself, or one of its interfaces) */
	char v[32] = "", id[32];
	for (int i = 0; i < 2 && !*v; i++)
		if (hw_readf(v, sizeof v, "%s%s/bcdDevice", sys, at[i]) && hw_readf(id, sizeof id, "%s%s/idVendor", sys, at[i]) && !strcmp(id, "1d6b"))
			return;
	if (!*v && hw_readf(id, sizeof id, "%s/id/bustype", sys)) {   /* (an input device) */
		unsigned long bus = strtoul(id, NULL, 16);
		if (bus == 3 || bus == 5)
			hw_readf(v, sizeof v, "%s/id/version", sys);
	}
	char *end;
	unsigned long b = strtoul(v, &end, 16);
	if (end == v || *end || !b || b > 0xffff)
		return;
	setf(v, sizeof v, "%lx.%02lx", b >> 8, b & 0xff);
	put(l, _("Device release"), v);
}

int firmware_read(const char *sys, char line[][FW_LINE], int max)
{
	List l = {line, 0, max};
	char v[128], date[64];
	if (!*sys)
		return 0;
	if (hw_readf(v, sizeof v, "%s/bios_version", sys)) {   /* (the computer) */
		if (hw_bios_date(sys, date, sizeof date))
			setf(v + strlen(v), sizeof v - strlen(v), " (%s)", date);
		put(&l, "BIOS", v);
		put_file(&l, _("Embedded controller"), sys, "ec_firmware_release");
	}
	if (hw_readf(v, sizeof v, "%s/fw_ver", sys)) {   /* (Intel's Management Engine: "0:16.1.25.2091", what's before the colon its platform) */
		char *c = strchr(v, ':');
		put(&l, "", c ? c + 1 : v);
	}
	put_file(&l, "", sys, "nvm_version");   /* (a Thunderbolt controller's) */
	put_file(&l, "TEE", sys, "tee_version");   /* (AMD's security processor: its two parts) */
	put_file(&l, "Bootloader", sys, "bootloader_version");
	put_file(&l, _("Microcode"), sys, "microcode/version");
	put_file(&l, _("Video BIOS"), sys, "vbios_version");
	amd_parts(&l, sys);
	nvidia(&l, sys);
	if (hw_disk_firmware(sys, v, sizeof v))
		put(&l, "", v);
	nvme(&l, sys);
	network(&l, sys);
	/* (a controller's, as its driver gives it: an input device's is a folder up) */
	put_file(&l, "", sys, "firmware_version");
	put_file(&l, "", sys, "device/firmware_version");
	if (!l.n)
		release(&l, sys);
	return l.n;
}
