/* deskpad-archive: New Archive. */
#define _GNU_SOURCE
#include "window.h"
#include "browse.h"
#include "../explorer/explorer.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- New Archive ---------- */

static const struct { const char *name, *ext; int kind, comp; } formats[] = {
    {"ZIP", ".zip", K_ZIP, 0},          {"7z", ".7z", K_7Z, 0},           {"tar.gz", ".tar.gz", K_TAR, 'z'},
    {"tar.xz", ".tar.xz", K_TAR, 'J'},  {"tar.zst", ".tar.zst", K_TAR, 'Z'}, {"tar", ".tar", K_TAR, 0},
};
#define NFORMATS ((int)(sizeof formats / sizeof *formats))

UiWindow *nd;
static Widget *nd_path, *nd_format, *nd_level, *nd_pass, *nd_pass2, *nd_names, *nd_list, *nd_remove;
static char **nd_in;
static int nd_n, nd_fmt[NFORMATS], nd_nfmt, nd_count;
static long long nd_bytes;
static char nd_out[PATH_MAX], nd_tmp[PATH_MAX + 16];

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
	file_save_as(nd, nd_path->text, path_name(nd_path->text), types, ext, nd_nfmt, nd_format->value, nd_saved);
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
	(void)p, (void)f;
	nd_count++;
	nd_bytes += flag == FTW_F ? st->st_size : 0;
	return nd_count > 200000;   /* (enough to show a bar by) */
}

long long tree_bytes(char *const *paths, int n, int *count)
{
	nd_count = 0, nd_bytes = 0;
	int all = 1;
	for (int i = 0; i < n && all; i++)
		all = nftw(paths[i], count_one, 32, FTW_PHYS) <= 0;
	if (count)
		*count = nd_count;
	return all ? nd_bytes : -1;
}

static struct { int f, level, names; char pw[256]; } nd_opt;

static void create_run(int yes, void *arg)
{
	(void)arg;
	if (!yes || job)   /* (asked twice, and answered twice) */
		return;
	const int f = nd_opt.f;
	struct stat st;   /* (under a name nothing has: a browser's downloads end in .part too) */
	snprintf(nd_tmp, sizeof nd_tmp, "%s.part", nd_out);
	for (int k = 2; k < 1000 && lstat(nd_tmp, &st) == 0; k++)
		snprintf(nd_tmp, sizeof nd_tmp, "%s.%d.part", nd_out, k);
	char **argv = arc_create_cmd(nd_tmp, formats[f].kind, formats[f].comp, nd_opt.level, nd_opt.pw, nd_opt.names, nd_in,
	                             nd_n);
	int count;
	long long bytes = tree_bytes(nd_in, nd_n, &count);
	job = job_run(argv, NULL, NULL, 0, ex_line, create_done, NULL);
	if (!job) {
		ui_message(_("New Archive"), _("The program that makes this kind of archive couldn't be started."));
		return;
	}
	if (nd)
		ui_close(nd);   /* (after the job's begun: started from Explorer, closing it with nothing going on ends here) */
	char text[PATH_MAX + 100];
	snprintf(text, sizeof text, _("Making %s..."), path_name(nd_out));
	progress_open(win, _("New Archive"), text, WAY_IN, count, simple_cancel);
	progress_measure(job, BY_READ, bytes, NULL, nd_out);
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
	if (nd_out[0] != '/' || !*path_name(nd_out)) {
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
		snprintf(q, sizeof q, _("%s already exists.\nDo you want to replace it?"), path_name(nd_out));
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

void new_dialog(char *const *paths, int n)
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
				snprintf(stem, sizeof stem, "%s", path_name(nd_in[0]));
			else
				arc_strip_ext(path_name(nd_in[0]), stem, sizeof stem);
		} else
			snprintf(stem, sizeof stem, "%.255s", strcmp(dir, "/") ? path_name(dir) : "archive");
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
