/* deskpad-defrag: Disk Defragmenter, Windows 2000's with what Windows 10's Optimize Drives added: each volume's
 * media type and state, Analyze (how fragmented its files are, drawn as the familiar strip of coloured cells),
 * and Optimize, which does what suits the volume: TRIM for solid state drives, defragmenting for hard disks.
 *
 * Analyzing needs no password: deskpad-fragscan reads where the files' pieces lie (the files the user can read).
 * Optimizing does (pkexec deskpad-defrag-helper): fstrim, e4defrag, btrfs filesystem defragment, xfs_fsr, and
 * deskpad-udefrag (UltraDefrag: apps/defrag/ntfs) for NTFS volumes that aren't mounted.
 *
 * `deskpad-defrag [MOUNTPOINT or DEVICE]`: that volume chosen. */
#define _GNU_SOURCE
#include "config.h"
#include "i18n.h"
#include "job.h"
#include "ui.h"
#include "version.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MENU_H 20
#define STATUS_H 22
#define CELLS 1000
#define MAX_VOLS 64
#define MAX_TOP 40
#define NEEDS_PCT 10       /* this fragmented, or more: "Needs optimization" */
#define TRIM_DAYS 30       /* an SSD not trimmed for this long: the same */

enum {
	M_ANALYZE = 1, M_OPTIMIZE, M_DEFRAG, M_TRIM, M_NTFS_QUICK, M_NTFS_FULL, M_NTFS_MFT, M_STOP, M_REPORT, M_REFRESH,
	M_EXIT, M_ABOUT
};
enum { OP_NONE, OP_ANALYZE, OP_DEFRAG, OP_TRIM, OP_NTFS_QUICK, OP_NTFS_FULL, OP_NTFS_MFT };

typedef struct { unsigned long long pieces, size; char *path; } TopFile;

typedef struct {
	char dev[128], mount[PATH_MAX], fs[24], label[96];
	int rotational, discard;
	unsigned long long size, avail;
	/* the last analysis (analyzed 0: none this run) */
	int analyzed, pct;
	unsigned long long files, fragmented, bytes, fragbytes;
	char map[2][CELLS + 1];   /* before optimizing, and after */
	int have_map[2];
	TopFile top[MAX_TOP];
	int ntop;
	/* kept between runs */
	time_t last_run;
	int last_kind, last_pct;   /* (last_pct -1: never analyzed) */
} Vol;

static UiWindow *win;
static Widget *menubar, *list, *maps[2], *map_label[2], *btn[4], *sched, *status;
static Vol vols[MAX_VOLS];
static int nvols;
static Job *job;
static int op, op_vol, op_after, op_ntfs;   /* (op_after: this analysis follows an optimization: the "after" strip; op_ntfs:
                                             deskpad-udefrag's at work) */
static char status_text[400];
static int timer_known, timer_on;
static Job *timer_job;

static void refresh(void);

/* ---------- small things ---------- */

static void size_text(unsigned long long b, char *out, size_t n)
{
	char num[32];
	const unsigned long long MiB = 1024ull * 1024;
	if (b < MiB)
		snprintf(out, n, "%llu KB", (b + 1023) / 1024);
	else if (b < 1024 * MiB)
		snprintf(out, n, "%llu MB", b / MiB);
	else if (b < 1024 * 1024 * MiB)
		snprintf(out, n, "%s GB", i18n_number(num, sizeof num, (double)b / (1024.0 * (double)MiB), 2));
	else
		snprintf(out, n, "%s TB", i18n_number(num, sizeof num, (double)b / (1024.0 * 1024.0 * (double)MiB), 2));
}

static const char *fs_name(const char *fs)
{
	return !strcmp(fs, "vfat") ? "FAT32" : !strcmp(fs, "exfat") ? "exFAT" : !strcmp(fs, "ntfs") ? "NTFS"
	       : !strcmp(fs, "btrfs") ? "Btrfs" : !strcmp(fs, "xfs") ? "XFS" : !strcmp(fs, "f2fs") ? "F2FS" : fs;
}

/* the file systems with a defragmenter of their own here (NTFS: only unmounted) */
static int can_defrag(const Vol *v)
{
	if (!strcmp(v->fs, "ntfs"))
		return !*v->mount;
	return *v->mount && (!strcmp(v->fs, "ext4") || !strcmp(v->fs, "btrfs") || !strcmp(v->fs, "xfs"));
}

static int can_ntfs_opt(const Vol *v)
{
	return !strcmp(v->fs, "ntfs") && !*v->mount;
}

static int can_trim(const Vol *v)
{
	return *v->mount && v->discard;
}

static void helper_path(char *out, size_t n, const char *name)
{
	const char *dir = getenv("DESKPAD_HELPER_DIR");   /* (for trying it out from the source tree) */
	snprintf(out, n, "%s/%s", dir && *dir ? dir : DESKPAD_LIBDIR, name);
}

static char **argv_of(int n, ...)
{
	char **v = calloc((size_t)n + 1, sizeof *v);
	va_list ap;
	va_start(ap, n);
	for (int i = 0; v && i < n; i++) {
		const char *s = va_arg(ap, const char *);
		if (!(v[i] = strdup(s))) {
			argv_free(v);
			v = NULL;
		}
	}
	va_end(ap);
	return v;
}

/* the helper's command, through pkexec (not needed when already root) */
static char **helper_argv2(const char *cmd, const char *arg, const char *arg2)
{
	char h[PATH_MAX];
	helper_path(h, sizeof h, "deskpad-defrag-helper");
	if (arg2)
		return geteuid() == 0 ? argv_of(4, h, cmd, arg, arg2) : argv_of(5, "pkexec", h, cmd, arg, arg2);
	return geteuid() == 0 ? argv_of(3, h, cmd, arg) : argv_of(4, "pkexec", h, cmd, arg);
}

static char **helper_argv(const char *cmd, const char *arg)
{
	return helper_argv2(cmd, arg, NULL);
}

/* ---------- the volumes ---------- */

/* a block device's disk: spinning or not, and whether it takes TRIM (a partition's queue is its disk's) */
static void media_of(Vol *v)
{
	struct stat st;
	v->rotational = 1, v->discard = 0;
	if (stat(v->dev, &st) != 0 || !S_ISBLK(st.st_mode))
		return;
	char p[200];
	static const char *const up[] = {"", "/.."};
	for (int i = 0; i < 2; i++) {
		snprintf(p, sizeof p, "/sys/dev/block/%u:%u%s/queue/rotational", major(st.st_rdev), minor(st.st_rdev), up[i]);
		int r = sys_read_int(p);
		if (r < 0)
			continue;
		v->rotational = r;
		snprintf(p, sizeof p, "/sys/dev/block/%u:%u%s/queue/discard_granularity", major(st.st_rdev), minor(st.st_rdev), up[i]);
		v->discard = sys_read_int(p) > 0;
		return;
	}
}

/* udev's notes on a block device (world-readable): its file system and label */
static void udev_of(const char *dev, char *fs, size_t fn, char *label, size_t ln)
{
	struct stat st;
	*fs = *label = 0;
	if (stat(dev, &st) != 0 || !S_ISBLK(st.st_mode))
		return;
	char p[100], line[400];
	snprintf(p, sizeof p, "/run/udev/data/b%u:%u", major(st.st_rdev), minor(st.st_rdev));
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, "E:ID_FS_TYPE=", 13))
			snprintf(fs, fn, "%.60s", line + 13);
		else if (!strncmp(line, "E:ID_FS_LABEL=", 14))
			snprintf(label, ln, "%.90s", line + 14);
	}
	if (f)
		fclose(f);
}

static Vol *vol_by_dev(const char *dev)
{
	for (int i = 0; i < nvols; i++)
		if (!strcmp(vols[i].dev, dev))
			return &vols[i];
	return NULL;
}

/* it's one of the volumes listed, by whatever name: mounted as /dev/mapper/x, a volume is /dev/dm-0 in /sys */
static int listed(const char *dev)
{
	struct stat a, b;
	if (stat(dev, &a) != 0)
		return 0;
	for (int i = 0; i < nvols; i++)
		if (stat(vols[i].dev, &b) == 0 && S_ISBLK(b.st_mode) && a.st_rdev == b.st_rdev)
			return 1;
	return 0;
}

static void key_of(const Vol *v, char *out, size_t n)
{
	snprintf(out, n, "volume %.180s", v->dev);
}

static void vols_load(void)
{
	Vol old[MAX_VOLS];
	int nold = nvols;
	memcpy(old, vols, sizeof *old * (size_t)nold);
	nvols = 0;
	static const char *const kinds[] = {"ext4", "ext3", "btrfs", "xfs", "f2fs", "vfat", "exfat", "ntfs", "ntfs3", "fuseblk"};
	FILE *f = fopen("/proc/self/mountinfo", "r");
	char line[PATH_MAX * 2 + 512];
	while (f && fgets(line, sizeof line, f) && nvols < MAX_VOLS) {
		char root[PATH_MAX], mount[PATH_MAX], fs[64], dev[PATH_MAX];
		char *sep = strstr(line, " - ");
		if (!sep || sscanf(line, "%*d %*d %*s %4095s %4095s", root, mount) != 2 || sscanf(sep + 3, "%63s %4095s", fs, dev) != 2)
			continue;
		int known = 0;
		for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
			known |= !strcmp(fs, kinds[i]);
		mount_unescape(mount, mount, sizeof mount);
		mount_unescape(dev, dev, sizeof dev);
		if (!known || strncmp(dev, "/dev/", 5) || strlen(dev) >= sizeof vols[0].dev || vol_by_dev(dev))
			continue;   /* (the first mount of a device is the one shown) */
		Vol *v = &vols[nvols++];
		memset(v, 0, sizeof *v);
		snprintf(v->dev, sizeof v->dev, "%s", dev);
		snprintf(v->mount, sizeof v->mount, "%s", mount);
		char ufs[64], label[96];
		udev_of(dev, ufs, sizeof ufs, label, sizeof label);
		snprintf(v->label, sizeof v->label, "%s", label);
		if (!strcmp(fs, "ntfs3") || !strcmp(fs, "fuseblk"))
			snprintf(v->fs, sizeof v->fs, "%.20s", !strcmp(fs, "ntfs3") || !strcmp(ufs, "ntfs") ? "ntfs" : *ufs ? ufs : fs);
		else
			snprintf(v->fs, sizeof v->fs, "%.20s", fs);
	}
	if (f)
		fclose(f);
	/* NTFS volumes that aren't mounted: the ones udefrag can work on */
	DIR *d = opendir("/sys/class/block");
	struct dirent *de;
	while (d && (de = readdir(d)) && nvols < MAX_VOLS) {
		char dev[300], fs[64], label[96];
		if (de->d_name[0] == '.')
			continue;
		snprintf(dev, sizeof dev, "/dev/%s", de->d_name);
		udev_of(dev, fs, sizeof fs, label, sizeof label);
		if (strcmp(fs, "ntfs") || strlen(dev) >= sizeof vols[0].dev || listed(dev))
			continue;
		Vol *v = &vols[nvols++];
		memset(v, 0, sizeof *v);
		snprintf(v->dev, sizeof v->dev, "%s", dev);
		snprintf(v->fs, sizeof v->fs, "ntfs");
		snprintf(v->label, sizeof v->label, "%s", label);
		char p[400];
		snprintf(p, sizeof p, "/sys/class/block/%s/size", de->d_name);
		FILE *sf = fopen(p, "r");
		if (sf) {
			if (fscanf(sf, "%llu", &v->size) == 1)
				v->size *= 512;
			fclose(sf);
		}
	}
	if (d)
		closedir(d);
	char path[1024];
	config_path(path, sizeof path, "defrag.conf");
	Config *c = config_load(path);
	for (int i = 0; i < nvols; i++) {
		Vol *v = &vols[i];
		media_of(v);
		struct statvfs s;
		if (*v->mount && statvfs(v->mount, &s) == 0) {
			v->size = (unsigned long long)s.f_blocks * s.f_frsize;
			v->avail = (unsigned long long)s.f_bavail * s.f_frsize;
		}
		char key[200];
		key_of(v, key, sizeof key);
		v->last_run = (time_t)atoll(config_get(c, key, "last_run", "0"));
		v->last_kind = config_int(c, key, "last_kind", OP_NONE);
		v->last_pct = config_int(c, key, "fragmented", -1);
		for (int k = 0; k < nold; k++)   /* (this run's analysis stays with its volume) */
			if (!strcmp(old[k].dev, v->dev)) {
				v->analyzed = old[k].analyzed, v->pct = old[k].pct;
				v->files = old[k].files, v->fragmented = old[k].fragmented;
				v->bytes = old[k].bytes, v->fragbytes = old[k].fragbytes;
				memcpy(v->map, old[k].map, sizeof v->map);
				memcpy(v->have_map, old[k].have_map, sizeof v->have_map);
				memcpy(v->top, old[k].top, sizeof v->top);
				v->ntop = old[k].ntop;
				old[k].ntop = 0;
			}
	}
	config_free(c);
	for (int k = 0; k < nold; k++)   /* (volumes that went away) */
		for (int t = 0; t < old[k].ntop; t++)
			free(old[k].top[t].path);
}

static void vol_save(const Vol *v)
{
	char path[1024], key[200], n[32];
	config_path(path, sizeof path, "defrag.conf");
	Config *c = config_load(path);
	key_of(v, key, sizeof key);
	snprintf(n, sizeof n, "%lld", (long long)v->last_run);
	config_set(c, key, "last_run", n);
	config_set_int(c, key, "last_kind", v->last_kind);
	config_set_int(c, key, "fragmented", v->last_pct);
	config_save(c, path);
	config_free(c);
}

static Vol *cur(void)
{
	return list->value >= 0 && list->value < nvols ? &vols[list->value] : NULL;
}

/* ----- what's mounted, and what the disks have on them, changes while the window's open: it's read again then ----- */

static int changes = -1, old_list;   /* (an epoll of the mount table and udev's notes; the list is to be read again, after the job) */

static void reload(void)
{
	char dev[sizeof vols[0].dev] = "";
	if (cur())
		snprintf(dev, sizeof dev, "%s", cur()->dev);
	vols_load();
	const Vol *v = vol_by_dev(dev);   /* (the one chosen stays chosen; gone, none is: a menu that's open isn't for another) */
	list->value = v ? (int)(v - vols) : -1;
	refresh();
}

static void reload_soon(void *arg)
{
	(void)arg;
	if (job)   /* (it goes by its volume's place in the list) */
		old_list = 1;
	else
		reload();
}

static void changed(void *arg)
{
	struct epoll_event e;
	char b[4096];
	int *notes = arg;
	while (read(*notes, b, sizeof b) > 0)
		;
	while (epoll_wait(changes, &e, 1, 0) > 0 && e.data.fd != *notes)   /* (asked about, the mount table is as it was again) */
		;
	ui_timer_cancel(reload_soon, NULL);
	ui_timer(300, reload_soon, NULL);   /* (several come together) */
}

static void watch_changes(void)
{
	static int notes;
	int table = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
	notes = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	changes = epoll_create1(EPOLL_CLOEXEC);
	struct epoll_event t = {.events = EPOLLPRI, .data.fd = table}, n = {.events = EPOLLIN, .data.fd = notes};
	if (inotify_add_watch(notes, "/run/udev/data", IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE) >= 0)
		epoll_ctl(changes, EPOLL_CTL_ADD, notes, &n);
	epoll_ctl(changes, EPOLL_CTL_ADD, table, &t);
	ui_watch(changes, changed, &notes);
}

/* "OK (3% fragmented)", "Needs optimization", as Optimize Drives says */
static void state_text(const Vol *v, char *out, size_t n)
{
	time_t now = time(NULL);
	if (job && &vols[op_vol] == v) {
		snprintf(out, n, "%s",
		         op == OP_ANALYZE ? _("Analyzing...")
		         : op == OP_TRIM ? _("Trimming...")
		         : op == OP_NTFS_MFT ? _("Optimizing MFT...")
		         : (op == OP_NTFS_QUICK || op == OP_NTFS_FULL) ? _("Optimizing...")
		         : _("Defragmenting..."));
		return;
	}
	if (!v->rotational && v->discard) {
		if (!v->last_run || v->last_kind != OP_TRIM)
			snprintf(out, n, "%s", _("Needs optimization (never trimmed)"));
		else {
			int days = (int)((now - v->last_run) / 86400);
			if (days > TRIM_DAYS)
				snprintf(out, n, P_("Needs optimization (trimmed %d day ago)", "Needs optimization (trimmed %d days ago)", days), days);
			else
				snprintf(out, n, P_("OK (trimmed %d day ago)", "OK (trimmed %d days ago)", days), days);
		}
		return;
	}
	int pct = v->analyzed ? v->pct : v->last_pct;
	if (pct < 0)
		snprintf(out, n, "%s", !*v->mount ? _("Not mounted") : _("Not analyzed"));
	else if (pct >= NEEDS_PCT)
		snprintf(out, n, _("Needs optimization (%d%% fragmented)"), pct);
	else
		snprintf(out, n, _("OK (%d%% fragmented)"), pct);
}

static void fill_list(void)
{
	char *items[MAX_VOLS] = {0};
	const char *icons[MAX_VOLS];
	int sel = list->value;
	for (int i = 0; i < nvols; i++) {
		const Vol *v = &vols[i];
		char name[PATH_MAX + 240], cap[32], fr[32] = "", last[64] = "", st[160];
		const char *dev = strrchr(v->dev, '/') ? strrchr(v->dev, '/') + 1 : v->dev;
		if (*v->label)
			snprintf(name, sizeof name, "%.95s (%.4095s)", v->label, *v->mount ? v->mount : dev);
		else
			snprintf(name, sizeof name, "%.4095s (%.127s)", *v->mount ? v->mount : _("Local Disk"), dev);
		size_text(v->size, cap, sizeof cap);
		if (*v->mount)
			size_text(v->avail, fr, sizeof fr);
		if (v->last_run) {
			struct tm tm;
			localtime_r(&v->last_run, &tm);
			strftime(last, sizeof last, "%x %H:%M", &tm);
		} else
			snprintf(last, sizeof last, "%s", _("Never run"));
		state_text(v, st, sizeof st);
		if (asprintf(&items[i], "%s\t%s\t%s\t%s\t%s\t%s\t%s", name,
		             v->rotational ? _("Hard disk drive") : _("Solid state drive"), fs_name(v->fs), cap, fr, last, st) < 0)
			items[i] = NULL;
		icons[i] = "drive-harddisk";
	}
	ui_set_items(list, (const char *const *)items, nvols);
	ui_set_item_icons(list, icons, nvols);
	for (int i = 0; i < nvols; i++)
		free(items[i]);
	list->value = sel < nvols ? sel : -1;
}

/* ---------- the strips ---------- */

static const RGB cell_rgb[4] = {{255, 255, 255}, {0, 0, 200}, {220, 0, 0}, {0, 150, 0}};

static void draw_map(Widget *wd, Surface *s)
{
	int which = wd == maps[1];
	const Vol *v = cur();
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	if (!v || !v->have_map[which])
		return;
	int iw = wd->w - 4;
	for (int x = 0; x < iw; x++) {   /* (a column of pixels: the worst of the cells that fall in it) */
		int a = (int)((long long)x * CELLS / iw), b = (int)((long long)(x + 1) * CELLS / iw), k = 0;
		static const int rank[4] = {0, 1, 3, 2};
		for (int c = a; c < b || c == a; c++) {
			int t = v->map[which][c] - '0';
			if (t >= 0 && t < 4 && rank[t] > rank[k])
				k = t;
		}
		if (k)
			line(s->pm, wd->x + 2 + x, wd->y + 2, wd->x + 2 + x, wd->y + wd->h - 3, cell_rgb[k]);
	}
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	BFont *f = ui_font(0);
	int y = wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f);
	if (*status_text) {
		font_draw_fit(f, s, wd->x + 8, y, wd->w - 16, C_TEXT, status_text);
		return;
	}
	const char *const names[] = {_("Fragmented files"), _("Contiguous files"), _("Folders"), _("Free space")};
	static const int kinds[] = {2, 1, 3, 0};
	int x = wd->x + 8;
	for (int i = 0; i < 4; i++) {
		fill(s->pm, x, wd->y + (wd->h - 11) / 2, 11, 11, cell_rgb[kinds[i]]);
		bevel(s->pm, x, wd->y + (wd->h - 11) / 2, 11, 11, BEVEL_THIN_IN);
		font_draw(f, s, x + 16, y, C_TEXT, names[i], -1);
		x += 16 + font_width(f, names[i], -1) + 14;
	}
}

/* ---------- analyzing, optimizing ---------- */

static void set_status(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(status_text, sizeof status_text, fmt, ap);
	va_end(ap);
	ui_damage(status);
}

static void analyze(int vol, int after);

static unsigned long ntfs_left, ntfs_files;   /* (what deskpad-udefrag last said: the files still in pieces, of so many) */

static void op_line(const char *line, void *arg)
{
	(void)arg;
	Vol *v = &vols[op_vol];
	if (op == OP_ANALYZE) {
		int which = op_after;
		if (line[0] == 'P' && line[1] == ' ') {
			long n = atol(line + 2);
			const char *path = strchr(line + 2, ' ');
			set_status(_("Analyzing: %ld files... %s"), n, path ? path + 1 : "");
		} else if (line[0] == 'S' && line[1] == ' ') {
			sscanf(line, "S files=%llu fragmented=%llu bytes=%llu fragbytes=%llu", &v->files, &v->fragmented, &v->bytes,
			       &v->fragbytes);
			v->pct = v->bytes ? (int)(v->fragbytes * 100 / v->bytes) : 0;
			for (int i = 0; i < v->ntop; i++)
				free(v->top[i].path);
			v->ntop = 0;
		} else if (line[0] == 'M' && line[1] == ' ') {
			snprintf(v->map[which], sizeof v->map[which], "%s", line + 2);
			v->have_map[which] = strlen(v->map[which]) == CELLS;
		} else if (line[0] == 'T' && line[1] == ' ' && v->ntop < MAX_TOP) {
			TopFile *t = &v->top[v->ntop];
			int used = 0;
			if (sscanf(line, "T %llu %llu %n", &t->pieces, &t->size, &used) >= 2 && used && (t->path = strdup(line + used)))
				v->ntop++;
		}
		return;
	}
	if (op_ntfs) {   /* deskpad-udefrag's: "P PERCENT FRAGMENTED FILES", "D FRAGMENTED FILES" */
		int pct = 0;
		if (sscanf(line, "P %d%*[.0-9] %lu %lu", &pct, &ntfs_left, &ntfs_files) == 3)
			set_status(_("%d%% done. Fragmented files: %lu of %lu"), pct, ntfs_left, ntfs_files);
		else
			sscanf(line, "D %lu %lu", &ntfs_left, &ntfs_files);
		return;
	}
	/* the tools' own lines: e4defrag's "[12/3456]/path: 100% ..." (with the terminal's codes round it), fstrim's
	   "/: 1 GiB (...) trimmed", the others' file names */
	const char *p = line;
	while (*p == 27 || *p == '[') {   /* (ESC [ 79;0H, ESC [ K) */
		if (*p == 27) {
			p++;
			if (*p == '[')
				p++;
			while (*p && !isalpha((unsigned char)*p))
				p++;
			if (*p)
				p++;
		} else
			break;
	}
	if (*p)
		set_status("%s", p);
}

static void op_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job_cancelled(job), status = job_status(job), did = op, vol = op_vol, after = op_after, ntfs = op_ntfs;
	job = NULL;
	op = OP_NONE;
	Vol *v = &vols[vol];
	char last[400];
	snprintf(last, sizeof last, "%s", status_text);
	status_text[0] = 0;
	if (cancelled || (ntfs && status == 4)) {   /* (4: told to end by something else, as at log-off) */
		refresh();
		return;
	}
	if (did == OP_ANALYZE) {
		if (!v->have_map[after]) {
			char t[500];
			size_t n = strcspn(out, "\n");   /* (why, when it says: it's gone, say) */
			snprintf(t, sizeof t, "%s%s%.*s", _("The volume couldn't be analyzed."), n ? "\n\n" : "", (int)(n < 350 ? n : 350), out);
			ui_message(_("Disk Defragmenter"), t);
			refresh();
			return;
		}
		v->analyzed = 1;
		v->last_pct = v->pct;
		vol_save(v);
		refresh();
		if (!after) {
			char t[500], name[PATH_MAX + 100];
			snprintf(name, sizeof name, "%s", *v->mount ? v->mount : v->dev);
			if (!v->rotational && v->discard)
				snprintf(t, sizeof t, _("Analysis is complete for: %.200s\n\n%d%% of it is fragmented. That doesn't slow a "
				                        "solid state drive down: it needs trimming, not defragmenting."), name, v->pct);
			else if (v->pct >= NEEDS_PCT)
				snprintf(t, sizeof t, _("Analysis is complete for: %.200s\n\n%d%% of it is fragmented.\nYou should "
				                        "defragment this volume."), name, v->pct);
			else
				snprintf(t, sizeof t, _("Analysis is complete for: %.200s\n\n%d%% of it is fragmented.\nYou do not need to "
				                        "defragment this volume."), name, v->pct);
			ui_message(_("Disk Defragmenter"), t);
		}
		return;
	}
	/* (e4defrag ends with 1 when some files couldn't be moved: in use, or not its to move) */
	int fine = ok || (did == OP_DEFRAG && status == 1 && !strcmp(v->fs, "ext4"));
	if (!fine) {
		char t[900];
		size_t n = strlen(out);
		while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
			n--;
		size_t from = n > 300 ? n - 300 : 0;
		for (size_t i = 0; ntfs && i < n; i++)   /* (what went wrong is the last of what's said that isn't a count) */
			if (!strncmp(out + i, "deskpad-", 8) && (!i || out[i - 1] == '\n'))
				from = i;
		if (status == 126 || status == 127)   /* (pkexec: the password wasn't given, or the helper isn't there) */
			snprintf(t, sizeof t, "%s", _("The volume wasn't optimized: that needs an administrator's password."));
		else if (ntfs && status == 5)
			snprintf(t, sizeof t, "%s\n\n%s", _("The volume couldn't be optimized."),
			         _("There's too little free space in one piece to move anything. Delete or move some files, and try again."));
		else if (ntfs && status == 3)
			snprintf(t, sizeof t, "%s\n\n%s", _("The volume couldn't be optimized."),
			         _("Windows may have left it hibernated (its fast startup does that too), or it has errors. Start Windows, check "
			           "the disk for errors, shut down completely, and try again."));
		else
			snprintf(t, sizeof t, "%s\n\n%.*s", _("The volume couldn't be optimized."), (int)(n - from), out + from);
		ui_message(_("Disk Defragmenter"), t);
		refresh();
		return;
	}
	v->last_run = time(NULL), v->last_kind = (did == OP_TRIM ? OP_TRIM : OP_DEFRAG);
	vol_save(v);
	if (did == OP_TRIM) {
		char t[600];
		snprintf(t, sizeof t, "%s\n\n%.400s", _("The drive was trimmed."), last);
		refresh();
		ui_message(_("Disk Defragmenter"), t);
		return;
	}
	if (ntfs) {
		char t[600];
		snprintf(t, sizeof t, "%s\n\n", did == OP_NTFS_MFT  ? _("The NTFS Master File Table (MFT) was optimized.")
		                              : did == OP_DEFRAG ? _("The NTFS volume was defragmented.")
		                                                 : _("The NTFS volume was optimized."));
		size_t n = strlen(t);
		snprintf(t + n, sizeof t - n, _("Fragmented files: %lu of %lu"), ntfs_left, ntfs_files);
		n = strlen(t);
		if (ntfs_left && (did == OP_DEFRAG || did == OP_NTFS_QUICK))
			snprintf(t + n, sizeof t - n, "\n\n%s",
			         _("There was no room for them in one piece. Full Optimize, in NTFS Options, makes room first, and takes longer."));
		refresh();
		ui_message(_("Disk Defragmenter"), t);
		return;
	}
	if (*v->mount)
		analyze(vol, 1);   /* (how it is now: the second strip) */
	else
		refresh();
}

static void start(int what, int vol, char **argv, const char *text)
{
	op = what, op_vol = vol, ntfs_left = ntfs_files = 0;
	op_ntfs = what != OP_ANALYZE && !strcmp(vols[vol].fs, "ntfs") && !*vols[vol].mount;
	job = job_run(argv, "/", NULL, 0, op_line, op_done, NULL);
	if (!job) {
		op = OP_NONE;
		ui_message(_("Disk Defragmenter"), _("The program for it couldn't be started."));
		return;
	}
	set_status("%s", text);
	refresh();
}

static void analyze(int vol, int after)
{
	Vol *v = &vols[vol];
	if (job || !*v->mount)
		return;
	char scan[PATH_MAX], cells[16];
	helper_path(scan, sizeof scan, "deskpad-fragscan");
	snprintf(cells, sizeof cells, "%d", CELLS);
	op_after = after;
	v->have_map[after] = 0;
	if (!after)
		v->have_map[1] = 0;
	start(OP_ANALYZE, vol, argv_of(3, scan, v->mount, cells), _("Analyzing..."));
}

/* UltraDefrag (deskpad-udefrag) there, and the library that it needs; if not, what's missing, before any password's asked for */
static int ntfs_ready(void)
{
	char h[PATH_MAX], cmd[PATH_MAX + 40];
	helper_path(h, sizeof h, "deskpad-udefrag");
	snprintf(cmd, sizeof cmd, "'%s' > /dev/null 2>&1", h);
	int st = system(cmd);
	if (WIFEXITED(st) && WEXITSTATUS(st) == 2)   /* (used wrongly: it runs) */
		return 1;
	ui_message(_("Disk Defragmenter"),
	           _("Defragmenting NTFS volumes needs ntfs-3g, and it isn't installed, or it wasn't when Deskpad was built."));
	return 0;
}

typedef struct { int what; char dev[128]; } NtfsAsk;

static void ntfs_go(int yes, void *arg)
{
	NtfsAsk *a = arg;
	for (int i = 0; yes && !job && i < nvols; i++)   /* (looked for again: the list may have been read again meanwhile) */
		if (!strcmp(vols[i].dev, a->dev) && can_ntfs_opt(&vols[i])) {
			const char *mode = a->what == OP_NTFS_MFT ? "mft" : a->what == OP_NTFS_FULL ? "full"
			                   : a->what == OP_NTFS_QUICK ? "quick" : "defrag";
			start(a->what, i, helper_argv2("ntfs", a->dev, mode),
			      a->what == OP_NTFS_MFT ? _("Optimizing MFT...") : a->what == OP_DEFRAG ? _("Defragmenting...") : _("Optimizing..."));
			break;
		}
	free(a);
}

/* every NTFS job moves files about on a volume that's usually Windows' own: asked about first */
static void ntfs_ask(int vol, int what)
{
	const Vol *v = &vols[vol];
	NtfsAsk *a = ntfs_ready() ? calloc(1, sizeof *a) : NULL;
	if (!a)
		return;
	a->what = what;
	snprintf(a->dev, sizeof a->dev, "%s", v->dev);
	char t[1200];
	int spins = v->rotational;
	snprintf(t, sizeof t, "%s%s%s\n\n%s",
	         _("This moves the files on the volume. Back up what you can't lose first, and don't turn the computer off or take the "
	           "drive out before it's done."),
	         spins ? "" : "\n\n", spins ? "" : _("This is a solid state drive: it won't be faster for it, and it wears a little."),
	         _("Do you want to go on?"));
	ui_confirm(_("Disk Defragmenter"), t, "dialog-warning", _("Yes"), _("No"), ntfs_go, a);
}

static void optimize(int vol, int what)
{
	Vol *v = &vols[vol];
	if (job)
		return;
	if (what == OP_NTFS_QUICK || what == OP_NTFS_FULL || what == OP_NTFS_MFT) {
		if (!can_ntfs_opt(v)) {
			ui_message(_("Disk Defragmenter"),
			           !strcmp(v->fs, "ntfs") ? _("An NTFS volume is optimized while it isn't mounted. Unmount it first.")
			                                  : _("This option is only available for unmounted NTFS volumes."));
			return;
		}
		ntfs_ask(vol, what);
		return;
	}
	if (what == OP_NONE)   /* what suits it: TRIM for what doesn't spin, defragmenting for what does */
		what = !v->rotational && can_trim(v) ? OP_TRIM : can_defrag(v) ? OP_DEFRAG : can_trim(v) ? OP_TRIM : OP_NONE;
	if (what == OP_NONE || (what == OP_TRIM && !can_trim(v)) || (what == OP_DEFRAG && !can_defrag(v))) {
		char t[400];
		if (!strcmp(v->fs, "ntfs") && *v->mount)
			snprintf(t, sizeof t, "%s", _("An NTFS volume is defragmented while it isn't mounted. Unmount it first."));
		else if (!v->rotational)
			snprintf(t, sizeof t, "%s", _("This solid state drive doesn't take TRIM, and defragmenting would only wear it."));
		else
			snprintf(t, sizeof t, _("%s volumes have no defragmenter on Linux."), fs_name(v->fs));
		ui_message(_("Disk Defragmenter"), t);
		return;
	}
	if (what == OP_TRIM)
		start(OP_TRIM, vol, helper_argv("trim", v->mount), _("Trimming..."));
	else if (*v->mount)
		start(OP_DEFRAG, vol, helper_argv("defrag", v->mount), _("Defragmenting..."));
	else
		ntfs_ask(vol, OP_DEFRAG);
}

/* ----- the report ----- */

static UiWindow *rw;

static void rw_gone(UiWindow *uw)
{
	(void)uw;
	rw = NULL;
}

static void report(void)
{
	const Vol *v = cur();
	if (!v || !v->analyzed)
		return;
	if (rw)
		ui_close(rw);
	int w = 560, h = 400;
	rw = ui_window(_("Analysis Report"), w, h, 1);
	if (!rw)
		return;
	rw->on_destroy = rw_gone;
	char t[900], used[32], frag[32];
	size_text(v->bytes, used, sizeof used);
	size_text(v->fragbytes, frag, sizeof frag);
	snprintf(t, sizeof t, _("Volume: %.300s\nFiles analyzed: %llu (%s)\nFragmented files: %llu (%s)\nFragmentation: %d%%"),
	         *v->mount ? v->mount : v->dev, v->files, used, v->fragmented, frag, v->pct);
	ui_add(rw, UI_LABEL, 12, 12, w - 24, 64, t);
	ui_add(rw, UI_LABEL, 12, 84, w - 24, 16, _("Most fragmented files:"));
	Widget *l = ui_add(rw, UI_LIST, 12, 104, w - 24, h - 104 - 46, "");
	l->view = UI_VIEW_DETAILS;
	l->full_row = 1;
	const char *const cols[] = {_("Fragments"), _("File Size"), _("File Name")};
	const int widths[] = {84, 90, 600}, right[] = {1, 1, 0};
	ui_list_columns(l, cols, widths, right, 3);
	char *items[MAX_TOP] = {0};
	for (int i = 0; i < v->ntop; i++) {
		char sz[32];
		size_text(v->top[i].size, sz, sizeof sz);
		if (asprintf(&items[i], "%llu\t%s\t%s", v->top[i].pieces, sz, v->top[i].path) < 0)
			items[i] = NULL;
	}
	ui_set_items(l, (const char *const *)items, v->ntop);
	for (int i = 0; i < v->ntop; i++)
		free(items[i]);
	l->value = -1;
	Widget *c = ui_add(rw, UI_BUTTON, w - 12 - 75, h - 35, 75, 23, _("Close"));
	c->on_change = ui_close_clicked, c->is_default = c->is_cancel = 1;
	XSetTransientForHint(ui_display(), rw->xwin, win->xwin);
	ui_show(rw);
}

/* ----- the weekly TRIM: systemd's fstrim.timer ----- */

static void timer_checked(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	timer_job = NULL;
	timer_known = strstr(out, "abled") != NULL || strstr(out, "static") != NULL;   /* (enabled, disabled...) */
	timer_on = !strncmp(out, "enabled", 7);
	refresh();
}

static void timer_check(void)
{
	if (!timer_job)
		timer_job = job_run(argv_of(3, "systemctl", "is-enabled", "fstrim.timer"), NULL, NULL, 1, NULL, timer_checked, NULL);
}

static void timer_set(int ok, const char *out, void *arg)
{
	(void)out, (void)arg;
	timer_job = NULL;
	if (!ok)
		ui_message(_("Disk Defragmenter"), _("The schedule couldn't be changed."));
	timer_check();
}

static void sched_toggled(Widget *w)
{
	if (timer_job) {
		w->value = timer_on;
		return;
	}
	timer_job = job_run(helper_argv("timer", w->value ? "on" : "off"), NULL, NULL, 0, NULL, timer_set, NULL);
	if (!timer_job)
		w->value = timer_on;
}

/* ---------- the window ---------- */

static void refresh(void)
{
	if (!job && old_list) {
		old_list = 0;
		ui_timer(1, reload_soon, NULL);
	}
	fill_list();
	const Vol *v = cur();
	int busy = job != NULL;
	btn[0]->disabled = busy || !v || !*v->mount;
	btn[1]->disabled = busy || !v;
	btn[2]->disabled = !busy;
	btn[3]->disabled = !v || !v->analyzed;
	sched->disabled = !timer_known;
	sched->value = timer_on;
	ui_redraw(win);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	int i = list->value;
	switch (id) {
	case M_ANALYZE: if (i >= 0) analyze(i, 0); break;
	case M_OPTIMIZE: if (i >= 0) optimize(i, OP_NONE); break;
	case M_DEFRAG: if (i >= 0) optimize(i, OP_DEFRAG); break;
	case M_TRIM: if (i >= 0) optimize(i, OP_TRIM); break;
	case M_NTFS_QUICK: if (i >= 0) optimize(i, OP_NTFS_QUICK); break;
	case M_NTFS_FULL: if (i >= 0) optimize(i, OP_NTFS_FULL); break;
	case M_NTFS_MFT: if (i >= 0) optimize(i, OP_NTFS_MFT); break;
	case M_STOP:
		if (job) {
			job_cancel(job);
			set_status("%s", _("Stopping..."));   /* (an NTFS volume's stops when the file it's moving is whole) */
		}
		break;
	case M_REPORT: report(); break;
	case M_REFRESH:
		if (!job)
			reload();
		break;
	case M_EXIT: ui_quit(); break;
	case M_ABOUT: {
		char t[700];
		snprintf(t, sizeof t, _("Disk Defragmenter\nDeskpad %s\n\nAnalyzes volumes, defragments hard disks and trims solid "
		                        "state drives."), DESKPAD_VERSION);
		size_t n = strlen(t);
		snprintf(t + n, sizeof t - n, "\n\n%s", _("NTFS: UltraDefrag, by Dmitri Arkhangelski, Stefan Pendl, Justin Dearing and "
		                                         "Jean-Pierre André."));
		ui_message(_("About Disk Defragmenter"), t);
		break;
	}
	}
}

static int build_action_menu(UiMenuItem *m, int with_exit)
{
	const Vol *v = cur();
	int busy = job != NULL, ntfs_ok = !busy && v && can_ntfs_opt(v);
	static UiMenuItem ntfs_sub[3];
	ntfs_sub[0] = (UiMenuItem){.label = _("Quick Optimize"), .id = M_NTFS_QUICK, .disabled = !ntfs_ok};
	ntfs_sub[1] = (UiMenuItem){.label = _("Full Optimize"), .id = M_NTFS_FULL, .disabled = !ntfs_ok};
	ntfs_sub[2] = (UiMenuItem){.label = _("Optimize MFT"), .id = M_NTFS_MFT, .disabled = !ntfs_ok};
	int k = 0;
	m[k++] = (UiMenuItem){.label = _("Analyze"), .id = M_ANALYZE, .disabled = busy || !v || !*v->mount};
	m[k++] = (UiMenuItem){.label = _("Optimize"), .id = M_OPTIMIZE, .disabled = busy || !v};
	m[k++] = (UiMenuItem){.label = _("Defragment"), .id = M_DEFRAG, .disabled = busy || !v || !can_defrag(v)};
	m[k++] = (UiMenuItem){.label = _("Trim"), .id = M_TRIM, .disabled = busy || !v || !can_trim(v)};
	m[k++] = (UiMenuItem){.label = _("NTFS Options"), .sub = ntfs_sub, .nsub = 3, .disabled = !ntfs_ok};
	m[k++] = (UiMenuItem){.label = _("Stop"), .id = M_STOP, .disabled = !busy};
	m[k++] = (UiMenuItem){.separator = 1};
	m[k++] = (UiMenuItem){.label = _("View Report..."), .id = M_REPORT, .disabled = !v || !v->analyzed};
	m[k++] = (UiMenuItem){.label = _("Refresh\tF5"), .id = M_REFRESH, .disabled = busy};
	if (with_exit) {
		m[k++] = (UiMenuItem){.separator = 1};
		m[k++] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
	}
	return k;
}

static void list_context(Widget *wd, int item, int x_root, int y_root)
{
	if (item < 0)
		return;
	UiMenuItem m[12];
	int n = build_action_menu(m, 0);
	ui_menu(wd->win, m, n, x_root, y_root, menu_chosen);
}

static void menubar_clicked(Widget *w)
{
	if (w->value == 0) {
		UiMenuItem m[12];
		int n = build_action_menu(m, 1);
		ui_menubar_open(w, m, n, menu_chosen);
	} else {
		UiMenuItem m[] = {{.label = _("About Disk Defragmenter"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
}

static void btn_clicked(Widget *w)
{
	static const int ids[4] = {M_ANALYZE, M_OPTIMIZE, M_STOP, M_REPORT};
	for (int i = 0; i < 4; i++)
		if (w == btn[i])
			menu_chosen(win, ids[i]);
}

static void list_changed(Widget *w)
{
	(void)w;
	const Vol *v = cur();
	btn[0]->disabled = job || !v || !*v->mount;
	btn[1]->disabled = job || !v;
	btn[3]->disabled = !v || !v->analyzed;
	ui_redraw(win);
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym == XK_Escape)
		return 1;
	if (sym == XK_F5) {
		menu_chosen(win, M_REFRESH);
		return 1;
	}
	return 0;
}

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h, bottom = 16 + 44 + 8 + 16 + 44 + 10 + 23 + 10 + 20 + 6 + STATUS_H;
	ui_place(menubar, 0, 0, W, MENU_H);
	ui_place(list, 8, MENU_H + 6, W - 16, H - MENU_H - 12 - bottom);
	int y = list->y + list->h + 6;
	for (int i = 0; i < 2; i++) {
		ui_place(map_label[i], 8, y, W - 16, 16);
		ui_place(maps[i], 8, y + 16, W - 16, 44);
		y += 16 + 44 + 8;
	}
	for (int i = 0, x = 8; i < 4; i++) {   /* (each as wide as its words, no narrower than 100) */
		int w = ui_fit_w(btn[i]->text, 16, 100);
		ui_place(btn[i], x, y + 2, w, 23);
		x += w + 6;
	}
	y += 23 + 10;
	ui_place(sched, 8, y, W - 16, 20);
	ui_place(status, 0, H - STATUS_H, W, STATUS_H);
}

static void closed(UiWindow *uw)
{
	(void)uw;
	if (job)
		job_cancel(job);
	ui_quit();
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-defrag");
	if (ui_init()) {
		fprintf(stderr, "deskpad-defrag: can't open the display\n");
		return 1;
	}
	win = ui_window(_("Disk Defragmenter"), 800, 500, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-defrag");
	win->on_resize = layout;
	win->on_close = closed;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("Action"), _("Help")};
	ui_set_items(menubar, menus, 2);
	menubar->on_change = menubar_clicked;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	const char *const cols[] = {C_("disk", "Volume"), _("Media Type"), _("File System"), _("Capacity"), _("Free Space"), _("Last Run"),
	                            _("Current Status")};
	const int widths[] = {160, 110, 84, 76, 84, 104, 250}, right[] = {0, 0, 0, 1, 1, 0, 0};
	ui_list_columns(list, cols, widths, right, 7);
	list->on_change = list_changed;
	list->on_context = list_context;
	map_label[0] = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Estimated disk usage before optimization:"));
	map_label[1] = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Estimated disk usage after optimization:"));
	for (int i = 0; i < 2; i++) {
		maps[i] = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
		maps[i]->draw = draw_map;
	}
	const char *const names[4] = {_("Analyze"), _("Optimize"), _("Stop"), _("View Report")};
	for (int i = 0; i < 4; i++) {
		btn[i] = ui_add(win, UI_BUTTON, 0, 0, 10, 10, names[i]);
		btn[i]->on_change = btn_clicked;
	}
	sched = ui_add(win, UI_CHECK, 0, 0, 10, 10, _("Trim solid state drives every week (scheduled optimization)"));
	sched->on_change = sched_toggled;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	ui_show(win);
	watch_changes();
	vols_load();
	list->value = nvols ? 0 : -1;
	for (int i = 0; argc > 1 && i < nvols; i++)   /* (a volume asked for: Explorer's drive Properties > Optimize) */
		if (!strcmp(vols[i].mount, argv[1]) || !strcmp(vols[i].dev, argv[1]))
			list->value = i;
	refresh();
	timer_check();
	ui_run();
	return 0;
}
