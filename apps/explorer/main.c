/* deskpad-explorer: the file explorer, Windows 2000 style: menu bar, toolbar, address bar, the web view
 * pane describing the selection, and the folder in Large Icons, Small Icons, List or Details.
 * `deskpad-explorer [folder or file]`. */
#include "window.h"
#include "toolband.h"
#include "evsound.h"
#include "browse.h"
#include "i18n.h"

#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <signal.h>
#include <stdint.h>
#include <unistd.h>

#define PANE_H 58        /* the details pane, under the files */
#define TREE_W 210       /* the Folders bar */
#define ADDR_H 27        /* the address bar */
#define TABS_H 24        /* the tabs (only with two or more) */
#define STATUS_H 20

UiWindow *win;
Widget *menubar, *toolbar, *addr, *addr_label, *pane, *list, *status, *rename_edit, *tree, *tabbar, *sbox;
BFont *title_font;

char cwd[PATH_MAX];
Entry *ents;
int nents;
int in_trash;   /* looking at the Trash: its own columns, Restore and Empty Trash */
/* searching (the box beside the address): the files found under the folder, in the list in its place */
int in_search, search_pending;
int in_quick;   /* (the results are Quick access's: its folders, and what was opened lately) */   /* (search_pending: the list's refresh is on its way) */
Entry *sres;           /* (what's been found, each with its path) */
int nsres, csres;
char search_hint[NAME_MAX + 64];
int in_computer;   /* looking at My Computer: the disks, from UDisks (cwd is COMPUTER then) */
char vol_obj[MAX_VOLUMES][256], vol_mount[MAX_VOLUMES][4096], vol_icon[MAX_VOLUMES][64];   /* (its entries') */
unsigned long long vol_total[MAX_VOLUMES], vol_free[MAX_VOLUMES];
int vol_mounted[MAX_VOLUMES];
char cwd_vol[256], cwd_vol_mount[4096];   /* (a removable disk the folder shown is on: gone, My Computer then) */
int view = UI_VIEW_DETAILS, show_hidden, sort_by = SORT_NAME, sort_desc, show_pane = 1, show_tree;
char *back_hist[MAX_HISTORY], *fwd_hist[MAX_HISTORY];
int nback, nfwd;
static int ino = -1, ino_wd = -1;
int renaming = -1;            /* 1 while a name is being typed in place (else -1) */
char rename_path[PATH_MAX];   /* (what's being renamed: by path, since a reload reorders the list) */
char status_left[256], status_right[128];
int ntabs = 1;

/* ---------- small helpers ---------- */

/* the entry's full path; an empty string if it wouldn't fit (so nothing acts on a cut-short path) */
void path_of(int i, char *out, size_t n)
{
	if (i >= 0 && i < nents && ents[i].path) {   /* (search result or Trash item: full path stored on the entry) */
		snprintf(out, n, "%s", ents[i].path);
		return;
	}
	if (in_search) {
		*out = 0;
		return;
	}
	if (in_computer) {   /* (a disk: the folder it's mounted on; nothing when it isn't) */
		snprintf(out, n, "%s", i >= 0 && i < nents && i < MAX_VOLUMES ? vol_mount[i] : "");
		return;
	}
	int len = snprintf(out, n, "%s/%s", strcmp(cwd, "/") ? cwd : "", ents[i].name);
	if (len < 0 || (size_t)len >= n)
		*out = 0;
}

/* what tells the entry from the others: its path where there may be two of one name (a search, the Trash) */
const char *entry_key(int i)
{
	return ents[i].path ? ents[i].path : ents[i].name;
}

const char *path_label(const char *path)
{
	const Volume *v = disks_for_path(path);
	if (v && v->mtp && !strcmp(v->mount, path))
		return v->name;
	const char *b = strrchr(path, '/');
	return b && b[1] ? b + 1 : path;
}

/* the folder's name, as shown (the Trash by that name, not "files") */
const char *folder_name(void)
{
	static char title[NAME_MAX + 64];
	if (in_quick)
		return _("Quick access");
	if (in_search) {
		snprintf(title, sizeof title, _("Search Results in %s"), path_label(cwd));
		return title;
	}
	if (in_trash)
		return _("Trash");
	if (in_computer)
		return _("My Computer");
	return path_label(cwd);
}

int selected(int *out, int max)
{
	return ui_list_selected(list, out, max);
}

/* something to paste: files we copied or cut, or whatever another program has on the clipboard (its
 * kind only shows when asked for) */
int can_paste(void)
{
	char **p;
	int cut;
	return !in_trash && !in_computer && !in_search && !fs_busy() && (xsel_clip_mine(&p, &cut) > 0 || xsel_clip_has_owner());
}

void save_prefs(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	static const char *views[] = {"icons", "small", "list", "details", "thumbnails"}, *sorts[] = {"name", "size", "type", "date"};
	config_set(c, "view", "mode", views[default_view]);
	config_set_bool(c, "view", "hidden", show_hidden);
	config_set(c, "view", "sort", sorts[default_sort]);
	config_set_bool(c, "view", "descending", default_desc);
	config_set_bool(c, "view", "pane", show_pane);
	config_set_bool(c, "view", "folders", show_tree);
	config_set_bool(c, "view", "preview", show_preview);
	config_set_int(c, "view", "preview_width", preview_w);
	config_save(c, path);
	config_free(c);
}

static void load_prefs(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	const char *v = config_get(c, "view", "mode", "details"), *s = config_get(c, "view", "sort", "name");
	view = !strcmp(v, "small") ? UI_VIEW_SMALL : !strcmp(v, "list") ? UI_VIEW_LIST : !strcmp(v, "details") ? UI_VIEW_DETAILS
	     : !strcmp(v, "thumbnails") ? UI_VIEW_THUMBS : UI_VIEW_ICONS;
	sort_by = !strcmp(s, "size") ? SORT_SIZE : !strcmp(s, "type") ? SORT_TYPE : !strcmp(s, "date") ? SORT_DATE : SORT_NAME;
	show_hidden = config_bool(c, "view", "hidden", 0);
	sort_desc = config_bool(c, "view", "descending", 0);
	default_view = view, default_sort = sort_by, default_desc = sort_desc;
	show_pane = config_bool(c, "view", "pane", 1);
	show_tree = config_bool(c, "view", "folders", 1);
	show_preview = config_bool(c, "view", "preview", 0);
	preview_w = config_int(c, "view", "preview_width", preview_w);
	preview_w = preview_w < 120 ? 120 : preview_w > 4000 ? 4000 : preview_w;
	config_free(c);
}

/* ---------- layout ---------- */

void layout(UiWindow *uw)
{
	int w = uw->w, h = uw->h;
	ui_place(menubar, 0, 0, w, 20);
	ui_place(toolbar, 0, 21, w, BAND_H);
	int ay = 21 + BAND_H + 1;
	addr_label->x = 6, addr_label->y = ay + 6;
	int sw = w / 4 < 140 ? 140 : w / 4 > 240 ? 240 : w / 4;   /* (the search box: a quarter of the width) */
	int al = font_width(ui_font(0), addr_label->text, -1) + 12;   /* (Enter goes: no Go button, as Windows 7 had it) */
	addr_label->w = al;
	ui_place(addr, 6 + al, ay + 3, w - 6 - al - 6 - sw - 4, 21);
	ui_place(sbox, w - sw - 4, ay + 3, sw, 21);
	int top = ay + ADDR_H + 1, bottom = h - STATUS_H - 1;
	tabbar->hidden = ntabs < 2;
	ui_place(tabbar, 0, top, w, TABS_H);
	if (ntabs >= 2)
		top += TABS_H;
	int pw = show_tree && w >= 520 ? TREE_W : 0, ph = show_pane && bottom - top >= 3 * PANE_H ? PANE_H : 0;
	pane->hidden = !ph;
	tree->hidden = !pw;
	ui_place(tree, 0, top, pw - 2, bottom - top);
	list->x = pw, list->y = top, list->h = bottom - top - ph;
	list->w = preview_layout(pw, top, w - pw, list->h);
	ui_place(pane, pw, bottom - ph, w - pw, ph);
	ui_place(status, 0, h - STATUS_H, w, STATUS_H);
	if (!rename_edit->hidden) {   /* (a resize ends a rename: the box would be in the wrong place) */
		rename_edit->hidden = 1, renaming = -1, list->editing = -1;
		if (uw->focus == rename_edit)
			uw->focus = list;
	}
	folders_tell();
}

/* ---------- loading and moving about ---------- */

static void watch_dir(void)
{
	if (ino < 0)
		return;
	if (ino_wd >= 0)
		inotify_rm_watch(ino, ino_wd);
	ino_wd = -1;
	if (in_computer)   /* (the disks tell when they change: UDisks) */
		return;
	ino_wd = inotify_add_watch(ino, cwd, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE |
	                                         IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);
}

static void reload_later(void *arg)
{
	(void)arg;
	if (renaming >= 0)   /* (not while a name is being typed: after) */
		return;
	struct stat st;
	if (in_computer || (stat(cwd, &st) == 0 && S_ISDIR(st.st_mode))) {
		load(1);
		if (show_tree)
			tree_refresh(cwd);
		return;
	}
	/* the folder itself was deleted or moved away: to the nearest folder above that's still there */
	char up[PATH_MAX];
	snprintf(up, sizeof up, "%s", cwd);
	for (;;) {
		char *slash = strrchr(up, '/');
		if (!slash || slash == up) {
			snprintf(up, sizeof up, "/");
			break;
		}
		*slash = 0;
		if (stat(up, &st) == 0 && S_ISDIR(st.st_mode))
			break;
	}
	navigate(up, 0);
}

static void dir_changed(void *arg)
{
	(void)arg;
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	while (read(ino, buf, sizeof buf) > 0)
		;
	ui_timer_cancel(reload_later, NULL);
	ui_timer(250, reload_later, NULL);   /* (a burst of changes: one reload) */
}

/* View > Thumbnails, and Large Icons as Windows' since Vista: the picture's or the film's own little picture (in a
   frame, or in the icon's place), once it's made */
int shows_thumbs(int v)
{
	return v == UI_VIEW_THUMBS || v == UI_VIEW_ICONS;
}

static const char *thumb_of(int i)
{
	if (!shows_thumbs(view) || in_trash || in_computer || (ents[i].kind != K_IMAGE && ents[i].kind != K_VIDEO))
		return NULL;
	char p[PATH_MAX];
	path_of(i, p, sizeof p);
	return *p ? thumbs_get(p) : NULL;
}

/* every item's picture again: thumbnails, or the icons (only those that change are redrawn) */
void thumb_icons(void)
{
	for (int i = 0; i < nents && i < list->nitems; i++) {
		const char *want = thumb_of(i);
		if (!want)
			want = ents[i].icon;
		const char *now = list->item_icons ? list->item_icons[i] : NULL;
		if (!now != !want || (now && strcmp(now, want)))
			ui_list_set_icon(list, i, want);
	}
}

static int by_name(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* selects the entries with these keys (which it sorts, to look each entry's up: a few thousand selected
 * among a few thousand, a name at a time, held the window up at every change in the folder) */
void select_names(char **names, int n)
{
	if (n < 1)
		return;
	qsort(names, (size_t)n, sizeof *names, by_name);
	for (int k = 0; k < nents; k++) {
		const char *key = entry_key(k);
		if (bsearch(&key, names, (size_t)n, sizeof *names, by_name))
			ui_list_select(list, k, 1);
	}
}

/* reads the folder again; keep_selection: the same ones stay selected, the view where it was */
void load(int keep_selection)
{
	char **was = NULL, focus[PATH_MAX] = "";
	int nwas = 0, scroll = list->scroll, hscroll = list->hscroll;
	if (show_tree)   /* (the Trash's icon: full or empty, as things are thrown away or it's emptied) */
		tree_trash_check();
	if (keep_selection && nents) {
		int sel[MAX_SEL], n = selected(sel, MAX_SEL);
		was = calloc((size_t)(n ? n : 1), sizeof *was);
		for (int i = 0; was && i < n; i++)
			if ((was[nwas] = strdup(entry_key(sel[i]))))
				nwas++;
		if (list->value >= 0 && list->value < nents)
			snprintf(focus, sizeof focus, "%s", entry_key(list->value));
	}
	Entry *fresh;
	int n = in_computer ? list_volumes(&fresh) : in_search ? search_list(&fresh) : in_trash ? fs_trash_list(&fresh) : fs_list(cwd, show_hidden, &fresh);
	if (n < 0) {
		for (int i = 0; i < nwas; i++)
			free(was[i]);
		free(was);
		if (!keep_selection) {
			char msg[PATH_MAX + 128];
			snprintf(msg, sizeof msg, "%s\n\n%s.", cwd, strerror(errno));
			ui_message(_("Explorer"), msg);
		}
		return;
	}
	fs_free(ents, nents);
	ents = fresh;
	nents = n;
	if (!in_computer)   /* (the disks stay in My Computer's order) */
		fs_sort(ents, nents, sort_by, sort_desc);
	char **items = calloc((size_t)(n ? n : 1), sizeof *items);   /* (zeroed: freed below whatever else fails) */
	const char **icons = malloc((size_t)(n ? n : 1) * sizeof *icons);
	for (int i = 0; items && icons && i < n; i++) {
		char size[64] = "", date[64], orig[PATH_MAX] = "";
		const char *third = ents[i].desc;
		if (!ents[i].dir)
			fs_size_text(ents[i].size, size, sizeof size);
		i18n_when(ents[i].mtime, date, sizeof date);
		if (in_computer) {   /* (a disk: its type, its size, and what's free on it) */
			third = ents[i].desc;
			*size = *date = 0;
			if (vol_mounted[i]) {
				disk_size_text(vol_total[i], size, sizeof size);
				disk_size_text(vol_free[i], date, sizeof date);
			}
			size_t len = strlen(ents[i].name) + strlen(size) + strlen(third) + strlen(date) + 4;
			if ((items[i] = malloc(len)))
				snprintf(items[i], len, "%s\t%s\t%s\t%s", ents[i].name, third, size, date);
			icons[i] = ents[i].icon;
			continue;
		}
		if (in_search && ents[i].path) {   /* (a result: the folder it's in, from the one searched) */
			size_t rl = strlen(cwd);
			const char *slash = strrchr(ents[i].path, '/');
			int dl = slash ? (int)(slash - ents[i].path) : 0;
			if (!strncmp(ents[i].path, cwd, rl) && (ents[i].path[rl] == '/' || !ents[i].path[rl]) && dl >= (int)rl) {
				const char *top = path_label(cwd);
				int tl = (int)strnlen(top, NAME_MAX), room = (int)sizeof orig - 1 - tl, rest = dl - (int)rl;
				snprintf(orig, sizeof orig, "%.*s%.*s", tl, top, rest < room ? rest : room, ents[i].path + rl);
			} else
				snprintf(orig, sizeof orig, "%.*s", dl, ents[i].path);
			third = orig;
		}
		if (in_trash) {   /* (the Trash: where each came from, and when it was deleted) */
			char p[PATH_MAX];
			path_of(i, p, sizeof p);
			if (fs_trash_info(p, orig, sizeof orig, date, sizeof date) == 0) {
				char *sl = strrchr(orig, '/');
				if (sl)
					*(sl == orig ? sl + 1 : sl) = 0;
			}
			third = orig;
		}
		if (!in_trash && windows_kind(ents[i].type, ents[i].name) == WIN_EXE) {   /* (its own icon, once read) */
			char p[PATH_MAX];
			path_of(i, p, sizeof p);
			const char *key = *p ? exeicon_get(p) : NULL;
			if (key)
				ents[i].icon = key;
		}
		size_t len = strlen(ents[i].name) + strlen(size) + strlen(third) + strlen(date) + 4;
		items[i] = malloc(len);
		if (items[i])
			snprintf(items[i], len, "%s\t%s\t%s\t%s", ents[i].name, size, third, date);
		const char *thumb = thumb_of(i);
		icons[i] = thumb ? thumb : ents[i].icon;
	}
	if (items && icons) {
		ui_set_items(list, (const char *const *)items, n);
		ui_set_item_icons(list, icons, n);
	}
	for (int i = 0; items && i < n; i++)
		free(items[i]);
	free(items);
	free(icons);
	list->value = -1;
	select_names(was, nwas);   /* the same names selected again */
	for (int i = 0; i < nwas; i++)
		free(was[i]);
	free(was);
	for (int k = 0; *focus && k < nents; k++)
		if (!strcmp(entry_key(k), focus))
			list->value = list->anchor = k;
	if (keep_selection) {
		list->scroll = scroll;
		list->hscroll = hscroll;
	}
	apply_dims();
	list->view = view;
	list->sort_col = sort_by == SORT_NAME ? 0 : sort_by == SORT_SIZE ? 1 : sort_by == SORT_TYPE ? 2 : 3;
	list->sort_desc = sort_desc;
	update_status();
	ui_redraw(win);
}

/* Windows programs' icons came in (read in the background): they take the plain ones' place */
static void exe_icons_arrived(void)
{
	for (int i = 0; i < nents && !in_trash; i++) {
		if (ents[i].icon && ents[i].icon[0] == '#')
			continue;
		if (windows_kind(ents[i].type, ents[i].name) != WIN_EXE)
			continue;
		char p[PATH_MAX];
		path_of(i, p, sizeof p);
		const char *key = *p ? exeicon_get(p) : NULL;
		if (key) {
			ents[i].icon = key;
			ui_list_set_icon(list, i, key);
		}
	}
	ui_damage(pane);
	preview_follow();
}

/* the address box: where it is, with the place's icon before it */
void set_address(const char *text)
{
	ui_set_text(addr, text);
	snprintf(addr->icon_name, sizeof addr->icon_name, "%s", in_computer ? "computer" : in_trash ? "user-trash"
	         : in_quick ? "user-bookmarks" : "folder");
}

void set_title(void)
{
	const char *name = folder_name();
	ui_set_title(win, name);
}

/* the one of that name selected, focused and in view: which it is, or -1 */
int pick_entry(const char *name)
{
	for (int k = 0; k < nents; k++)
		if (!strcmp(ents[k].name, name)) {
			ui_list_select(list, k, 1);
			list->value = list->anchor = k;
			ui_list_show(list, k);
			return k;
		}
	return -1;
}

static void push(char **stack, int *n, const char *path)
{
	if (*n == MAX_HISTORY) {
		free(stack[0]);
		memmove(stack, stack + 1, (MAX_HISTORY - 1) * sizeof *stack);
		(*n)--;
	}
	stack[(*n)++] = strdup(path);
}

/* to another folder; remember: 1 adds where we were to Back (and clears Forward). 0 when we went
 * there (or it was a file, and opened) */
static int is_computer(const char *path)
{
	return !strcmp(path, COMPUTER) || !strcmp(path, "computer:") || !strcmp(path, "computer://") ||
	       !strcasecmp(path, _("My Computer"));
}

/* the folder's columns: a folder's, the Trash's or My Computer's */
void set_columns(int mode)
{
	static int now = -1;
	if (mode == now)
		return;
	now = mode;
	const char *const cols[] = {_("Name"), _("Size"), _("Type"), _("Modified")};
	const char *const tcols[] = {_("Name"), _("Size"), _("Original Location"), _("Date Deleted")};
	const char *const ccols[] = {_("Name"), _("Type"), _("Total Size"), _("Free Space")};
	const char *const scols[] = {_("Name"), _("Size"), _("In Folder"), _("Modified")};
	static const int widths[] = {220, 80, 150, 130}, twidths[] = {200, 80, 200, 130}, cwidths[] = {150, 96, 88, 110};
	static const int right[] = {0, 1, 0, 0}, cright[] = {0, 0, 1, 1};
	ui_list_columns(list, mode == 1 ? tcols : mode == 2 ? ccols : mode == 3 ? scols : cols,
	                mode == 1 || mode == 3 ? twidths : mode == 2 ? cwidths : widths, mode == 2 ? cright : right, 4);
}

int nav_quiet;   /* (another tab shown: its folder isn't gone into) */

int navigate(const char *path, int remember)
{
	char real[PATH_MAX];
	int to_computer = is_computer(path);
	if (fs_is_trash(path))   /* (from the folders pane or the desktop, with nothing deleted at home yet: made, so it
	                            opens and shows what's in the other disks' Trash) */
		fs_trash_make();
	if (to_computer)
		snprintf(real, sizeof real, "%s", COMPUTER);
	else if (!realpath(path, real)) {
		char msg[PATH_MAX + 128];
		snprintf(msg, sizeof msg, _("Explorer can't find '%s'.\n\nCheck the spelling and try again."), path);
		ui_message(_("Explorer"), msg);
		return -1;
	}
	struct stat st;
	if (!to_computer && (stat(real, &st) != 0 || !S_ISDIR(st.st_mode))) {   /* a file: open it */
		explorer_open(real);
		return 0;
	}
	if (!to_computer) {
		DIR *d = opendir(real);
		if (!d) {
			char msg[PATH_MAX + 128];
			snprintf(msg, sizeof msg, _("%s is not accessible.\n\n%s."), real, strerror(errno));
			ui_message(_("Explorer"), msg);
			return -1;
		}
		closedir(d);
	}
	if (remember && *cwd && strcmp(cwd, real)) {
		push(back_hist, &nback, cwd);
		while (nfwd)
			free(fwd_hist[--nfwd]);
	}
	/* (the folder we came up out of stays selected, as Windows did) */
	char from[NAME_MAX + 1] = "";
	size_t rl = strlen(real);
	if (!strncmp(cwd, real, rl) && cwd[rl] == '/' && !strchr(cwd + rl + 1, '/'))
		snprintf(from, sizeof from, "%.*s", NAME_MAX, cwd + rl + 1);
	else if (!strcmp(real, "/") && cwd[0] == '/' && cwd[1] && !strchr(cwd + 1, '/'))
		snprintf(from, sizeof from, "%.*s", NAME_MAX, cwd + 1);
	else if (to_computer && *cwd == '/') {   /* (up out of a disk: that disk selected) */
		const Volume *v = disks_for_path(cwd);
		if (v && !strcmp(v->mount, cwd))
			snprintf(from, sizeof from, "%.*s", NAME_MAX, v->name);
	}
	if (in_search)
		search_end(0);
	if (*cwd && strcmp(cwd, real) && !nav_quiet)   /* (into another folder: Windows' "Start Navigation") */
		sound_event("navigate");
	snprintf(cwd, sizeof cwd, "%s", real);
	if (!to_computer)   /* (the folder's own view, when it has one) */
		views_recall(cwd);
	in_trash = fs_is_trash(cwd);
	in_computer = to_computer;
	set_columns(in_computer ? 2 : in_trash ? 1 : 0);
	*cwd_vol = *cwd_vol_mount = 0;
	if (!in_computer) {   /* (on a removable disk: when it goes, My Computer is shown instead) */
		const Volume *v = disks_for_path(cwd);
		if (v && v->removable) {
			snprintf(cwd_vol, sizeof cwd_vol, "%s", v->obj);
			snprintf(cwd_vol_mount, sizeof cwd_vol_mount, "%s", v->mount);
		}
	}
	set_address(in_computer ? _("My Computer") : cwd);
	set_title();
	search_hint_set();
	if (tabbar)
		ui_damage(tabbar);
	watch_dir();
	if (!in_computer && !in_trash)
		tree_visited(cwd);
	if (show_tree)
		tree_show_path(cwd);
	list->scroll = list->hscroll = 0;
	exeicon_forget_pending();
	thumbs_forget_pending();
	load(0);
	if (*from && pick_entry(from) >= 0) {
		update_status();
		ui_redraw(win);
	}
	folders_tell();
	return 0;
}

/* a result's own folder, with it selected (Windows' "Open file location") */
void open_location(int i)
{
	char p[PATH_MAX];
	path_of(i, p, sizeof p);
	char *slash = strrchr(p, '/');
	if (!*p || !slash)
		return;
	char name[NAME_MAX + 1];
	snprintf(name, sizeof name, "%s", slash + 1);
	*(slash == p ? slash + 1 : slash) = 0;
	if (navigate(p, 1) != 0)
		return;
	ui_list_select_all(list, 0);
	pick_entry(name);
	update_status();
	ui_redraw(win);
}

void go_up(void)
{
	if (in_search) {   /* (up out of the search: the folder searched) */
		search_end(1);
		return;
	}
	if (in_computer)
		return;
	const Volume *v = disks_for_path(cwd);   /* (up from a disk's top, or from /: My Computer, as from C:\) */
	if (disks_ready() && (!strcmp(cwd, "/") || (v && !strcmp(v->mount, cwd)))) {
		navigate(COMPUTER, 1);
		return;
	}
	char up[PATH_MAX];
	snprintf(up, sizeof up, "%s", cwd);
	char *slash = strrchr(up, '/');
	if (!slash || !strcmp(up, "/"))
		return;
	if (slash == up)
		slash[1] = 0;
	else
		*slash = 0;
	navigate(up, 1);
}

void go_back(void)
{
	if (in_search) {   /* (back out of the search: the folder again) */
		search_end(1);
		return;
	}
	if (!nback)
		return;
	char *to = back_hist[--nback];
	push(fwd_hist, &nfwd, cwd);
	if (navigate(to, 0) != 0)   /* (gone: it's dropped from the history, and we stay) */
		free(fwd_hist[--nfwd]);
	free(to);
}

void go_forward(void)
{
	if (!nfwd)
		return;
	char *to = fwd_hist[--nfwd];
	push(back_hist, &nback, cwd);
	if (navigate(to, 0) != 0)
		free(back_hist[--nback]);
	free(to);
}

void open_selected(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	if (in_computer) {
		if (n >= 1)
			open_volume(sel[0]);
		return;
	}
	if (n == 1 && ents[sel[0]].dir) {
		char p[PATH_MAX];
		path_of(sel[0], p, sizeof p);
		navigate(p, 1);
		return;
	}
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		path_of(sel[i], p, sizeof p);
		if (ents[sel[i]].dir) {   /* (several folders: each in a window of its own) */
			char *argv[] = {"deskpad-explorer", p, NULL};
			explorer_launch(argv, NULL);
		} else
			explorer_open(p);
	}
}

/* ---------- the Trash ---------- */

void restore_selected(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), taken = 0, failed = 0;
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		path_of(sel[i], p, sizeof p);
		if (!*p || fs_restore(p) == 0)
			continue;
		if (errno == EEXIST)
			taken++;
		else
			failed++;
	}
	load(1);
	if (taken)
		ui_message(_("Restore"), taken == 1 ? _("There's already a file where it came from: rename or move that one first.")
		                                 : _("Some of them have files where they came from: rename or move those first."));
	else if (failed)
		ui_message(_("Restore"), _("Some of the items couldn't be put back."));
}

static void emptied(int yes, void *arg)
{
	(void)arg;
	if (!yes)
		return;
	if (fs_empty_trash() != 0)
		ui_message(_("Empty Trash"), _("Some of the items couldn't be deleted."));
	else
		sound_event("recycle");
	load(1);
}

void empty_trash(void)
{
	ui_confirm(_("Confirm Multiple File Delete"), _("Are you sure you want to delete all of the items in the Trash?"),
	           "dialog-warning", _("Yes"), _("No"), emptied, NULL);
}

/* ---------- input ---------- */

static void list_changed(Widget *wd)
{
	(void)wd;
	update_status();
	ui_damage(toolbar);
}

static void list_activated(Widget *wd)
{
	(void)wd;
	open_selected();
}

static void header_clicked(Widget *wd, int col)
{
	(void)wd;
	menu_chosen(win, M_S_NAME + (col < 4 ? col : 0));
}

static void address_go(Widget *wd)
{
	(void)wd;
	char p[PATH_MAX];
	const char *t = addr->text, *home = getenv("HOME");
	while (*t == ' ')
		t++;
	if (t[0] == '~' && (t[1] == '/' || !t[1]))
		snprintf(p, sizeof p, "%s%s", home ? home : "", t + 1);
	else if (!strncmp(t, "file://", 7))
		snprintf(p, sizeof p, "%s", t + 7);
	else if (!strncmp(t, "smb://", 6) || !strncmp(t, "sftp://", 7) || !strncmp(t, "ssh://", 6)) {
		char err[256] = "";
		if (network_mount_uri(t, p, sizeof p, err, sizeof err) != 0) {
			ui_message(_("Network Drive"), err[0] ? err : _("Could not mount the network share."));
			return;
		}
	} else
		snprintf(p, sizeof p, "%s", t);
	navigate(p, 1);
	win->focus = list;
}

static void address_escape(Widget *wd)
{
	ui_set_text(wd, in_quick ? _("Quick access") : in_computer ? _("My Computer") : cwd);   /* (back to where we are) */
	win->focus = list;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int ctrl = state & ControlMask, alt = state & Mod1Mask, shift = state & ShiftMask;
	if (ctrl && (sym == XK_Tab || sym == XK_ISO_Left_Tab)) {   /* (the next tab, or with Shift the one before) */
		if (ntabs > 1)
			tab_switch((cur + (shift || sym == XK_ISO_Left_Tab ? ntabs - 1 : 1)) % ntabs);
		return 1;
	}
	if (ctrl && (sym == XK_t || sym == XK_T)) {
		if (shift)
			tab_reopen();
		else
			tab_open(cwd, 1);
		return 1;
	}
	if ((sym == XK_F3 || (ctrl && (sym == XK_f || sym == XK_F || sym == XK_e || sym == XK_E))) && !sbox->disabled) {
		win->focus = sbox;   /* (Windows' keys for the search box) */
		sbox->all_selected = 1;
		ui_redraw(win);
		return 1;
	}
	if (win->focus != rename_edit &&
	    ((alt && (sym == XK_d || sym == XK_D)) || (!ctrl && !alt && !shift && sym == XK_F4))) {
		win->focus = addr;
		addr->all_selected = 1;
		ui_redraw(win);
		return 1;
	}
	if (win->focus != rename_edit && alt && !ctrl && (sym == XK_p || sym == XK_P)) {
		preview_toggle();
		return 1;
	}
	if (win->focus == addr || win->focus == rename_edit || win->focus == sbox) {
		if (sym == XK_F5 && win->focus == addr)
			load(1);
		return sym == XK_F5;   /* (typing goes to the box) */
	}
	if (sym == XK_Escape) {   /* (Explorer isn't a dialog: Escape doesn't close it. In a search: back to the folder) */
		if (in_search)
			search_end(1);
		return 1;
	}
	if ((sym == XK_BackSpace && !alt) || (alt && sym == XK_Up))
		go_up();
	else if (alt && sym == XK_Left)
		go_back();
	else if (alt && sym == XK_Right)
		go_forward();
	else if (alt && (sym == XK_Return || sym == XK_KP_Enter))
		show_properties();
	else if (sym == XK_F2)
		rename_selected();
	else if (sym == XK_F5)
		load(1);
	else if (sym == XK_Delete || sym == XK_KP_Delete)
		do_delete(shift != 0);
	else if (ctrl && shift && (sym == XK_n || sym == XK_N))
		new_folder();
	else if (ctrl && (sym == XK_c || sym == XK_C))
		do_cut_copy(0);
	else if (ctrl && (sym == XK_x || sym == XK_X))
		do_cut_copy(1);
	else if (ctrl && (sym == XK_z || sym == XK_Z))
		undo_do();
	else if (ctrl && (sym == XK_v || sym == XK_V))
		do_paste();
	else if (ctrl && (sym == XK_h || sym == XK_H))
		menu_chosen(win, M_HIDDEN);
	else if (ctrl && (sym == XK_l || sym == XK_L)) {
		win->focus = addr;
		addr->all_selected = 1;
		ui_redraw(win);
	} else if (ctrl && (sym == XK_w || sym == XK_W))
		tab_close(cur);   /* (the last tab: the window) */
	else
		return 0;
	return 1;
}

void tree_picked(const char *path)
{
	if (!strcmp(path, "quick:")) {
		quick_show();
		return;
	}
	if (!strcmp(path, "network:")) {
		menu_chosen(win, M_MAP_DRIVE);
		return;
	}
	if (!strncmp(path, "disk:", 5)) {   /* (a disk not mounted: mounted, then opened) */
		const Volume *v;
		int n = disks_list(&v);
		for (int i = 0; i < n; i++)
			if (!strcmp(v[i].obj, path + 5) && disks_do(&v[i], DISK_MOUNT, disk_opened, (void *)(intptr_t)v[i].mtp) != 0)
				ui_message(_("Explorer"), v[i].mtp ? _("The device couldn't be opened.") : _("The disk couldn't be opened."));
		return;
	}
	if (strcmp(path, cwd))
		navigate(path, 1);
}

static int closing;   /* (put away: gone once the copy ends) */

void close_window(void)
{
	if (!fs_busy()) {
		ui_quit();
		return;
	}
	closing = 1;   /* (the copy stops with the program: its box stays up, to cancel it by) */
	XWithdrawWindow(ui_display(), win->xwin, DefaultScreen(ui_display()));
}

/* a copy or a move ended: the window goes with it now, or comes back, under what's being said of it */
void close_done(int ok)
{
	if (!closing)
		return;
	closing = 0;
	if (ok)
		ui_quit();
	else
		XMapWindow(ui_display(), win->xwin);
}

static void closed(UiWindow *uw)
{
	(void)uw;
	close_window();
}

/* My Computer in Details: the free space as a bar (what's used filled), then the number */
static int draw_cell(Widget *wd, Surface *s, int i, int col, int x, int y, int w, int h)
{
	(void)wd;
	if (!in_computer || col != 3 || i < 0 || i >= nents || !vol_mounted[i] || !vol_total[i] || w < 70)
		return 0;
	int bw = 44, bh = h - 6, bx = x + 6, by = y + 3;
	fill(s->pm, bx, by, bw, bh, C_WINDOW);
	bevel(s->pm, bx, by, bw, bh, BEVEL_THIN_IN);
	double used = (double)(vol_total[i] - vol_free[i]) / (double)vol_total[i];
	int fw = (int)((bw - 2) * used + 0.5);
	fill(s->pm, bx + 1, by + 1, fw, bh - 2, used > 0.9 ? (RGB){200, 0, 0} : C_SELECT);   /* (red: nearly full) */
	char t[64];
	disk_size_text(vol_free[i], t, sizeof t);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, bx + bw + 6, y + (h - font_height(f)) / 2 + font_ascent(f), w - bw - 18, C_TEXT, t);
	return 1;
}

/* the list's stand-in icons (when there's none by an item's name) */
static void draw_list_icon(Widget *wd, Surface *s)
{
	if (wd->value >= 0 && wd->value < nents)
		icons_show(s, ents[wd->value].kind == K_EXEC ? "application-x-executable" : "application-octet-stream", wd->x, wd->y,
		           wd->icon_size);
}

static int pick_result;

static void pick_done(const char *path)
{
	if (path && *path) {
		printf("%s\n", path);
		fflush(stdout);
		pick_result = 0;
	}
	ui_quit();
}

static void pick_saved(const char *path, int type)
{
	(void)type;
	pick_done(path);
}

static int pick_dialog_main(int mode, const char *start, const char *name, const char *title, unsigned long parent)
{
	pick_result = 1;
	if (title && *title)
		file_dialog_set_title(title);
	file_dialog_set_parent(parent);
	if (mode == 0)
		file_browse(NULL, start, NULL, NULL, pick_done);
	else if (mode == 1)
		folder_browse(NULL, start, pick_done);
	else {
		const char *types[1] = {_("All Files (*.*)")};
		const char *exts[1] = {""};
		file_save_as(NULL, start, name ? name : "", types, exts, 1, 0, pick_saved);
	}
	ui_run();
	return pick_result;
}

/* a file or a folder chosen for another program: "--pick-file", "--pick-folder" or "--save-file" [START [NAME]] */
static int pick_main(int argc, char **argv)
{
	int mode = !strcmp(argv[1], "--pick-file") ? 0 : !strcmp(argv[1], "--pick-folder") ? 1 : 2;
	const char *title = NULL, *pos[2] = {NULL, NULL};
	unsigned long parent = 0;
	int np = 0, opts = 1;
	for (int i = 2; i < argc; i++) {
		if (opts && !strcmp(argv[i], "--"))
			opts = 0;
		else if (opts && !strcmp(argv[i], "--title") && i + 1 < argc)
			title = argv[++i];
		else if (opts && !strcmp(argv[i], "--parent") && i + 1 < argc)
			parent = strtoul(argv[++i], NULL, 16);
		else if (np < 2)
			pos[np++] = argv[i];
	}
	return pick_dialog_main(mode, pos[0], pos[1], title, parent);
}

static void window_make(void)
{
	win = ui_window(_("Explorer"), 640, 460, 0);
	ui_window_icon_named(win, "folder");
	win->on_resize = layout;
	win->on_close = closed;
	win->on_overlay = draw_drag_overlay;
	win->on_key = on_key;
	win->alt_keys = "dp";   /* (Alt+D: the address bar, Alt+P: the Preview Pane, as Windows', not access keys) */
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Edit"), _("View"), _("Go"), _("Tools"), _("Help")};
	ui_set_items(menubar, menus, 6);
	menubar->on_change = menubar_clicked;
	toolbar = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	toolbar->draw = draw_toolbar;
	toolbar->event = toolbar_event;
	addr_label = ui_add(win, UI_LABEL, 0, 0, 50, 16, _("Address"));
	addr = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");
	addr->on_activate = address_go;
	addr->on_escape = address_escape;
	addr->lead = 20;
	sbox = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");
	sbox->lead = 18;
	snprintf(sbox->icon_name, sizeof sbox->icon_name, "system-search");
	sbox->on_change = search_typed;
	sbox->on_activate = search_enter;
	sbox->on_escape = search_escape;
	tabbar = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	tabbar->draw = draw_tabbar;
	tabbar->event = tabbar_event;
	tabbar->hidden = 1;
	pane = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	pane->draw = draw_pane;
	tree = tree_create(win, tree_picked);
	tree_set_context(tree_context);
	tree_set_middle(tree_middle);
	list = ui_add(win, UI_LIST, 0, 0, 0, 0, "");
	list->multi = 1;
	list->view = view;
	list->draw = draw_list_icon;
	list->on_change = list_changed;
	list->on_activate = list_activated;
	list->on_context = list_context;
	list->on_header = header_clicked;
	list->on_drag = start_drag;
	list->on_middle = list_middle;
	list->draw_cell = draw_cell;
	set_columns(0);
	preview_create();
	status = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	status->draw = draw_status;
	rename_edit = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");   /* (on top of the list, while renaming) */
	rename_edit->hidden = 1;
	rename_edit->on_activate = rename_enter;
	rename_edit->on_escape = rename_escape;
	rename_edit->on_blur = rename_blur;
	rename_edit->on_change = rename_typed;
	layout(win);
}

/* where it begins: a folder, or a file's, with that selected and those after it */
static void begin_at(const char *start, int argc, char **argv)
{
	char first[PATH_MAX], select_name[NAME_MAX + 1] = "";
	snprintf(first, sizeof first, "%s", start && *start ? start : "/");
	struct stat st;
	if (stat(first, &st) == 0 && !S_ISDIR(st.st_mode)) {   /* a file: its folder, with it selected */
		char *slash = strrchr(first, '/');
		snprintf(select_name, sizeof select_name, "%.*s", NAME_MAX, slash ? slash + 1 : first);
		if (slash)
			*(slash == first ? slash + 1 : slash) = 0;
		else
			snprintf(first, sizeof first, ".");
	}
	navigate(first, 0);
	if (!*cwd) {   /* (couldn't open it: home, then the root) */
		navigate(getenv("HOME") ? getenv("HOME") : "/", 0);
		if (!*cwd)
			navigate("/", 0);
	}
	if (*select_name)
		pick_entry(select_name);
	win->focus = list;
	for (int i = 2; *select_name && i < argc; i++) {   /* (the others, selected too: "Show in Folder" with several) */
		const char *b = strrchr(argv[i], '/');
		for (int k = 0; k < nents; k++)
			if (!strcmp(ents[k].name, b ? b + 1 : argv[i]))
				ui_list_select(list, k, 1);
	}
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	int again = argc > 1 && !strcmp(argv[1], "--restore");
	if (again) {   /* (a window of the last session's, from here on) */
		if (!restore_main())
			return 0;
		argc = 1;
	}
	ui_set_class("deskpad-explorer");
	if (ui_init()) {
		fprintf(stderr, "deskpad-explorer: can't open the display\n");
		return 1;
	}
	if (argc > 1 && !strcmp(argv[1], "--desktop"))
		return desktop_main();
	if (argc > 1 && (!strcmp(argv[1], "--pick-file") || !strcmp(argv[1], "--pick-folder") || !strcmp(argv[1], "--save-file")))
		return pick_main(argc, argv);
	if (argc > 2 && !strcmp(argv[1], "--properties"))   /* (files of one folder: their Properties alone) */
		props_only = 1, argv++, argc--;
	load_prefs();
	options_load();
	exeicon_init(exe_icons_arrived);
	thumbs_init(thumb_icons);
	title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	if (!title_font)
		title_font = ui_font(1);
	window_make();
	tree_set_hidden(show_hidden);
	if (disks_init(disks_changed) == 0)
		disks_changed();
	xsel_init(win->xwin, &xsel_hooks, more_events);
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino >= 0)
		ui_watch(ino, dir_changed, NULL);
	begin_at(again ? restore_first() : argc > 1 ? argv[1] : getenv("HOME"), argc, argv);
	update_status();
	if (props_only) {
		show_properties();
		if (!props)
			return 1;
	} else {
		if (again)
			restore_place();
		ui_show(win);
		if (again)
			restore_shown();
	}
	ui_run();
	xsel_handoff();
	return 0;
}
