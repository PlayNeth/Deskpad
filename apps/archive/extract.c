/* deskpad-archive: extracting, Extract To's question of where, and a file looked at from inside the archive. */
#include "window.h"
#include "../explorer/explorer.h"
#include "browse.h"
#include "config.h"
#include "openwith.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- extracting ---------- */

static struct {
	char dest[PATH_MAX], tmp[PATH_MAX], base[PATH_MAX], list[PATH_MAX];
	int use_list, total, show, quiet;
	long long bytes;   /* (of all that comes out; -1: not known) */
	void (*after)(int ok);
	int replace, conflicts, failed;
} ex;

int ex_quiet;   /* (the next extraction shows no window: it's for a drag) */

void ex_cancel(void)
{
	job_cancel(job);
}

void ex_line(const char *line, void *arg)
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
	chmod(src, 0700);   /* (ours, and gone after this: its files can be seen and taken out whatever it allowed) */
	DIR *d = opendir(src);
	struct dirent *de;
	if (!d) {
		ex.failed++;
		return;
	}
	while ((de = readdir(d))) {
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
		else if (ex.replace && (S_ISDIR(ts.st_mode) || move_in(s, t, &ss) != 0))
			ex.failed++;   /* (a folder isn't given up for a file) */
	}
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

/* the window closes (in the middle of a question, say): nothing half-done stays in the folder */
void ex_abandon(void)
{
	rm_rf(ex.tmp);
	ex.tmp[0] = 0;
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
	ex_finish(!ex.failed);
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
	progress_ended();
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
		snprintf(t, sizeof t, _("%s couldn't be extracted."), path_name(arc.file));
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
	snprintf(text, sizeof text, _("Extracting %s..."), path_name(arc.file));
	if (config_make_dirs(ex.dest, 0777, 0777) != 0 || snprintf(ex.tmp, sizeof ex.tmp, "%s/.extract-XXXXXX", ex.dest) >= (int)sizeof ex.tmp ||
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
		struct stat st;
		progress_open(win, _("Extract"), text, WAY_OUT, arc.kind == K_SINGLE ? 0 : ex.total, ex_cancel);
		if (ex.bytes > 0)
			progress_measure(job, BY_WRITTEN, ex.bytes, ex.tmp, NULL);
		else if (arc.kind == K_SINGLE && stat(arc.file, &st) == 0)   /* (what's in it isn't known: what's been read of it, then) */
			progress_measure(job, BY_READ, st.st_size, ex.tmp, NULL);
		if (win)
			update_ui();
	}
}

/* a folder's path inside the archive, from its last ".." on: the tools leave those out of what they write, so that
   nothing lands outside the folder extracted to, and what's looked for by it mustn't go up out of there either */
static const char *after_dots(const char *path)
{
	const char *from = path;
	for (const char *p = path; *p;) {
		size_t l = strcspn(p, "/");
		const char *next = p + l + (p[l] == '/');
		if (l == 2 && !memcmp(p, "..", 2))
			from = next;
		p = next;
	}
	return from;
}

static void add_bytes(const AEntry *e)
{
	if (!e->dir && ex.bytes >= 0)
		ex.bytes = e->size < 0 ? -1 : ex.bytes + e->size;
}

/* the rows chosen (n of them; n 0: everything in the archive) to dest */
void extract(const int *sel, int n, const char *dest, int show, void (*after)(int ok))
{
	if (job || !loaded)
		return;
	memset(&ex, 0, sizeof ex);
	snprintf(ex.dest, sizeof ex.dest, "%s", dest);
	ex.after = after, ex.show = show, ex.total = arc.n, ex.quiet = ex_quiet;
	int need_pw = arc.has_enc;
	for (int i = 0; n <= 0 && i < arc.n; i++)
		add_bytes(&arc.e[i]);
	if (n > 0) {   /* (the names chosen and everything under them, as the tool lists them) */
		snprintf(ex.base, sizeof ex.base, "%s", after_dots(cur));
		snprintf(ex.list, sizeof ex.list, "%s/list-%d", cache_dir(), serial++);
		FILE *f = fopen(ex.list, "w");
		if (!f) {
			ui_message(_("Extract"), _("The list of files to extract couldn't be written."));
			ex_finish(0);
			return;
		}
		ex.use_list = 1, ex.total = 0, need_pw = 0;
		size_t cl = strlen(cur);
		int bad = 0;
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
					bad |= arc_list_name(f, &arc, e->raw ? e->raw : e->path) != 0;
					ex.total++;
					add_bytes(e);
					need_pw |= e->enc;
					break;
				}
			}
		}
		if (fclose(f) != 0 || !ex.total || bad) {
			if (bad)
				ui_message(_("Extract"), _("A file chosen has a * or ? in its name, which unrar can only take as a "
				                           "pattern. Extract the whole archive instead."));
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

UiWindow *xd;
static Widget *xd_path, *xd_all, *xd_sel, *xd_show;
static void (*xd_go)(const char *dest, int selected, int show);
int xd_accepted;   /* (closed by OK) */

void xd_gone(UiWindow *uw)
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

void extract_dialog(const char *dest, int with_sel, void (*go)(const char *dest, int selected, int show))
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
void default_dest(const char *file, char *out, size_t n)
{
	char dir[PATH_MAX], name[NAME_MAX + 1];
	snprintf(dir, sizeof dir, "%s", file);
	char *s = strrchr(dir, '/');
	if (s)
		*(s == dir ? s + 1 : s) = 0;
	arc_strip_ext(path_name(file), name, sizeof name);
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

void cmd_extract(void)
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

void cmd_open(void)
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

void cmd_up(void)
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
