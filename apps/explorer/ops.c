/* What the Explorer window does to files: cut, copy and paste, delete, new folders and files, renaming in place. */
#include "window.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- file operations ---------- */

/* cut items show ghosted, while they're on the clipboard */
static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

void apply_dims(void)
{
	char **paths;
	int cut = 0, n = xsel_clip_mine(&paths, &cut);
	char **sorted = n && cut ? malloc((size_t)n * sizeof *sorted) : NULL;   /* (looked up, not walked) */
	if (sorted) {
		memcpy(sorted, paths, (size_t)n * sizeof *sorted);
		qsort(sorted, (size_t)n, sizeof *sorted, cmp_str);
	}
	for (int i = 0; i < nents; i++) {
		int on = 0;
		if (sorted) {
			char p[PATH_MAX], *key = p;
			path_of(i, p, sizeof p);
			on = *p && bsearch(&key, sorted, (size_t)n, sizeof *sorted, cmp_str) != NULL;
		}
		ui_list_dim(list, i, on);
	}
	free(sorted);
}

void clip_lost(void)
{
	apply_dims();
	ui_damage(list);
	ui_damage(toolbar);
}

/* the selected paths (malloc'd, each too); how many */
int selected_paths(char ***out)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), k = 0;
	char **v = calloc((size_t)(n ? n : 1), sizeof *v);
	for (int i = 0; v && i < n; i++) {
		char p[PATH_MAX];
		path_of(sel[i], p, sizeof p);
		if (*p && (v[k] = strdup(p)))
			k++;
	}
	*out = v;
	return k;
}

void do_cut_copy(int cut)
{
	if (in_computer)
		return;
	char **v;
	int n = selected_paths(&v);
	if (n)
		xsel_clip_set(v, n, cut);
	xsel_free_paths(v, n);
	apply_dims();
	ui_damage(list);
	ui_damage(toolbar);
}

/* ---------- copying and moving (the progress box: progress.c) ---------- */

static void transfer_after(int ok)
{
	(void)ok;
	undo_transfer_done();
	load(1);
	ui_damage(toolbar);
}

/* copies or moves into dir; was_cut: from the clipboard, cut */
int transfer(char **paths, int n, const char *dir, int move, int was_cut)
{
	undo_transfer(paths, n, dir, move);
	if (xfer_start(paths, n, dir, move, was_cut, transfer_after) != 0) {
		undo_transfer_done();
		return -1;
	}
	update_status();
	ui_damage(toolbar);
	return 0;
}

static char paste_dir[PATH_MAX];

static void got_clipboard(char **paths, int n, int cut)
{
	if (!n) {
		ui_message(_("Explorer"), _("There are no files on the clipboard to paste."));
		return;
	}
	if (transfer(paths, n, paste_dir, cut, cut) != 0)
		ui_message(_("Explorer"), _("The files couldn't be pasted."));
}

void do_paste(void)
{
	if (fs_busy() || in_trash || in_computer || in_search)
		return;
	char **paths;
	int cut = 0, n = xsel_clip_mine(&paths, &cut);
	snprintf(paste_dir, sizeof paste_dir, "%s", cwd);
	if (n) {
		char **v = calloc((size_t)n, sizeof *v);   /* (copies: the clipboard may change under the copy) */
		int k = 0;
		for (int i = 0; v && i < n; i++)
			if ((v[k] = strdup(paths[i])))
				k++;
		if (v && transfer(v, k, cwd, cut, cut) != 0)
			ui_message(_("Explorer"), _("The files couldn't be pasted."));
		xsel_free_paths(v, k);
	} else if (xsel_clip_get(got_clipboard) != 0)
		ui_message(_("Explorer"), _("There are no files on the clipboard to paste."));
}

/* deleting: to the Trash (or for good: Shift+Delete, or things on another disk, after asking) */
static char **pending;
static int npending, pending_forever;

static void free_pending(void)
{
	for (int i = 0; i < npending; i++)
		free(pending[i]);
	free(pending);
	pending = NULL;
	npending = 0;
}

static void delete_for_good(int yes, void *arg)
{
	(void)arg;
	int failed = 0;
	for (int i = 0; yes && i < npending; i++)
		failed |= (in_trash ? fs_trash_forget(pending[i]) : fs_delete(pending[i])) != 0;
	free_pending();
	if (failed)
		ui_message(_("Explorer"), _("Some of the files couldn't be deleted."));
	load(1);
}

static void confirmed_delete(int yes, void *arg)
{
	(void)arg;
	if (!yes) {
		free_pending();
		return;
	}
	if (pending_forever) {
		delete_for_good(1, NULL);
		return;
	}
	/* to the Trash; what can't go there (on another disk, say) is offered for deleting for good */
	int left = 0;
	undo_begin(UNDO_DELETE);
	for (int i = 0; i < npending; i++) {
		if (fs_trash(pending[i]) == 0) {
			undo_add(pending[i], fs_last_trashed());
			free(pending[i]);
		} else
			pending[left++] = pending[i];
	}
	undo_end();
	npending = left;
	load(1);
	if (left) {
		char msg[512];
		const char *b = strrchr(pending[0], '/');
		if (left == 1)
			snprintf(msg, sizeof msg, _("'%s' can't be moved to the Trash.\n\nDelete it for good?"), b ? b + 1 : pending[0]);
		else
			snprintf(msg, sizeof msg, P_("%d item can't be moved to the Trash.\n\nDelete it for good?", "%d items can't be moved to the Trash.\n\nDelete them for good?", left), left);
		ui_confirm(_("Confirm File Delete"), msg, "dialog-warning", _("Yes"), _("No"), delete_for_good, NULL);
	} else
		free_pending();
}

void do_delete(int forever)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	if (!n || npending || in_computer)
		return;
	if (in_trash)   /* (out of the Trash: for good) */
		forever = 1;
	pending = calloc((size_t)n, sizeof *pending);
	if (!pending)
		return;
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		path_of(sel[i], p, sizeof p);
		if (*p && (pending[npending] = strdup(p)))
			npending++;
	}
	if (!npending) {
		free_pending();
		return;
	}
	int no_trash = 1;   /* (a phone's or a camera's files: no Trash there, so asked about for good straight away) */
	for (int i = 0; i < npending && no_trash; i++)
		no_trash = fs_no_trash(pending[i]);
	if (no_trash)
		forever = 1;
	pending_forever = forever;
	char msg[512];
	if (n == 1)
		snprintf(msg, sizeof msg, forever ? _("Are you sure you want to delete '%s' for good?") :
		                                    _("Are you sure you want to send '%s' to the Trash?"), ents[sel[0]].name);
	else
		snprintf(msg, sizeof msg, forever ? P_("Are you sure you want to delete these %d items for good?",
		                                       "Are you sure you want to delete these %d items for good?", n) :
		                                    P_("Are you sure you want to send these %d items to the Trash?",
		                                       "Are you sure you want to send these %d items to the Trash?", n), n);
	ui_confirm(n == 1 ? _("Confirm File Delete") : _("Confirm Multiple File Delete"), msg,
	           forever ? "dialog-warning" : "dialog-question", _("Yes"), _("No"), confirmed_delete, NULL);
}

char pin_target[PATH_MAX];   /* (the folder a menu's Pin or Unpin is for) */

/* a new item in the folder: selected, with its name ready to type over (as Windows did) */
static void select_and_rename(const char *name)
{
	load(0);
	for (int k = 0; k < nents; k++)
		if (!strcmp(ents[k].name, name)) {
			ui_list_select(list, k, 1);
			list->value = list->anchor = k;
			ui_list_show(list, k);
			ui_redraw(win);
			start_rename(k);
		}
}

void new_folder(void)
{
	if (in_trash || in_computer || in_search)
		return;
	char name[NAME_MAX + 1], p[PATH_MAX + NAME_MAX + 2];
	fs_unique(cwd, _("New Folder"), 0, name, sizeof name);
	snprintf(p, sizeof p, "%s/%s", cwd, name);
	if (mkdir(p, 0755) != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, _("The folder couldn't be made.\n\n%s."), strerror(errno));
		ui_message(_("Explorer"), msg);
		return;
	}
	undo_note(UNDO_NEW, NULL, p);
	select_and_rename(name);
}
char *tmpl_path[MAX_TEMPLATES], *tmpl_label[MAX_TEMPLATES];
int ntmpl;
UiMenuItem new_items[3 + MAX_TEMPLATES];

static int cmp_coll(const void *a, const void *b)
{
	return i18n_collate(*(char *const *)a, *(char *const *)b);
}

void new_file(const char *tmpl)
{
	if (in_trash || in_computer)
		return;
	char want[NAME_MAX + 1], name[NAME_MAX + 1];
	if (tmpl) {
		const char *b = strrchr(tmpl, '/');
		snprintf(want, sizeof want, "%s", b ? b + 1 : tmpl);
	} else
		snprintf(want, sizeof want, "%s.txt", _("New Text Document"));
	if (fs_new_file(cwd, want, tmpl, name, sizeof name) != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, _("The file couldn't be made.\n\n%s."), strerror(errno));
		ui_message(_("Explorer"), msg);
		return;
	}
	char made[PATH_MAX + NAME_MAX + 2];
	snprintf(made, sizeof made, "%s/%s", cwd, name);
	undo_note(UNDO_NEW, NULL, made);
	select_and_rename(name);
}

/* the user's templates (their Templates folder's files), read again each time a New menu opens */
void templates_read(void)
{
	for (int i = 0; i < ntmpl; i++) {
		free(tmpl_path[i]);
		free(tmpl_label[i]);
	}
	ntmpl = 0;
	char dir[PATH_MAX], *names[MAX_TEMPLATES];
	int nn = 0;
	DIR *d = config_user_dir("TEMPLATES", "Templates", dir, sizeof dir) ? opendir(dir) : NULL;
	struct dirent *de;
	while (d && nn < MAX_TEMPLATES && (de = readdir(d))) {
		char p[PATH_MAX];
		struct stat st;
		if (de->d_name[0] == '.' || snprintf(p, sizeof p, "%s/%s", dir, de->d_name) >= (int)sizeof p ||
		    stat(p, &st) != 0 || !S_ISREG(st.st_mode))
			continue;
		if ((names[nn] = strdup(de->d_name)))
			nn++;
	}
	if (d)
		closedir(d);
	qsort(names, (size_t)nn, sizeof *names, cmp_coll);
	for (int i = 0; i < nn; i++) {
		char p[PATH_MAX + NAME_MAX + 2];   /* (it fitted PATH_MAX above) */
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		const char *dot = strrchr(names[i], '.');   /* (shown without its extension: "Spreadsheet") */
		tmpl_path[ntmpl] = strdup(p);
		tmpl_label[ntmpl] = strndup(names[i], dot && dot != names[i] ? (size_t)(dot - names[i]) : strlen(names[i]));
		free(names[i]);
		if (!tmpl_path[ntmpl] || !tmpl_label[ntmpl]) {
			free(tmpl_path[ntmpl]);
			free(tmpl_label[ntmpl]);
			continue;
		}
		ntmpl++;
	}
}

/* the New menu's items; how many */
int new_menu(void)
{
	templates_read();
	int n = 0;
	new_items[n++] = (UiMenuItem){.label = _("Folder"), .id = M_NEWFOLDER};
	new_items[n++] = (UiMenuItem){.separator = 1};
	new_items[n++] = (UiMenuItem){.label = _("Text Document"), .id = M_NEWTEXT};
	for (int i = 0; i < ntmpl; i++)
		new_items[n++] = (UiMenuItem){.label = tmpl_label[i], .id = M_TEMPLATE + i};
	return n;
}

/* ---------- renaming, in place ---------- */

/* several at once (F2 with more than one selected): their paths as they were listed, and which has the box over it */
static char **group;
static int ngroup, group_first;

static void group_drop(void)
{
	xsel_free_paths(group, ngroup);
	group = NULL, ngroup = 0;
}

typedef struct { const char *was, *is; } Named;

static int by_was(const void *a, const void *b)
{
	return strcmp(((const Named *)a)->was, ((const Named *)b)->was);
}

static const char *named_now(const Named *v, int n, const char *was)
{
	Named key = {was, NULL};
	const Named *f = bsearch(&key, v, (size_t)n, sizeof *v, by_was);
	return f && strcmp(f->is, was) ? f->is : NULL;
}

/* the group renamed, and each kept selected under its new name */
static void group_rename(const char *want)
{
	char **now = calloc((size_t)ngroup, sizeof *now), p[PATH_MAX];
	Named *v = calloc((size_t)ngroup, sizeof *v);
	int err = ENOMEM, k = 0, failed = now && v ? rename_several(group, ngroup, group_first, want, now, &err) : -1;
	for (int i = 0; failed >= 0 && i < ngroup; i++)
		if (now[i])
			v[k++] = (Named){group[i], now[i]};
	if (k)
		qsort(v, (size_t)k, sizeof *v, by_was);
	for (int i = 0; k && i < nents; i++) {
		path_of(i, p, sizeof p);
		const char *is = named_now(v, k, p);
		char *name = is ? strdup(strrchr(is, '/') + 1) : NULL;
		if (name)
			free(ents[i].name), ents[i].name = name;
	}
	for (int i = 0; k && in_search && i < nsres; i++) {   /* (a search's results: found under their new names) */
		const char *is = named_now(v, k, sres[i].path);
		char *name = is ? strdup(strrchr(is, '/') + 1) : NULL, *path = is ? strdup(is) : NULL;
		if (name && path) {
			free(sres[i].name), free(sres[i].path);
			sres[i].name = name, sres[i].path = path;
		} else
			free(name), free(path);
	}
	for (int i = 0; now && i < ngroup; i++)
		free(now[i]);
	free(now), free(v);
	group_drop();
	if (failed)
		rename_failed(failed, err);
}

static void end_rename(int commit)
{
	if (renaming < 0)
		return;
	renaming = -1;   /* (first: committing moves the focus, which would come back here) */
	rename_edit->hidden = 1;
	list->editing = -1;
	char want[sizeof rename_edit->text];
	snprintf(want, sizeof want, "%s", rename_edit->text);
	if (win->focus == rename_edit)
		win->focus = list;
	const char *old = strrchr(rename_path, '/');
	old = old ? old + 1 : rename_path;
	if (commit && *want && strcmp(want, old)) {
		char to[PATH_MAX];
		int dl = (int)(old - rename_path);
		if (strchr(want, '/') || !strcmp(want, ".") || !strcmp(want, "..")) {
			ui_message(_("Rename"), _("A file name can't be '.' or '..', or contain a '/'."));
		} else if (strlen(want) > NAME_MAX || snprintf(to, sizeof to, "%.*s%s", dl, rename_path, want) >= (int)sizeof to) {
			ui_message(_("Rename"), _("That name is too long."));
		} else if (ngroup > 1) {
			group_rename(want);
		} else if (fs_rename(rename_path, to) != 0) {
			char msg[sizeof want + 64];
			snprintf(msg, sizeof msg, _("There is already a file named '%s'."), want);
			if (errno == EEXIST)
				ui_message(_("Rename"), msg);
			else
				rename_failed(-1, errno);
		} else {   /* (it keeps its selection under the new name) */
			undo_note(UNDO_RENAME, rename_path, to);
			for (int k = 0; k < nents; k++)
				if (!strcmp(ents[k].name, old)) {
					free(ents[k].name);
					ents[k].name = strdup(want);
					break;
				}
			for (int k = 0; in_search && k < nsres; k++)   /* (a search's result: found under its new name) */
				if (!strcmp(sres[k].path, rename_path)) {
					char *nn = strdup(want), *np = strdup(to);
					if (nn && np) {
						free(sres[k].name), free(sres[k].path);
						sres[k].name = nn, sres[k].path = np;
					} else
						free(nn), free(np);
				}
		}
	}
	group_drop();
	load(1);
}

void rename_enter(Widget *wd) { (void)wd; end_rename(1); }
void rename_escape(Widget *wd) { (void)wd; end_rename(0); }
void rename_blur(Widget *wd) { (void)wd; end_rename(1); }

/* Icons and Thumbnails: the box as big as the name, as Windows' was: wider as it's typed, up to a little more than
   the names' width, then a line more at a time, centred under the icon and kept inside the list */
static int rename_cx, rename_y, rename_cw;   /* (the middle of the item, the top of its name, its cell's width) */

static void rename_fit(void)
{
	if (!rename_edit->wrap)
		return;
	int w, h, ox = rename_edit->x, oy = rename_edit->y, ow = rename_edit->w, oh = rename_edit->h, lim = list->w - 4 - UI_SCROLL_W;
	int maxw = rename_cw + 24;
	ui_edit_fit(rename_edit, 20, maxw < lim ? maxw : lim, &w, &h);
	int x = rename_cx - w / 2, y = rename_y;
	int right = list->x + list->w - 2 - UI_SCROLL_W, bottom = list->y + list->h - 2;
	x = x + w > right ? right - w : x;
	x = x < list->x + 2 ? list->x + 2 : x;
	if (y + h > bottom)   /* (at the bottom: it grows upwards instead) */
		y = bottom - h > list->y + 2 ? bottom - h : list->y + 2;
	rename_edit->x = x, rename_edit->y = y, rename_edit->w = w, rename_edit->h = h;
	if (!rename_edit->hidden && (ox != x || oy != y || ow != w || oh != h)) {   /* (what the old box covered) */
		int x0 = ox < x ? ox : x, y0 = oy < y ? oy : y;
		int x1 = ox + ow > x + w ? ox + ow : x + w, y1 = oy + oh > y + h ? oy + oh : y + h;
		ui_damage_rect(win, x0 - 3, y0 - 3, x1 - x0 + 6, y1 - y0 + 6);
	}
}

void rename_typed(Widget *wd)
{
	(void)wd;
	rename_fit();
}

void start_rename(int i)
{
	int x, y, w, h;
	if (in_trash || in_computer || i < 0 || i >= nents || !ui_list_item_rect(list, i, &x, &y, &w, &h))
		return;
	path_of(i, rename_path, sizeof rename_path);
	if (!*rename_path)
		return;
	group_drop();   /* (one that was given up unsaid: the window was sized) */
	renaming = 1;
	ui_set_text(rename_edit, ents[i].name);
	rename_edit->wrap = list->view == UI_VIEW_ICONS || list->view == UI_VIEW_THUMBS;
	if (rename_edit->wrap) {
		rename_cx = x + w / 2, rename_y = y - 2, rename_cw = w + 4;
		rename_edit->hidden = 1;   /* (sized before it's shown: nothing to uncover yet) */
		rename_fit();
		list->editing = i;
	} else {
		int tw = font_width(ui_font(0), ents[i].name, -1) + 16;
		if (tw > w)
			w = tw < list->x + list->w - x - 4 ? tw : list->x + list->w - x - 4;
		rename_edit->x = x, rename_edit->y = y, rename_edit->w = w < 60 ? 60 : w, rename_edit->h = 20;
	}
	const char *dot = ents[i].dir ? NULL : strrchr(ents[i].name, '.');
	if (dot && dot > ents[i].name)   /* (a file's name without its extension selected, as Windows did) */
		ui_edit_select(rename_edit, 0, (int)(dot - ents[i].name));
	else
		rename_edit->all_selected = 1;
	rename_edit->hidden = 0;
	win->focus = rename_edit;
	ui_redraw(win);
}

/* F2, or Rename in a menu: the name typed is the focused one's; with several selected, theirs too, numbered */
void rename_selected(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), first = 0;
	if (n < 2) {
		if (list->value >= 0)
			start_rename(list->value);
		return;
	}
	for (int k = 0; k < n; k++)
		if (sel[k] == list->value)
			first = k;
	int was = renaming;
	ui_list_show(list, sel[first]);
	start_rename(sel[first]);
	if (was >= 0 || renaming < 0)
		return;
	ngroup = selected_paths(&group);
	group_first = 0;
	for (int k = 0; k < ngroup; k++)
		if (!strcmp(group[k], rename_path))
			group_first = k;
}
