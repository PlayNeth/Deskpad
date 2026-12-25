/* Which disks are watched for running out of space, and when to say so (disks.h). */
#define _GNU_SOURCE
#include "disks.h"
#include "config.h"
#include "sys.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#define MB (1024ull * 1024)
#define GB (1024 * MB)
#define SMALLEST GB              /* (a disk smaller than this is a recovery or a boot partition, full on purpose) */
#define CRITICAL_LEFT (200 * MB) /* (as Windows') */
#define LOW_LEFT (5 * GB)        /* (less than this, and less than a tenth of the disk) */
#define DAY (24 * 3600)

/* ---------- which ---------- */

typedef struct { int id, parent, ro; unsigned major, minor; char dir[PATH_MAX], type[32], dev[256]; } Mount;

static int one_of(const char *s, const char *const *list)
{
	for (; *list; list++)
		if (!strcmp(s, *list))
			return 1;
	return 0;
}

/* file systems that live on a disk (all others are left alone, untouched: a network's that doesn't answer hangs
   whoever looks at it) */
static const char *const on_disk[] = {"ext2", "ext3", "ext4", "btrfs", "xfs", "f2fs", "jfs", "reiserfs", "nilfs2", "bcachefs", "zfs",
                                      "ntfs", "ntfs3", "fuseblk", "vfat", "exfat", "hfsplus", NULL};
/* those in memory or laid over others: a disk mounted somewhere under one is as good as any */
static const char *const harmless[] = {"tmpfs", "ramfs", "devtmpfs", "overlay", "squashfs", "erofs", "iso9660", "udf", "rootfs", NULL};

/* a block device's folder in /sys: is it, or anything it's made of (an encrypted disk's, a RAID's), one that can be taken
   out: a memory card, a stick, anything on USB */
static int comes_and_goes(const char *folder, int deep)
{
	char real[PATH_MAX], p[PATH_MAX + 32];
	if (!realpath(folder, real))
		return 0;
	if (strstr(real, "/usb"))
		return 1;
	for (int up = 0; up < 2; up++) {   /* (it, or for a partition its disk) */
		snprintf(p, sizeof p, "%s%s/removable", real, up ? "/.." : "");
		if (sys_read_int(p) > 0)
			return 1;
		snprintf(p, sizeof p, "%s%s/device/type", real, up ? "/.." : "");
		char type[8] = "";
		FILE *f = fopen(p, "r");
		if (f && fscanf(f, "%7s", type) == 1 && !strcmp(type, "SD")) {   /* (a card in a slot, which says it isn't removable) */
			fclose(f);
			return 1;
		}
		if (f)
			fclose(f);
	}
	snprintf(p, sizeof p, "%s/slaves", real);
	DIR *d = deep < 4 ? opendir(p) : NULL;
	struct dirent *e;
	int yes = 0;
	while (d && !yes && (e = readdir(d)))
		if (e->d_name[0] != '.') {
			char s[PATH_MAX + 300];
			snprintf(s, sizeof s, "%s/%s", p, e->d_name);
			yes = comes_and_goes(s, deep + 1);
		}
	if (d)
		closedir(d);
	return yes;
}

static int fixed(const Mount *m, const char *root)
{
	unsigned a = m->major, b = m->minor;
	struct stat st;
	if (!strcmp(m->type, "zfs"))   /* (a pool, by its name: it has no device to ask about) */
		return 1;
	if (strncmp(m->dev, "/dev/", 5) || !strncmp(m->dev, "/dev/loop", 9))
		return 0;
	if (!strcmp(m->dir, "/") || !strcmp(m->dir, "/home"))   /* (the system's own, wherever it runs from) */
		return 1;
	if (!a) {   /* (Btrfs's numbers are its own: its device's) */
		char dev[256];
		snprintf(dev, sizeof dev, "%.*s", (int)strcspn(m->dev, ":"), m->dev);   /* (bcachefs: "/dev/sda1:/dev/sdb1") */
		if (stat(dev, &st) != 0 || !S_ISBLK(st.st_mode))
			return 0;
		a = major(st.st_rdev), b = minor(st.st_rdev);
	}
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s/sys/dev/block/%u:%u", root, a, b);
	return !comes_and_goes(p, 0);
}

static int under(const char *dir, const char *top)   /* (it, or a folder in it) */
{
	size_t n = strlen(top);
	return !strncmp(dir, top, n) && (dir[n] == '/' || !dir[n]);
}

/* can its folder be looked at without going through a mount that might not answer? */
static int in_reach(const Mount *all, int n, const Mount *m)
{
	for (int hops = 0; hops < 64; hops++) {
		const Mount *up = NULL;
		for (int i = 0; i < n && !up; i++)
			if (all[i].id == m->parent && &all[i] != m)
				up = &all[i];
		if (!up)
			return 1;
		if (!one_of(up->type, on_disk) && !one_of(up->type, harmless))
			return 0;
		m = up;
	}
	return 0;
}

int disks_read(FILE *f, const char *root, Disk *out, int max)
{
	Mount *all = NULL;
	int n = 0, room = 0, found = 0;
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, f) > 0) {
		/* "36 35 98:0 /mnt1 /mnt2 rw,noatime master:1 - ext3 /dev/root rw,errors=continue" */
		char opts[512], super[512] = "";
		const char *dash = strstr(line, " - ");
		if (n == room) {
			Mount *more = realloc(all, (size_t)(room = room ? room * 2 : 64) * sizeof *all);
			if (!more)
				break;
			all = more;
		}
		Mount *m = &all[n];
		if (!dash || sscanf(line, "%d %d %u:%u %*s %4095s %511s", &m->id, &m->parent, &m->major, &m->minor, m->dir, opts) != 6 ||
		    sscanf(dash + 3, "%31s %255s %511s", m->type, m->dev, super) < 2)
			continue;
		mount_unescape(m->dir, m->dir, sizeof m->dir);
		mount_unescape(m->dev, m->dev, sizeof m->dev);
		m->ro = !strncmp(opts, "ro", 2) && (opts[2] == ',' || !opts[2]);
		m->ro |= !strncmp(super, "ro", 2) && (super[2] == ',' || !super[2]);
		n++;
	}
	free(line);
	for (int i = 0; i < n; i++) {
		const Mount *m = &all[i];
		if (m->ro || !one_of(m->type, on_disk) || under(m->dir, "/boot") || under(m->dir, "/efi") || strchr(m->dir, '\n'))
			continue;
		int hidden = 0;   /* (something else mounted over it since) */
		for (int k = i + 1; k < n && !hidden; k++)
			hidden = !strcmp(all[k].dir, m->dir);
		if (hidden || !in_reach(all, n, m) || !fixed(m, root))
			continue;
		char dev[256];
		snprintf(dev, sizeof dev, "%s", m->dev);
		if (!strcmp(m->type, "zfs"))   /* (a pool's file systems share its space) */
			dev[strcspn(dev, "/")] = 0;
		int k = 0;
		while (k < found && strcmp(out[k].dev, dev))
			k++;
		if (k < found && strlen(out[k].dir) <= strlen(m->dir))   /* (there already: by the shortest of its folders) */
			continue;
		if (k == max)
			continue;
		found += k == found;
		snprintf(out[k].dir, sizeof out[k].dir, "%s", m->dir);
		snprintf(out[k].dev, sizeof out[k].dev, "%s", dev);
	}
	free(all);
	return found;
}

/* ---------- when ---------- */

/* it's low (or critical) from its limit down, and that's over once it has a quarter more than that: a disk that goes to
   and fro about the limit is spoken of once */
int disk_step(DiskState *s, unsigned long long total, unsigned long long avail, time_t now)
{
	unsigned long long low = total / 10 < LOW_LEFT ? total / 10 : LOW_LEFT;
	if (total < SMALLEST) {
		s->said = DISK_FINE;
		return DISK_FINE;
	}
	int is = avail < CRITICAL_LEFT ? DISK_CRITICAL : avail < low ? DISK_LOW : DISK_FINE;
	if (is > s->said) {
		s->said = is, s->when = now;
		return is;
	}
	if (s->said == DISK_CRITICAL && avail >= CRITICAL_LEFT / 4 * 5)
		s->said = DISK_LOW;
	if (s->said == DISK_LOW && avail >= low / 4 * 5)
		s->said = DISK_FINE;
	return DISK_FINE;
}

int disks_load(const char *path, DiskState *s, int max, time_t now)
{
	FILE *f = fopen(path, "r");
	char line[PATH_MAX + 64];
	int n = 0;
	while (f && n < max && fgets(line, sizeof line, f)) {
		int said, at = 0;
		long long when;
		line[strcspn(line, "\n")] = 0;
		if (sscanf(line, "%d %lld %n", &said, &when, &at) != 2 || !at || line[at] != '/' || said < DISK_LOW || said > DISK_CRITICAL)
			continue;
		if (when > now || now - when >= DAY || strlen(line + at) >= sizeof s->dir)   /* (a day ago: said again) */
			continue;
		s[n].said = said, s[n].when = (time_t)when;
		snprintf(s[n].dir, sizeof s[n].dir, "%.*s", (int)sizeof s->dir - 1, line + at);
		n++;
	}
	if (f)
		fclose(f);
	return n;
}

void disks_save(const char *path, const DiskState *s, int n)
{
	char *lines[DISKS_MAX] = {0};
	int k = 0;
	for (int i = 0; i < n && k < DISKS_MAX; i++)
		if (s[i].said && asprintf(&lines[k], "%d %lld %s", s[i].said, (long long)s[i].when, s[i].dir) > 0)
			k++;
	config_save_lines(path, lines, k);
	while (k)
		free(lines[--k]);
}
