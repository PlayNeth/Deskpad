/* The file dialog: a folder read into the list, My Computer's disks (mounted when opened), the names offered
 * while typing (the ones they match tinted in the list), searching, and moving from folder to folder. */
#define _GNU_SOURCE
#include "browse_internal.h"
#include "i18n.h"
#include "sys.h"

#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define AC_ROW_H 32   /* (a suggestion: its name, then where it is, when, how big) */

/* ---------- directory listing & Computer drives ---------- */

static int push_entry(BrowseEntry **arr, int *n, int *cap, const BrowseEntry *e)
{
	if (*n == *cap) {
		int nc = *cap ? *cap * 2 : 64;
		BrowseEntry *na = realloc(*arr, sizeof **arr * (size_t)nc);
		if (!na)
			return 0;
		*arr = na, *cap = nc;
	}
	(*arr)[(*n)++] = *e;
	return 1;
}

int b_is_real_fs(const char *fstype, const char *mnt)
{
	static const char *const skip_fs[] = {
	    "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2", "pstore", "bpf",
	    "tracefs", "debugfs", "securityfs", "configfs", "fusectl", "hugetlbfs", "mqueue",
	    "autofs", "efivarfs", "ramfs", "squashfs", "overlay", "nsfs", "fuse.portal",
	    "fuse.gvfsd-fuse", "rpc_pipefs", NULL,
	};
	for (int i = 0; skip_fs[i]; i++)
		if (!strcmp(fstype, skip_fs[i]))
			return 0;
	if (!strcmp(mnt, "/"))
		return 1;
	if (!strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7) || !strncmp(mnt, "/mnt/", 5))
		return 1;
	if (!strcmp(mnt, "/home"))
		return 1;
	return 0;
}

/* ---------- My Computer's disks that aren't mounted: listed too, and mounted when opened ---------- */

/* one of udev's properties for a block device ("E:ID_FS_TYPE=ntfs" in /run/udev/data/b8:17) */
static int udev_prop(const char *text, const char *key, char *out, size_t n)
{
	size_t kl = strlen(key);
	*out = 0;
	for (const char *p = text; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL)
		if (!strncmp(p, "E:", 2) && !strncmp(p + 2, key, kl) && p[2 + kl] == '=') {
			snprintf(out, n, "%.*s", (int)strcspn(p + 3 + kl, "\n"), p + 3 + kl);
			return 1;
		}
	return 0;
}

static int read_small(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "r");
	size_t got = f ? fread(out, 1, n - 1, f) : 0;
	if (f)
		fclose(f);
	out[got] = 0;
	out[strcspn(out, "\n")] = 0;
	return f != NULL;
}

/* the file systems udev knows of that aren't mounted (nor hidden, nor part of something else: an encrypted
   disk's inside, a RAID's member), as "Games (sdb1)": what Explorer's My Computer calls them */
static void fill_unmounted(int *cap)
{
	const char *root = getenv("DESKPAD_SYSFS"), *udev = getenv("DESKPAD_UDEV_DATA");
	root = root ? root : "";
	udev = udev && *udev ? udev : "/run/udev/data";
	/* what's mounted: by device number, and by name (Btrfs mounts show a number of their own) */
	char mounted[8192] = " ", line[2048], p[PATH_MAX];
	FILE *f = fopen("/proc/self/mountinfo", "r");
	while (f && fgets(line, sizeof line, f)) {
		char num[32], src[256] = "";
		const char *dash = strstr(line, " - ");
		if (sscanf(line, "%*d %*d %31s", num) != 1)
			continue;
		if (dash)
			sscanf(dash + 3, "%*s %255s", src);
		size_t l = strlen(mounted);
		snprintf(mounted + l, sizeof mounted - l, "%s %s ", num, src);
	}
	if (f)
		fclose(f);
	snprintf(p, sizeof p, "%s/sys/class/block", root);
	DIR *d = opendir(p);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		const char *nm = de->d_name;
		if (nm[0] == '.' || !strncmp(nm, "loop", 4) || !strncmp(nm, "ram", 3) || !strncmp(nm, "zram", 4))
			continue;
		char num[32], text[16384], v[256], label[128], key[300];   /* (udev lists the device's links first: long) */
		snprintf(p, sizeof p, "%s/sys/class/block/%s/dev", root, nm);
		if (!read_small(p, num, sizeof num) || !*num)
			continue;
		snprintf(key, sizeof key, " %s ", num);
		if (strstr(mounted, key))
			continue;
		snprintf(key, sizeof key, " /dev/%.255s ", nm);
		if (strstr(mounted, key))
			continue;
		snprintf(p, sizeof p, "%s/b%s", udev, num);
		FILE *u = fopen(p, "r");
		if (!u)
			continue;
		size_t got = fread(text, 1, sizeof text - 1, u);
		fclose(u);
		text[got] = 0;
		if (!udev_prop(text, "ID_FS_USAGE", v, sizeof v) || strcmp(v, "filesystem"))
			continue;
		if (udev_prop(text, "UDISKS_IGNORE", v, sizeof v) && !strcmp(v, "1"))
			continue;
		if (udev_prop(text, "ID_PART_ENTRY_TYPE", v, sizeof v) && !strcasecmp(v, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"))
			continue;   /* (the EFI system partition) */
		snprintf(p, sizeof p, "%s/sys/class/block/%s/holders", root, nm);
		DIR *h = opendir(p);
		int held = 0;
		for (struct dirent *he; h && (he = readdir(h));)
			held |= he->d_name[0] != '.';
		if (h)
			closedir(h);
		if (held)
			continue;
		int removable = udev_prop(text, "ID_BUS", v, sizeof v) && !strcmp(v, "usb");
		snprintf(p, sizeof p, "%s/sys/class/block/%s/removable", root, nm);
		removable |= read_small(p, v, sizeof v) && !strcmp(v, "1");
		snprintf(p, sizeof p, "%s/sys/class/block/%s/../removable", root, nm);   /* (a partition: its disk's) */
		removable |= read_small(p, v, sizeof v) && !strcmp(v, "1");
		udev_prop(text, "ID_FS_LABEL", label, sizeof label);
		const char *kind = removable ? _("Removable Disk") : _("Local Disk");
		char name[512], devp[300];
		snprintf(name, sizeof name, "%s (%.255s)", *label ? label : kind, nm);
		snprintf(devp, sizeof devp, "/dev/%.255s", nm);
		BrowseEntry e = {.name = strdup(name), .dev = strdup(devp), .dir = 1, .size = -1,
		                 .icon = removable ? "drive-removable-media" : "drive-harddisk"};
		snprintf(e.type_desc, sizeof e.type_desc, "%s", kind);
		if (!e.name || !e.dev || !push_entry(&b_ents, &b_n, cap, &e)) {
			free(e.name);
			free(e.dev);
		}
	}
	if (d)
		closedir(d);
}

/* mounting one: udisksctl does it (as the user, asking for a password where the system wants one), away from
   this program (not its child: nothing to wait for), what it says read here: "Mounted /dev/sdb1 at /run/..." */
static struct {
	int fd;              /* (-1: none being mounted) */
	char out[1024];
	size_t n;
} b_mnt = {.fd = -1};

void b_mount_stop(void)
{
	if (b_mnt.fd < 0)
		return;
	ui_unwatch(b_mnt.fd);
	close(b_mnt.fd);
	b_mnt.fd = -1;
}

static void mount_readable(void *arg)
{
	(void)arg;
	size_t room = b_mnt.n < sizeof b_mnt.out - 1 ? sizeof b_mnt.out - 1 - b_mnt.n : 0;
	char more[256];
	ssize_t got = read(b_mnt.fd, more, sizeof more);
	if (got < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (got > 0) {   /* (what doesn't fit is read and dropped: it's waited for to the end) */
		size_t take = (size_t)got < room ? (size_t)got : room;
		memcpy(b_mnt.out + b_mnt.n, more, take);
		b_mnt.n += take;
		return;
	}
	b_mnt.out[b_mnt.n] = 0;
	b_mount_stop();
	if (!b_win)
		return;
	char *at = !strncmp(b_mnt.out, "Mounted ", 8) ? strstr(b_mnt.out, " at ") : NULL;
	if (at) {
		char *path = at + 4;
		struct stat st;
		path[strcspn(path, "\n")] = 0;
		size_t l = strlen(path);
		if (l > 1 && path[l - 1] == '.' && stat(path, &st) != 0)   /* (older ones end the sentence) */
			path[l - 1] = 0;
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			b_navigate_to(path, 1);
			return;
		}
	}
	char msg[1200];
	while (b_mnt.n && (b_mnt.out[b_mnt.n - 1] == '\n' || b_mnt.out[b_mnt.n - 1] == ' '))
		b_mnt.out[--b_mnt.n] = 0;
	snprintf(msg, sizeof msg, "%s%s%s", _("The disk couldn't be mounted."), b_mnt.n ? "\n\n" : "", b_mnt.out);
	ui_message(_("My Computer"), msg);
	if (b_win && !strcmp(b_dir, COMPUTER_DIR))   /* (mounted by something else meanwhile, say) */
		b_navigate_to(COMPUTER_DIR, 0);
}

void b_mount_start(const char *dev)
{
	int fds[2];
	if (b_mnt.fd >= 0 || pipe(fds) != 0)
		return;   /* (one at a time) */
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			dup2(fds[1], 1);
			dup2(fds[1], 2);
			close(fds[0]);
			close(fds[1]);
			setenv("LC_ALL", "C", 1);
			execlp("udisksctl", "udisksctl", "mount", "-b", dev, (char *)NULL);
			printf("udisksctl: %s\n", strerror(errno));
			fflush(stdout);
		}
		_exit(0);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return;
	}
	waitpid(pid, NULL, 0);
	b_mnt.fd = fds[0];
	b_mnt.n = 0;
	ui_watch(b_mnt.fd, mount_readable, NULL);
}

static void fill_computer(void)
{
	int cap = 0;
	BrowseEntry root_e = {
	    .name = strdup(_("File System (/)")),
	    .path = strdup("/"),
	    .dir = 1,
	    .size = -1,
	    .icon = "drive-harddisk",
	};
	snprintf(root_e.type_desc, sizeof root_e.type_desc, "%s", _("Local Disk"));
	if (root_e.name && root_e.path)
		push_entry(&b_ents, &b_n, &cap, &root_e);
	else {
		free(root_e.name);
		free(root_e.path);
	}

	FILE *fp = fopen("/proc/mounts", "r");
	if (fp) {
		char line[2048];
		while (fgets(line, sizeof line, fp)) {
			char dev[256], mnt_raw[1024], fs[128];
			if (sscanf(line, "%255s %1023s %127s", dev, mnt_raw, fs) != 3)
				continue;
			char mnt[1024];
			mount_unescape(mnt_raw, mnt, sizeof mnt);
			if (!strcmp(mnt, "/") || !b_is_real_fs(fs, mnt))
				continue;
			int dup = 0;
			for (int i = 0; i < b_n; i++)
				if (b_ents[i].path && !strcmp(b_ents[i].path, mnt))
					dup = 1;
			if (dup)
				continue;
			const char *sl = strrchr(mnt, '/');
			const char *base = (sl && sl[1]) ? sl + 1 : mnt;
			char label[512];
			snprintf(label, sizeof label, "%.180s (%.300s)", base, mnt);
			BrowseEntry e = {
			    .name = strdup(label),
			    .path = strdup(mnt),
			    .dir = 1,
			    .size = -1,
			    .icon = (!strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7))
			                ? "drive-removable-media"
			                : "drive-harddisk",
			};
			snprintf(e.type_desc, sizeof e.type_desc, "%s",
			         (!strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7))
			             ? _("Removable Disk")
			             : _("Local Disk"));
			if (e.name && e.path) {
				if (!push_entry(&b_ents, &b_n, &cap, &e)) {
					free(e.name);
					free(e.path);
				}
			} else {
				free(e.name);
				free(e.path);
			}
		}
		fclose(fp);
	}
	fill_unmounted(&cap);
}

void b_entry_full_path(int i, char *out, size_t n)
{
	if (i < 0 || i >= b_n || b_ents[i].dev) {
		out[0] = 0;
		return;
	}
	if (b_ents[i].path)
		snprintf(out, n, "%s", b_ents[i].path);
	else
		snprintf(out, n, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", b_ents[i].name);
}

void b_ac_hide(void)
{
	if (!b_ac)
		return;
	int was = !b_ac->hidden;
	b_ac->hidden = 1;
	b_ac_n = 0;
	b_ac_sel = -1;
	if (was && b_win)
		ui_redraw(b_win);
}

void b_ac_set_name(const char *s)
{
	if (!b_name)
		return;
	b_ac_suppress = 1;
	ui_set_text(b_name, s);
	b_name->caret = (int)strlen(b_name->text);
	b_name->sel_on = 0;
	b_name->all_selected = 0;
	b_ac_suppress = 0;
}

/* the rows matching the name typed: tinted (the list's tint, kept here) */
static char *tint;
static int tint_n;

static void tint_clear(void)
{
	if (tint && b_list) {
		memset(tint, 0, (size_t)tint_n);
		ui_damage(b_list);
	}
}

static void tint_alloc(int n)
{
	free(tint);
	tint = calloc((size_t)(n > 0 ? n : 1), 1);
	tint_n = tint ? n : 0;
	if (b_list)
		b_list->tint = tint;
}

static void ac_update(void)
{
	if (!b_ac || !b_name || b_ac_suppress || b_folder || !strcmp(b_dir, COMPUTER_DIR)) {
		b_ac_hide();
		return;
	}
	const char *typed = b_name->text;   /* (what's before the caret: typing over a name, its extension stays after) */
	size_t len = b_name->caret >= 0 && (size_t)b_name->caret < strlen(typed) ? (size_t)b_name->caret : strlen(typed);
	if (len == 0 || strchr(typed, '/') || strchr(typed, '*') || strchr(typed, '?') || b_searching) {
		tint_clear();
		b_ac_hide();
		return;
	}
	b_ac_n = 0;
	for (int i = 0; i < b_n; i++) {
		int hit = b_ents[i].name && strncasecmp(b_ents[i].name, typed, len) == 0;
		if (tint && i < tint_n)
			tint[i] = (char)hit;
		if (hit && b_ac_n < AC_MAX)
			b_ac_idx[b_ac_n++] = i;
	}
	ui_damage(b_list);
	if (b_ac_n == 0 || (b_ac_n == 1 && !strcasecmp(b_ents[b_ac_idx[0]].name, typed))) {
		if (!b_ac_n)
			tint_clear();
		b_ac_hide();
		return;
	}
	int h = b_ac_n * AC_ROW_H + 2;
	int y = b_name->y - h;
	if (y < b_list->y) {
		int avail = b_name->y - b_list->y - 2;
		int fit = avail / AC_ROW_H;
		if (fit <= 0) {
			b_ac_hide();
			return;
		}
		if (fit < b_ac_n)
			b_ac_n = fit;
		h = b_ac_n * AC_ROW_H + 2;
		y = b_name->y - h;
	}
	b_ac->x = b_name->x;
	b_ac->y = y;
	b_ac->w = b_name->w;
	b_ac->h = h;
	b_ac->hidden = 0;
	b_ac_sel = -1;
	ui_redraw(b_win);
}

void b_name_changed(Widget *w)
{
	(void)w;
	if (!b_save) {   /* (a name typed is what's opened, not what was chosen in the list before) */
		ui_list_select_all(b_list, 0);
		b_list->value = -1;
	}
	ac_update();
}

void b_name_blur(Widget *w)
{
	(void)w;
	if (b_win && b_win->focus != b_ac)
		b_ac_hide();
}

void b_draw_ac(Widget *w, Surface *s)
{
	if (w->hidden || b_ac_n <= 0)
		return;
	fill(s->pm, w->x, w->y, w->w, w->h, C_DKSHADOW);
	fill(s->pm, w->x + 1, w->y + 1, w->w - 2, w->h - 2, C_WINDOW);
	BFont *f = ui_font(0), *b = ui_font(1);
	size_t typed = b_name->caret >= 0 && (size_t)b_name->caret < strlen(b_name->text) ? (size_t)b_name->caret : strlen(b_name->text);
	const char *sl = strrchr(b_dir, '/'), *folder = sl && sl[1] ? sl + 1 : b_dir;
	for (int i = 0; i < b_ac_n; i++) {
		int idx = b_ac_idx[i];
		if (idx < 0 || idx >= b_n)
			continue;
		int ry = w->y + 1 + i * AC_ROW_H, sel = i == b_ac_sel;
		RGB fg = sel ? C_SELTEXT : C_TEXT, dim = sel ? C_SELTEXT : (RGB){0x50, 0x50, 0x50};
		if (sel)
			fill(s->pm, w->x + 1, ry, w->w - 2, AC_ROW_H, C_SELECT);
		Picture p = icons_lookup(b_ents[idx].icon, 22);
		if (!p)
			p = icons_lookup(b_ents[idx].icon, 16);
		if (p)
			icons_draw(s, p, w->x + 6, ry + (AC_ROW_H - 22) / 2, 22);
		/* the part typed in bold, then the rest; under it, where it is, when, how big */
		const char *nm = b_ents[idx].name;
		size_t hl = typed < strlen(nm) ? typed : strlen(nm);
		int tx = w->x + 34, room = w->w - 40, base = ry + 3 + font_ascent(f);
		int bw = font_width(b, nm, (int)hl);
		font_draw(b, s, tx, base, fg, nm, (int)hl);
		if (room - bw > 8)
			font_draw_fit(f, s, tx + bw, base, room - bw, fg, nm + hl);
		char info[512], when[64], size[32];
		b_fmt_date(b_ents[idx].mtime, when, sizeof when);
		b_fmt_size(b_ents[idx].size, size, sizeof size);
		snprintf(info, sizeof info, *size ? "%s \u00b7 %s \u00b7 %s" : "%s \u00b7 %s", folder, when, size);
		font_draw_fit(f, s, tx, base + font_height(f) + 1, room, dim, info);
	}
}

int b_ac_event(Widget *w, XEvent *e)
{
	if (w->hidden || b_ac_n <= 0)
		return 0;
	if (e->type == MotionNotify) {
		int row = (e->xmotion.y - w->y - 1) / AC_ROW_H;
		if (row >= 0 && row < b_ac_n && row != b_ac_sel) {
			b_ac_sel = row;
			ui_damage(w);
		}
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int row = (e->xbutton.y - w->y - 1) / AC_ROW_H;
		if (row >= 0 && row < b_ac_n) {
			int idx = b_ac_idx[row];
			if (idx >= 0 && idx < b_n)
				b_ac_set_name(b_ents[idx].name);
		}
		b_ac_hide();
		if (b_win) {
			b_win->focus = b_name;
			ui_redraw(b_win);
		}
		return 1;
	}
	return 0;
}

static void search_run(void);

void b_browse_fill(const char *select_name)
{
	if (b_searching) {   /* (a search's results: looked for again) */
		search_run();
		return;
	}
	b_ac_hide();
	b_end_rename(0);
	b_entries_free();
	int in_comp = !strcmp(b_dir, COMPUTER_DIR);
	if (in_comp) {
		fill_computer();
	} else {
		int cap = 0;
		DIR *d = opendir(b_dir);
		struct dirent *de;
		while (d && (de = readdir(d))) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			int hid = de->d_name[0] == '.';
			if (hid && !b_hidden)
				continue;
			char p[2048];
			struct stat st;
			snprintf(p, sizeof p, "%s/%s", strcmp(b_dir, "/") ? b_dir : "", de->d_name);
			if (stat(p, &st) != 0)
				continue;
			int is_dir = S_ISDIR(st.st_mode);
			if (!is_dir) {
				if (b_folder)
					continue;
				if (*b_glob) {
					if (fnmatch(b_glob, de->d_name, FNM_CASEFOLD) != 0)
						continue;
				} else if (b_save) {
					if (!file_has_ext(de->d_name, b_exts))
						continue;
				} else if (b_has_open_exts && !b_open_all) {
					if (!file_has_ext(de->d_name, b_open_exts))
						continue;
				}
			}
			BrowseEntry e = {0};
			e.name = strdup(de->d_name);
			if (!e.name)
				break;
			e.dir = is_dir;
			e.hidden = hid;
			e.size = is_dir ? -1 : st.st_size;
			e.mtime = st.st_mtime;
			b_describe_file(de->d_name, is_dir, st.st_mode, &e.icon, e.type_desc, sizeof e.type_desc);
			if (!push_entry(&b_ents, &b_n, &cap, &e)) {
				free(e.name);
				break;
			}
		}
		if (d)
			closedir(d);
		if (b_n > 1)
			qsort(b_ents, (size_t)b_n, sizeof *b_ents, b_cmp_entry);
	}

	char **rows = malloc(sizeof *rows * (size_t)(b_n + 1));
	const char **icons = malloc(sizeof *icons * (size_t)(b_n + 1));
	if (rows && icons) {
		for (int i = 0; i < b_n; i++) {
			char ssz[32], sdt[64], row[1024];
			b_fmt_size(b_ents[i].size, ssz, sizeof ssz);
			b_fmt_date(b_ents[i].mtime, sdt, sizeof sdt);
			snprintf(row, sizeof row, "%s\t%s\t%s\t%s", b_ents[i].name, ssz, b_ents[i].type_desc, sdt);
			rows[i] = strdup(row);
			if (!rows[i])
				rows[i] = strdup(b_ents[i].name);
			icons[i] = b_ents[i].icon;
		}
		ui_set_items(b_list, (const char *const *)rows, b_n);
		ui_set_item_icons(b_list, icons, b_n);
		for (int i = 0; i < b_n; i++)
			free(rows[i]);
	}
	free(rows);
	free(icons);

	b_list->view = b_view;
	b_list->sort_col = b_sort_col;
	b_list->sort_desc = b_sort_desc;
	tint_alloc(b_n);

	int sel = -1;
	if (select_name && *select_name) {
		for (int i = 0; i < b_n; i++)
			if (!strcmp(b_ents[i].name, select_name)) {
				sel = i;
				break;
			}
	}
	b_list->value = sel;
	ui_list_select(b_list, sel, 1);
	b_list->scroll = 0;
	b_list->hscroll = 0;
	if (sel >= 0)
		ui_list_show(b_list, sel);

	if (!b_searching) {
		ui_set_text(b_path, in_comp ? _("My Computer") : b_dir);
		snprintf(b_path->icon_name, sizeof b_path->icon_name, "%s", in_comp ? "computer" : "folder");
		static char hint[300];   /* ("Search Documents", greyed in the empty box) */
		const char *sl = strrchr(b_dir, '/');
		snprintf(hint, sizeof hint, _("Search %s"), in_comp ? _("My Computer") : sl && sl[1] ? sl + 1 : b_dir);
		b_search->hint = hint;
		b_search->disabled = in_comp;
	}
	ui_redraw(b_win);
}

void b_navigate_to(const char *dir, int record)
{
	if (!dir || !*dir)
		return;
	char target[1024];
	if (!strcmp(dir, COMPUTER_DIR)) {
		snprintf(target, sizeof target, "%s", COMPUTER_DIR);
	} else {
		b_expand_tilde(dir, target, sizeof target);
		b_norm_path(target);
		struct stat st;
		if (stat(target, &st) != 0 || !S_ISDIR(st.st_mode) || access(target, R_OK) != 0) {
			ui_message(b_save ? _("Save As") : _("Open"),
			           _("The folder couldn't be opened. Check the path and try again."));
			return;
		}
	}
	if (record && (!b_hist_n || strcmp(b_hist[b_hist_pos], target) != 0)) {
		if (b_hist_pos + 1 < MAX_HIST) {
			b_hist_pos = b_hist_n ? b_hist_pos + 1 : 0;
			snprintf(b_hist[b_hist_pos], sizeof b_hist[0], "%s", target);
			b_hist_n = b_hist_pos + 1;
		} else {
			memmove(b_hist[0], b_hist[1], sizeof b_hist[0] * (MAX_HIST - 1));
			b_hist_pos = MAX_HIST - 1;
			b_hist_n = MAX_HIST;
			snprintf(b_hist[b_hist_pos], sizeof b_hist[0], "%s", target);
		}
	}
	snprintf(b_dir, sizeof b_dir, "%s", target);
	b_glob[0] = 0;
	if (b_searching)
		b_search_end();
	b_browse_fill(NULL);
	b_tree_show(b_dir);
}

void b_go_back(void)
{
	if (b_hist_pos <= 0)
		return;
	b_hist_pos--;
	b_navigate_to(b_hist[b_hist_pos], 0);
}

void b_go_forward(void)
{
	if (b_hist_pos + 1 >= b_hist_n)
		return;
	b_hist_pos++;
	b_navigate_to(b_hist[b_hist_pos], 0);
}

void b_go_up(void)
{
	if (!strcmp(b_dir, COMPUTER_DIR) || !strcmp(b_dir, "/"))
		return;
	char parent[1024];
	snprintf(parent, sizeof parent, "%s", b_dir);
	char *s = strrchr(parent, '/');
	if (s && s != parent)
		*s = 0;
	else
		snprintf(parent, sizeof parent, "/");
	b_navigate_to(parent, 1);
}

/* ---------- the columns ---------- */

void b_set_columns(int search)
{
	const char *const cols[] = {_("Name"), _("Size"), _("Type"), _("Date Modified"), _("Folder")};
	const int widths[] = {210, 72, 114, 132}, swidths[] = {170, 70, 100, 110, 110}, right[] = {0, 1, 0, 0, 0};
	ui_list_columns(b_list, cols, search ? swidths : widths, right, search ? 5 : 4);
	if (b_win && b_win->on_resize)
		b_win->on_resize(b_win);
}

/* ---------- searching: names with the words typed, in the folder and its folders (or everywhere) ---------- */

static int wanted(const char *name, int is_dir)   /* (what the folder's list would show) */
{
	if (is_dir)
		return 1;
	if (b_folder)
		return 0;
	if (*b_glob)
		return fnmatch(b_glob, name, FNM_CASEFOLD) == 0;
	if (b_save)
		return file_has_ext(name, b_exts);
	if (b_has_open_exts && !b_open_all)
		return file_has_ext(name, b_open_exts);
	return 1;
}

static void search_gather(void)   /* (into b_ents) */
{
	int cap = 0, dirs = 0;
	char **queue = NULL;
	int qn = 0, qcap = 0, qi = 0;
	const char *home = getenv("HOME");
	/* where to look: the folder; everywhere: home, then the disks mounted */
	const char *starts[34];
	int ns = 0;
	char mounts[32][1024];
	if (b_search_all) {
		starts[ns++] = home && *home ? home : "/";
		FILE *fp = fopen("/proc/mounts", "r");
		char line[2048];
		int nm = 0;
		while (fp && nm < 32 && fgets(line, sizeof line, fp)) {
			char dev[256], raw[1024], fs[128];
			if (sscanf(line, "%255s %1023s %127s", dev, raw, fs) != 3)
				continue;
			mount_unescape(raw, mounts[nm], sizeof mounts[nm]);
			if (strcmp(mounts[nm], "/") && strcmp(mounts[nm], "/home") && b_is_real_fs(fs, mounts[nm]))
				starts[ns++] = mounts[nm++];
		}
		if (fp)
			fclose(fp);
	} else
		starts[ns++] = b_dir;
	for (int k = 0; k < ns; k++) {
		if (qn == qcap) {
			qcap = qcap ? qcap * 2 : 256;
			char **nq = realloc(queue, (size_t)qcap * sizeof *nq);
			if (!nq)
				break;
			queue = nq;
		}
		if ((queue[qn] = strdup(starts[k])))
			qn++;
	}
	while (qi < qn && dirs < 4000 && b_n < MAX_RESULTS) {   /* (folder by folder, nearest first) */
		char *dir = queue[qi++];
		dirs++;
		DIR *d = opendir(dir);
		struct dirent *de;
		while (d && (de = readdir(d)) && b_n < MAX_RESULTS) {
			if (de->d_name[0] == '.' && (!b_hidden || !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")))
				continue;
			char p[2048];
			struct stat st;
			if (snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name) >= (int)sizeof p ||
			    lstat(p, &st) != 0)
				continue;
			int is_dir = S_ISDIR(st.st_mode);
			if (is_dir && qn < 20000) {   /* (its folders looked in after) */
				if (qn == qcap) {
					qcap *= 2;
					char **nq = realloc(queue, (size_t)qcap * sizeof *nq);
					if (nq)
						queue = nq;
				}
				if (qn < qcap && (queue[qn] = strdup(p)))
					qn++;
			}
			if (S_ISLNK(st.st_mode) && stat(p, &st) == 0)
				is_dir = S_ISDIR(st.st_mode);
			if (!strcasestr(de->d_name, b_search_q) || !wanted(de->d_name, is_dir))
				continue;
			BrowseEntry e = {0};
			e.name = strdup(de->d_name);
			e.path = strdup(p);
			if (!e.name || !e.path) {
				free(e.name), free(e.path);
				continue;
			}
			e.dir = is_dir;
			e.hidden = de->d_name[0] == '.';
			e.size = is_dir ? -1 : st.st_size;
			e.mtime = st.st_mtime;
			b_describe_file(de->d_name, is_dir, st.st_mode, &e.icon, e.type_desc, sizeof e.type_desc);
			if (!push_entry(&b_ents, &b_n, &cap, &e)) {
				free(e.name), free(e.path);
				break;
			}
		}
		if (d)
			closedir(d);
	}
	for (int i = 0; i < qn; i++)
		free(queue[i]);
	free(queue);
}

/* the rows: the folder each is in last, as "Documents › Projects" under the folder searched */
static void search_rows(void)
{
	const char *home = getenv("HOME");
	char **rows = malloc(sizeof *rows * (size_t)(b_n + 1));
	const char **icons = malloc(sizeof *icons * (size_t)(b_n + 1));
	size_t bl = strlen(b_dir);
	for (int i = 0; rows && icons && i < b_n; i++) {
		char ssz[32], sdt[64], where[1100], row[2048];
		b_fmt_size(b_ents[i].size, ssz, sizeof ssz);
		b_fmt_date(b_ents[i].mtime, sdt, sizeof sdt);
		char dir[1024];
		snprintf(dir, sizeof dir, "%s", b_ents[i].path);
		char *sl = strrchr(dir, '/');
		if (sl)
			*(sl == dir ? sl + 1 : sl) = 0;
		if (!b_search_all && !strncmp(dir, b_dir, bl) && (dir[bl] == '/' || !dir[bl])) {
			const char *top = strrchr(b_dir, '/');
			size_t o = (size_t)snprintf(where, sizeof where, "%s", top && top[1] ? top + 1 : b_dir);
			for (const char *c = dir + bl; *c && o + 4 < sizeof where; c++)
				if (*c == '/')
					o += (size_t)snprintf(where + o, sizeof where - o, " \u203a ");
				else
					where[o++] = *c, where[o] = 0;
		} else {   /* (everywhere: where it is, the home folder as ~) */
			size_t hl = home ? strlen(home) : 0;
			if (hl > 1 && !strncmp(dir, home, hl) && (dir[hl] == '/' || !dir[hl]))
				snprintf(where, sizeof where, "~%s", dir + hl);
			else
				snprintf(where, sizeof where, "%s", dir);
		}
		snprintf(row, sizeof row, "%s\t%s\t%s\t%s\t%s", b_ents[i].name, ssz, b_ents[i].type_desc, sdt, where);
		rows[i] = strdup(row);
		icons[i] = b_ents[i].icon;
	}
	if (rows && icons) {
		ui_set_items(b_list, (const char *const *)rows, b_n);
		ui_set_item_icons(b_list, icons, b_n);
		for (int i = 0; i < b_n; i++)
			free(rows[i]);
	}
	free(rows);
	free(icons);
	tint_alloc(b_n);
	b_list->value = -1;
	b_list->scroll = b_list->hscroll = 0;
	ui_redraw(b_win);
}

static void search_run(void)
{
	b_ac_hide();
	b_end_rename(0);
	b_entries_free();
	search_gather();
	b_list->sort_col = -1;   /* (as they were found, the nearest first) */
	search_rows();
}

void b_search_sort(void)   /* (what's been found, as b_sort_col and b_sort_desc say) */
{
	b_ac_hide();
	b_end_rename(0);
	if (b_n > 1)
		qsort(b_ents, (size_t)b_n, sizeof *b_ents, b_cmp_entry);
	b_list->sort_col = b_sort_col;
	b_list->sort_desc = b_sort_desc;
	search_rows();
}

static void search_now(void *arg)
{
	(void)arg;
	if (!b_win || !b_search)
		return;
	snprintf(b_search_q, sizeof b_search_q, "%.255s", b_search->text);
	if (!*b_search_q) {
		b_search_end();
		b_browse_fill(NULL);
		return;
	}
	if (!b_searching) {
		b_searching = 1;
		b_set_columns(1);
	}
	b_ac_hide();
	search_run();
}

void b_search_typed(Widget *w)
{
	(void)w;
	ui_timer_cancel(search_now, NULL);
	ui_timer(350, search_now, NULL);   /* (once the typing stops a moment) */
}

void b_search_enter(Widget *w)
{
	(void)w;
	ui_timer_cancel(search_now, NULL);
	search_now(NULL);
}

void b_search_escape(Widget *w)
{
	(void)w;
	ui_timer_cancel(search_now, NULL);
	if (!b_searching && !*b_search->text)
		return;
	ui_set_text(b_search, "");
	b_search_end();
	b_browse_fill(NULL);
	b_win->focus = b_list;
}

/* back to the folder (its list read again by the caller) */
void b_search_end(void)
{
	ui_timer_cancel(search_now, NULL);
	if (!b_searching)
		return;
	b_searching = b_search_all = 0;
	b_search_q[0] = 0;
	if (b_sort_col == 4)   /* (by the folder each was in: there's no such column now) */
		b_sort_col = b_sort_desc = 0;
	if (b_search)
		ui_set_text(b_search, "");
	b_set_columns(0);
}

/* the line over the results: how many, for what, where; and Search everywhere */
static int everywhere_x(Widget *w, int *lw)
{
	const char *t = _("Search everywhere");
	*lw = font_width(ui_font(0), t, -1);
	return w->x + w->w - 10 - *lw;
}

void b_draw_sbar(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, (RGB){0xff, 0xf8, 0xdc});
	line(s->pm, w->x, w->y + w->h - 1, w->x + w->w - 1, w->y + w->h - 1, (RGB){0xe0, 0xd6, 0xa8});
	BFont *f = ui_font(0), *b = ui_font(1);
	Picture p = icons_lookup("system-search", 16);
	if (p)
		icons_draw(s, p, w->x + 6, w->y + (w->h - 16) / 2, 16);
	int base = w->y + (w->h - font_height(f)) / 2 + font_ascent(f), lw, lx = everywhere_x(w, &lw);
	char head[128], tail[600];
	const char *sl = strrchr(b_dir, '/');
	snprintf(head, sizeof head, P_("%d result for", "%d results for", b_n), b_n);
	if (b_search_all)
		snprintf(tail, sizeof tail, "%s", _("everywhere"));
	else
		snprintf(tail, sizeof tail, _("in %s and its folders"), sl && sl[1] ? sl + 1 : b_dir);
	int x = w->x + 28, room = (b_search_all ? w->x + w->w - 8 : lx - 12);
	font_draw_fit(f, s, x, base, room - x, C_TEXT, head);
	x += font_width(f, head, -1) + 4;
	if (x < room) {
		font_draw_fit(b, s, x, base, room - x, C_TEXT, b_search_q);
		x += font_width(b, b_search_q, -1) + 4;
	}
	if (x < room)
		font_draw_fit(f, s, x, base, room - x, C_TEXT, tail);
	if (!b_search_all) {   /* (a link, as Windows 7's was) */
		font_draw(f, s, lx, base, C_ACTIVE1, _("Search everywhere"), -1);
		fill(s->pm, lx, base + 2, lw, 1, C_ACTIVE1);
	}
}

int b_sbar_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return e->type == ButtonRelease;
	int lw, lx = everywhere_x(w, &lw);
	if (!b_search_all && e->xbutton.x >= lx && e->xbutton.x < lx + lw) {
		b_search_all = 1;
		search_run();
	}
	return 1;
}
