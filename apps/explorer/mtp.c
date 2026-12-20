/* Phones and portable media players over MTP: discovered from sysfs and udev (kept up to date over a
 * netlink socket as devices come and go), mounted asynchronously through gvfs-mtp (via gio) when it's installed,
 * else whichever MTP FUSE tool is (aft-mtp-mount, jmtpfs, simple-mtpfs). Existing gvfs-mtp mounts are
 * recognized too, so Explorer never fights gvfsd-mtp for the USB interface. */
#define _GNU_SOURCE
#include "explorer.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/netlink.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_MTP 16
#define OP_TIMEOUT_MS 20000

enum { MTP_NONE, MTP_AFT, MTP_JMTPFS, MTP_SIMPLE, MTP_GIO };

typedef struct {
	int bus, dev;
	char sysname[64];
	char obj[64];         /* "mtp:usb:001,004" */
	char name[192];
	char serial[128];
	char usbid[16];       /* "18d1:4ee1": the USB vendor and product, which aft-mtp-mount can pick by without opening */
	char mount[PATH_MAX];
	int backend;          /* (which backend mounted it, when mounted) */
} MtpDev;

typedef struct MtpOp {
	struct MtpOp *next;
	uintptr_t id;
	char obj[64], mp[PATH_MAX];
	int bus, dev, what, backend;
	pid_t pid;
	int fd;
	char err[512];
	size_t errlen;
	int finished;
	DiskDone done;
	void *arg;
} MtpOp;

static MtpDev devs[MAX_MTP];
static int ndevs;
static int uev_fd = -1;
static int rescan_armed, poll_armed;
static void (*changed_cb)(void);
static MtpOp *ops;
static uintptr_t next_op_id;
static char orphans[MAX_MTP][PATH_MAX];
static int norphans;

static const char *usb_sys_dir(void)
{
	const char *e = getenv("DESKPAD_USB_SYS");
	return e && *e ? e : "/sys/bus/usb/devices";
}

static const char *udev_data_dir(void)
{
	const char *e = getenv("DESKPAD_UDEV_DATA");
	return e && *e ? e : "/run/udev/data";
}

static const char *mounts_file(void)
{
	const char *e = getenv("DESKPAD_MOUNTS_FILE");
	return e && *e ? e : "/proc/self/mounts";
}

static void mtp_base_dir(char *out, size_t n)
{
	const char *e = getenv("DESKPAD_MTP_DIR");
	if (e && *e) {
		snprintf(out, n, "%s", e);
		return;
	}
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (rt && *rt)
		snprintf(out, n, "%s/deskpad-mtp", rt);
	else
		snprintf(out, n, "/tmp/deskpad-mtp-%lu", (unsigned long)getuid());
}

static void gvfs_base_dir(char *out, size_t n)
{
	const char *e = getenv("DESKPAD_GVFS_DIR");
	if (e && *e) {
		snprintf(out, n, "%s", e);
		return;
	}
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (rt && *rt)
		snprintf(out, n, "%s/gvfs", rt);
	else
		*out = 0;
}

static void mtp_mount_path(int bus, int dev, char *out, size_t n)
{
	char base[PATH_MAX - 32];
	mtp_base_dir(base, sizeof base);
	snprintf(out, n, "%s/%d-%d", base, bus, dev);
}

static int read_trimmed(const char *path, char *out, size_t n)
{
	if (!n)
		return 0;
	*out = 0;
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	if (!fgets(out, (int)n, f))
		*out = 0;
	fclose(f);
	size_t l = strlen(out);
	while (l && isspace((unsigned char)out[l - 1]))
		out[--l] = 0;
	size_t s = 0;
	while (out[s] == ' ' || out[s] == '\t')
		s++;
	if (s)
		memmove(out, out + s, l - s + 1);
	return *out != 0;
}

static int in_path(const char *prog)
{
	const char *path = getenv("PATH");
	char dirs[4096], p[4400];
	snprintf(dirs, sizeof dirs, "%s", path && *path ? path : "/usr/local/bin:/usr/bin:/bin");
	for (char *save = NULL, *d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(p, sizeof p, "%s/%s", d, prog);
		if (access(p, X_OK) == 0)
			return 1;
	}
	return 0;
}

static int has_gvfs_mtp(void)
{
	const char *e = getenv("DESKPAD_GIO_MTP");
	if (e && !strcmp(e, "1"))
		return in_path("gio");
	if (e && !strcmp(e, "0"))
		return 0;
	if (!in_path("gio"))
		return 0;
	return access("/usr/lib/gvfsd-mtp", X_OK) == 0 || access("/usr/libexec/gvfsd-mtp", X_OK) == 0;
}

/* gvfs-mtp first when it's there: a file manager on GIO (Thunar, Nautilus) claims the phone's USB interface through
   gvfsd-mtp, and then no FUSE tool can open it; through gio the two share the one connection */
static int pick_backend(void)
{
	if (has_gvfs_mtp())
		return MTP_GIO;
	if (in_path("aft-mtp-mount"))
		return MTP_AFT;
	if (in_path("jmtpfs"))
		return MTP_JMTPFS;
	if (in_path("simple-mtpfs"))
		return MTP_SIMPLE;
	return MTP_NONE;
}

/* ---------- sysfs + udev discovery ---------- */

static void clean_underscores(char *s)
{
	char *r = s, *w = s;
	int sp = 1;
	for (; *r; r++) {
		char c = *r == '_' ? ' ' : *r;
		if (c == ' ' || c == '\t') {
			if (!sp)
				*w++ = ' ', sp = 1;
		} else {
			*w++ = c;
			sp = 0;
		}
	}
	if (w > s && w[-1] == ' ')
		w--;
	*w = 0;
}

static int is_generic_name(const char *s)
{
	return !*s || !strcasecmp(s, "MTP") || !strcasecmp(s, "PTP") || !strcasecmp(s, "USB") ||
	       !strcasecmp(s, "Android") || !strcasecmp(s, "MTP Device") || !strcasecmp(s, "Android Device");
}

static void copy_str(char *dst, size_t n, const char *src)
{
	if (!n)
		return;
	size_t l = strlen(src);
	if (l >= n)
		l = n - 1;
	memcpy(dst, src, l);
	dst[l] = 0;
}

static void make_name(const char *mfg_in, const char *prod_in, char *out, size_t n)
{
	char mfg[128], prod[128];
	copy_str(mfg, sizeof mfg, mfg_in ? mfg_in : "");
	copy_str(prod, sizeof prod, prod_in ? prod_in : "");
	clean_underscores(mfg);
	clean_underscores(prod);
	if (!*prod || (is_generic_name(prod) && *mfg)) {
		if (*mfg && *prod && strncasecmp(prod, mfg, strlen(mfg)) != 0) {
			if (snprintf(out, n, "%s %s", mfg, prod) < 0 && n)
				*out = 0;
		} else if (*mfg)
			copy_str(out, n, mfg);
		else
			copy_str(out, n, _("Portable Device"));
		return;
	}
	if (*mfg && strncasecmp(prod, mfg, strlen(mfg)) != 0) {
		if (snprintf(out, n, "%s %s", mfg, prod) < 0 && n)
			*out = 0;
	} else
		copy_str(out, n, prod);
	if (!*out)
		copy_str(out, n, _("Portable Device"));
}

/* read udev's database entry for char device major:minor (written by 69-libmtp.rules) */
static void read_udev_mtp(int major, int minor, int *is_mtp, int *no_probe, char *mfg, size_t mn, char *prod, size_t pn)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/c%d:%d", udev_data_dir(), major, minor);
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[512];
	while (fgets(line, sizeof line, f)) {
		size_t l = strlen(line);
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r'))
			line[--l] = 0;
		if (!strcmp(line, "E:ID_MTP_DEVICE=1"))
			*is_mtp = 1;
		else if (!strcmp(line, "E:MTP_NO_PROBE=1") || !strcmp(line, "E:libsane_matched=yes"))
			*no_probe = 1;
		else if (!strncmp(line, "E:ID_VENDOR_FROM_DATABASE=", 26) && !*mfg)
			copy_str(mfg, mn, line + 26);
		else if (!strncmp(line, "E:ID_MODEL_FROM_DATABASE=", 25) && !*prod)
			copy_str(prod, pn, line + 25);
		else if (!strncmp(line, "E:ID_VENDOR=", 12) && !*mfg)
			copy_str(mfg, mn, line + 12);
		else if (!strncmp(line, "E:ID_MODEL=", 11) && !*prod)
			copy_str(prod, pn, line + 11);
	}
	fclose(f);
}

/* inspect a USB device's interfaces in sysfs when udev didn't tag ID_MTP_DEVICE */
static int probe_sysfs_ifaces(const char *usb_root, const char *sysname)
{
	DIR *d = opendir(usb_root);
	if (!d)
		return 0;
	size_t sl = strlen(sysname);
	int mtp = 0, ptp = 0, printer = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (strncmp(de->d_name, sysname, sl) != 0 || de->d_name[sl] != ':')
			continue;
		char p[PATH_MAX], v[128], cls[16], sub[16], proto[16];
		snprintf(p, sizeof p, "%s/%s/bInterfaceClass", usb_root, de->d_name);
		read_trimmed(p, cls, sizeof cls);
		if (!strcmp(cls, "07"))
			printer = 1;
		snprintf(p, sizeof p, "%s/%s/interface", usb_root, de->d_name);
		if (read_trimmed(p, v, sizeof v) && strcasestr(v, "MTP"))
			mtp = 1;
		snprintf(p, sizeof p, "%s/%s/bInterfaceSubClass", usb_root, de->d_name);
		read_trimmed(p, sub, sizeof sub);
		snprintf(p, sizeof p, "%s/%s/bInterfaceProtocol", usb_root, de->d_name);
		read_trimmed(p, proto, sizeof proto);
		if (!strcmp(cls, "06") && !strcmp(sub, "01") && !strcmp(proto, "01"))
			ptp = 1;
	}
	closedir(d);
	return mtp || (ptp && !printer);
}

/* /proc/self/mounts octal escapes (\040 -> space, \134 -> backslash...) */
static void unescape_mount(const char *src, char *dst, size_t n)
{
	size_t w = 0;
	for (size_t i = 0; src[i] && w + 1 < n; i++) {
		if (src[i] == '\\' && src[i + 1] >= '0' && src[i + 1] <= '3' &&
		    src[i + 2] >= '0' && src[i + 2] <= '7' && src[i + 3] >= '0' && src[i + 3] <= '7') {
			dst[w++] = (char)(((src[i + 1] - '0') << 6) | ((src[i + 2] - '0') << 3) | (src[i + 3] - '0'));
			i += 3;
		} else
			dst[w++] = src[i];
	}
	dst[w] = 0;
}

static void spawn_lazy_unmount(const char *mp)
{
	const char *um = in_path("fusermount3") ? "fusermount3" : in_path("fusermount") ? "fusermount" : NULL;
	if (!um)
		return;
	/* (double-fork so the lazy unmount never blocks Explorer and leaves no zombie to reap) */
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			int devnull = open("/dev/null", O_RDWR);
			if (devnull >= 0) {
				dup2(devnull, 0);
				dup2(devnull, 1);
				dup2(devnull, 2);
				if (devnull > 2)
					close(devnull);
			}
			execlp(um, um, "-uz", mp, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static int cmp_mtp(const void *a, const void *b)
{
	const MtpDev *x = a, *y = b;
	if (x->bus != y->bus)
		return x->bus - y->bus;
	return x->dev - y->dev;
}

/* match an entry in $XDG_RUNTIME_DIR/gvfs ("mtp:host=...") to one of our devices */
static void match_gvfs_mounts(MtpDev *list, int count)
{
	char gdir[PATH_MAX];
	gvfs_base_dir(gdir, sizeof gdir);
	if (!*gdir)
		return;
	DIR *d = opendir(gdir);
	if (!d)
		return;
	char entries[MAX_MTP][256];
	int ne = 0;
	struct dirent *de;
	while ((de = readdir(d)) && ne < MAX_MTP) {
		if (!strncmp(de->d_name, "mtp:host=", 9))
			snprintf(entries[ne++], sizeof entries[0], "%s", de->d_name);
	}
	closedir(d);
	if (!ne)
		return;
	for (int i = 0; i < count; i++) {
		if (*list[i].mount)
			continue;
		char usb_pat[64];
		snprintf(usb_pat, sizeof usb_pat, "%%5Busb%%3A%03d%%2C%03d%%5D", list[i].bus, list[i].dev);
		int hit = -1;
		for (int j = 0; j < ne && hit < 0; j++) {
			if (strstr(entries[j], usb_pat))
				hit = j;
			else if (strlen(list[i].serial) >= 4 && strcasestr(entries[j], list[i].serial))
				hit = j;
		}
		if (hit < 0 && count == 1 && ne == 1)
			hit = 0;
		if (hit >= 0) {
			int k = snprintf(list[i].mount, sizeof list[i].mount, "%s/%s", gdir, entries[hit]);
			if (k > 0 && (size_t)k < sizeof list[i].mount)
				list[i].backend = MTP_GIO;
			else
				*list[i].mount = 0;
		}
	}
}

static int scan_all(int allow_notify)
{
	MtpDev fresh[MAX_MTP];
	int nf = 0;
	const char *usb_root = usb_sys_dir();
	DIR *d = opendir(usb_root);
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) && nf < MAX_MTP) {
			const char *sn = de->d_name;
			if (sn[0] == '.' || strchr(sn, ':') || !strncmp(sn, "usb", 3))
				continue;
			char p[PATH_MAX], t[64];
			snprintf(p, sizeof p, "%s/%s/busnum", usb_root, sn);
			if (!read_trimmed(p, t, sizeof t))
				continue;
			int bus = atoi(t);
			snprintf(p, sizeof p, "%s/%s/devnum", usb_root, sn);
			if (!read_trimmed(p, t, sizeof t))
				continue;
			int dev = atoi(t);
			if (bus <= 0 || dev <= 0)
				continue;
			snprintf(p, sizeof p, "%s/%s/bDeviceClass", usb_root, sn);
			if (read_trimmed(p, t, sizeof t) && !strcmp(t, "09"))
				continue;   /* (a USB hub) */

			int maj = 0, min = 0;
			snprintf(p, sizeof p, "%s/%s/dev", usb_root, sn);
			if (read_trimmed(p, t, sizeof t))
				sscanf(t, "%d:%d", &maj, &min);

			int is_mtp = 0, no_probe = 0;
			char u_mfg[128] = "", u_prod[128] = "";
			if (maj > 0)
				read_udev_mtp(maj, min, &is_mtp, &no_probe, u_mfg, sizeof u_mfg, u_prod, sizeof u_prod);
			if (!is_mtp && !no_probe)
				is_mtp = probe_sysfs_ifaces(usb_root, sn);
			if (!is_mtp)
				continue;

			MtpDev *m = &fresh[nf++];
			memset(m, 0, sizeof *m);
			m->bus = bus;
			m->dev = dev;
			copy_str(m->sysname, sizeof m->sysname, sn);
			snprintf(m->obj, sizeof m->obj, "mtp:usb:%03d,%03d", bus, dev);

			char mfg[128] = "", prod[128] = "";
			snprintf(p, sizeof p, "%s/%s/manufacturer", usb_root, sn);
			read_trimmed(p, mfg, sizeof mfg);
			snprintf(p, sizeof p, "%s/%s/product", usb_root, sn);
			read_trimmed(p, prod, sizeof prod);
			snprintf(p, sizeof p, "%s/%s/serial", usb_root, sn);
			read_trimmed(p, m->serial, sizeof m->serial);
			char vid[16] = "", pid[16] = "";
			snprintf(p, sizeof p, "%s/%s/idVendor", usb_root, sn);
			read_trimmed(p, vid, sizeof vid);
			snprintf(p, sizeof p, "%s/%s/idProduct", usb_root, sn);
			read_trimmed(p, pid, sizeof pid);
			if (strlen(vid) == 4 && strlen(pid) == 4 && strspn(vid, "0123456789abcdefABCDEF") == 4 &&
			    strspn(pid, "0123456789abcdefABCDEF") == 4)
				snprintf(m->usbid, sizeof m->usbid, "%.4s:%.4s", vid, pid);
			const char *use_mfg = *mfg ? mfg : u_mfg;
			const char *use_prod = (*prod && !is_generic_name(prod)) ? prod
			                     : (*u_prod && !is_generic_name(u_prod)) ? u_prod
			                     : (*prod ? prod : u_prod);
			make_name(use_mfg, use_prod, m->name, sizeof m->name);
		}
		closedir(d);
	}
	if (nf > 1)
		qsort(fresh, (size_t)nf, sizeof *fresh, cmp_mtp);

	/* (disambiguate identical device names when two of the same phone are plugged in) */
	int dup[MAX_MTP] = {0};
	for (int i = 0; i < nf; i++)
		for (int j = i + 1; j < nf; j++)
			if (!strcmp(fresh[i].name, fresh[j].name))
				dup[i] = dup[j] = 1;
	for (int i = 0; i < nf; i++)
		if (dup[i]) {
			char base_name[160];
			snprintf(base_name, sizeof base_name, "%s", fresh[i].name);
			snprintf(fresh[i].name, sizeof fresh[i].name, "%s (%d:%d)", base_name, fresh[i].bus, fresh[i].dev);
		}

	/* match mounts under our base dir, and lazily detach any orphaned mount whose phone was unplugged */
	char base[PATH_MAX - 32];
	mtp_base_dir(base, sizeof base);
	size_t blen = strlen(base);
	char want[MAX_MTP][PATH_MAX];
	for (int i = 0; i < nf; i++)
		snprintf(want[i], sizeof want[i], "%s/%d-%d", base, fresh[i].bus, fresh[i].dev);
	char seen_orphans[MAX_MTP][PATH_MAX];
	int nseen_orphans = 0;
	FILE *mf = fopen(mounts_file(), "r");
	if (mf) {
		char line[8192], raw_mp[4096], mp[PATH_MAX];
		while (fgets(line, sizeof line, mf)) {
			if (sscanf(line, "%*s %4095s", raw_mp) != 1)
				continue;
			unescape_mount(raw_mp, mp, sizeof mp);
			if (strncmp(mp, base, blen) != 0 || mp[blen] != '/')
				continue;
			int matched = 0;
			for (int i = 0; i < nf; i++) {
				if (!strcmp(mp, want[i])) {
					snprintf(fresh[i].mount, sizeof fresh[i].mount, "%s", mp);
					fresh[i].backend = MTP_AFT;
					matched = 1;
					break;
				}
			}
			if (!matched) {
				int already = 0;
				for (int k = 0; k < norphans && !already; k++)
					already = !strcmp(orphans[k], mp);
				if (!already)
					spawn_lazy_unmount(mp);
				if (nseen_orphans < MAX_MTP)
					snprintf(seen_orphans[nseen_orphans++], sizeof seen_orphans[0], "%s", mp);
			}
		}
		fclose(mf);
	}
	memcpy(orphans, seen_orphans, (size_t)nseen_orphans * sizeof *seen_orphans);
	norphans = nseen_orphans;
	match_gvfs_mounts(fresh, nf);

	/* clean up any empty leftover directories under base dir */
	DIR *bd = opendir(base);
	if (bd) {
		struct dirent *de;
		while ((de = readdir(bd))) {
			if (de->d_name[0] == '.')
				continue;
			char p[PATH_MAX];
			int k = snprintf(p, sizeof p, "%s/%s", base, de->d_name);
			if (k <= 0 || (size_t)k >= sizeof p)
				continue;
			int keep = 0;
			for (int i = 0; i < nf; i++)
				if (*fresh[i].mount && !strcmp(fresh[i].mount, p))
					keep = 1;
			for (MtpOp *op = ops; op && !keep; op = op->next)
				if (!strcmp(op->mp, p))
					keep = 1;
			if (!keep)
				rmdir(p);   /* (fails harmlessly if still mounted or non-empty) */
		}
		closedir(bd);
	}

	int changed = nf != ndevs;
	for (int i = 0; !changed && i < nf; i++)
		if (strcmp(fresh[i].obj, devs[i].obj) || strcmp(fresh[i].name, devs[i].name) ||
		    strcmp(fresh[i].mount, devs[i].mount))
			changed = 1;

	memcpy(devs, fresh, (size_t)nf * sizeof *fresh);
	ndevs = nf;

	if (changed && allow_notify && changed_cb)
		changed_cb();
	return changed;
}

/* ---------- hotplug and gentle mount polling ---------- */

static void poll_timer(void *arg);

static void arm_poll(void)
{
	if (!poll_armed && ndevs > 0) {
		poll_armed = 1;
		ui_timer(2000, poll_timer, NULL);
	}
}

static void poll_timer(void *arg)
{
	(void)arg;
	poll_armed = 0;
	scan_all(1);
	arm_poll();
}

static void rescan_timer(void *arg)
{
	(void)arg;
	rescan_armed = 0;
	scan_all(1);
	arm_poll();
}

static const char *uev_field(const char *buf, size_t n, const char *key)
{
	size_t kl = strlen(key);
	for (size_t i = 0; i < n; i += strlen(buf + i) + 1)
		if (!strncmp(buf + i, key, kl) && buf[i + kl] == '=')
			return buf + i + kl + 1;
	return NULL;
}

static void on_uevent(void *arg)
{
	(void)arg;
	char buf[8192];
	ssize_t n;
	int need_now = 0, need_later = 0;
	while ((n = recv(uev_fd, buf, sizeof buf - 1, MSG_DONTWAIT)) > 0) {
		buf[n] = 0;
		const char *sub = uev_field(buf, (size_t)n, "SUBSYSTEM");
		const char *act = uev_field(buf, (size_t)n, "ACTION");
		if (!sub || !act || strcmp(sub, "usb") != 0)
			continue;
		if (!strcmp(act, "remove") || !strcmp(act, "unbind"))
			need_now = 1;
		if (!strcmp(act, "add") || !strcmp(act, "bind") || !strcmp(act, "change") || !strcmp(act, "remove"))
			need_later = 1;
	}
	if (need_now) {
		scan_all(1);
		arm_poll();
	}
	if (need_later && !rescan_armed) {
		rescan_armed = 1;
		ui_timer(350, rescan_timer, NULL);
	}
}

void mtp_init(void (*on_changed)(void))
{
	changed_cb = on_changed;
	if (uev_fd < 0) {
		uev_fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
		if (uev_fd >= 0) {
			/* (groups 1 | 2: kernel events and udev's post-rule events; fall back to kernel-only) */
			struct sockaddr_nl sa = {.nl_family = AF_NETLINK, .nl_groups = 3};
			if (bind(uev_fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
				sa.nl_groups = 1;
				if (bind(uev_fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
					close(uev_fd);
					uev_fd = -1;
				}
			}
			if (uev_fd >= 0)
				ui_watch(uev_fd, on_uevent, NULL);
		}
	}
	scan_all(0);
	arm_poll();
}

void mtp_refresh(void)
{
	scan_all(0);
	arm_poll();
}

int mtp_is_obj(const char *obj)
{
	return obj && !strncmp(obj, "mtp:", 4);
}

int mtp_volumes(Volume *out, int max)
{
	int n = ndevs < max ? ndevs : max;
	for (int i = 0; i < n; i++) {
		Volume *v = &out[i];
		memset(v, 0, sizeof *v);
		snprintf(v->obj, sizeof v->obj, "%s", devs[i].obj);
		snprintf(v->mount, sizeof v->mount, "%s", devs[i].mount);
		snprintf(v->fstype, sizeof v->fstype, "mtp");
		snprintf(v->name, sizeof v->name, "%s", devs[i].name);
		v->desc = _("Portable Device");
		snprintf(v->icon_buf, sizeof v->icon_buf, "phone");
		v->icon = v->icon_buf;
		v->mountable = 1;
		v->removable = 1;
		v->mtp = 1;
	}
	return n;
}

/* ---------- async mount / unmount ---------- */

static MtpDev *find_dev(const char *obj)
{
	for (int i = 0; i < ndevs; i++)
		if (!strcmp(devs[i].obj, obj))
			return &devs[i];
	return NULL;
}

static void trim_first_line(const char *in, char *out, size_t n)
{
	while (*in && (*in == '\n' || *in == '\r' || *in == ' ' || *in == '\t'))
		in++;
	size_t l = 0;
	while (in[l] && in[l] != '\n' && in[l] != '\r')
		l++;
	while (l && isspace((unsigned char)in[l - 1]))
		l--;
	snprintf(out, n, "%.*s", (int)(l < n ? l : n - 1), in);
}

static void op_unlink(MtpOp *op)
{
	for (MtpOp **p = &ops; *p; p = &(*p)->next)
		if (*p == op) {
			*p = op->next;
			return;
		}
}

static void op_poll_wait(void *arg);
static void op_timeout(void *arg);

static void op_finish(MtpOp *op, int ok, const char *text)
{
	if (op->finished)
		return;
	op->finished = 1;
	if (op->fd >= 0) {
		ui_unwatch(op->fd);
		close(op->fd);
		op->fd = -1;
	}
	op_unlink(op);
	ui_timer_cancel(op_poll_wait, (void *)op->id);
	ui_timer_cancel(op_timeout, (void *)op->id);
	DiskDone done = op->done;
	void *arg = op->arg;
	char msg[PATH_MAX];
	snprintf(msg, sizeof msg, "%s", text ? text : "");
	free(op);
	/* (rebuild volumes before calling done, so navigate() sees the new mount in disks_for_path) */
	if (changed_cb)
		changed_cb();
	if (done)
		done(ok, msg, arg);
}

static void op_drain(MtpOp *op)
{
	if (op->fd < 0)
		return;
	char buf[256];
	ssize_t n;
	while ((n = read(op->fd, buf, sizeof buf)) > 0) {
		size_t room = sizeof op->err - 1 - op->errlen;
		if (room > 0) {
			size_t cp = (size_t)n < room ? (size_t)n : room;
			memcpy(op->err + op->errlen, buf, cp);
			op->errlen += cp;
			op->err[op->errlen] = 0;
		}
	}
}

static void op_complete(MtpOp *op, int status)
{
	op_drain(op);
	int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	scan_all(0);
	arm_poll();
	MtpDev *d = find_dev(op->obj);
	if (op->what == DISK_MOUNT) {
		if (ok && d && *d->mount) {
			op_finish(op, 1, d->mount);
			return;
		}
		if (op->backend != MTP_GIO && *op->mp)
			rmdir(op->mp);
		char line[256], msg[600];
		trim_first_line(op->err, line, sizeof line);
		const char *hint = _("Make sure the device is unlocked and set to File Transfer (MTP).");
		if (*line)
			snprintf(msg, sizeof msg, "%s\n\n%s", line, hint);
		else
			snprintf(msg, sizeof msg, "%s", hint);
		op_finish(op, 0, msg);
	} else {
		if (ok) {
			if (op->backend != MTP_GIO && *op->mp)
				rmdir(op->mp);
			op_finish(op, 1, "");
			return;
		}
		char line[256];
		trim_first_line(op->err, line, sizeof line);
		op_finish(op, 0, *line ? line : _("The device couldn't be reached."));
	}
}

static MtpOp *find_op(uintptr_t id)
{
	for (MtpOp *p = ops; p; p = p->next)
		if (p->id == id)
			return p;
	return NULL;
}

static void op_poll_wait(void *arg)
{
	MtpOp *op = find_op((uintptr_t)arg);
	if (!op || op->finished)
		return;
	op_drain(op);
	int status = 0;
	pid_t r = waitpid(op->pid, &status, WNOHANG);
	if (r == op->pid) {
		op_complete(op, status);
		return;
	}
	if (r < 0 && errno == ECHILD) {
		op_complete(op, 1 << 8);
		return;
	}
	ui_timer(100, op_poll_wait, arg);
}

static void op_timeout(void *arg)
{
	MtpOp *op = find_op((uintptr_t)arg);
	if (!op || op->finished)
		return;
	kill(op->pid, SIGTERM);
	int status = 0;
	if (waitpid(op->pid, &status, WNOHANG) == 0) {
		kill(op->pid, SIGKILL);
		waitpid(op->pid, &status, 0);
	}
	if (op->what == DISK_MOUNT && op->backend != MTP_GIO && *op->mp)
		rmdir(op->mp);
	op_finish(op, 0, op->what == DISK_MOUNT ? _("The mount command timed out.") : _("The unmount command timed out."));
}

static void op_readable(void *arg)
{
	MtpOp *op = find_op((uintptr_t)arg);
	if (!op || op->finished)
		return;
	op_drain(op);
	int status = 0;
	pid_t r = waitpid(op->pid, &status, WNOHANG);
	if (r == op->pid)
		op_complete(op, status);
}

static int start_cmd(MtpOp *op, char *const argv[], int lc_c)
{
	int pfd[2];
	if (pipe2(pfd, O_CLOEXEC | O_NONBLOCK) < 0)
		return -1;
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, 0);
			if (devnull > 2)
				close(devnull);
		}
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close(pfd[0]);
		close(pfd[1]);
		if (lc_c)
			setenv("LC_ALL", "C", 1);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pfd[1]);
	op->id = ++next_op_id;
	op->pid = pid;
	op->fd = pfd[0];
	op->next = ops;
	ops = op;
	void *tok = (void *)op->id;
	ui_watch(op->fd, op_readable, tok);
	ui_timer(100, op_poll_wait, tok);
	ui_timer(OP_TIMEOUT_MS, op_timeout, tok);
	return 0;
}

int mtp_do(const Volume *v, int what, DiskDone done, void *arg)
{
	if (!v || !mtp_is_obj(v->obj))
		return -1;
	if (what != DISK_MOUNT && what != DISK_UNMOUNT)
		return -1;
	for (MtpOp *p = ops; p; p = p->next)
		if (!strcmp(p->obj, v->obj))
			return 0;   /* (already mounting or unmounting: ignore duplicate click) */
	MtpDev *d = find_dev(v->obj);
	if (!d)
		return -1;

	if (what == DISK_MOUNT && *d->mount) {
		if (done)
			done(1, d->mount, arg);
		return 0;
	}
	if (what == DISK_UNMOUNT && !*d->mount) {
		if (done)
			done(1, "", arg);
		return 0;
	}

	MtpOp *op = calloc(1, sizeof *op);
	if (!op)
		return -1;
	snprintf(op->obj, sizeof op->obj, "%s", d->obj);
	op->bus = d->bus;
	op->dev = d->dev;
	op->what = what;
	op->fd = -1;
	op->done = done;
	op->arg = arg;

	if (what == DISK_MOUNT) {
		int be = pick_backend();
		if (be == MTP_NONE) {
			free(op);
			if (done)
				done(0, _("No MTP mount tool is installed (install gvfs-mtp or android-file-transfer)."), arg);
			return 0;
		}
		op->backend = be;
		char uri[64], devarg[64], idxarg[16];
		if (be == MTP_GIO) {
			snprintf(uri, sizeof uri, "mtp://[usb:%03d,%03d]/", d->bus, d->dev);
			char *argv[] = {"gio", "mount", uri, NULL};
			if (start_cmd(op, argv, 1) < 0) {
				free(op);
				return -1;
			}
			return 0;
		}
		char base[PATH_MAX - 32];
		struct stat bs;
		mtp_base_dir(base, sizeof base);
		mkdir(base, 0700);
		/* (in /tmp, without XDG_RUNTIME_DIR: one someone else made first, or a link, isn't where a phone goes) */
		if (lstat(base, &bs) != 0 || !S_ISDIR(bs.st_mode) || bs.st_uid != getuid() || (bs.st_mode & 077)) {
			free(op);
			return -1;
		}
		mtp_mount_path(d->bus, d->dev, op->mp, sizeof op->mp);
		if (mkdir(op->mp, 0700) < 0 && errno != EEXIST) {
			free(op);
			return -1;
		}
		char *argv[6];
		int k = 0;
		if (be == MTP_AFT) {
			/* (a filter only with another phone plugged in: -D makes it reset the device first. By USB id when
			   that tells them apart; its serial is matched against what the phone says over MTP, which isn't
			   always the USB one) */
			argv[k++] = "aft-mtp-mount";
			if (ndevs > 1) {
				int same = 0;
				for (int i = 0; i < ndevs; i++)
					same += &devs[i] != d && *d->usbid && !strcmp(devs[i].usbid, d->usbid);
				if (*d->usbid && !same) {
					argv[k++] = "-D";
					argv[k++] = d->usbid;
				} else if (*d->serial) {
					argv[k++] = "-D";
					argv[k++] = d->serial;
				}
			}
			argv[k++] = op->mp;
		} else if (be == MTP_JMTPFS) {
			snprintf(devarg, sizeof devarg, "-device=%d,%d", d->bus, d->dev);
			argv[k++] = "jmtpfs";
			argv[k++] = devarg;
			argv[k++] = op->mp;
		} else {
			argv[k++] = "simple-mtpfs";
			if (ndevs > 1) {
				int idx = (int)(d - devs) + 1;
				snprintf(idxarg, sizeof idxarg, "%d", idx);
				argv[k++] = "--device";
				argv[k++] = idxarg;
			}
			argv[k++] = op->mp;
		}
		argv[k] = NULL;
		if (start_cmd(op, argv, 0) < 0) {
			rmdir(op->mp);
			free(op);
			return -1;
		}
		return 0;
	}

	/* DISK_UNMOUNT */
	snprintf(op->mp, sizeof op->mp, "%s", d->mount);
	op->backend = d->backend;
	if (d->backend == MTP_GIO) {
		char *argv[] = {"gio", "mount", "-u", op->mp, NULL};
		if (start_cmd(op, argv, 1) < 0) {
			free(op);
			return -1;
		}
		return 0;
	}
	const char *um = in_path("fusermount3") ? "fusermount3" : in_path("fusermount") ? "fusermount" : "umount";
	char *argv[4];
	if (!strcmp(um, "umount")) {
		argv[0] = "umount";
		argv[1] = op->mp;
		argv[2] = NULL;
	} else {
		argv[0] = (char *)um;
		argv[1] = "-u";
		argv[2] = op->mp;
		argv[3] = NULL;
	}
	if (start_cmd(op, argv, 0) < 0) {
		free(op);
		return -1;
	}
	return 0;
}
