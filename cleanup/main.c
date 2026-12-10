/* deskpad-cleanup: Disk Cleanup, as Windows' is. A disk is chosen (or given: deskpad-cleanup /mnt/games), what can
 * go from it is added up, and what's ticked is deleted together. The user's own (the Trash, thumbnails, old
 * temporary files, programs' caches) are deleted here; the system's (old logs, downloaded packages, crash dumps)
 * through pkexec deskpad-cleanup-helper, which works them out again itself. Only what's on the disk is counted. */
#define _GNU_SOURCE
#include "../common/i18n.h"
#include "../common/job.h"
#include "../common/ui.h"

#include <dirent.h>
#include <ftw.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define OLD (7 * 24 * 3600)   /* (temporary files and logs older than a week) */
#define MAX_PATHS 4096

enum { C_TRASH, C_THUMBS, C_TEMP, C_CACHE, C_LOGS, C_PKGS, C_DUMPS, NCATS };

typedef struct {
	const char *name, *desc, *icon;
	const char *word;    /* the helper's (the system's), else NULL */
	int on;              /* ticked */
	int found;           /* on this disk */
	unsigned long long size;
	char **paths;        /* (the user's: what's deleted, each as a whole) */
	int npaths;
	char view[PATH_MAX]; /* (the folder View Files opens) */
} Cat;

static Cat cats[NCATS] = {
	[C_TRASH] = {N_("Trash"), N_("The Trash holds what's been deleted from Explorer. Until it's emptied, the files can "
	             "be put back, and they still take up space."), "user-trash-full", NULL, .on = 0},
	[C_THUMBS] = {N_("Thumbnails"), N_("The small pictures of pictures and videos that Explorer shows. They're made again "
	              "when they're needed."), "image-x-generic", NULL, .on = 1},
	[C_TEMP] = {N_("Temporary files"), N_("Files programs left in the temporary folders (/tmp and /var/tmp) and haven't "
	            "touched for a week."), "text-x-generic", NULL, .on = 1},
	[C_CACHE] = {N_("Programs' caches"), N_("What programs keep to start or load faster (web pages, fonts, compiled "
	             "code). They make it again, slower the first time. Close them first."), "folder", NULL, .on = 0},
	[C_LOGS] = {N_("Old system logs"), N_("The system's log (journald), from more than a week ago. Event Viewer won't "
	            "show what's deleted."), "text-x-generic", "journal", .on = 0},
	[C_PKGS] = {N_("Downloaded package files"), N_("Packages pacman downloaded for versions that aren't installed any "
	            "more. They're only needed to go back to an older version."), "package-x-generic", "packages", .on = 0},
	[C_DUMPS] = {N_("System error memory dump files"), N_("What crashed programs had in memory (systemd-coredump), "
	             "kept for finding out why."), "dialog-warning", "coredumps", .on = 0},
};

static char vol_dev[256], vol_mount[PATH_MAX], vol_name[300];
static UiWindow *win, *busy;
static Widget *list, *desc_l, *total_l, *view_b, *ok_b, *bar, *busy_cur;
static char checks[NCATS];
static int shown[NCATS], nshown;   /* (the list's rows: the categories found) */
static int scan_step;
static Job *job;
static int failed_root;

/* ---------- the mounts: which disk a path is on ---------- */

typedef struct { char dev[256], dir[PATH_MAX], type[32]; int ro; } Mount;
static Mount *mounts;
static int nmounts;

static void unescape(char *s)   /* (the mount table's \040 for a space) */
{
	char *o = s;
	for (; *s; s++)
		if (s[0] == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] >= '0' && s[2] <= '7' && s[3] >= '0' && s[3] <= '7') {
			*o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0'));
			s += 3;
		} else
			*o++ = *s;
	*o = 0;
}

static void read_mounts(void)
{
	FILE *f = fopen("/proc/self/mounts", "r");
	char line[8192];
	while (f && fgets(line, sizeof line, f)) {
		Mount m = {0};
		char opts[1024];
		if (sscanf(line, "%255s %4095s %31s %1023s", m.dev, m.dir, m.type, opts) != 4)
			continue;
		unescape(m.dev);
		unescape(m.dir);
		m.ro = !strncmp(opts, "ro,", 3) || !strcmp(opts, "ro");
		Mount *nm = realloc(mounts, (size_t)(nmounts + 1) * sizeof *nm);
		if (!nm)
			break;
		mounts = nm;
		mounts[nmounts++] = m;
	}
	if (f)
		fclose(f);
}

/* the device the path is on: the mount whose folder is the longest start of it (the last mounted, of equals) */
static const char *dev_of(const char *path)
{
	char real[PATH_MAX];
	if (!realpath(path, real))
		return "";
	const Mount *best = NULL;
	size_t bl = 0;
	for (int i = 0; i < nmounts; i++) {
		size_t l = strlen(mounts[i].dir);
		if (!strcmp(mounts[i].dir, "/"))
			l = 0;
		if ((l == 0 || (!strncmp(real, mounts[i].dir, l) && (real[l] == '/' || !real[l]))) && (!best || l >= bl))
			best = &mounts[i], bl = l;
	}
	return best ? best->dev : "";
}

static int on_vol(const char *path)
{
	return *vol_dev && !strcmp(dev_of(path), vol_dev);
}

/* a disk's name for show: its label, else its folder's name ("File System" for /) */
static void name_vol(const char *dev, const char *dir, char *out, size_t n)
{
	char label[256] = "", want[PATH_MAX], got[PATH_MAX], p[PATH_MAX];
	DIR *d = realpath(dev, want) ? opendir("/dev/disk/by-label") : NULL;
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.' && snprintf(p, sizeof p, "/dev/disk/by-label/%s", e->d_name) < (int)sizeof p &&
		    realpath(p, got) && !strcmp(got, want)) {
			snprintf(label, sizeof label, "%s", e->d_name);
			char *o = label;   /* (udev's \x20 for a space) */
			for (char *s = label; *s; s++)
				if (s[0] == '\\' && s[1] == 'x' && s[2] && s[3]) {
					char hex[3] = {s[2], s[3], 0};
					*o++ = (char)strtol(hex, NULL, 16);
					s += 3;
				} else
					*o++ = *s;
			*o = 0;
		}
	if (d)
		closedir(d);
	const char *base = strrchr(dir, '/');
	const char *nm = *label ? label : !strcmp(dir, "/") ? _("File System") : base ? base + 1 : dir;
	snprintf(out, n, "%s (%s)", nm, dir);
}

/* ---------- what's found ---------- */

static unsigned long long walk_size;
static time_t walk_newest;
static int walk_socket;

static int walk_cb(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)p, (void)f;
	if (flag == FTW_NS)
		return FTW_CONTINUE;
	walk_size += (unsigned long long)st->st_blocks * 512;   /* (the space it takes, not its length) */
	if (st->st_mtime > walk_newest)
		walk_newest = st->st_mtime;
	if (S_ISSOCK(st->st_mode))
		walk_socket = 1;
	return FTW_CONTINUE;
}

static unsigned long long du(const char *path)
{
	walk_size = 0, walk_newest = 0, walk_socket = 0;
	nftw(path, walk_cb, 16, FTW_PHYS | FTW_MOUNT | FTW_ACTIONRETVAL);
	return walk_size;
}

static void add_path(Cat *c, const char *path)
{
	if (c->npaths >= MAX_PATHS)
		return;
	char **np = realloc(c->paths, (size_t)(c->npaths + 1) * sizeof *np);
	if (!np)
		return;
	c->paths = np;
	if ((c->paths[c->npaths] = strdup(path)))
		c->npaths++;
}

static int join(char *out, size_t n, const char *dir, const char *name)   /* (0: too long) */
{
	size_t a = strlen(dir), b = strlen(name);
	if (a + 1 + b >= n)
		return 0;
	memcpy(out, dir, a);
	out[a] = '/';
	memcpy(out + a + 1, name, b + 1);
	return 1;
}

/* each thing in a folder (but `skip`), whole, when keep() says so (NULL: all) */
static void add_children(Cat *c, const char *dir, const char *skip, int (*keep)(const char *path))
{
	if (!on_vol(dir))
		return;
	DIR *d = opendir(dir);
	struct dirent *e;
	char p[PATH_MAX];
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (skip && !strcmp(e->d_name, skip)))
			continue;
		if (!join(p, sizeof p, dir, e->d_name))
			continue;
		unsigned long long sz = du(p);
		if (keep && !keep(p))
			continue;
		c->size += sz;
		c->found = 1;
		add_path(c, p);
	}
	if (d) {
		closedir(d);
		c->found = 1;
	}
}

static int old_temp(const char *path)   /* (the user's, untouched for a week, no program's socket in it) */
{
	struct stat st;
	return lstat(path, &st) == 0 && st.st_uid == getuid() && !walk_socket && walk_newest < time(NULL) - OLD;
}

static void home_path(char *out, size_t n, const char *env, const char *fallback, const char *rest)
{
	const char *e = getenv(env), *home = getenv("HOME");
	if (e && *e)
		snprintf(out, n, "%s/%s", e, rest);
	else
		snprintf(out, n, "%s/%s/%s", home ? home : "", fallback, rest);
}

static void scan_trash(Cat *c)
{
	char t[PATH_MAX], p[PATH_MAX];
	home_path(t, sizeof t, "XDG_DATA_HOME", ".local/share", "Trash");
	static const char *const sub[] = {"files", "info", "expunged"};
	if (on_vol(t)) {
		join(c->view, sizeof c->view, t, "files");
		for (int i = 0; i < 3; i++)
			if (join(p, sizeof p, t, sub[i]))
				add_children(c, p, NULL, NULL);
	}
	/* (the disk's own, for what was deleted on it: .Trash-<uid>, or .Trash/<uid>) */
	if (strcmp(vol_mount, "/")) {
		char own[PATH_MAX], name[32];
		for (int k = 0; k < 2; k++) {
			snprintf(name, sizeof name, k ? ".Trash/%u" : ".Trash-%u", (unsigned)getuid());
			struct stat st;
			if (!join(own, sizeof own, vol_mount, name) || !join(p, sizeof p, own, "files") || stat(p, &st) != 0)
				continue;
			if (!*c->view)
				snprintf(c->view, sizeof c->view, "%s", p);
			for (int i = 0; i < 2; i++)
				if (join(p, sizeof p, own, sub[i]))
					add_children(c, p, NULL, NULL);
		}
	}
	c->found = 1;   /* (an empty Trash is listed, as Windows lists an empty Recycle Bin) */
}

/* /var/cache/pacman/pkg's files of versions that aren't installed: name-version-release-arch.pkg.tar.* (.sig too),
   installed being /var/lib/pacman/local/name-version-release (the helper works it out the same way) */
static int not_installed(const char *path)
{
	const char *f = strrchr(path, '/') + 1;
	char base[NAME_MAX + 1], p[PATH_MAX];
	snprintf(base, sizeof base, "%s", f);
	char *t = strstr(base, ".pkg.tar.");
	if (!t)
		return 0;
	*t = 0;
	char *arch = strrchr(base, '-');
	if (!arch)
		return 0;
	*arch = 0;
	snprintf(p, sizeof p, "/var/lib/pacman/local/%s", base);
	struct stat st;
	return stat(p, &st) != 0;
}

static int old_journal(const char *path)   /* (a journal file that's been put by, last written over a week ago) */
{
	const char *f = strrchr(path, '/') + 1;
	struct stat st;
	return strchr(f, '@') && strstr(f, ".journal") && stat(path, &st) == 0 && st.st_mtime < time(NULL) - OLD;
}

static void scan_cat(int i)
{
	Cat *c = &cats[i];
	char p[PATH_MAX];
	switch (i) {
	case C_TRASH:
		scan_trash(c);
		break;
	case C_THUMBS:
		home_path(p, sizeof p, "XDG_CACHE_HOME", ".cache", "thumbnails");
		snprintf(c->view, sizeof c->view, "%s", p);
		add_children(c, p, NULL, NULL);
		break;
	case C_TEMP: {
		const char *tmp = getenv("TMPDIR");
		add_children(c, "/tmp", NULL, old_temp);
		add_children(c, "/var/tmp", NULL, old_temp);
		if (tmp && *tmp && strcmp(tmp, "/tmp") && strcmp(tmp, "/var/tmp"))
			add_children(c, tmp, NULL, old_temp);
		snprintf(c->view, sizeof c->view, "/tmp");
		break;
	}
	case C_CACHE:
		home_path(p, sizeof p, "XDG_CACHE_HOME", ".cache", "");
		p[strlen(p) - 1] = 0;
		snprintf(c->view, sizeof c->view, "%s", p);
		add_children(c, p, "thumbnails", NULL);
		break;
	case C_LOGS: {   /* (the system's: added up here, deleted by the helper) */
		DIR *d = on_vol("/var/log/journal") ? opendir("/var/log/journal") : NULL;
		struct dirent *e;
		while (d && (e = readdir(d)))
			if (e->d_name[0] != '.') {
				snprintf(p, sizeof p, "/var/log/journal/%s", e->d_name);
				add_children(c, p, NULL, old_journal);
			}
		if (d)
			closedir(d);
		break;
	}
	case C_PKGS:
		if (access("/var/lib/pacman/local", F_OK) == 0)
			add_children(c, "/var/cache/pacman/pkg", NULL, not_installed);
		break;
	case C_DUMPS:
		add_children(c, "/var/lib/systemd/coredump", NULL, NULL);
		break;
	}
	if (c->word) {   /* (the helper's to find again: nothing kept) */
		for (int k = 0; k < c->npaths; k++)
			free(c->paths[k]);
		c->npaths = 0;
	}
}

/* ---------- the window ---------- */

static unsigned long long total(int ticked)
{
	unsigned long long t = 0;
	for (int i = 0; i < nshown; i++)
		if (!ticked || checks[i])
			t += cats[shown[i]].size;
	return t;
}

static void show_total(void)
{
	char sz[48];
	ui_set_text(total_l, i18n_size(sz, sizeof sz, total(1)));
	ui_damage_rect(win, total_l->x, total_l->y, total_l->w, total_l->h);
	total_l->w = font_width(ui_font(0), sz, -1) + 1;   /* (under the sizes, lined up as they are) */
	total_l->x = list->x + list->w - 10 - total_l->w;
	ui_damage(total_l);
	int any = 0;
	for (int i = 0; i < nshown; i++)
		any |= checks[i];
	ok_b->disabled = !any;
	ui_damage(ok_b);
}

static void row_chosen(Widget *wd)
{
	const Cat *c = wd->value >= 0 && wd->value < nshown ? &cats[shown[wd->value]] : NULL;
	ui_set_text(desc_l, c ? _(c->desc) : "");
	view_b->disabled = !c || c->word || !*c->view;
	ui_damage(desc_l);
	ui_damage(view_b);
}

static void ticked(Widget *wd, int i)
{
	checks[i] = !checks[i];
	ui_damage(wd);
	show_total();
}

static void launch(char *const argv[])
{
	pid_t p = fork();
	if (p == 0) {   /* (a double fork: nothing to wait for) */
		if (fork() == 0) {
			setsid();
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

static void view_clicked(Widget *w)
{
	(void)w;
	if (list->value < 0 || list->value >= nshown)
		return;
	char *argv[] = {"deskpad-explorer", cats[shown[list->value]].view, NULL};
	launch(argv);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	if (job)
		job_cancel(job);   /* (what's been deleted is gone; the rest stays) */
	ui_quit();
}

static void busy_closed(UiWindow *uw)
{
	(void)uw;
	cancel_clicked(NULL);
}

static void gone(UiWindow *uw)
{
	if (uw == busy)
		busy = NULL;
	if (uw == win)
		win = NULL;
}

static void busy_window(const char *title, const char *text)
{
	int W = 360, H = 150;
	busy = ui_window(title, W, H, 1);
	if (!busy)
		return;
	ui_window_icon_named(busy, "deskpad-cleanup");
	busy->on_close = busy_closed;
	busy->on_destroy = gone;
	Widget *ic = ui_add(busy, UI_ICON, 12, 12, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "deskpad-cleanup");
	ic->icon_size = 32;
	ui_add(busy, UI_LABEL, 56, 12, W - 68, 44, text);
	bar = ui_add(busy, UI_PROGRESS, 12, 66, W - 24, 18, "");
	busy_cur = ui_add(busy, UI_LABEL, 12, 92, W - 24, 16, "");
	Widget *c = ui_add(busy, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = cancel_clicked;
	ui_show(busy);
}

static void cleaned(int ok, const char *out, void *arg);

/* the next thing ticked, deleted: the user's one by one, then the system's together (one password) */
static void clean_next(void)
{
	static int at;
	while (at < nshown && (!checks[at] || cats[shown[at]].word || !cats[shown[at]].npaths))
		at++;
	if (at < nshown) {
		Cat *c = &cats[shown[at++]];
		char t[200];
		snprintf(t, sizeof t, _("Cleaning up: %s"), _(c->name));
		ui_set_text(busy_cur, t);
		bar->value++;
		ui_redraw(busy);
		char **argv = calloc((size_t)c->npaths + 5, sizeof *argv);
		int k = 0;
		if (argv) {
			argv[k++] = strdup("rm");
			argv[k++] = strdup("-rf");
			argv[k++] = strdup("--one-file-system");
			argv[k++] = strdup("--");
			for (int i = 0; i < c->npaths; i++)
				argv[k++] = strdup(c->paths[i]);
			for (int i = 0; i < k; i++)
				if (!argv[i]) {
					argv_free(argv);
					argv = NULL;
					break;
				}
		}
		job = job_run(argv, "/", NULL, 0, NULL, cleaned, NULL);
		if (!job)
			clean_next();
		return;
	}
	char **argv = calloc(NCATS + 3, sizeof *argv);
	int k = 0, any = 0;
	if (!argv) {
		ui_quit();
		return;
	}
	if (geteuid() != 0)
		argv[k++] = strdup("pkexec");
	const char *dir = getenv("DESKPAD_HELPER_DIR");
	char h[PATH_MAX];
	snprintf(h, sizeof h, "%s/deskpad-cleanup-helper", dir && *dir ? dir : DESKPAD_LIBDIR);
	argv[k++] = strdup(h);
	for (int i = 0; i < nshown; i++)
		if (checks[i] && cats[shown[i]].word) {
			argv[k++] = strdup(cats[shown[i]].word);
			any = 1;
		}
	for (int i = 0; i < k; i++)
		if (!argv[i])
			any = 0;
	if (!any) {
		argv_free(argv);
		ui_quit();
		return;
	}
	at = nshown + 1;   /* (this was the last) */
	ui_set_text(busy_cur, _("Cleaning up: the system's files"));
	bar->value = bar->max;
	ui_redraw(busy);
	failed_root = 1;
	job = job_run(argv, "/", NULL, 0, NULL, cleaned, NULL);
	if (!job)
		ui_quit();
}

static void cleaned(int ok, const char *out, void *arg)
{
	(void)arg;
	int status = job_status(job), root = failed_root;
	job = NULL;
	if (!root) {
		clean_next();
		return;
	}
	if (ok)
		ui_quit();
	else if (status == 126 || status == 127) {
		ui_message(_("Disk Cleanup"), _("The system's files weren't deleted: that needs an administrator's password."));
		ui_close(busy);
	} else {
		char t[700];
		snprintf(t, sizeof t, "%s\n\n%.400s", _("Some of the system's files couldn't be deleted."), out ? out : "");
		ui_message(_("Disk Cleanup"), t);
		ui_close(busy);
	}
}

static void sure(int yes, void *arg)
{
	(void)arg;
	if (!yes)
		return;
	char t[500];
	snprintf(t, sizeof t, _("Disk Cleanup is cleaning up files on %s."), vol_name);
	ui_close(win);
	busy_window(_("Disk Cleanup"), t);
	if (!busy) {
		ui_quit();
		return;
	}
	bar->max = 0;
	for (int i = 0; i < nshown; i++)
		bar->max += checks[i] && !cats[shown[i]].word;
	bar->max += 1;
	bar->value = 0;
	clean_next();
}

static void ok_clicked(Widget *w)
{
	(void)w;
	ui_confirm(_("Disk Cleanup"), _("Are you sure you want to permanently delete these files?"), "dialog-question",
	           _("Delete Files"), _("Cancel"), sure, NULL);
}

static void main_window(void)
{
	int W = 400, H = 470;
	char title[400];
	snprintf(title, sizeof title, _("Disk Cleanup for %s"), vol_name);
	win = ui_window(title, W, H, 1);
	if (!win)
		return;
	ui_window_icon_named(win, "deskpad-cleanup");
	win->on_destroy = gone;
	Widget *ic = ui_add(win, UI_ICON, 12, 12, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "drive-harddisk");
	ic->icon_size = 32;
	char t[600], sz[48];
	snprintf(t, sizeof t, _("You can use Disk Cleanup to free up to %s of disk space on %s."),
	         i18n_size(sz, sizeof sz, total(0)), vol_name);
	ui_add(win, UI_LABEL, 56, 12, W - 68, 44, t);
	ui_add(win, UI_LABEL, 12, 62, W - 24, 16, _("Files to delete:"));
	list = ui_add(win, UI_LIST, 12, 80, W - 24, 160, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("Name"), _("Size")};
	const int widths[] = {W - 24 - 4 - 100, 96}, right[] = {0, 1};
	ui_list_columns(list, cols, widths, right, 2);
	char *items[NCATS];
	const char *icons[NCATS];
	for (int i = 0; i < nshown; i++) {
		const Cat *c = &cats[shown[i]];
		if (asprintf(&items[i], "%s\t%s", _(c->name), i18n_size(sz, sizeof sz, c->size)) < 0)
			items[i] = NULL;
		icons[i] = c->icon;
		checks[i] = (char)c->on;
	}
	ui_set_items(list, (const char *const *)items, nshown);
	ui_set_item_icons(list, icons, nshown);
	for (int i = 0; i < nshown; i++)
		free(items[i]);
	list->checks = checks;
	list->on_check = ticked;
	list->on_change = row_chosen;
	ui_add(win, UI_LABEL, 12, 252, W - 24 - 110, 16, _("Total amount of disk space you gain:"));
	total_l = ui_add(win, UI_LABEL, W - 12 - 110, 252, 110, 16, "");
	ui_add(win, UI_GROUP, 12, 278, W - 24, 140, _("Description"));
	desc_l = ui_add(win, UI_LABEL, 24, 300, W - 48, 76, "");
	view_b = ui_add(win, UI_BUTTON, W - 24 - 100, 384, 100, 23, _("View Files"));
	view_b->on_change = view_clicked;
	ok_b = ui_add(win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok_b->is_default = 1;
	ok_b->on_change = ok_clicked;
	Widget *c = ui_add(win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = cancel_clicked;
	list->value = nshown ? 0 : -1;
	row_chosen(list);
	show_total();
	win->focus = list;
	ui_show(win);
}

static void scan_tick(void *arg)
{
	(void)arg;
	if (!busy)
		return;
	if (scan_step < NCATS) {
		char t[200];
		snprintf(t, sizeof t, _("Scanning: %s"), _(cats[scan_step].name));
		ui_set_text(busy_cur, t);
		bar->value = scan_step;
		ui_redraw(busy);
		XFlush(ui_display());
		scan_cat(scan_step++);
		ui_timer(1, scan_tick, NULL);
		return;
	}
	for (int i = 0; i < NCATS; i++)
		if (cats[i].found)
			shown[nshown++] = i;
	ui_close(busy);
	main_window();
}

static void start_scan(void)
{
	char t[500];
	snprintf(t, sizeof t, _("Disk Cleanup is calculating how much space you will be able to free on %s. This may take "
	                        "a few minutes."), vol_name);
	busy_window(_("Disk Cleanup"), t);
	if (!busy)
		return;
	bar->max = NCATS;
	ui_timer(50, scan_tick, NULL);
}

/* ---------- choosing the disk ---------- */

static UiWindow *pick;
static Widget *pick_c;
static int pick_n;
static int pick_of[64];

static int pickable(const Mount *m)
{
	static const char *const skip[] = {"squashfs", "iso9660", "udf", "erofs", "overlay"};
	if (strncmp(m->dev, "/dev/", 5) || m->ro)
		return 0;
	for (size_t i = 0; i < sizeof skip / sizeof *skip; i++)
		if (!strcmp(m->type, skip[i]))
			return 0;
	return strncmp(m->dir, "/boot", 5) && strncmp(m->dir, "/efi", 4);
}

static void choose(const Mount *m)
{
	snprintf(vol_dev, sizeof vol_dev, "%s", m->dev);
	snprintf(vol_mount, sizeof vol_mount, "%s", m->dir);
	name_vol(m->dev, m->dir, vol_name, sizeof vol_name);
}

static void pick_ok(Widget *w)
{
	(void)w;
	if (pick_c->value < 0 || pick_c->value >= pick_n)
		return;
	choose(&mounts[pick_of[pick_c->value]]);
	pick->on_destroy = NULL;
	ui_close(pick);
	start_scan();
}

static void pick_gone(UiWindow *uw)
{
	(void)uw;
	if (!busy && !win)
		ui_quit();
}

static void pick_window(void)
{
	int W = 300, H = 150;
	pick = ui_window(_("Disk Cleanup : Drive Selection"), W, H, 1);
	if (!pick)
		return;
	ui_window_icon_named(pick, "deskpad-cleanup");
	pick->on_destroy = pick_gone;
	Widget *ic = ui_add(pick, UI_ICON, 12, 12, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "deskpad-cleanup");
	ic->icon_size = 32;
	ui_add(pick, UI_LABEL, 56, 12, W - 68, 32, _("Select the drive you want to clean up."));
	ui_add(pick, UI_LABEL, 56, 52, W - 68, 16, _("Drives:"));
	pick_c = ui_add(pick, UI_COMBO, 56, 70, W - 68, 21, "");
	const char *items[64];
	char names[64][300];
	pick_n = 0;
	for (int i = 0; i < nmounts && pick_n < 64; i++) {
		if (!pickable(&mounts[i]))
			continue;
		int dup = 0;   /* (a disk once: btrfs's subvolumes are mounted from the same device) */
		for (int k = 0; k < pick_n && !dup; k++)
			dup = !strcmp(mounts[pick_of[k]].dev, mounts[i].dev);
		if (dup)
			continue;
		name_vol(mounts[i].dev, mounts[i].dir, names[pick_n], sizeof names[0]);
		items[pick_n] = names[pick_n];
		pick_of[pick_n++] = i;
	}
	ui_set_items(pick_c, items, pick_n);
	pick_c->value = pick_n ? 0 : -1;
	Widget *ok = ui_add(pick, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->disabled = !pick_n;
	ok->on_change = pick_ok;
	Widget *c = ui_add(pick, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Exit"));
	c->is_cancel = 1;
	c->on_change = cancel_clicked;
	ui_show(pick);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-cleanup");
	if (ui_init()) {
		fprintf(stderr, "deskpad-cleanup: can't open the display\n");
		return 1;
	}
	read_mounts();
	if (argc > 1) {   /* (a disk's folder, or anything on it) */
		const char *dev = dev_of(argv[1]);
		const Mount *m = NULL;
		for (int i = 0; i < nmounts && !m; i++)
			if (!strcmp(mounts[i].dev, dev) && pickable(&mounts[i]))
				m = &mounts[i];
		for (int i = 0; i < nmounts && m && strcmp(m->dir, "/"); i++)   /* (its shortest folder: / over /home) */
			if (!strcmp(mounts[i].dev, dev) && strlen(mounts[i].dir) < strlen(m->dir))
				m = &mounts[i];
		if (!m) {
			fprintf(stderr, "deskpad-cleanup: %s isn't on a disk that can be cleaned up\n", argv[1]);
			return 1;
		}
		choose(m);
		start_scan();
	} else
		pick_window();
	ui_run();
	return 0;
}
