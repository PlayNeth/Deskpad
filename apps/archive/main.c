/* deskpad-archive: the window (an archive's files and folders as a list, as WinRAR and 7-Zip show them), Extract,
 * New Archive, and what Explorer's menu starts without a window: --extract-here, --extract-to, --add. */
#define _GNU_SOURCE
#include "window.h"
#include "browse.h"
#include "version.h"
#include "../explorer/explorer.h"

#include <X11/keysym.h>
#include <errno.h>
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
       M_ABOUT, M_CS_AUTO, M_CS_UTF8, M_CS_FIRST };
/* View > Filename Encoding: automatic (-1), Unicode (NZIP_CHARSETS), or one of zip_charsets; for this window's
   archives until it's changed back */
static int cs_choice = -1;

UiWindow *win;
Widget *menubar, *tool[5], *up_btn, *addr, *list, *status;
Archive arc;
int loaded;            /* an archive is open (its listing read) */
char cur[PATH_MAX];    /* the folder shown, inside the archive ("": its top) */
Row *rows;
int nrows, sort_col, sort_desc;
Job *job;              /* (one thing at a time) */
static char cache[PATH_MAX - 64];  /* this run's own folder: lists of names, files being looked at */
int serial;
int batch;             /* started by Explorer's menu: no window, gone when done */
static void batch_next(void);

/* ---------- small things ---------- */

const char *base_of(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

int mkdirs(const char *path)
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

void rm_rf(const char *path)
{
	if (!*path)
		return;
	nftw(path, rm_open, 32, FTW_PHYS);   /* (first every folder made writable, top down; then emptied, bottom up) */
	nftw(path, rm_one, 32, FTW_DEPTH | FTW_PHYS);
}

const char *cache_dir(void)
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

void quit(void)
{
	if (job)
		job_cancel(job);
	if (*cache && strcmp(cache, "/tmp"))
		rm_rf(cache);
	ui_quit();
}

void show_in_explorer(const char *dir)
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
void tool_error(const char *title, const char *what, const char *out)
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

void update_ui(void)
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

void show_folder(const char *path)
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
void ask_password(int wrong, void (*then)(void), void (*cancelled)(void))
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
	if (ok && arc_parse(&arc, out) != 0) {
		char t[PATH_MAX + 200];
		snprintf(t, sizeof t, _("%s has a file whose name has a line break in it, so the list of what's in it can't "
		                        "be trusted. It wasn't opened."), base_of(arc.file));
		ui_message(_("Archives"), t);
		arc_free(&arc);
		load_end(0);
		return;
	}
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

void load(const char *file, void (*after)(int ok))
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
	/* a ZIP with names in a code page: bsdtar reads it in that one (the one chosen, else the one they read best in) */
	if (arc.kind == K_ZIP && arc_tool(B_BSDTAR) && cs_choice != NZIP_CHARSETS) {
		char cs[16];
		if (zip_guess_charset(arc.file, cs, sizeof cs)) {
			snprintf(arc.charset, sizeof arc.charset, "%s", cs_choice >= 0 ? zip_charsets[cs_choice].name : cs);
			arc.backend = B_BSDTAR;
		}
	}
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

void reload(void)
{
	char file[PATH_MAX], was[PATH_MAX];
	snprintf(file, sizeof file, "%s", arc.file);
	snprintf(was, sizeof was, "%s", cur);
	snprintf(keep_password, sizeof keep_password, "%s", arc.password);
	snprintf(reload_to, sizeof reload_to, "%s", was);
	load(file, NULL);   /* (the password it was opened with kept: load() starts with it) */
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
	case M_CS_AUTO:
	case M_CS_UTF8:
	default:
		if (id == M_CS_AUTO || id == M_CS_UTF8 || (id >= M_CS_FIRST && id < M_CS_FIRST + NZIP_CHARSETS)) {
			cs_choice = id == M_CS_AUTO ? -1 : id == M_CS_UTF8 ? NZIP_CHARSETS : id - M_CS_FIRST;
			if (loaded && arc.kind == K_ZIP)
				reload();   /* (the names read again, in the code page chosen) */
		}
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
	case 2: {   /* View: the code page an old ZIP's names are in */
		UiMenuItem cs[NZIP_CHARSETS + 3] = {
		    {.label = _("Automatic"), .id = M_CS_AUTO, .radio = 1, .checked = cs_choice < 0},
		    {.separator = 1},
		    {.label = _("Unicode (UTF-8)"), .id = M_CS_UTF8, .radio = 1, .checked = cs_choice == NZIP_CHARSETS}};
		for (int i = 0; i < NZIP_CHARSETS; i++)
			cs[3 + i] = (UiMenuItem){.label = _(zip_charsets[i].label), .id = M_CS_FIRST + i, .radio = 1,
			                         .checked = cs_choice == i};
		char now[160] = "";
		if (loaded && *arc.charset)
			for (int i = 0; i < NZIP_CHARSETS; i++)
				if (!strcmp(arc.charset, zip_charsets[i].name))
					snprintf(now, sizeof now, _("This archive's names: %s"), _(zip_charsets[i].label));
		UiMenuItem m[] = {{.label = _("Filename Encoding"), .sub = cs, .nsub = NZIP_CHARSETS + 3, .disabled = job != NULL},
		                  {.separator = 1},
		                  {.label = *now ? now : _("This archive's names: Unicode"), .disabled = 1}};
		ui_menubar_open(w, m, loaded && arc.kind == K_ZIP ? 3 : 1, menu_chosen);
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
	int uw2 = ui_text_w(up_btn->text, 0) + 16;   /* (wider where the word needs it) */
	uw2 = uw2 < 44 ? 44 : uw2;
	up_btn->x = 4, up_btn->y = y + 1, up_btn->w = uw2, up_btn->h = 23;
	addr->x = 8 + uw2, addr->y = y + 1, addr->w = W - 12 - uw2, addr->h = 23;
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
	const char *const menus[] = {_("File"), _("Commands"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	const char *const labels[5] = {_("Add"), _("Extract To"), _("Test"), _("Open"), _("Delete")};
	for (int i = 0, x = 4; i < 5; i++) {   /* (each as wide as its word, no narrower than 80) */
		int w = ui_text_w(labels[i], 0) + 16;
		w = w < 80 ? 80 : w;
		tool[i] = ui_add(win, UI_BUTTON, x, MENU_H + 4, w, 23, labels[i]);
		tool[i]->on_change = tool_clicked;
		x += w + 4;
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
