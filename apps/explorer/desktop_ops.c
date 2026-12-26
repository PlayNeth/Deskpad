/* The desktop's icons: opened, deleted, cut, copied and pasted, renamed in place, and new ones made. */
#include "desktop_internal.h"
#include "evsound.h"
#include "browse.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- doing ---------- */

static void spawn_explorer(const char *a, const char *b)
{
	char *argv[] = {"deskpad-explorer", (char *)a, (char *)b, NULL};
	explorer_launch(argv, NULL);
}

void desk_open_item(int i)
{
	Item *it = &desk_items[i];
	char p[PATH_MAX + NAME_MAX + 2];
	desk_item_path(it, p, sizeof p);
	if (it->kind == D_COMPUTER)
		spawn_explorer(COMPUTER, NULL);
	else if (it->kind != D_FILE)
		spawn_explorer(p, NULL);
	else if (it->dir)
		spawn_explorer(p, NULL);
	else
		explorer_open(p);
}

void desk_open_selected(void)
{
	for (int i = 0; i < desk_nitems; i++)
		if (desk_items[i].sel)
			desk_open_item(i);
}

void desk_properties(int i)
{
	if (i >= 0 && desk_items[i].kind == D_COMPUTER) {   /* (My Computer's: System Properties, as Windows had) */
		char *argv[] = {"deskpad-control", "system", NULL};
		explorer_launch(argv, NULL);
		return;
	}
	if (i < 0) {   /* (the desktop's: Display Properties) */
		char *argv[] = {"deskpad-control", "display", NULL};
		explorer_launch(argv, NULL);
		return;
	}
	char *argv[66] = {"deskpad-explorer", "--properties"};
	char paths[64][PATH_MAX + NAME_MAX + 2];
	int n = 2;
	if (desk_items[i].kind != D_FILE) {
		desk_item_path(&desk_items[i], paths[0], sizeof paths[0]);
		argv[n++] = paths[0];
	} else
		for (int k = 0; k < desk_nitems && n < 65; k++)
			if (desk_items[k].sel && desk_items[k].kind == D_FILE) {
				desk_item_path(&desk_items[k], paths[n - 2], sizeof paths[0]);
				argv[n] = paths[n - 2];
				n++;
			}
	argv[n] = NULL;
	if (n > 2)
		explorer_launch(argv, NULL);
}

/* deleting: to the Recycle Bin (forever: for good), asked first, as Windows did */
static char **del_paths;
static int del_n, del_forever;

static void deleted(int yes, void *arg)
{
	(void)arg;
	int failed = 0;
	if (yes && !del_forever)
		undo_begin(UNDO_DELETE);
	for (int i = 0; yes && i < del_n; i++) {
		int went = (del_forever ? fs_delete(del_paths[i]) : fs_trash(del_paths[i])) == 0;
		if (went && !del_forever)
			undo_add(del_paths[i], fs_last_trashed());
		failed |= !went;
	}
	if (yes && !del_forever)
		undo_end();
	if (yes && !del_forever && del_n)
		sound_event("recycle");
	xsel_free_paths(del_paths, del_n);
	del_paths = NULL, del_n = 0;
	if (failed)
		ui_message(_("Desktop"), del_forever ? _("Some of the files couldn't be deleted.")
		                                     : _("Some of the files couldn't be moved to the Recycle Bin."));
	desk_reload();
}

void desk_delete_selected(int forever)
{
	if (del_paths)
		return;
	del_n = desk_selected_paths(&del_paths);
	if (!del_n) {
		free(del_paths);
		del_paths = NULL;
		return;
	}
	del_forever = forever;
	char msg[600];
	if (del_n == 1) {
		const char *b = strrchr(del_paths[0], '/');
		snprintf(msg, sizeof msg, forever ? _("Are you sure you want to delete '%s' for good?")
		                                  : _("Are you sure you want to send '%s' to the Recycle Bin?"), b ? b + 1 : del_paths[0]);
	} else
		snprintf(msg, sizeof msg, forever ? P_("Are you sure you want to delete these %d items for good?",
		                                       "Are you sure you want to delete these %d items for good?", del_n)
		                                  : P_("Are you sure you want to send these %d items to the Recycle Bin?",
		                                       "Are you sure you want to send these %d items to the Recycle Bin?", del_n),
		         del_n);   /* (the plural entries, as Explorer's: _() would look up another, untranslated) */
	ui_confirm(del_n == 1 ? _("Confirm File Delete") : _("Confirm Multiple File Delete"), msg,
	           forever ? "dialog-warning" : "dialog-question", _("Yes"), _("No"), deleted, NULL);
}

static void emptied(int yes, void *arg)
{
	(void)arg;
	if (yes) {
		if (fs_empty_trash() != 0)
			ui_message(_("Recycle Bin"), _("Some of the items couldn't be deleted."));
		else
			sound_event("recycle");
	}
	desk_reload();
}

void desk_empty_trash(void)
{
	ui_confirm(_("Confirm Multiple File Delete"), _("Are you sure you want to delete everything in the Recycle Bin for good?"),
	           "dialog-warning", _("Yes"), _("No"), emptied, NULL);
}

void desk_cut_copy(int cut)
{
	char **v;
	int n = desk_selected_paths(&v);
	if (n)
		xsel_clip_set(v, n, cut);
	xsel_free_paths(v, n);
}

/* the files pasted or dropped: where they're to go (their names known once they're there) */
void desk_remember_place(char **paths, int n, int x, int y)
{
	for (int i = 0; i < n && desk_npending < 64; i++) {
		const char *b = strrchr(paths[i], '/');
		snprintf(desk_pending[desk_npending].name, sizeof desk_pending[0].name, "%s", b ? b + 1 : paths[i]);
		/* (several: one after the other down the column) */
		desk_pending[desk_npending].x = x - CELL_W / 2, desk_pending[desk_npending].y = y - ICON / 2 + i * CELL_H;
		desk_npending++;
	}
}

static void desk_xfer_after(int ok)
{
	(void)ok;
	undo_transfer_done();
	desk_reload();
}

int desk_transfer(char **paths, int n, const char *dir, int move, int was_cut)
{
	if (xfer_busy())   /* (the one going on keeps its Undo) */
		return -1;
	undo_transfer(paths, n, dir, move);
	if (xfer_start(paths, n, dir, move, was_cut, desk_xfer_after) == 0)
		return 0;
	undo_transfer_done();
	return -1;
}

int desk_paste_x = -1, desk_paste_y = -1, desk_paste_links;

/* links to them, here: "Shortcut to X" (Paste Shortcut, Create Shortcut) */
void desk_make_links(char **paths, int n, const char *dir)
{
	for (int i = 0; i < n; i++) {
		const char *b = strrchr(paths[i], '/');
		char want[NAME_MAX + 1], name[NAME_MAX + 1], to[PATH_MAX + NAME_MAX + 2];
		snprintf(want, sizeof want, _("Shortcut to %s"), b ? b + 1 : paths[i]);
		fs_unique(dir, want, 0, name, sizeof name);
		snprintf(to, sizeof to, "%s/%s", dir, name);
		if (symlink(paths[i], to) != 0) {
			ui_message(_("Desktop"), _("The shortcut couldn't be made."));
			return;
		}
		if (desk_paste_x >= 0 && desk_npending < 64) {
			snprintf(desk_pending[desk_npending].name, sizeof desk_pending[0].name, "%s", name);
			desk_pending[desk_npending].x = desk_paste_x + i * 0, desk_pending[desk_npending].y = desk_paste_y + i * CELL_H;
			desk_npending++;
		}
	}
}

static void got_clipboard(char **paths, int n, int cut)
{
	if (!n) {
		ui_message(_("Desktop"), _("There are no files on the clipboard to paste."));
		return;
	}
	if (desk_paste_links) {
		desk_make_links(paths, n, desk_dir);
		desk_reload();
		return;
	}
	if (desk_paste_x >= 0)
		desk_remember_place(paths, n, desk_paste_x + CELL_W / 2, desk_paste_y + ICON / 2);
	if (desk_transfer(paths, n, desk_dir, cut, cut) != 0)
		ui_message(_("Desktop"), _("The files couldn't be pasted."));
}

void desk_paste(int links, int x, int y)
{
	desk_paste_x = x, desk_paste_y = y, desk_paste_links = links;
	char **paths;
	int cut = 0, n = xsel_clip_mine(&paths, &cut);
	if (n) {
		char **v = calloc((size_t)n, sizeof *v);   /* (copies: the clipboard may change under the copy) */
		int k = 0;
		for (int i = 0; v && i < n; i++)
			if ((v[k] = strdup(paths[i])))
				k++;
		got_clipboard(v, k, cut);
		xsel_free_paths(v, k);
	} else if (xsel_clip_get(got_clipboard) != 0)
		ui_message(_("Desktop"), _("There are no files on the clipboard to paste."));
}

/* ---------- renaming, in place ---------- */

/* a launcher's name: its Name= line (the translated ones go: the name typed is the one shown) */
static int rename_launcher(const char *path, const char *name)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	char *out = NULL, line[4096];
	size_t len = 0;
	FILE *o = open_memstream(&out, &len);
	int in = 0, done = 0;
	while (o && fgets(line, sizeof line, f)) {
		if (line[0] == '[')
			in = !strncmp(line, "[Desktop Entry]", 15);
		if (in && !strncmp(line, "Name[", 5))
			continue;
		if (in && !done && !strncmp(line, "Name=", 5)) {
			fprintf(o, "Name=%s\n", name);
			done = 1;
			continue;
		}
		fputs(line, o);
	}
	fclose(f);
	if (!o)
		return -1;
	fclose(o);
	char tmp[PATH_MAX + NAME_MAX + 16];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	struct stat st;
	FILE *w = fopen(tmp, "w");
	int ok = w && fwrite(out, 1, len, w) == len;
	if (w && fclose(w) != 0)
		ok = 0;
	free(out);
	if (ok && stat(path, &st) == 0)
		chmod(tmp, st.st_mode & 07777);
	return ok && rename(tmp, path) == 0 ? 0 : (unlink(tmp), -1);
}

/* several at once: files (My Computer and the like, and the programs' shortcuts, whose names aren't their files', are
   renamed one at a time) */
static char **group;
static int ngroup, group_first;

int desk_can_rename(void)
{
	int n = desk_nselected(), files = 0;
	for (int i = 0; i < desk_nitems; i++)
		files += desk_items[i].sel && desk_items[i].kind == D_FILE && !desk_items[i].launcher;
	return n == 1 || (n > 1 && files == n);
}

static int by_place(const void *a, const void *b)   /* (as they're seen: down each column) */
{
	const Item *x = *(const Item *const *)a, *y = *(const Item *const *)b;
	int cx = (x->x - desk_wa_x) / CELL_W, cy = (y->x - desk_wa_x) / CELL_W;
	return cx != cy ? cx - cy : x->y != y->y ? x->y - y->y : strcmp(x->name, y->name);
}

/* F2, or Rename in the menu: i is the one that's typed over, the others get its name with numbers */
void desk_rename_selected(int i)
{
	static const Item *in[MAX_ITEMS];
	int n = 0;
	if (i < 0 || i >= desk_nitems || !desk_can_rename())
		return;
	for (int k = 0; k < desk_nitems; k++)
		if (desk_items[k].sel)
			in[n++] = &desk_items[k];
	if (n > 1 && !desk_items[i].sel)   /* (the focus went elsewhere: Ctrl and a click) */
		i = (int)(in[0] - desk_items);
	desk_start_rename(i);
	if (n < 2 || !(group = calloc((size_t)n, sizeof *group)))
		return;
	qsort(in, (size_t)n, sizeof *in, by_place);
	for (int k = 0; k < n; k++) {
		char p[PATH_MAX + NAME_MAX + 2];
		desk_item_path(in[k], p, sizeof p);
		if (in[k] == &desk_items[i])
			group_first = ngroup;
		if ((group[ngroup] = strdup(p)))
			ngroup++;
	}
}

/* an icon's file has another name: its place goes with it */
void desk_renamed(const char *was, const char *is)
{
	size_t dl = strlen(desk_dir);
	if (strncmp(was, desk_dir, dl) || was[dl] != '/')
		return;
	for (int k = 0; k < desk_nitems; k++)
		if (desk_items[k].kind == D_FILE && !strcmp(desk_items[k].name, was + dl + 1)) {
			snprintf(desk_items[k].name, sizeof desk_items[k].name, "%s", strrchr(is, '/') + 1);
			return;
		}
}

static void group_rename(const char *want)
{
	char **now = calloc((size_t)ngroup, sizeof *now);
	static int who[MAX_ITEMS];
	int err = ENOMEM, failed = now ? rename_several(group, ngroup, group_first, want, now, &err) : -1;
	for (int i = 0; i < ngroup; i++) {   /* (who's who first: they may have swapped names) */
		who[i] = -1;
		for (int k = 0; k < desk_nitems; k++)
			if (desk_items[k].kind == D_FILE && !strcmp(desk_items[k].name, strrchr(group[i], '/') + 1))
				who[i] = k;
	}
	for (int i = 0; now && i < ngroup; i++) {
		if (failed >= 0 && now[i] && who[i] >= 0)
			snprintf(desk_items[who[i]].name, sizeof desk_items[0].name, "%s", strrchr(now[i], '/') + 1);
		free(now[i]);
	}
	free(now);
	if (failed)
		rename_failed(failed, err);
}

static void group_drop(void)
{
	xsel_free_paths(group, ngroup);
	group = NULL, ngroup = 0;
}

void desk_end_rename(int commit)
{
	if (desk_renaming < 0)
		return;
	int i = -1;
	for (int k = 0; k < desk_nitems; k++)
		if (!strcmp(desk_items[k].name, desk_rename_name))
			i = k;
	desk_renaming = -1;
	desk_edit->hidden = 1;
	desk_win->focus = desk_canvas;
	if (commit && i >= 0 && *desk_edit->text && strcmp(desk_edit->text, desk_items[i].label)) {
		Item *it = &desk_items[i];
		const char *want = desk_edit->text;
		char from[PATH_MAX + NAME_MAX + 2], to[PATH_MAX + NAME_MAX + 2];
		desk_item_path(it, from, sizeof from);
		if (it->kind != D_FILE) {   /* (the special ones: their names in deskpad.conf, as Windows kept them) */
			char path[PATH_MAX];
			config_path(path, sizeof path, "deskpad.conf");
			Config *c = config_load(path);
			config_set(c, "desktop", it->kind == D_DOCS ? "documents_name" : it->kind == D_COMPUTER ? "computer_name"
			                                                                                          : "trash_name", want);
			config_save(c, path);
			config_free(c);
			snprintf(it->label, sizeof it->label, "%s", want);
		} else if (it->launcher) {
			if (rename_launcher(from, want) != 0)
				ui_message(_("Desktop"), _("The shortcut couldn't be renamed."));
		} else if (strlen(want) > NAME_MAX || strchr(want, '/') || !strcmp(want, ".") || !strcmp(want, ".."))
			ui_message(_("Rename"), _("A file name can't be '.' or '..', or contain a '/'."));
		else if (snprintf(to, sizeof to, "%s/%s", desk_dir, want) >= (int)sizeof to)
			ui_message(_("Rename"), _("That name is too long."));
		else if (ngroup > 1)
			group_rename(want);
		else if (fs_rename(from, to) != 0) {
			if (errno == EEXIST)
				ui_message(_("Rename"), _("There is already a file by that name."));
			else
				rename_failed(-1, errno);
		}
		else {
			undo_note(UNDO_RENAME, from, to);
			snprintf(it->name, sizeof it->name, "%s", want);   /* (its place goes with it) */
		}
		desk_save_positions();
		desk_reload();
	}
	group_drop();
	ui_redraw(desk_win);
}

void desk_rename_enter(Widget *w) { (void)w; desk_end_rename(1); }
void desk_rename_escape(Widget *w) { (void)w; desk_end_rename(0); }
void desk_rename_blur(Widget *w) { (void)w; desk_end_rename(1); }

/* the box as big as the name in it, as Windows' was: wider as it's typed, up to a little more than the names'
   width, then a line more at a time; centred under the icon, and kept on the screen */
#define RENAME_MAX_W (LABEL_W + 24)
static void rename_fit(void)
{
	if (desk_renaming < 0 || desk_renaming >= desk_nitems)
		return;
	const Item *it = &desk_items[desk_renaming];
	int w, h, ox = desk_edit->x, oy = desk_edit->y, ow = desk_edit->w, oh = desk_edit->h;
	ui_edit_fit(desk_edit, 20, RENAME_MAX_W, &w, &h);
	int x = it->x + (CELL_W - w) / 2, y = it->y + 2 + ICON + 2;
	x = x + w > desk_scr_w ? desk_scr_w - w : x;
	x = x < 0 ? 0 : x;
	if (y + h > desk_scr_h)   /* (at the bottom: it grows upwards instead) */
		y = desk_scr_h - h > 0 ? desk_scr_h - h : 0;
	desk_edit->x = x, desk_edit->y = y, desk_edit->w = w, desk_edit->h = h;
	if (!desk_edit->hidden && (ox != x || oy != y || ow != w || oh != h)) {   /* (what the old box covered, uncovered) */
		int x0 = ox < x ? ox : x, y0 = oy < y ? oy : y;
		int x1 = ox + ow > x + w ? ox + ow : x + w, y1 = oy + oh > y + h ? oy + oh : y + h;
		ui_damage_rect(desk_win, x0 - 3, y0 - 3, x1 - x0 + 6, y1 - y0 + 6);
	}
}

void desk_rename_typed(Widget *w)
{
	(void)w;
	rename_fit();
}

void desk_start_rename(int i)
{
	if (i < 0 || i >= desk_nitems)
		return;
	Item *it = &desk_items[i];
	group_drop();
	desk_renaming = i;
	snprintf(desk_rename_name, sizeof desk_rename_name, "%s", it->name);
	ui_set_text(desk_edit, it->label);
	desk_edit->hidden = 1;   /* (sized before it's shown: nothing to uncover yet) */
	rename_fit();
	desk_edit->hidden = 0;
	/* (a file's name without its extension selected, as Windows did; a shortcut's, all of it) */
	const char *dot = it->kind == D_FILE && !it->dir && !strcmp(it->label, it->name) ? strrchr(it->label, '.') : NULL;
	if (dot && dot > it->label)
		ui_edit_select(desk_edit, 0, (int)(dot - it->label));
	else
		desk_edit->all_selected = 1;
	desk_win->focus = desk_edit;
	ui_redraw(desk_win);
}

/* ---------- new things ---------- */

int desk_new_x = -1, desk_new_y = -1;

static void place_new(const char *name)
{
	if (desk_new_x >= 0 && desk_npending < 64) {
		snprintf(desk_pending[desk_npending].name, sizeof desk_pending[0].name, "%s", name);
		desk_pending[desk_npending].x = desk_new_x, desk_pending[desk_npending].y = desk_new_y;
		desk_npending++;
	}
	desk_reload();
	for (int k = 0; k < desk_nitems; k++)
		if (!strcmp(desk_items[k].name, name)) {
			desk_select_none();
			desk_items[k].sel = 1;
			desk_focus = k;
			desk_start_rename(k);
		}
}

void desk_new_folder(void)
{
	char name[NAME_MAX + 1], p[PATH_MAX + NAME_MAX + 2];
	fs_unique(desk_dir, _("New Folder"), 0, name, sizeof name);
	snprintf(p, sizeof p, "%s/%s", desk_dir, name);
	if (mkdir(p, 0755) != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, _("The folder couldn't be made.\n\n%s."), strerror(errno));
		ui_message(_("Desktop"), msg);
		return;
	}
	undo_note(UNDO_NEW, NULL, p);
	place_new(name);
}

void desk_new_file(const char *tmpl)
{
	char want[NAME_MAX + 1], name[NAME_MAX + 1];
	if (tmpl) {
		const char *b = strrchr(tmpl, '/');
		snprintf(want, sizeof want, "%s", b ? b + 1 : tmpl);
	} else
		snprintf(want, sizeof want, "%s.txt", _("New Text Document"));
	if (fs_new_file(desk_dir, want, tmpl, name, sizeof name) != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, _("The file couldn't be made.\n\n%s."), strerror(errno));
		ui_message(_("Desktop"), msg);
		return;
	}
	char made[PATH_MAX + NAME_MAX + 2];
	snprintf(made, sizeof made, "%s/%s", desk_dir, name);
	undo_note(UNDO_NEW, NULL, made);
	place_new(name);
}

/* New > Shortcut (Windows' Create Shortcut wizard, in one dialog): a file or folder becomes a link to it; an
   address (http://...), a launcher that opens it; anything else, a command a launcher runs */
static UiWindow *sc_win;
static Widget *sc_target, *sc_name;

static void sc_gone(UiWindow *uw)
{
	(void)uw;
	sc_win = NULL;
	file_browse_close(uw);
}

static void sc_browsed(const char *path)
{
	if (!sc_win)
		return;
	ui_set_text(sc_target, path);
	const char *b = strrchr(path, '/');
	if (!*sc_name->text)
		ui_set_text(sc_name, b ? b + 1 : path);
	ui_redraw(sc_win);
}

static void sc_browse(Widget *w)
{
	(void)w;
	file_browse(sc_win, getenv("HOME"), NULL, "text-x-generic", sc_browsed);
}

static void sc_finish(Widget *w)
{
	(void)w;
	char target[2048], name[NAME_MAX + 1];
	snprintf(target, sizeof target, "%s", sc_target->text);
	snprintf(name, sizeof name, "%.255s", sc_name->text);
	char *t = target;
	while (*t == ' ')
		t++;
	if (!*t) {
		ui_message(_("Create Shortcut"), _("Type the location of the item, or click Browse."));
		return;
	}
	if (t[0] == '~' && t[1] == '/') {   /* (~/: home) */
		char full[2048];
		snprintf(full, sizeof full, "%s%s", getenv("HOME") ? getenv("HOME") : "", t + 1);
		snprintf(target, sizeof target, "%s", full);
		t = target;
	}
	if (!*name || strchr(name, '/')) {
		ui_message(_("Create Shortcut"), _("Type a name for the shortcut (without '/')."));
		return;
	}
	struct stat st;
	char file[NAME_MAX + 1], path[PATH_MAX + NAME_MAX + 2];
	if (t[0] == '/' && stat(t, &st) == 0) {   /* (a file or folder: a link to it) */
		fs_unique(desk_dir, name, 0, file, sizeof file);
		snprintf(path, sizeof path, "%s/%s", desk_dir, file);
		if (symlink(t, path) != 0) {
			ui_message(_("Create Shortcut"), _("The shortcut couldn't be made."));
			return;
		}
	} else {   /* (an address, or a command: a launcher, trusted: it's the user's own) */
		int url = strstr(t, "://") != NULL;
		char want[NAME_MAX + 1];
		snprintf(want, sizeof want, "%.240s.desktop", name);
		fs_unique(desk_dir, want, 0, file, sizeof file);
		snprintf(path, sizeof path, "%s/%s", desk_dir, file);
		FILE *f = fopen(path, "w");
		if (!f) {
			ui_message(_("Create Shortcut"), _("The shortcut couldn't be made."));
			return;
		}
		fprintf(f, "[Desktop Entry]\nType=%s\nName=%s\n%s=%s\nIcon=%s\n", url ? "Link" : "Application", name,
		        url ? "URL" : "Exec", t, url ? "text-html" : "application-x-executable");
		if (fclose(f) != 0) {
			unlink(path);
			ui_message(_("Create Shortcut"), _("The shortcut couldn't be made."));
			return;
		}
		chmod(path, 0755);
	}
	ui_close(sc_win);
	place_new(file);
	desk_end_rename(0);   /* (named already) */
}

static void sc_cancel(Widget *w)
{
	ui_close(w->win);
}

void desk_new_shortcut(void)
{
	if (sc_win) {
		XRaiseWindow(desk_dpy, sc_win->xwin);
		return;
	}
	int W = 420, H = 210;
	sc_win = ui_window(_("Create Shortcut"), W, H, 1);
	if (!sc_win)
		return;
	sc_win->on_destroy = sc_gone;
	ui_add(sc_win, UI_LABEL, 12, 12, W - 24, 32, _("This creates a shortcut to a file, a folder, a program's command or an "
	                                               "Internet address."));
	ui_add(sc_win, UI_LABEL, 12, 52, W - 24, 16, _("Type the location of the item:"));
	sc_target = ui_add(sc_win, UI_EDIT, 12, 70, W - 24 - 86, 21, "");
	Widget *b = ui_add(sc_win, UI_BUTTON, W - 12 - 80, 69, 80, 23, _("Browse..."));
	b->on_change = sc_browse;
	ui_add(sc_win, UI_LABEL, 12, 104, W - 24, 16, _("Type a name for this shortcut:"));
	sc_name = ui_add(sc_win, UI_EDIT, 12, 122, W - 24, 21, "");
	sc_name->on_activate = sc_finish;
	Widget *ok = ui_add(sc_win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("Finish"));
	ok->is_default = 1;
	ok->on_change = sc_finish;
	Widget *c = ui_add(sc_win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = sc_cancel;
	sc_win->focus = sc_target;
	ui_show(sc_win);
}
