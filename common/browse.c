/* Open, Save As, and Browse for Folder: the file dialog shared by Deskpad's programs and the XDG Desktop Portal,
 * laid out as Explorer is: its toolbar band (Back, Forward, Up | New folder | Views), the address and a search box
 * (through the folder's subfolders, or everywhere), the folder tree (Folders | History) beside the files, then the
 * name (with names already there suggested as it's typed), the type, and Save or Open. Also: New Folder with inline
 * rename, the views (Large Icons, Small Icons, List, Details with sortable columns), Show Hidden Files, a
 * right-click menu (Open, New Folder, Rename, Delete to Trash), keyboard shortcuts, and a resizable layout. */
#include "browse_internal.h"
#include "toolband.h"
#include "config.h"
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

UiWindow *b_win;
Widget *b_in_lbl, *b_path, *b_toolbar, *b_tree, *b_list, *b_search, *b_sbar, *b_enc_lbl, *b_enc;
int b_searching, b_search_all;
char b_search_q[256];
Widget *b_name_lbl, *b_name, *b_type_lbl, *b_type, *b_ok, *b_cancel, *b_rename, *b_ac;

char b_dir[1024];
BrowseEntry *b_ents;
int b_n;

int b_save, b_folder;
int b_view = UI_VIEW_DETAILS;
int b_hidden;
int b_sort_col, b_sort_desc;

/* copied extension filters (so caller stack arrays are always safe) */
static char b_open_exts_buf[MAX_EXTS][24];
const char *b_open_exts[MAX_EXTS + 1];
int b_has_open_exts;
int b_open_all;   /* 1 when "All Files (*.*)" is selected in Open dialog */
char b_glob[128]; /* optional user-typed wildcard filter (e.g. "*.png") */

char b_save_exts[16][16];
const char *b_filter[2];
const char *const *b_exts;
const char *b_default_icon;
static char b_custom_title[256];

void (*b_picked)(const char *path);
void (*b_saved)(const char *path, int type);
static UiWindow *b_owner;

/* navigation history */
char b_hist[MAX_HIST][1024];
int b_hist_n, b_hist_pos;

/* the caller's own choice under the type (Notepad's Encoding): for the next dialog, and what was chosen in it */
static char choice_label[64], choice_items[8][64];
static int choice_n, choice_value;

/* toolbar hover/press state */
int b_tb_hover = -1, b_tb_press = -1;

/* inline rename & delete state */
int b_rename_idx = -1;
char b_del_path[2048];
char b_replace_path[2048];
int b_ac_idx[AC_MAX];
int b_ac_n;
int b_ac_sel = -1;
int b_ac_suppress;

void file_dialog_set_title(const char *title)
{
	snprintf(b_custom_title, sizeof b_custom_title, "%s", title ? title : "");
}

static int b_many;   /* (the next one's: file_dialog_set_many) */

void file_dialog_set_many(void) { b_many = 1; }

/* (the dialog's shown for another program, the portal's caller: that window is the one it belongs to) */
static Window b_foreign_owner;

void file_dialog_set_parent(unsigned long xwin)
{
	b_foreign_owner = (Window)xwin;
}

static void belongs_to(UiWindow *owner)
{
	Window w = owner ? owner->xwin : b_foreign_owner;
	if (w)
		XSetTransientForHint(ui_display(), b_win->xwin, w);
	b_foreign_owner = None;
}

int file_has_ext(const char *name, const char *const *exts)
{
	if (!exts)
		return 1;
	const char *e = strrchr(name, '.');
	for (int i = 0; e && exts[i]; i++)
		if (!strcasecmp(e, exts[i]))
			return 1;
	return 0;
}

static void prefs_load(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int v = config_int(c, "file_dialog", "view", UI_VIEW_DETAILS);
	if (v != UI_VIEW_ICONS && v != UI_VIEW_SMALL && v != UI_VIEW_LIST && v != UI_VIEW_DETAILS)
		v = UI_VIEW_DETAILS;
	b_view = v;
	b_hidden = config_bool(c, "file_dialog", "hidden", 0);
	config_free(c);
}

void b_prefs_save(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_int(c, "file_dialog", "view", b_view);
	config_set_bool(c, "file_dialog", "hidden", b_hidden);
	config_save(c, path);
	config_free(c);
}

void b_entries_free(void)
{
	for (int i = 0; i < b_n; i++) {
		free(b_ents[i].name);
		free(b_ents[i].path);
		free(b_ents[i].dev);
	}
	free(b_ents);
	b_ents = NULL, b_n = 0;
}

static void browse_gone(UiWindow *uw)
{
	(void)uw;
	b_mount_stop();
	b_win = NULL;
	b_picked = NULL;
	b_saved = NULL;
	b_save = b_folder = 0;
	b_rename_idx = -1;
	b_ac = NULL;
	b_ac_n = 0;
	b_ac_sel = -1;
	b_ac_suppress = 0;
	b_glob[0] = 0;
	b_custom_title[0] = 0;
	b_tb_hover = b_tb_press = -1;
	if (b_enc)
		choice_value = b_enc->value;
	choice_n = 0;
	b_searching = b_search_all = 0;
	b_search_q[0] = 0;
	b_list = b_search = b_sbar = b_enc = b_enc_lbl = NULL;
	b_tree_free();
	b_entries_free();
}

void file_dialog_set_choice(const char *label, const char *const *items, int n, int value)
{
	snprintf(choice_label, sizeof choice_label, "%s", label ? label : "");
	choice_n = n < 0 ? 0 : n > 8 ? 8 : n;
	for (int i = 0; i < choice_n; i++)
		snprintf(choice_items[i], sizeof choice_items[i], "%s", items[i]);
	choice_value = value >= 0 && value < choice_n ? value : 0;
}

int file_dialog_choice(void)
{
	return b_enc ? b_enc->value : choice_value;
}

/* ---------- layout ---------- */

#define SBAR_H 24   /* (the search's line over the results) */

static void browse_layout(UiWindow *uw)
{
	b_ac_hide();
	int W = uw->w, H = uw->h;
	b_toolbar->x = 0, b_toolbar->y = 0, b_toolbar->w = W, b_toolbar->h = BAND_H;

	int ay = BAND_H + 4, in_w = ui_text_w(b_in_lbl->text, 0) + 8;
	b_in_lbl->x = 8, b_in_lbl->y = ay + 3, b_in_lbl->w = in_w, b_in_lbl->h = 16;
	int sw = W / 4 < 150 ? 150 : W / 4 > 230 ? 230 : W / 4;
	b_search->x = W - 8 - sw, b_search->y = ay, b_search->w = sw, b_search->h = 21;
	b_path->x = 8 + in_w, b_path->y = ay, b_path->w = b_search->x - 6 - b_path->x, b_path->h = 21;

	int bottom_h = (b_type ? 60 : 32) + (b_enc ? 27 : 0) + 12, top = ay + 27;
	int tree_w = W >= 560 ? 190 : 0;
	b_tree->hidden = !tree_w;
	b_tree->x = 8, b_tree->y = top, b_tree->w = tree_w - 2, b_tree->h = H - top - bottom_h;
	int rx = 8 + tree_w, rw = W - rx - 8, sb = b_searching ? SBAR_H : 0;
	b_sbar->hidden = !b_searching;
	b_sbar->x = rx, b_sbar->y = top, b_sbar->w = rw, b_sbar->h = SBAR_H;
	b_list->x = rx, b_list->y = top + sb, b_list->w = rw, b_list->h = H - top - bottom_h - sb;

	/* the Name column takes what the others leave */
	int other = 0;
	for (int c = 1; c < b_list->ncols; c++)
		other += b_list->col_w[c];
	int name_w = rw - other - UI_SCROLL_W - 8;
	b_list->col_w[0] = name_w < 120 ? 120 : name_w;

	int bw = ui_text_w(b_ok->text, 0) + 22, cw = ui_text_w(b_cancel->text, 0) + 22;
	bw = cw > bw ? cw : bw;
	bw = bw < 84 ? 84 : bw;
	int flw = ui_text_w(b_name_lbl->text, 0) + 10;
	if (b_type_lbl && ui_text_w(b_type_lbl->text, 0) + 10 > flw)
		flw = ui_text_w(b_type_lbl->text, 0) + 10;
	if (flw < 80)
		flw = 80;
	int lx = 14, ex = lx + flw, ew = W - 8 - bw - 8 - ex, y1 = H - bottom_h + 10;
	b_name_lbl->x = lx, b_name_lbl->y = y1 + 3, b_name_lbl->w = flw - 4, b_name_lbl->h = 16;
	b_name->x = ex, b_name->y = y1, b_name->w = ew, b_name->h = 21;
	b_ok->x = W - 8 - bw, b_ok->y = y1 - 1, b_ok->w = bw, b_ok->h = 23;
	if (b_type && b_type_lbl) {
		int y2 = y1 + 28;
		b_type_lbl->x = lx, b_type_lbl->y = y2 + 3, b_type_lbl->w = flw - 4, b_type_lbl->h = 16;
		b_type->x = ex, b_type->y = y2, b_type->w = ew, b_type->h = 21;
		b_cancel->x = W - 8 - bw, b_cancel->y = y2 - 1, b_cancel->w = bw, b_cancel->h = 23;
		if (b_enc && b_enc_lbl) {   /* (under the type, its label beside it, as Notepad's Save As had it) */
			int y3 = y2 + 27, elw = ui_text_w(b_enc_lbl->text, 0) + 8;
			b_enc_lbl->x = ex, b_enc_lbl->y = y3 + 3, b_enc_lbl->w = elw, b_enc_lbl->h = 16;
			b_enc->x = ex + elw, b_enc->y = y3, b_enc->w = ew - elw < 160 ? ew - elw : 160, b_enc->h = 21;
		}
	} else {   /* (Browse for Folder: Cancel beside OK) */
		b_name->w = W - 8 - bw * 2 - 14 - ex;
		if (b_name->w < 80)
			b_name->w = 80;
		b_ok->x = W - 8 - bw * 2 - 6;
		b_cancel->x = W - 8 - bw, b_cancel->y = y1 - 1, b_cancel->w = bw, b_cancel->h = 23;
	}
}

/* ---------- shared dialog setup ---------- */

/* Where a program's dialogs last picked or saved a file: [dialogs] in deskpad.conf, the program's name = the
 * folder. A dialog asked to open nowhere in particular (no folder given, or the home folder or Documents, which
 * is where programs start out) opens there, so the folder worked in yesterday is the one shown today; a program
 * that asks for a folder of its own (the one its document is in) gets it. */
void b_remember_dir(const char *file)
{
	char path[1024], dir[2048];
	snprintf(dir, sizeof dir, "%s", file);
	char *slash = strrchr(dir, '/');
	if (!slash || !*ui_class())
		return;
	slash[slash == dir ? 1 : 0] = 0;
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	if (strcmp(config_get(c, "dialogs", ui_class(), ""), dir)) {
		config_set(c, "dialogs", ui_class(), dir);
		config_save(c, path);
	}
	config_free(c);
}

static int nowhere_in_particular(const char *start)
{
	char docs[1024], tmp[1024];
	const char *home = getenv("HOME");
	if (!start || !*start)
		return 1;
	b_expand_tilde(start, tmp, sizeof tmp);
	b_norm_path(tmp);
	if (home && !strcmp(tmp, home))
		return 1;
	return config_user_dir("DOCUMENTS", "Documents", docs, sizeof docs) && !strcmp(tmp, docs);
}

static void start_dir(const char *start)
{
	struct stat st;
	char tmp[1024], last[1024] = "";
	if (nowhere_in_particular(start)) {
		char path[1024];
		config_path(path, sizeof path, "deskpad.conf");
		Config *c = config_load(path);
		snprintf(last, sizeof last, "%s", config_get(c, "dialogs", ui_class(), ""));
		config_free(c);
		if (*last && stat(last, &st) == 0 && S_ISDIR(st.st_mode) && access(last, R_OK) == 0)
			start = last;
	}
	if (start && *start) {
		b_expand_tilde(start, tmp, sizeof tmp);
		if (stat(tmp, &st) == 0 && !S_ISDIR(st.st_mode)) {
			char *sl = strrchr(tmp, '/');
			if (sl && sl != tmp)
				*sl = 0;
			else if (sl == tmp)
				tmp[1] = 0;
		}
		if (stat(tmp, &st) == 0 && S_ISDIR(st.st_mode) && access(tmp, R_OK) == 0) {
			b_norm_path(tmp);
			snprintf(b_dir, sizeof b_dir, "%s", tmp);
			return;
		}
	}
	const char *home = getenv("HOME");
	snprintf(b_dir, sizeof b_dir, "%s", home && *home ? home : "/");
}

static UiWindow *create_dialog(UiWindow *owner, const char *def_title, int save, int folder)
{
	const char *title = *b_custom_title ? b_custom_title : def_title;
	int W = 760, H = 520;
	UiWindow *uw = ui_window(title, W, H, 0);
	b_custom_title[0] = 0;
	if (!uw)
		return NULL;
	XSizeHints sh = {.flags = PMinSize, .min_width = 520, .min_height = 380};
	ui_set_size_hints(uw, &sh);

	prefs_load();
	b_hist_n = b_hist_pos = 0;
	b_sort_col = 0, b_sort_desc = 0;
	b_glob[0] = 0;
	b_rename_idx = -1;
	b_tb_hover = b_tb_press = -1;
	b_searching = b_search_all = 0;
	b_search_q[0] = 0;
	b_save = save, b_folder = folder, b_owner = owner;

	uw->on_destroy = browse_gone;
	uw->on_resize = browse_layout;
	uw->on_key = b_on_key;

	b_toolbar = ui_add(uw, UI_CUSTOM, 0, 0, W, BAND_H, "");
	b_toolbar->draw = b_draw_toolbar;
	b_toolbar->event = b_tb_event;

	b_in_lbl = ui_add(uw, UI_LABEL, 0, 0, 60, 16, _("Address"));
	b_path = ui_add(uw, UI_EDIT, 0, 0, 200, 21, "");
	b_path->on_activate = b_path_entered;
	b_path->lead = 20;
	snprintf(b_path->icon_name, sizeof b_path->icon_name, "folder");
	b_search = ui_add(uw, UI_EDIT, 0, 0, 200, 21, "");
	b_search->lead = 18;
	snprintf(b_search->icon_name, sizeof b_search->icon_name, "system-search");
	b_search->on_change = b_search_typed;
	b_search->on_activate = b_search_enter;
	b_search->on_escape = b_search_escape;

	b_tree = b_tree_create(uw);
	b_sbar = ui_add(uw, UI_CUSTOM, 0, 0, 200, 24, "");
	b_sbar->draw = b_draw_sbar;
	b_sbar->event = b_sbar_event;
	b_sbar->hidden = 1;

	b_list = ui_add(uw, UI_LIST, 0, 0, 400, 300, "");
	b_list->view = b_view;
	b_list->full_row = 1;
	b_set_columns(0);
	b_list->on_activate = b_open_item;
	b_list->on_change = b_item_chosen;
	b_list->on_header = b_header_clicked;
	b_list->on_context = b_list_context;

	b_name_lbl = ui_add(uw, UI_LABEL, 0, 0, 80, 16, folder ? _("Folder:") : _("File name:"));
	b_name = ui_add(uw, UI_EDIT, 0, 0, 200, 21, "");
	b_name->on_activate = save ? b_save_clicked : b_ok_clicked;
	b_name->on_change = b_name_changed;
	b_name->on_blur = b_name_blur;

	b_ok = ui_add(uw, UI_BUTTON, 0, 0, 80, 23, save ? _("Save") : folder ? _("OK") : _("Open"));
	b_ok->is_default = 1;
	b_ok->on_change = save ? b_save_clicked : b_ok_clicked;

	if (!folder) {
		b_type_lbl = ui_add(uw, UI_LABEL, 0, 0, 80, 16, save ? _("Save as type:") : _("Files of type:"));
		b_type = ui_add(uw, UI_COMBO, 0, 0, 200, 21, "");
		b_type->on_change = b_type_changed;
	} else {
		b_type_lbl = NULL;
		b_type = NULL;
	}
	b_enc_lbl = b_enc = NULL;
	if (save && choice_n) {   /* (the caller's choice: Notepad's Encoding) */
		b_enc_lbl = ui_add(uw, UI_LABEL, 0, 0, 80, 16, choice_label);
		b_enc = ui_add(uw, UI_COMBO, 0, 0, 160, 21, "");
		const char *items[8];
		for (int i = 0; i < choice_n; i++)
			items[i] = choice_items[i];
		ui_set_items(b_enc, items, choice_n);
		b_enc->value = choice_value;
	}

	b_cancel = ui_add(uw, UI_BUTTON, 0, 0, 80, 23, _("Cancel"));
	b_cancel->is_cancel = 1;
	b_cancel->on_change = b_cancel_clicked;

	/* inline rename edit overlay */
	b_rename = ui_add(uw, UI_EDIT, 0, 0, 140, 21, "");
	b_rename->hidden = 1;
	b_rename->on_activate = b_rename_enter;
	b_rename->on_escape = b_rename_escape;
	b_rename->on_blur = b_rename_blur;

	/* filename autocomplete popup (added last so it renders and hit-tests above b_list) */
	b_ac = ui_add(uw, UI_CUSTOM, 0, 0, 200, 20, "");
	b_ac->hidden = 1;
	b_ac->draw = b_draw_ac;
	b_ac->event = b_ac_event;

	return uw;
}

/* ---------- public entry points ---------- */

void file_save_as(UiWindow *owner, const char *start, const char *name, const char *const *types,
                  const char *const *exts, int ntypes, int type, void (*cb)(const char *path, int type))
{
	if (b_win) {
		XRaiseWindow(ui_display(), b_win->xwin);
		return;
	}
	b_win = create_dialog(owner, _("Save As"), 1, 0);
	if (!b_win)
		return;
	b_saved = cb;
	b_picked = NULL;
	b_default_icon = "text-x-generic";
	b_has_open_exts = 0;
	if (ntypes > 16)
		ntypes = 16;
	for (int i = 0; i < ntypes; i++)
		snprintf(b_save_exts[i], sizeof b_save_exts[i], "%s", exts[i] ? exts[i] : "");
	ui_set_items(b_type, types, ntypes);
	b_type->value = type >= 0 && type < ntypes ? type : 0;
	b_filter[0] = (b_type->value < ntypes && *b_save_exts[b_type->value]) ? b_save_exts[b_type->value] : NULL;
	b_filter[1] = NULL;
	b_exts = b_filter[0] ? b_filter : NULL;

	ui_set_text(b_name, name ? name : "");
	browse_layout(b_win);
	start_dir(start);
	b_navigate_to(b_dir, 1);

	b_win->focus = b_name;
	const char *dot = name ? strrchr(name, '.') : NULL;
	if (dot && dot != name)
		ui_edit_select(b_name, 0, (int)(dot - name));
	else
		b_name->all_selected = 1;

	belongs_to(owner);
	ui_show(b_win);
}

static void browse_open(UiWindow *owner, const char *title, const char *start, const char *const *exts,
                        const char *icon, int folder, void (*picked)(const char *path))
{
	if (b_win) {
		XRaiseWindow(ui_display(), b_win->xwin);
		b_many = 0;
		return;
	}
	b_win = create_dialog(owner, title, 0, folder);
	if (!b_win) {
		b_many = 0;
		return;
	}
	b_list->multi = b_many && !folder;
	b_many = 0;
	b_picked = picked;
	b_saved = NULL;
	b_default_icon = icon ? icon : "text-x-generic";
	b_has_open_exts = 0;
	b_open_all = 0;
	if (exts && !folder) {
		int k = 0;
		for (; exts[k] && k < MAX_EXTS; k++) {
			snprintf(b_open_exts_buf[k], sizeof b_open_exts_buf[k], "%s", exts[k]);
			b_open_exts[k] = b_open_exts_buf[k];
		}
		b_open_exts[k] = NULL;
		b_has_open_exts = k > 0;
	}
	if (!folder && b_type) {
		if (b_has_open_exts) {
			char sup[256];
			int r = snprintf(sup, sizeof sup - 2, "%s (", _("Supported Files"));
			size_t o = r > 0 ? ((size_t)r < sizeof sup - 2 ? (size_t)r : sizeof sup - 3) : 0;
			for (int k = 0; b_open_exts[k] && o + 8 < sizeof sup; k++) {
				if (k > 0) {
					r = snprintf(sup + o, sizeof sup - 2 - o, "; ");
					if (r > 0 && (size_t)r < sizeof sup - 2 - o)
						o += (size_t)r;
					else
						break;
				}
				if (k >= 5) {
					r = snprintf(sup + o, sizeof sup - 2 - o, "...");
					if (r > 0 && (size_t)r < sizeof sup - 2 - o)
						o += (size_t)r;
					break;
				}
				r = snprintf(sup + o, sizeof sup - 2 - o, "*%s", b_open_exts[k]);
				if (r > 0 && (size_t)r < sizeof sup - 2 - o)
					o += (size_t)r;
				else
					break;
			}
			snprintf(sup + o, sizeof sup - o, ")");
			const char *const items[] = {sup, _("All Files (*.*)")};
			ui_set_items(b_type, items, 2);
			b_type->value = 0;
		} else {
			const char *const items[] = {_("All Files (*.*)")};
			ui_set_items(b_type, items, 1);
			b_type->value = 0;
			b_open_all = 1;
		}
	}

	browse_layout(b_win);
	start_dir(start);
	b_navigate_to(b_dir, 1);
	b_win->focus = b_list;

	belongs_to(owner);
	ui_show(b_win);
}

void file_browse(UiWindow *owner, const char *start, const char *const *exts, const char *icon,
                 void (*picked)(const char *path))
{
	browse_open(owner, _("Open"), start, exts, icon, 0, picked);
}

void folder_browse(UiWindow *owner, const char *start, void (*picked)(const char *path))
{
	browse_open(owner, _("Browse for Folder"), start, NULL, "folder", 1, picked);
}

int file_dialog_open(void)
{
	return b_win != NULL;
}

void file_browse_close(UiWindow *owner)
{
	if (b_win && b_owner == owner)
		ui_close(b_win);
}
