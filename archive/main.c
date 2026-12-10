/* deskpad-archive: the window (an archive's files and folders as a list, as WinRAR and 7-Zip show them), Extract,
 * New Archive, and what Explorer's menu starts without a window: --extract-here, --extract-to, --add. */
#define _GNU_SOURCE
#include "archive.h"
#include "../common/browse.h"
#include "../common/config.h"
#include "../common/i18n.h"
#include "../common/openwith.h"
#include "../common/version.h"
#include "../explorer/explorer.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MENU_H 20
#define TOOL_H 31
#define ADDR_H 25
#define STATUS_H 20

enum { M_NEW = 1, M_OPEN, M_EXIT, M_ADD_FILE, M_ADD_FOLDER, M_EXTRACT, M_TEST, M_VIEW, M_DELETE, M_SELECT_ALL, M_UP,
       M_ABOUT };

typedef struct {
	char *name;
	int dir, enc;
	long long size, packed;
	time_t mtime;
	const char *desc, *icon;
} Row;

static UiWindow *win;
static Widget *menubar, *tool[5], *up_btn, *addr, *list, *status;
static Archive arc;
static int loaded;            /* an archive is open (its listing read) */
static char cur[PATH_MAX];    /* the folder shown, inside the archive ("": its top) */
static Row *rows;
static int nrows, sort_col, sort_desc;
static Job *job;              /* (one thing at a time) */
static char cache[PATH_MAX - 64];  /* this run's own folder: lists of names, files being looked at */
static int serial;
static int batch;             /* started by Explorer's menu: no window, gone when done */

static void reload(void);
static void batch_next(void);

/* ---------- small things ---------- */

static const char *base_of(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

static int mkdirs(const char *path)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			if (mkdir(p, 0777) != 0 && errno != EEXIST)
				return -1;
			*s = '/';
		}
	return mkdir(p, 0777) != 0 && errno != EEXIST ? -1 : 0;
}

static int rm_open(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)st, (void)f;
	if (flag == FTW_D || flag == FTW_DNR)   /* (a folder that came out of an archive read-only) */
		chmod(p, 0700);
	return 0;
}

static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)st, (void)flag, (void)f;
	remove(p);
	return 0;
}

static void rm_rf(const char *path)
{
	if (!*path)
		return;
	nftw(path, rm_open, 32, FTW_PHYS);   /* (first every folder made writable, top down; then emptied, bottom up) */
	nftw(path, rm_one, 32, FTW_DEPTH | FTW_PHYS);
}

static const char *cache_dir(void)
{
	if (!*cache) {
		const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
		char dir[PATH_MAX - 128];
		if (c && *c)
			snprintf(dir, sizeof dir, "%s/deskpad", c);
		else
			snprintf(dir, sizeof dir, "%s/.cache/deskpad", home ? home : "/tmp");
		mkdirs(dir);
		snprintf(cache, sizeof cache, "%s/archive-XXXXXX", dir);
		if (!mkdtemp(cache))
			snprintf(cache, sizeof cache, "/tmp");
	}
	return cache;
}

static void quit(void)
{
	if (job)
		job_cancel(job);
	if (*cache && strcmp(cache, "/tmp"))
		rm_rf(cache);
	ui_quit();
}

static void show_in_explorer(const char *dir)
{
	pid_t p = fork();
	if (p == 0) {   /* (a double fork: nothing left to wait for) */
		if (fork() == 0) {
			setsid();
			execlp("deskpad-explorer", "deskpad-explorer", dir, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

/* what a tool said, the end of it: the reason it failed is there */
static void tool_error(const char *title, const char *what, const char *out)
{
	char tail[400];
	size_t n = strlen(out);
	while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
		n--;
	size_t from = n;
	for (int lines = 0; from > 0 && lines < 4 && n - from < sizeof tail - 1; from--)
		if (out[from - 1] == '\n' && ++lines == 4)
			break;
	if (n - from > sizeof tail - 1)
		from = n - (sizeof tail - 1);
	snprintf(tail, sizeof tail, "%.*s", (int)(n - from), out + from);
	char t[700];
	snprintf(t, sizeof t, "%s%s%s", what, *tail ? "\n\n" : "", tail);
	ui_message(title, t);
}

static void set_title(void)
{
	char t[400];
	if (loaded)
		snprintf(t, sizeof t, "%.255s - %s", base_of(arc.file), _("Archives"));
	else
		snprintf(t, sizeof t, "%s", _("Archives"));
	Display *dpy = ui_display();
	XStoreName(dpy, win->xwin, t);
	XChangeProperty(dpy, win->xwin, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

/* ---------- the folder shown ---------- */

static void rows_free(void)
{
	for (int i = 0; i < nrows; i++)
		free(rows[i].name);
	free(rows);
	rows = NULL, nrows = 0;
}

static int by_name(const void *a, const void *b)
{
	const Row *x = a, *y = b;
	int c = strcmp(x->name, y->name);
	return c ? c : y->dir - x->dir;
}

static int by_col(const void *a, const void *b)
{
	const Row *x = a, *y = b;
	if (x->dir != y->dir)
		return y->dir - x->dir;   /* (folders first, whichever way) */
	long long c = 0;
	switch (sort_col) {
	case 1: c = x->size - y->size; break;
	case 2: c = x->packed - y->packed; break;
	case 3: c = i18n_collate(x->desc, y->desc); break;
	case 4: c = (long long)x->mtime - (long long)y->mtime; break;
	}
	if (!c)
		c = i18n_natural(x->name, y->name);
	return sort_desc ? (c < 0) - (c > 0) : (c > 0) - (c < 0);
}

/* the entries one level under `cur`: the files there, and a folder for each first part of what's deeper (archives
   don't always list their folders) */
static void rows_build(void)
{
	rows_free();
	size_t cl = strlen(cur);
	int cap = 0;
	for (int i = 0; i < arc.n; i++) {
		const AEntry *e = &arc.e[i];
		const char *rest = e->path;
		if (cl) {
			if (strncmp(rest, cur, cl) || rest[cl] != '/')
				continue;
			rest += cl + 1;
		}
		if (!*rest)
			continue;
		const char *slash = strchr(rest, '/');
		if (nrows == cap) {
			int c = cap ? cap * 2 : 128;
			Row *nr = realloc(rows, (size_t)c * sizeof *nr);
			if (!nr)
				break;
			rows = nr, cap = c;
		}
		Row *r = &rows[nrows];
		memset(r, 0, sizeof *r);
		r->name = slash ? strndup(rest, (size_t)(slash - rest)) : strdup(rest);
		if (!r->name)
			break;
		r->dir = slash || e->dir;
		r->size = slash ? -1 : e->size, r->packed = slash ? -1 : e->packed;
		r->mtime = slash ? 0 : e->mtime, r->enc = slash ? 0 : e->enc;
		nrows++;
	}
	if (nrows > 1) {   /* (a folder met many times: once, with its own date when it's listed itself) */
		qsort(rows, (size_t)nrows, sizeof *rows, by_name);
		int k = 0;
		for (int i = 1; i < nrows; i++)
			if (!strcmp(rows[i].name, rows[k].name)) {
				if (rows[i].mtime && !rows[k].mtime)
					rows[k].mtime = rows[i].mtime;
				rows[k].dir |= rows[i].dir;
				free(rows[i].name);
			} else
				rows[++k] = rows[i];
		nrows = k + 1;
	}
	for (int i = 0; i < nrows; i++) {
		Entry d = {0};
		fs_describe(rows[i].name, rows[i].dir, &d);
		rows[i].desc = d.desc, rows[i].icon = d.icon;
		if (rows[i].dir)
			rows[i].size = rows[i].packed = -1;
	}
	if (nrows > 1)
		qsort(rows, (size_t)nrows, sizeof *rows, by_col);
}

static void show_rows(void)
{
	char **items = calloc((size_t)nrows + 1, sizeof *items);
	const char **icons = calloc((size_t)nrows + 1, sizeof *icons);
	for (int i = 0; items && icons && i < nrows; i++) {
		char size[32] = "", packed[32] = "", date[64] = "";
		if (rows[i].size >= 0)
			fs_size_text((off_t)rows[i].size, size, sizeof size);
		if (rows[i].packed >= 0)
			fs_size_text((off_t)rows[i].packed, packed, sizeof packed);
		if (rows[i].mtime)
			fs_date_text(rows[i].mtime, date, sizeof date);
		if (asprintf(&items[i], "%s\t%s\t%s\t%s\t%s", rows[i].name, size, packed, rows[i].desc, date) < 0)
			items[i] = NULL;
		icons[i] = rows[i].icon;
	}
	if (items && icons) {
		ui_set_items(list, (const char *const *)items, nrows);
		ui_set_item_icons(list, icons, nrows);
	}
	for (int i = 0; items && i < nrows; i++)
		free(items[i]);
	free(items);
	free(icons);
	list->value = -1;
	list->scroll = 0;
	list->sort_col = sort_col, list->sort_desc = sort_desc;
}

static void update_ui(void)
{
	int can = loaded && !job, change = can && arc_can_change(&arc);
	tool[0]->disabled = !change;
	tool[1]->disabled = tool[2]->disabled = !can;
	int sel[2], n = loaded ? ui_list_selected(list, sel, 2) : 0;
	tool[3]->disabled = !can || n != 1;
	tool[4]->disabled = !change || !n;
	up_btn->disabled = !loaded || !*cur;
	set_title();
	ui_redraw(win);
}

static void show_folder(const char *path)
{
	snprintf(cur, sizeof cur, "%s", path);
	rows_build();
	show_rows();
	update_ui();
}

static void draw_addr(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	if (!loaded)
		return;
	Picture ic = icons_lookup(*cur ? "folder" : "package-x-generic", 16);
	if (ic)
		icons_draw(s, ic, wd->x + 4, wd->y + (wd->h - 16) / 2, 16);
	char t[PATH_MAX + 300];
	snprintf(t, sizeof t, "%.255s%s%s", base_of(arc.file), *cur ? "/" : "", cur);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x + 24, wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f), wd->w - 30, C_TEXT, t);
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y + 2, wd->w - 2, wd->h - 3, BEVEL_THIN_IN);
	char t[300] = "";
	if (job)
		snprintf(t, sizeof t, "%s", _("Working..."));
	else if (loaded) {
		int *sel = malloc(sizeof *sel * (size_t)(nrows + 1));
		int n = sel ? ui_list_selected(list, sel, nrows) : 0, files = 0, dirs = 0;
		long long bytes = 0;
		for (int i = 0; i < (n ? n : nrows); i++) {
			const Row *r = &rows[n ? sel[i] : i];
			if (r->dir)
				dirs++;
			else
				files++, bytes += r->size > 0 ? r->size : 0;
		}
		free(sel);
		char size[32], a[100], b[100];
		fs_size_text((off_t)bytes, size, sizeof size);
		snprintf(a, sizeof a, P_("%d file", "%d files", files), files);
		snprintf(b, sizeof b, P_("%d folder", "%d folders", dirs), dirs);
		if (n)
			snprintf(t, sizeof t, _("Selected: %s, %s (%s)"), a, b, size);
		else
			snprintf(t, sizeof t, "%s, %s (%s)", a, b, size);
	}
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x + 5, wd->y + 2 + (wd->h - 3 - font_height(f)) / 2 + font_ascent(f), wd->w - 12, C_TEXT, t);
}

/* ---------- the password ---------- */

static UiWindow *pass_win;
static Widget *pass_edit;
static void (*pass_then)(void);
static void (*pass_cancelled)(void);

static void pass_ok(Widget *w)
{
	(void)w;
	void (*then)(void) = pass_then;
	snprintf(arc.password, sizeof arc.password, "%.255s", pass_edit->text);
	pass_then = pass_cancelled = NULL;
	ui_close(pass_win);
	if (then)
		then();
}

static void pass_no(Widget *w)
{
	(void)w;
	ui_close(pass_win);
}

static void pass_gone(UiWindow *uw)
{
	(void)uw;
	void (*c)(void) = pass_cancelled;
	pass_win = NULL;
	pass_then = pass_cancelled = NULL;
	if (c)
		c();
}

/* asks for it; then() once it's given, cancelled() if not */
static void ask_password(int wrong, void (*then)(void), void (*cancelled)(void))
{
	if (pass_win)
		return;
	pass_win = ui_window(_("Enter Password"), 340, 132, 1);
	if (!pass_win)
		return;
	pass_then = then, pass_cancelled = cancelled;
	pass_win->on_destroy = pass_gone;
	Widget *ic = ui_add(pass_win, UI_ICON, 12, 12, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-password");
	char t[400];
	snprintf(t, sizeof t, wrong ? _("That password isn't right. Enter the password for %s:") : _("Enter the password for %s:"),
	         base_of(arc.file));
	ui_add(pass_win, UI_LABEL, 54, 12, 274, 32, t);
	pass_edit = ui_add(pass_win, UI_EDIT, 54, 52, 274, 21, "");
	pass_edit->password = 1;
	pass_edit->on_activate = pass_ok;
	Widget *o = ui_add(pass_win, UI_BUTTON, 340 - 12 - 75 - 6 - 75, 132 - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = pass_ok;
	Widget *c = ui_add(pass_win, UI_BUTTON, 340 - 12 - 75, 132 - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = pass_no;
	pass_win->focus = pass_edit;
	if (win)
		XSetTransientForHint(ui_display(), pass_win->xwin, win->xwin);
	ui_show(pass_win);
}

/* ---------- opening an archive ---------- */

static void (*after_load)(int ok);   /* (the batch's next step) */
static int load_tried;               /* (the tools tried so far, as a set) */
static char reload_to[PATH_MAX];     /* (the folder to show once it's read) */

static void load_end(int ok)
{
	void (*a)(int) = after_load;
	after_load = NULL;
	if (win)
		update_ui();
	if (a)
		a(ok);
}

static void load_start(void);

static void load_no_password(void)
{
	load_end(0);
}

static void listed(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job && job_cancelled(job);
	job = NULL;
	if (cancelled) {
		load_end(0);
		return;
	}
	if (!ok && arc_wants_password(out)) {
		int wrong = *arc.password != 0;
		arc.password[0] = 0;
		if (win)
			update_ui();
		ask_password(wrong, load_start, load_no_password);
		return;
	}
	if (ok)
		arc_parse(&arc, out);
	if (!ok || (!arc.n && arc.kind == K_NONE)) {   /* (this tool can't: the next one that reads the kind) */
		static const int all[] = {B_UNRAR, B_7Z, B_BSDTAR, B_TAR};
		load_tried |= 1 << arc.backend;
		for (int i = 0; i < 4; i++)
			if (!(load_tried & 1 << all[i]) && arc_tool(all[i]) && (all[i] != B_UNRAR || arc.kind == K_RAR) &&
			    (all[i] != B_TAR || arc.kind == K_TAR)) {
				arc.backend = all[i];
				load_start();
				return;
			}
		char t[PATH_MAX + 200];
		snprintf(t, sizeof t, _("%s couldn't be opened as an archive."), base_of(arc.file));
		tool_error(_("Archives"), t, ok ? "" : out);
		arc_free(&arc);
		load_end(0);
		return;
	}
	loaded = 1;
	if (win) {   /* (read again after a change: the folder that was shown, if it's still there) */
		show_folder(reload_to);
		if (*reload_to && !nrows)
			show_folder("");
	}
	reload_to[0] = 0;
	load_end(1);
}

static void load_start(void)
{
	char **argv = arc_list_cmd(&arc);
	job = job_run(argv, NULL, NULL, 1, NULL, listed, NULL);
	if (!job) {
		ui_message(_("Archives"), _("The program that reads this kind of archive couldn't be started."));
		load_end(0);
		return;
	}
	if (win)
		update_ui();
}

static char keep_password[sizeof ((Archive *)0)->password];

static void load(const char *file, void (*after)(int ok))
{
	if (job)
		return;
	arc_free(&arc);
	loaded = 0;
	cur[0] = 0;
	rows_free();
	memset(&arc, 0, sizeof arc);
	snprintf(arc.password, sizeof arc.password, "%s", keep_password);
	keep_password[0] = 0;
	after_load = after;
	load_tried = 0;
	if (!realpath(file, arc.file))
		snprintf(arc.file, sizeof arc.file, "%s", file);
	if (win) {
		ui_set_items(list, NULL, 0);
		update_ui();
	}
	struct stat st;
	if (stat(arc.file, &st) != 0 || !S_ISREG(st.st_mode)) {
		char t[PATH_MAX + 100];
		snprintf(t, sizeof t, _("%s isn't there, or isn't a file."), base_of(arc.file));
		ui_message(_("Archives"), t);
		load_end(0);
		return;
	}
	arc.kind = arc_kind(arc.file, &arc.comp);
	arc.backend = arc_backend(arc.kind);
	if (arc.kind == K_SINGLE) {   /* (one file inside: its name without the ending) */
		char name[NAME_MAX + 1];
		arc_strip_ext(base_of(arc.file), name, sizeof name);
		arc.e = calloc(1, sizeof *arc.e);
		if (arc.e && (arc.e[0].path = strdup(name))) {
			arc.n = arc.cap = 1;
			arc.e[0].size = -1, arc.e[0].packed = st.st_size, arc.e[0].mtime = st.st_mtime;
		}
		loaded = arc.n == 1;
		if (win)
			show_folder("");
		load_end(loaded);
		return;
	}
	if (arc.backend == B_NONE) {
		ui_message(_("Archives"), _("No program that opens this kind of archive is installed.\n\n"
		                            "7-Zip (the 7zip package) opens most kinds; unrar opens RAR archives."));
		load_end(0);
		return;
	}
	load_start();
}

static void reload(void)
{
	char file[PATH_MAX], was[PATH_MAX];
	snprintf(file, sizeof file, "%s", arc.file);
	snprintf(was, sizeof was, "%s", cur);
	snprintf(keep_password, sizeof keep_password, "%s", arc.password);
	snprintf(reload_to, sizeof reload_to, "%s", was);
	load(file, NULL);   /* (the password it was opened with kept: load() starts with it) */
}

/* ---------- extracting ---------- */

static struct {
	char dest[PATH_MAX], tmp[PATH_MAX], base[PATH_MAX], list[PATH_MAX];
	int use_list, total, show, quiet;
	void (*after)(int ok);
	int replace, conflicts, failed;
} ex;

static int ex_quiet;   /* (the next extraction shows no window: it's for a drag) */

static void ex_cancel(void)
{
	job_cancel(job);
}

static void ex_line(const char *line, void *arg)
{
	(void)arg;
	progress_step(line);
}

/* a file or folder moved into place (a read-only folder can't be moved as it is: it's made writable for it) */
static int move_in(const char *s, const char *t, const struct stat *ss)
{
	if (rename(s, t) == 0)
		return 0;
	if (errno != EACCES || !S_ISDIR(ss->st_mode))
		return -1;
	chmod(s, ss->st_mode | S_IWUSR);
	int r = rename(s, t);
	chmod(r == 0 ? t : s, ss->st_mode & 07777);
	return r;
}

/* what's in src put in dst: folders joined, files moved (over what's there when `replace`; counted, when
   `count_only`) */
static void merge(const char *src, const char *dst, int count_only)
{
	if (!count_only)
		chmod(src, 0700);   /* (ours, and gone after this: its files can be taken out whatever it allowed) */
	DIR *d = opendir(src);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		char s[PATH_MAX], t[PATH_MAX];
		if (snprintf(s, sizeof s, "%s/%s", src, de->d_name) >= (int)sizeof s ||
		    snprintf(t, sizeof t, "%s/%s", dst, de->d_name) >= (int)sizeof t) {
			ex.failed++;
			continue;
		}
		struct stat ss, ts;
		if (lstat(s, &ss) != 0)
			continue;
		int there = lstat(t, &ts) == 0;
		if (S_ISDIR(ss.st_mode)) {
			if (!there) {
				if (!count_only && move_in(s, t, &ss) != 0)
					ex.failed++;
			} else if (S_ISDIR(ts.st_mode))
				merge(s, t, count_only);
			else if (count_only)
				ex.conflicts++;
			else
				ex.failed++;   /* (a file where the folder would go: left alone) */
		} else if (!there) {
			if (!count_only && move_in(s, t, &ss) != 0)
				ex.failed++;
		} else if (count_only)
			ex.conflicts++;
		else if (ex.replace && !S_ISDIR(ts.st_mode)) {
			if (move_in(s, t, &ss) != 0)
				ex.failed++;
		}
	}
	if (d)
		closedir(d);
}

static void ex_finish(int ok)
{
	void (*after)(int) = ex.after;
	ex.after = NULL;
	if (*ex.tmp)
		rm_rf(ex.tmp);
	ex.tmp[0] = 0;
	if (ex.use_list)
		unlink(ex.list);
	if (ok && ex.show)
		show_in_explorer(ex.dest);
	if (win)
		update_ui();
	if (after)
		after(ok);
}

static void ex_merge(int replace, void *arg)
{
	(void)arg;
	char src[PATH_MAX * 2];
	snprintf(src, sizeof src, "%s%s%s", ex.tmp, *ex.base ? "/" : "", ex.base);
	ex.replace = replace, ex.failed = 0;
	merge(src, ex.dest, 0);
	if (ex.failed) {
		char t[200];
		snprintf(t, sizeof t, P_("%d item couldn't be put in place.", "%d items couldn't be put in place.", ex.failed),
		         ex.failed);
		ui_message(_("Extract"), t);
	}
	ex_finish(1);
}

static void ex_run(void);

static void ex_no_password(void)
{
	ex_finish(0);
}

static void ex_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job_cancelled(job);
	job = NULL;
	if (!batch)
		progress_close();
	if (cancelled) {
		ex_finish(0);
		return;
	}
	if (!ok) {
		rm_rf(ex.tmp);
		ex.tmp[0] = 0;
		if (arc_wants_password(out)) {
			int wrong = *arc.password != 0;
			arc.password[0] = 0;
			ask_password(wrong, ex_run, ex_no_password);
			return;
		}
		char t[PATH_MAX + 100];
		snprintf(t, sizeof t, _("%s couldn't be extracted."), base_of(arc.file));
		tool_error(_("Extract"), t, out);
		ex_finish(0);
		return;
	}
	char src[PATH_MAX * 2];
	snprintf(src, sizeof src, "%s%s%s", ex.tmp, *ex.base ? "/" : "", ex.base);
	ex.conflicts = 0;
	merge(src, ex.dest, 1);
	if (ex.conflicts) {
		char t[300];
		snprintf(t, sizeof t, P_("%d file is already in the folder.\nDo you want to replace it?",
		                         "%d files are already in the folder.\nDo you want to replace them?", ex.conflicts),
		         ex.conflicts);
		ui_confirm(_("Extract"), t, "dialog-question", _("Replace"), _("Skip"), ex_merge, NULL);
		return;
	}
	ex_merge(1, NULL);
}

/* out into a folder of its own inside the destination (the same disk: moving it into place then is a rename),
   so that nothing half-done is left there and what's replaced is asked about once */
static void ex_run(void)
{
	char text[PATH_MAX + 100];
	snprintf(text, sizeof text, _("Extracting %s..."), base_of(arc.file));
	if (mkdirs(ex.dest) != 0 || snprintf(ex.tmp, sizeof ex.tmp, "%s/.extract-XXXXXX", ex.dest) >= (int)sizeof ex.tmp ||
	    !mkdtemp(ex.tmp)) {
		ex.tmp[0] = 0;
		ui_message(_("Extract"), _("The folder to extract to couldn't be made or written to."));
		ex_finish(0);
		return;
	}
	char **argv = arc_extract_cmd(&arc, ex.tmp, ex.use_list ? ex.list : NULL);
	char single[PATH_MAX * 2] = "";
	if (arc.kind == K_SINGLE && arc.n)
		snprintf(single, sizeof single, "%s/%s", ex.tmp, arc.e[0].path);
	job = job_run(argv, NULL, *single ? single : NULL, 0, ex_line, ex_done, NULL);
	if (!job) {
		ui_message(_("Extract"), _("The program that extracts this kind of archive couldn't be started."));
		ex_finish(0);
		return;
	}
	if (!ex.quiet) {
		progress_open(win, _("Extract"), text, arc.kind == K_SINGLE ? 0 : ex.total, ex_cancel);
		if (win)
			update_ui();
	}
}

/* the rows chosen (n of them; n 0: everything in the archive) to dest */
static void extract(const int *sel, int n, const char *dest, int show, void (*after)(int ok))
{
	if (job || !loaded)
		return;
	memset(&ex, 0, sizeof ex);
	snprintf(ex.dest, sizeof ex.dest, "%s", dest);
	ex.after = after, ex.show = show, ex.total = arc.n, ex.quiet = ex_quiet;
	int need_pw = arc.has_enc;
	if (n > 0) {   /* (the names chosen and everything under them, as the tool lists them) */
		snprintf(ex.base, sizeof ex.base, "%s", cur);
		snprintf(ex.list, sizeof ex.list, "%s/list-%d", cache_dir(), serial++);
		FILE *f = fopen(ex.list, "w");
		if (!f) {
			ui_message(_("Extract"), _("The list of files to extract couldn't be written."));
			ex_finish(0);
			return;
		}
		ex.use_list = 1, ex.total = 0, need_pw = 0;
		size_t cl = strlen(cur);
		for (int i = 0; i < arc.n; i++) {
			const AEntry *e = &arc.e[i];
			const char *rest = e->path;
			if (cl) {
				if (strncmp(rest, cur, cl) || rest[cl] != '/')
					continue;
				rest += cl + 1;
			}
			for (int k = 0; k < n; k++) {
				size_t nl = strlen(rows[sel[k]].name);
				if (!strncmp(rest, rows[sel[k]].name, nl) && (!rest[nl] || rest[nl] == '/')) {
					fprintf(f, "%s\n", e->raw ? e->raw : e->path);
					ex.total++;
					need_pw |= e->enc;
					break;
				}
			}
		}
		if (fclose(f) != 0 || !ex.total) {
			ex_finish(0);
			return;
		}
	}
	if (need_pw && !*arc.password)
		ask_password(0, ex_run, ex_no_password);
	else
		ex_run();
}

/* ----- Extract To: where ----- */

static UiWindow *xd;
static Widget *xd_path, *xd_all, *xd_sel, *xd_show;
static void (*xd_go)(const char *dest, int selected, int show);
static int xd_accepted;   /* (closed by OK) */

static void xd_gone(UiWindow *uw)
{
	file_browse_close(uw);
	xd = NULL;
}

static void xd_picked(const char *path)
{
	if (xd) {
		ui_set_text(xd_path, path);
		ui_redraw(xd);
	}
}

static void xd_browse(Widget *w)
{
	(void)w;
	char start[PATH_MAX];
	snprintf(start, sizeof start, "%s", xd_path->text);
	struct stat st;
	while (*start && stat(start, &st) != 0) {   /* (a folder not made yet: the nearest one that's there) */
		char *s = strrchr(start, '/');
		if (!s || s == start)
			break;
		*s = 0;
	}
	folder_browse(xd, start, xd_picked);
}

static void xd_ok(Widget *w)
{
	(void)w;
	char dest[PATH_MAX];
	const char *t = xd_path->text, *home = getenv("HOME");
	if (t[0] == '~' && (t[1] == '/' || !t[1]) && home)
		snprintf(dest, sizeof dest, "%s%s", home, t + 1);
	else
		snprintf(dest, sizeof dest, "%s", t);
	if (dest[0] != '/') {
		ui_message(_("Extract"), _("Type the whole path of the folder to extract to, from / on."));
		return;
	}
	void (*go)(const char *, int, int) = xd_go;
	int selected = xd_sel && xd_sel->value, show = xd_show->value;
	xd_accepted = 1;
	ui_close(xd);
	go(dest, selected, show);
}

static void xd_cancel(Widget *w)
{
	(void)w;
	ui_close(xd);
}

static void extract_dialog(const char *dest, int with_sel, void (*go)(const char *dest, int selected, int show))
{
	if (xd) {
		XRaiseWindow(ui_display(), xd->xwin);
		return;
	}
	int W = 420, H = with_sel >= 0 ? 190 : 140;
	xd = ui_window(_("Extract"), W, H, 1);
	if (!xd)
		return;
	xd_go = go;
	xd_accepted = 0;
	xd->on_destroy = xd_gone;
	ui_add(xd, UI_LABEL, 12, 12, W - 24, 16, _("Extract to this folder (made if it isn't there):"));
	xd_path = ui_add(xd, UI_EDIT, 12, 32, W - 24 - 81, 21, dest);
	xd_path->on_activate = xd_ok;
	Widget *b = ui_add(xd, UI_BUTTON, W - 12 - 75, 31, 75, 23, _("Browse..."));
	b->on_change = xd_browse;
	int y = 64;
	xd_all = xd_sel = NULL;
	if (with_sel >= 0) {
		xd_all = ui_add(xd, UI_RADIO, 12, y, 180, 18, _("All files"));
		xd_sel = ui_add(xd, UI_RADIO, 12, y + 22, 180, 18, _("Selected files"));
		xd_all->group = xd_sel->group = 1;
		xd_sel->disabled = !with_sel;
		xd_sel->value = with_sel > 0, xd_all->value = !with_sel;
		y += 50;
	}
	xd_show = ui_add(xd, UI_CHECK, 12, y, W - 24, 18, _("Show the files when done"));
	xd_show->value = 1;
	Widget *o = ui_add(xd, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = xd_ok;
	Widget *c = ui_add(xd, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = xd_cancel;
	xd->focus = xd_path;
	xd_path->all_selected = 1;
	if (win)
		XSetTransientForHint(ui_display(), xd->xwin, win->xwin);
	ui_show(xd);
}

/* the folder an archive's files go to by default: beside it, named as it is without its ending */
static void default_dest(const char *file, char *out, size_t n)
{
	char dir[PATH_MAX], name[NAME_MAX + 1];
	snprintf(dir, sizeof dir, "%s", file);
	char *s = strrchr(dir, '/');
	if (s)
		*(s == dir ? s + 1 : s) = 0;
	arc_strip_ext(base_of(file), name, sizeof name);
	if (snprintf(out, n, "%s/%s", strcmp(dir, "/") ? dir : "", name) >= (int)n)
		snprintf(out, n, "%s", dir);   /* (too long a path: its folder) */
}

static void win_extract_go(const char *dest, int selected, int show)
{
	int *sel = malloc(sizeof *sel * (size_t)(nrows + 1));
	int n = sel && selected ? ui_list_selected(list, sel, nrows) : 0;
	extract(sel, n, dest, show, NULL);
	free(sel);
}

static void cmd_extract(void)
{
	if (!loaded || job)
		return;
	char dest[PATH_MAX];
	default_dest(arc.file, dest, sizeof dest);
	int sel[2];
	extract_dialog(dest, ui_list_selected(list, sel, 2) > 0, win_extract_go);
}

/* ----- a file looked at: out to this run's folder, then opened with its program ----- */

static char view_path[PATH_MAX * 2];

static void view_ready(int ok)
{
	if (!ok)
		return;
	Entry d = {0};
	fs_describe(view_path, 0, &d);
	const char *files[1] = {view_path};
	char err[300] = "";
	if (openwith_launch(d.type, files, 1, err, sizeof err) != 0 && *err)
		ui_message(_("Archives"), err);
}

static void cmd_open(void)
{
	int sel[2];
	if (!loaded || job || ui_list_selected(list, sel, 2) != 1)
		return;
	const Row *r = &rows[sel[0]];
	if (r->dir) {
		char p[PATH_MAX];
		if (snprintf(p, sizeof p, "%s%s%s", cur, *cur ? "/" : "", r->name) < (int)sizeof p)
			show_folder(p);
		return;
	}
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s/view-%d", cache_dir(), serial++);
	snprintf(view_path, sizeof view_path, "%s/%s", dir, r->name);
	extract(sel, 1, dir, 0, view_ready);
}

static void cmd_up(void)
{
	if (!loaded || !*cur)
		return;
	char p[PATH_MAX], was[NAME_MAX + 1];
	snprintf(p, sizeof p, "%s", cur);
	char *s = strrchr(p, '/');
	snprintf(was, sizeof was, "%.255s", s ? s + 1 : p);
	if (s)
		*s = 0;
	else
		p[0] = 0;
	show_folder(p);
	for (int i = 0; i < nrows; i++)   /* (the folder left: the one picked) */
		if (!strcmp(rows[i].name, was)) {
			ui_list_select(list, i, 1);
			list->value = i;
			ui_list_show(list, i);
			update_ui();
			break;
		}
}

/* ---------- test, delete, add ---------- */

static void simple_cancel(void)
{
	job_cancel(job);
}

static void test_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job_cancelled(job);
	job = NULL;
	progress_close();
	update_ui();
	if (cancelled)
		return;
	char t[PATH_MAX + 100];
	if (ok) {
		snprintf(t, sizeof t, _("No errors were found in %s."), base_of(arc.file));
		ui_message(_("Test"), t);
	} else if (arc_wants_password(out)) {
		arc.password[0] = 0;
		ui_message(_("Test"), _("The password isn't right, or the archive needs one."));
	} else {
		snprintf(t, sizeof t, _("Errors were found in %s."), base_of(arc.file));
		tool_error(_("Test"), t, out);
	}
}

static void test_run(void)
{
	char text[PATH_MAX + 100];
	snprintf(text, sizeof text, _("Testing %s..."), base_of(arc.file));
	job = job_run(arc_test_cmd(&arc), NULL, arc.backend == B_BSDTAR ? "/dev/null" : NULL, 0, ex_line, test_done, NULL);
	if (!job) {
		ui_message(_("Test"), _("The program that tests this kind of archive couldn't be started."));
		return;
	}
	progress_open(win, _("Test"), text, arc.backend == B_7Z || arc.backend == B_UNRAR || arc.backend == B_TAR ? arc.n : 0,
	              simple_cancel);
	update_ui();
}

static void cmd_test(void)
{
	if (!loaded || job)
		return;
	if (arc.has_enc && !*arc.password)
		ask_password(0, test_run, NULL);
	else
		test_run();
}

static char change_list[PATH_MAX], stage[PATH_MAX];

static void change_done(int ok, const char *out, void *arg)
{
	const char *title = arg;
	int cancelled = job_cancelled(job);
	job = NULL;
	progress_close();
	if (*change_list)
		unlink(change_list);
	change_list[0] = 0;
	if (*stage)
		rm_rf(stage);
	stage[0] = 0;
	if (!ok && !cancelled)
		tool_error(title, _("The archive couldn't be changed."), out);
	reload();
}

static void delete_answered(int yes, void *arg)
{
	(void)arg;
	if (!yes || job || !loaded)
		return;
	int *sel = malloc(sizeof *sel * (size_t)(nrows + 1));
	int n = sel ? ui_list_selected(list, sel, nrows) : 0;
	snprintf(change_list, sizeof change_list, "%s/list-%d", cache_dir(), serial++);
	FILE *f = n ? fopen(change_list, "w") : NULL;
	if (!f) {
		free(sel);
		change_list[0] = 0;
		return;
	}
	for (int k = 0; k < n; k++)   /* (7-Zip takes a folder's name for all that's in it) */
		fprintf(f, "%s%s%s\n", cur, *cur ? "/" : "", rows[sel[k]].name);
	free(sel);
	fclose(f);
	job = job_run(arc_delete_cmd(&arc, change_list), NULL, NULL, 0, NULL, change_done, _("Delete"));
	if (!job) {
		ui_message(_("Delete"), _("The program that changes this kind of archive couldn't be started."));
		return;
	}
	progress_open(win, _("Delete"), _("Deleting from the archive..."), 0, simple_cancel);
	update_ui();
}

static void cmd_delete(void)
{
	int sel[2], n;
	if (!loaded || job || !arc_can_change(&arc) || !(n = ui_list_selected(list, sel, 2)))
		return;
	char t[NAME_MAX + 200];
	if (n == 1)
		snprintf(t, sizeof t, _("Are you sure you want to delete '%s' from the archive?"), rows[sel[0]].name);
	else
		snprintf(t, sizeof t, "%s", _("Are you sure you want to delete these items from the archive?"));
	ui_confirm(_("Delete"), t, "dialog-warning", _("Yes"), _("No"), delete_answered, NULL);
}

/* files and folders added to the folder shown: at the top, as they are (7-Zip stores each from its last part
   on); deeper, through a folder of links laid out as the archive is (it stores names from where it's run) */
static void add_paths(char **paths, int n)
{
	if (job || !loaded || !arc_can_change(&arc) || n < 1)
		return;
	char **argv;
	const char *dir = NULL;
	if (*cur) {
		char in[PATH_MAX * 2], top[PATH_MAX];
		snprintf(stage, sizeof stage, "%s/stage-%d", cache_dir(), serial++);
		snprintf(in, sizeof in, "%s/%s", stage, cur);
		int ok = strlen(in) < PATH_MAX && mkdirs(in) == 0;
		for (int i = 0; ok && i < n; i++) {
			char link[PATH_MAX * 3];
			snprintf(link, sizeof link, "%s/%s", in, base_of(paths[i]));
			ok = symlink(paths[i], link) == 0 || errno == EEXIST;
		}
		if (!ok) {
			rm_rf(stage);
			stage[0] = 0;
			ui_message(_("Add"), _("The files couldn't be made ready to add."));
			return;
		}
		snprintf(top, sizeof top, "%s", cur);
		top[strcspn(top, "/")] = 0;   /* (the first folder of the way down: all that's under it) */
		char *names[1] = {top};
		argv = arc_add_cmd(&arc, names, 1);
		dir = stage;
	} else
		argv = arc_add_cmd(&arc, paths, n);
	job = job_run(argv, dir, NULL, 0, ex_line, change_done, _("Add"));
	if (!job) {
		ui_message(_("Add"), _("The program that changes this kind of archive couldn't be started."));
		return;
	}
	progress_open(win, _("Add"), _("Adding to the archive..."), 0, simple_cancel);
	update_ui();
}

static void add_picked(const char *path)
{
	char p[PATH_MAX], *v[1] = {p};
	snprintf(p, sizeof p, "%s", path);
	add_paths(v, 1);
}

/* ---------- drag and drop: out of the archive (extracted to where it's dropped), into it (added) ---------- */

static char drag_dir[PATH_MAX];
static int dragging;

static void drag_extracted(int ok)
{
	(void)ok;
}

/* the target asks for the files: they have to be there now */
static void drag_wanted(void)
{
	if (dragging && job)
		job_wait(&job, 120000);
}

static void drag_finished(void)
{
	dragging = 0;
	update_ui();
}

static void list_drag(Widget *w, int x_root, int y_root)
{
	(void)w, (void)x_root, (void)y_root;
	if (!loaded || job || dragging)
		return;
	if (arc.has_enc && !*arc.password) {   /* (a drag can't wait for it: asked for now, then dragged again) */
		ask_password(0, NULL, NULL);
		return;
	}
	int *sel = malloc(sizeof *sel * (size_t)(nrows + 1));
	int n = sel ? ui_list_selected(list, sel, nrows) : 0;
	char **paths = calloc((size_t)n + 1, sizeof *paths);
	snprintf(drag_dir, sizeof drag_dir, "%s/drag-%d", cache_dir(), serial++);
	int ok = n > 0 && paths != NULL;
	for (int i = 0; ok && i < n; i++)
		ok = asprintf(&paths[i], "%s/%s", drag_dir, rows[sel[i]].name) >= 0;
	/* they come out while the drag goes on (no window in its way: it has the pointer), and are waited for when
	   it's dropped; a password would have to be asked for now, so it's asked for, and the drag is made again */
	if (ok && xsel_drag(paths, n, drag_finished) == 0) {
		dragging = 1;
		ex_quiet = 1;
		extract(sel, n, drag_dir, 0, drag_extracted);
		ex_quiet = 0;
	}
	for (int i = 0; paths && i < n; i++)
		free(paths[i]);
	free(paths);
	free(sel);
}

static int drop_over(int x, int y, char *dir, size_t n)
{
	(void)x, (void)y;
	char **v;
	if (!loaded || job || !arc_can_change(&arc) || xsel_dragging(&v))   /* (not its own files back in) */
		return 0;
	snprintf(dir, n, "%s", arc.file);
	return 1;
}

static void drop_leave(void)
{
}

static int drop_files(char **paths, int n, const char *dir, int move)
{
	(void)dir, (void)move;
	add_paths(paths, n);
	return 0;
}

static void clip_lost(void)
{
}

static void cmd_add(int folder)
{
	if (!loaded || job || !arc_can_change(&arc))
		return;
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", arc.file);
	char *s = strrchr(dir, '/');
	if (s && s != dir)
		*s = 0;
	if (folder)
		folder_browse(win, dir, add_picked);
	else
		file_browse(win, dir, NULL, "text-x-generic", add_picked);
}

/* ---------- New Archive ---------- */

static const struct { const char *name, *ext; int kind, comp; } formats[] = {
    {"ZIP", ".zip", K_ZIP, 0},          {"7z", ".7z", K_7Z, 0},           {"tar.gz", ".tar.gz", K_TAR, 'z'},
    {"tar.xz", ".tar.xz", K_TAR, 'J'},  {"tar.zst", ".tar.zst", K_TAR, 'Z'}, {"tar", ".tar", K_TAR, 0},
};
#define NFORMATS ((int)(sizeof formats / sizeof *formats))

static UiWindow *nd;
static Widget *nd_path, *nd_format, *nd_level, *nd_pass, *nd_pass2, *nd_names, *nd_list, *nd_remove;
static char **nd_in;
static int nd_n, nd_fmt[NFORMATS], nd_nfmt, nd_count;
static char nd_out[PATH_MAX], nd_tmp[PATH_MAX + 8];

static int format_usable(int i)
{
	if (formats[i].kind == K_TAR)
		return arc_tool(B_TAR) || arc_tool(B_BSDTAR);
	return arc_tool(B_7Z) || arc_tool(B_BSDTAR);
}

static void nd_fill(void)
{
	ui_set_items(nd_list, (const char *const *)nd_in, nd_n);
	nd_list->value = -1;
	nd_remove->disabled = 1;
	ui_redraw(nd);
}

static void nd_add_path(const char *path)
{
	for (int i = 0; i < nd_n; i++)
		if (!strcmp(nd_in[i], path))
			return;
	char **v = realloc(nd_in, sizeof *v * (size_t)(nd_n + 1));
	if (!v)
		return;
	nd_in = v;
	if ((nd_in[nd_n] = strdup(path)))
		nd_n++;
}

static void nd_picked(const char *path)
{
	if (!nd)
		return;
	nd_add_path(path);
	nd_fill();
}

static void nd_add_file(Widget *w)
{
	(void)w;
	file_browse(nd, nd_n ? nd_in[nd_n - 1] : getenv("HOME"), NULL, "text-x-generic", nd_picked);
}

static void nd_add_folder(Widget *w)
{
	(void)w;
	folder_browse(nd, nd_n ? nd_in[nd_n - 1] : getenv("HOME"), nd_picked);
}

static void nd_remove_clicked(Widget *w)
{
	(void)w;
	int i = nd_list->value;
	if (i < 0 || i >= nd_n)
		return;
	free(nd_in[i]);
	memmove(nd_in + i, nd_in + i + 1, sizeof *nd_in * (size_t)(nd_n - i - 1));
	nd_n--;
	nd_fill();
}

static void nd_selected(Widget *w)
{
	nd_remove->disabled = w->value < 0;
	ui_redraw(nd);
}

static void nd_format_changed(Widget *w)
{
	const int f = nd_fmt[w->value];
	int crypt = (formats[f].kind == K_ZIP || formats[f].kind == K_7Z) && arc_tool(B_7Z);
	nd_pass->disabled = nd_pass2->disabled = !crypt;
	nd_level->disabled = !crypt;
	nd_names->disabled = !(crypt && formats[f].kind == K_7Z);
	/* (the name's ending follows the kind) */
	char name[PATH_MAX], stem[PATH_MAX];
	snprintf(name, sizeof name, "%s", nd_path->text);
	char *slash = strrchr(name, '/');
	const char *base = slash ? slash + 1 : name;
	if (*base) {
		arc_strip_ext(base, stem, sizeof stem);
		char out[PATH_MAX * 2 + 16];
		snprintf(out, sizeof out, "%.*s%s%s", (int)(base - name), name, stem, formats[f].ext);
		ui_set_text(nd_path, out);
	}
	ui_redraw(nd);
}

static void nd_saved(const char *path, int type)
{
	if (!nd)
		return;
	ui_set_text(nd_path, path);
	if (type >= 0 && type < nd_nfmt && type != nd_format->value) {
		nd_format->value = type;
		nd_format_changed(nd_format);
	}
	ui_redraw(nd);
}

static void nd_browse(Widget *w)
{
	(void)w;
	static char names[NFORMATS][64];
	const char *types[NFORMATS], *ext[NFORMATS];
	for (int i = 0; i < nd_nfmt; i++) {
		snprintf(names[i], sizeof names[i], _("%s archive (*%s)"), formats[nd_fmt[i]].name, formats[nd_fmt[i]].ext);
		types[i] = names[i], ext[i] = formats[nd_fmt[i]].ext;
	}
	file_save_as(nd, nd_path->text, base_of(nd_path->text), types, ext, nd_nfmt, nd_format->value, nd_saved);
}

static void nd_gone(UiWindow *uw)
{
	file_browse_close(uw);
	nd = NULL;
	if (batch && !job)
		quit();
}

static void create_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job_cancelled(job);
	job = NULL;
	progress_close();
	if (ok && rename(nd_tmp, nd_out) != 0)
		ok = 0;
	if (!ok) {
		unlink(nd_tmp);
		if (!cancelled)
			tool_error(_("New Archive"), _("The archive couldn't be made."), out);
	}
	if (batch) {
		if (ok || cancelled)
			quit();
		return;   /* (the message, then gone with it) */
	}
	if (ok)
		load(nd_out, NULL);
	else
		update_ui();
}

static int count_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)p, (void)st, (void)flag, (void)f;
	nd_count++;
	return nd_count > 200000;   /* (enough to show a bar by) */
}

static struct { int f, level, names; char pw[256]; } nd_opt;

static void create_run(int yes, void *arg)
{
	(void)arg;
	if (!yes)
		return;
	const int f = nd_opt.f;
	snprintf(nd_tmp, sizeof nd_tmp, "%s.part", nd_out);
	unlink(nd_tmp);
	char **argv = arc_create_cmd(nd_tmp, formats[f].kind, formats[f].comp, nd_opt.level, nd_opt.pw, nd_opt.names, nd_in,
	                             nd_n);
	nd_count = 0;
	for (int i = 0; i < nd_n; i++)
		nftw(nd_in[i], count_one, 32, FTW_PHYS);
	job = job_run(argv, NULL, NULL, 0, ex_line, create_done, NULL);
	if (!job) {
		ui_message(_("New Archive"), _("The program that makes this kind of archive couldn't be started."));
		return;
	}
	if (nd)
		ui_close(nd);   /* (after the job's begun: started from Explorer, closing it with nothing going on ends here) */
	char text[PATH_MAX + 100];
	snprintf(text, sizeof text, _("Making %s..."), base_of(nd_out));
	progress_open(win, _("New Archive"), text, nd_count, simple_cancel);
	if (win)
		update_ui();
}

static void nd_ok(Widget *w)
{
	(void)w;
	if (job)
		return;
	const int f = nd_fmt[nd_format->value];
	const char *t = nd_path->text, *home = getenv("HOME");
	if (t[0] == '~' && t[1] == '/' && home)
		snprintf(nd_out, sizeof nd_out, "%s%s", home, t + 1);
	else
		snprintf(nd_out, sizeof nd_out, "%s", t);
	if (nd_out[0] != '/' || !*base_of(nd_out)) {
		ui_message(_("New Archive"), _("Type the whole path of the archive to make, from / on."));
		return;
	}
	if (!nd_n) {
		ui_message(_("New Archive"), _("Add the files or folders to put in the archive first."));
		return;
	}
	if (!nd_pass->disabled && strcmp(nd_pass->text, nd_pass2->text)) {
		ui_message(_("New Archive"), _("The two passwords aren't the same. Type them again."));
		return;
	}
	for (int i = 0; i < nd_n; i++)
		if (!strcmp(nd_in[i], nd_out)) {
			ui_message(_("New Archive"), _("An archive can't be put inside itself. Give it another name."));
			return;
		}
	nd_opt.f = f, nd_opt.level = nd_level->value, nd_opt.names = nd_names->value && !nd_names->disabled;
	snprintf(nd_opt.pw, sizeof nd_opt.pw, "%.255s", nd_pass->disabled ? "" : nd_pass->text);
	struct stat st;
	if (stat(nd_out, &st) == 0) {
		char q[PATH_MAX + 100];
		snprintf(q, sizeof q, _("%s already exists.\nDo you want to replace it?"), base_of(nd_out));
		ui_confirm(_("New Archive"), q, "dialog-warning", _("Yes"), _("No"), create_run, NULL);
		return;
	}
	create_run(1, NULL);
}

static void nd_cancel(Widget *w)
{
	(void)w;
	ui_close(nd);
}

static void new_dialog(char *const *paths, int n)
{
	if (nd) {
		XRaiseWindow(ui_display(), nd->xwin);
		return;
	}
	nd_nfmt = 0;
	for (int i = 0; i < NFORMATS; i++)
		if (format_usable(i))
			nd_fmt[nd_nfmt++] = i;
	if (!nd_nfmt) {
		ui_message(_("New Archive"), _("No program that makes archives is installed.\n\n"
		                               "7-Zip (the 7zip package) makes ZIP and 7z archives; tar makes the tar kinds."));
		return;
	}
	int W = 440, H = 398;
	nd = ui_window(_("New Archive"), W, H, 1);
	if (!nd)
		return;
	nd->on_destroy = nd_gone;
	for (int i = 0; i < nd_n; i++)
		free(nd_in[i]);
	free(nd_in);
	nd_in = NULL, nd_n = 0;
	for (int i = 0; i < n; i++) {
		char real[PATH_MAX];
		nd_add_path(realpath(paths[i], real) ? real : paths[i]);
	}
	/* (its name: the one thing's, or its folder's when there are several; in the same folder) */
	char out[PATH_MAX * 2] = "";
	if (nd_n) {
		char dir[PATH_MAX], stem[NAME_MAX + 1];
		snprintf(dir, sizeof dir, "%s", nd_in[0]);
		char *s = strrchr(dir, '/');
		if (s)
			*(s == dir ? s + 1 : s) = 0;
		if (nd_n == 1) {
			struct stat st;
			if (stat(nd_in[0], &st) == 0 && S_ISDIR(st.st_mode))
				snprintf(stem, sizeof stem, "%s", base_of(nd_in[0]));
			else
				arc_strip_ext(base_of(nd_in[0]), stem, sizeof stem);
		} else
			snprintf(stem, sizeof stem, "%.255s", strcmp(dir, "/") ? base_of(dir) : "archive");
		snprintf(out, sizeof out, "%s/%s%s", strcmp(dir, "/") ? dir : "", stem, formats[nd_fmt[0]].ext);
	} else {
		char docs[PATH_MAX];
		if (!config_user_dir("DOCUMENTS", "Documents", docs, sizeof docs))
			snprintf(docs, sizeof docs, "%s", getenv("HOME") ? getenv("HOME") : "");
		snprintf(out, sizeof out, "%s/%s%s", docs, _("Archive"), formats[nd_fmt[0]].ext);
	}
	ui_add(nd, UI_LABEL, 12, 12, 120, 16, _("Archive:"));
	nd_path = ui_add(nd, UI_EDIT, 12, 30, W - 24 - 81, 21, out);
	Widget *b = ui_add(nd, UI_BUTTON, W - 12 - 75, 29, 75, 23, _("Browse..."));
	b->on_change = nd_browse;
	ui_add(nd, UI_LABEL, 12, 64, 96, 16, _("Format:"));
	nd_format = ui_add(nd, UI_COMBO, 110, 60, 110, 21, "");
	const char *names[NFORMATS];
	for (int i = 0; i < nd_nfmt; i++)
		names[i] = formats[nd_fmt[i]].name;
	ui_set_items(nd_format, names, nd_nfmt);
	nd_format->value = 0;
	nd_format->on_change = nd_format_changed;
	ui_add(nd, UI_LABEL, 232, 64, 86, 16, _("Compression:"));
	nd_level = ui_add(nd, UI_COMBO, 320, 60, W - 12 - 320, 21, "");
	const char *const levels[] = {_("Store"), _("Fast"), _("Normal"), _("Best")};
	ui_set_items(nd_level, levels, 4);
	nd_level->value = 2;
	ui_add(nd, UI_LABEL, 12, 94, 96, 16, _("Password:"));
	nd_pass = ui_add(nd, UI_EDIT, 110, 90, 110, 21, "");
	ui_add(nd, UI_LABEL, 232, 94, 86, 16, _("Again:"));
	nd_pass2 = ui_add(nd, UI_EDIT, 320, 90, W - 12 - 320, 21, "");
	nd_pass->password = nd_pass2->password = 1;
	nd_names = ui_add(nd, UI_CHECK, 110, 116, W - 122, 18, _("Encrypt the file names too"));
	ui_add(nd, UI_LABEL, 12, 144, W - 24, 16, _("Files and folders to put in it:"));
	nd_list = ui_add(nd, UI_LIST, 12, 162, W - 24, H - 162 - 78, "");
	nd_list->view = UI_VIEW_PLAIN;
	nd_list->on_change = nd_selected;
	int by = H - 70;
	Widget *af = ui_add(nd, UI_BUTTON, 12, by, 116, 23, _("Add File..."));
	af->on_change = nd_add_file;
	Widget *ad = ui_add(nd, UI_BUTTON, 134, by, 110, 23, _("Add Folder..."));
	ad->on_change = nd_add_folder;
	nd_remove = ui_add(nd, UI_BUTTON, 250, by, 80, 23, _("Remove"));
	nd_remove->on_change = nd_remove_clicked;
	Widget *o = ui_add(nd, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	o->is_default = 1, o->on_change = nd_ok;
	Widget *c = ui_add(nd, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1, c->on_change = nd_cancel;
	nd_fill();
	nd_format_changed(nd_format);
	nd->focus = nd_path;
	if (win)
		XSetTransientForHint(ui_display(), nd->xwin, win->xwin);
	ui_show(nd);
}

/* ---------- the window ---------- */

static void opened(const char *path)
{
	load(path, NULL);
}

static void cmd_open_archive(void)
{
	static const char *const kinds[] = {".zip", ".7z", ".rar", ".tar", ".gz", ".tgz", ".bz2", ".tbz2", ".xz", ".txz",
	                                    ".zst", ".tzst", ".lz4", ".lzma", ".jar", ".apk", ".iso", ".cab", ".rpm", ".deb",
	                                    ".arj", ".lzh", ".cpio", ".wim", ".cbz", ".cbr", ".xpi", NULL};
	char dir[PATH_MAX];
	if (loaded)
		snprintf(dir, sizeof dir, "%s", arc.file);
	else
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	file_browse(win, dir, kinds, "package-x-generic", opened);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_NEW: new_dialog(NULL, 0); break;
	case M_OPEN: cmd_open_archive(); break;
	case M_EXIT: quit(); break;
	case M_ADD_FILE: cmd_add(0); break;
	case M_ADD_FOLDER: cmd_add(1); break;
	case M_EXTRACT: cmd_extract(); break;
	case M_TEST: cmd_test(); break;
	case M_VIEW: cmd_open(); break;
	case M_DELETE: cmd_delete(); break;
	case M_UP: cmd_up(); break;
	case M_SELECT_ALL:
		ui_list_select_all(list, 1);
		update_ui();
		break;
	case M_ABOUT: {
		char t[300];
		snprintf(t, sizeof t, _("Archives\nDeskpad %s\n\nOpens, extracts and makes archives with 7-Zip, tar and unrar."),
		         DESKPAD_VERSION);
		ui_message(_("About Archives"), t);
		break;
	}
	}
}

static void menubar_clicked(Widget *w)
{
	int can = loaded && !job, change = can && arc_can_change(&arc);
	int sel[2], n = loaded ? ui_list_selected(list, sel, 2) : 0;
	switch (w->value) {
	case 0: {
		UiMenuItem m[] = {{.label = _("New Archive...\tCtrl+N"), .id = M_NEW, .disabled = job != NULL},
		                  {.label = _("Open Archive...\tCtrl+O"), .id = M_OPEN, .disabled = job != NULL},
		                  {.separator = 1},
		                  {.label = _("Exit"), .id = M_EXIT}};
		ui_menubar_open(w, m, 4, menu_chosen);
		break;
	}
	case 1: {
		UiMenuItem m[] = {{.label = _("Add File..."), .id = M_ADD_FILE, .disabled = !change},
		                  {.label = _("Add Folder..."), .id = M_ADD_FOLDER, .disabled = !change},
		                  {.label = _("Extract To...\tCtrl+E"), .id = M_EXTRACT, .disabled = !can},
		                  {.label = _("Test\tCtrl+T"), .id = M_TEST, .disabled = !can},
		                  {.separator = 1},
		                  {.label = _("Open\tEnter"), .id = M_VIEW, .disabled = !can || n != 1},
		                  {.label = _("Delete\tDel"), .id = M_DELETE, .disabled = !change || !n},
		                  {.separator = 1},
		                  {.label = _("Up One Level\tBackspace"), .id = M_UP, .disabled = !loaded || !*cur},
		                  {.label = _("Select All\tCtrl+A"), .id = M_SELECT_ALL, .disabled = !loaded}};
		ui_menubar_open(w, m, 10, menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Archives"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
	}
}

static void tool_clicked(Widget *w)
{
	static const int ids[5] = {M_ADD_FILE, M_EXTRACT, M_TEST, M_VIEW, M_DELETE};
	for (int i = 0; i < 5; i++)
		if (w == tool[i])
			menu_chosen(win, ids[i]);
}

static void up_clicked(Widget *w)
{
	(void)w;
	cmd_up();
}

static void list_activated(Widget *w)
{
	(void)w;
	cmd_open();
}

static void list_changed(Widget *w)
{
	(void)w;
	update_ui();
}

static void list_header(Widget *w, int col)
{
	(void)w;
	if (col == sort_col)
		sort_desc = !sort_desc;
	else
		sort_col = col, sort_desc = 0;
	if (nrows > 1)
		qsort(rows, (size_t)nrows, sizeof *rows, by_col);
	show_rows();
	update_ui();
}

static void list_context(Widget *w, int item, int x_root, int y_root)
{
	(void)w;
	if (!loaded)
		return;
	int can = !job, change = can && arc_can_change(&arc);
	int sel[2], n = ui_list_selected(list, sel, 2);
	if (item < 0)
		n = 0;
	UiMenuItem m[] = {{.label = _("Open"), .id = M_VIEW, .disabled = !can || n != 1, .bold = 1},
	                  {.label = _("Extract To..."), .id = M_EXTRACT, .disabled = !can},
	                  {.separator = 1},
	                  {.label = _("Delete"), .id = M_DELETE, .disabled = !change || !n},
	                  {.separator = 1},
	                  {.label = _("Select All"), .id = M_SELECT_ALL}};
	ui_menu(win, m, 6, x_root, y_root, menu_chosen);
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int ctrl = (state & ControlMask) != 0;
	if (ctrl && (sym == XK_n || sym == XK_N))
		menu_chosen(win, M_NEW);
	else if (ctrl && (sym == XK_o || sym == XK_O))
		menu_chosen(win, M_OPEN);
	else if (ctrl && (sym == XK_e || sym == XK_E))
		cmd_extract();
	else if (ctrl && (sym == XK_t || sym == XK_T))
		cmd_test();
	else if (ctrl && (sym == XK_a || sym == XK_A))
		menu_chosen(win, M_SELECT_ALL);
	else if (sym == XK_BackSpace && win->focus == list)
		cmd_up();
	else if (sym == XK_Delete && win->focus == list)
		cmd_delete();
	else if (sym == XK_F5 && loaded && !job)
		reload();
	else
		return 0;
	return 1;
}

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	int y = MENU_H + TOOL_H;
	up_btn->x = 4, up_btn->y = y + 1, up_btn->w = 44, up_btn->h = 23;
	addr->x = 52, addr->y = y + 1, addr->w = W - 56, addr->h = 23;
	y += ADDR_H + 2;
	list->x = 0, list->y = y, list->w = W, list->h = H - y - STATUS_H;
	status->x = 0, status->y = H - STATUS_H, status->w = W, status->h = STATUS_H;
}

static void closed(UiWindow *uw)
{
	(void)uw;
	quit();
}

static void draw_icon(Drawable d, int x, int y, int arg)   /* a box with a strap round it */
{
	(void)arg;
	fill(d, x + 4, y + 8, 24, 19, (RGB){214, 170, 92});
	bevel(d, x + 4, y + 8, 24, 19, BEVEL_RAISED);
	fill(d, x + 3, y + 5, 26, 5, (RGB){190, 142, 64});
	bevel(d, x + 3, y + 5, 26, 5, BEVEL_RAISED);
	fill(d, x + 14, y + 5, 4, 22, (RGB){128, 128, 128});
	fill(d, x + 13, y + 14, 6, 5, (RGB){64, 64, 64});
}

static void make_window(void)
{
	win = ui_window(_("Archives"), 660, 440, 0);
	if (!win)
		exit(1);
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Commands"), _("Help")};
	ui_set_items(menubar, menus, 3);
	menubar->on_change = menubar_clicked;
	const char *const labels[5] = {_("Add"), _("Extract To"), _("Test"), _("Open"), _("Delete")};
	for (int i = 0; i < 5; i++) {
		tool[i] = ui_add(win, UI_BUTTON, 4 + i * 84, MENU_H + 4, 80, 23, labels[i]);
		tool[i]->on_change = tool_clicked;
	}
	up_btn = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Up"));
	up_btn->on_change = up_clicked;
	addr = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	addr->draw = draw_addr;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->multi = 1;
	list->full_row = 1;
	const char *const cols[] = {_("Name"), _("Size"), _("Packed"), _("Type"), _("Modified")};
	const int widths[] = {230, 80, 90, 130, 120}, right[] = {0, 1, 1, 0, 0};
	ui_list_columns(list, cols, widths, right, 5);
	list->on_activate = list_activated;
	list->on_change = list_changed;
	list->on_header = list_header;
	list->on_context = list_context;
	list->on_drag = list_drag;
	static const XselHooks hooks = {drop_over, drop_leave, drop_files, clip_lost};
	xsel_init(win->xwin, &hooks, NULL);
	xsel_drag_ready(drag_wanted);
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	win->focus = list;
	update_ui();
	ui_show(win);
}

/* ---------- from Explorer's menu: no window of its own ---------- */

static char **b_files;
static int b_n, b_at, b_mode, b_show;   /* (mode 1: here; 2: to the folder asked for) */
static char b_dest[PATH_MAX];

static int b_failed;   /* (something went wrong, and a message says so: it's left up at the end) */

static void batch_extracted(int ok)
{
	b_failed |= !ok;
	b_at++;
	batch_next();
}

static void batch_loaded(int ok)
{
	if (!ok) {
		batch_extracted(0);
		return;
	}
	char dest[PATH_MAX];
	if (b_mode == 2 && b_n == 1)
		snprintf(dest, sizeof dest, "%s", b_dest);
	else if (b_mode == 2) {   /* (several into one folder: each in a folder of its name) */
		char name[NAME_MAX + 1];
		arc_strip_ext(base_of(arc.file), name, sizeof name);
		if (snprintf(dest, sizeof dest, "%s/%s", b_dest, name) >= (int)sizeof dest) {
			batch_extracted(0);
			return;
		}
	} else {   /* here: what has one thing at its top, as it is; the rest in a folder of the archive's name */
		char first[PATH_MAX] = "";
		int many = 0;
		for (int i = 0; i < arc.n && !many; i++) {
			size_t l = strcspn(arc.e[i].path, "/");
			if (!*first)
				snprintf(first, sizeof first, "%.*s", (int)l, arc.e[i].path);
			else if (strlen(first) != l || strncmp(first, arc.e[i].path, l))
				many = 1;
		}
		default_dest(arc.file, dest, sizeof dest);
		if (!many) {
			char *s = strrchr(dest, '/');
			if (s)
				*(s == dest ? s + 1 : s) = 0;
		}
	}
	extract(NULL, 0, dest, b_show && b_at == b_n - 1, batch_extracted);
}

static void batch_next(void)
{
	if (b_at >= b_n) {
		progress_close();   /* (the last window, unless a message is up: gone with it then) */
		if (!b_failed)
			quit();
		return;
	}
	char text[PATH_MAX + 100];
	snprintf(text, sizeof text, _("Reading %s..."), base_of(b_files[b_at]));
	progress_open(NULL, _("Extract"), text, 0, ex_cancel);
	load(b_files[b_at], batch_loaded);
}

static void batch_dest(const char *dest, int selected, int show)
{
	(void)selected;
	snprintf(b_dest, sizeof b_dest, "%s", dest);
	b_show = show;
	b_mode = 2;
	batch_next();
}

static void batch_cancelled(UiWindow *uw)   /* (the Extract dialog closed without OK) */
{
	xd_gone(uw);
	if (!xd_accepted)
		quit();
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-archive");
	if (ui_init()) {
		fprintf(stderr, "deskpad-archive: can't open the display\n");
		return 1;
	}
	if (argc > 2 && (!strcmp(argv[1], "--extract-here") || !strcmp(argv[1], "--extract-to"))) {
		batch = 1;
		b_files = argv + 2, b_n = argc - 2;
		if (!strcmp(argv[1], "--extract-here")) {
			b_mode = 1;
			batch_next();
		} else {
			char real[PATH_MAX], dest[PATH_MAX];
			default_dest(realpath(argv[2], real) ? real : argv[2], dest, sizeof dest);
			if (b_n > 1) {   /* (several: their folder; each gets one of its own in it) */
				char *s = strrchr(dest, '/');
				if (s)
					*(s == dest ? s + 1 : s) = 0;
			}
			extract_dialog(dest, -1, batch_dest);
			if (xd)
				xd->on_destroy = batch_cancelled;
		}
	} else if (argc > 2 && !strcmp(argv[1], "--add")) {
		batch = 1;
		new_dialog(argv + 2, argc - 2);
		if (!nd)
			return 1;
	} else {
		make_window();
		if (argc > 1)
			load(argv[1], NULL);
	}
	ui_run();
	if (*cache && strcmp(cache, "/tmp"))
		rm_rf(cache);
	return 0;
}
