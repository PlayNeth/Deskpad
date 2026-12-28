/* The desktop's icons (deskpad-explorer --desktop: Deskpad starts it), as Windows 2000's: My Documents,
 * My Computer and the Recycle Bin, then what's in the Desktop folder, launchers (.desktop files) by their
 * names and icons, shortcuts (links) with the arrow on them.
 *   Icons go where they're put (kept in ~/.config/deskpad/desktop-icons), lined up on a grid unless Align to
 *   Grid is off; Auto Arrange keeps them in columns from the top left, as Windows did; Arrange Icons sorts them
 *   once, by name, type, size or date.
 *   Clicking, Ctrl+click, dragging a box around them; Enter, the arrows, Delete, F2, F5, Ctrl+A/C/X/V, typing a
 *   name's first letters. Dragging them moves them, or into a folder, onto the Recycle Bin, onto a program's
 *   shortcut (opened with it), or out to Explorer; files dropped here from elsewhere land where they're dropped.
 *   The right-click menus: the desktop's (Arrange Icons, Line Up Icons, Refresh, Paste, Paste Shortcut, New,
 *   Properties: Display Properties) and each icon's (Open, Explore, Open With, Cut, Copy, Create Shortcut,
 *   Delete, Rename, Properties; Empty Recycle Bin).
 * The window is the screen's size, of the desktop's type: Deskpad keeps it under every window. It draws the
 * wallpaper Deskpad publishes (_XROOTPMAP_ID) under the icons. deskpad.conf [desktop]: icons (shown at all),
 * show_documents, show_computer, show_trash, auto_arrange, align_to_grid. */
#define _GNU_SOURCE
#include "desktop_internal.h"
#include "util.h"

#include <X11/Xatom.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

Display *desk_dpy;
Window desk_root;
UiWindow *desk_win;
Widget *desk_canvas, *desk_edit;
Item desk_items[MAX_ITEMS];
int desk_nitems, desk_focus = -1, desk_scr_w, desk_scr_h;
char desk_dir[PATH_MAX], desk_trash_files[PATH_MAX + 8];
int desk_ino = -1, desk_trash_full;
Atom desk_a_rootpm, desk_a_workarea, desk_a_me;
Pixmap desk_rootpm;
int desk_wa_x, desk_wa_y, desk_wa_w, desk_wa_h;

struct DeskCfg desk_cfg;
Picture desk_tint;   /* (the selection's blue, half see-through: over a selected icon) */
Picture desk_ghost_alpha;   /* (~53% alpha mask: dragged icons drawn translucent) */

/* pressing, dragging, the box */
int desk_press_x, desk_press_y, desk_pressing, desk_moving, desk_banding, desk_band_x, desk_band_y, desk_ghost_dx, desk_ghost_dy, desk_ghosts;
int desk_drop_target = -1;   /* (a folder, app shortcut, or Recycle Bin lit as a drop target) */
Time desk_last_click;
int desk_last_click_item = -1;
int desk_renaming = -1;
char desk_rename_name[NAME_MAX + 1];

struct DeskPending desk_pending[64];
int desk_npending;
char desk_typed[64];
long desk_typed_at;

/* ---------- where things are ---------- */

void desk_item_path(const Item *it, char *out, size_t n)
{
	out[0] = 0;
	if (it->kind == D_FILE)
		snprintf(out, n, "%s/%s", desk_dir, it->name);
	else if (it->kind == D_DOCS && !config_user_dir("DOCUMENTS", "Documents", out, n))
		out[0] = 0;
	else if (it->kind == D_TRASH)
		snprintf(out, n, "%s", desk_trash_files);
}

static void positions_path(char *out, size_t n)
{
	config_path(out, n, "desktop-icons");
}

void desk_settings(void)
{
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	desk_cfg.icons = config_bool(c, "desktop", "icons", 1);
	desk_cfg.docs = config_bool(c, "desktop", "show_documents", 1);
	desk_cfg.computer = config_bool(c, "desktop", "show_computer", 1);
	desk_cfg.trash = config_bool(c, "desktop", "show_trash", 1);
	desk_cfg.auto_arrange = config_bool(c, "desktop", "auto_arrange", 0);
	desk_cfg.grid = config_bool(c, "desktop", "align_to_grid", 1);
	config_free(c);
}

void desk_setting_set(const char *key, int v)
{
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "desktop", key, v);
	if (config_save(c, path) != 0)
		ui_message(_("Desktop"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	config_free(c);
}

/* the work area (the screen less the taskbar), as the window manager says */
static void workarea(void)
{
	desk_wa_x = 0, desk_wa_y = 0, desk_wa_w = desk_scr_w, desk_wa_h = desk_scr_h;
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(desk_dpy, desk_root, desk_a_workarea, 0, 4, False, XA_CARDINAL, &type, &fmt, &n, &after,
	                       &data) == Success &&
	    data && fmt == 32 && n >= 4) {
		long *v = (long *)data;   /* (the screen's pixels: made logical) */
		int x = dlx((int)v[0]), y = dlx((int)v[1]), w = dlx((int)(v[0] + v[2])) - x, h = dlx((int)(v[1] + v[3])) - y;
		if (w > CELL_W && h > CELL_H)
			desk_wa_x = x, desk_wa_y = y, desk_wa_w = w, desk_wa_h = h;
	}
	if (data)
		XFree(data);
}

static int cols(void)
{
	int c = (desk_wa_w - 4) / CELL_W;
	return c > 0 ? c : 1;
}

static int rows(void)
{
	int r = (desk_wa_h - 4) / CELL_H;
	return r > 0 ? r : 1;
}

static void slot_xy(int slot, int *x, int *y)   /* (column by column, from the top left: Windows' order) */
{
	*x = desk_wa_x + 2 + slot / rows() * CELL_W;
	*y = desk_wa_y + 4 + slot % rows() * CELL_H;
}

/* is a cell taken (by a placed icon other than `skip`)? */
int desk_taken(int x, int y, int skip)
{
	for (int i = 0; i < desk_nitems; i++)
		if (i != skip && desk_items[i].placed && abs(desk_items[i].x - x) < CELL_W / 2 &&
		    abs(desk_items[i].y - y) < CELL_H / 2)
			return 1;
	return 0;
}

/* the free grid cell nearest a place (or the first free one, for -1) */
void desk_free_slot(int want_x, int want_y, int skip, int *x, int *y)
{
	int total = cols() * rows(), best = -1;
	long best_d = 0;
	for (int s = 0; s < total; s++) {
		int sx, sy;
		slot_xy(s, &sx, &sy);
		if (desk_taken(sx, sy, skip))
			continue;
		long d = want_x < 0 ? s : (long)(sx - want_x) * (sx - want_x) + (long)(sy - want_y) * (sy - want_y);
		if (best < 0 || d < best_d)
			best = s, best_d = d;
	}
	if (best < 0)   /* (the screen's full: piled up at the end) */
		best = total - 1;
	slot_xy(best, x, y);
}

void desk_save_positions(void)
{
	char path[PATH_MAX];
	Saving s;
	positions_path(path, sizeof path);
	if (save_open(&s, path) != 0)
		return;
	/* (relative to the work area: the taskbar moving doesn't move them) */
	for (int i = 0; i < desk_nitems; i++)
		if (desk_items[i].placed)
			fprintf(s.f, "%d %d %s\n", desk_items[i].x - desk_wa_x, desk_items[i].y - desk_wa_y, desk_items[i].name);
	save_close(&s);
}

static void load_positions(void)
{
	char path[PATH_MAX], line[PATH_MAX + 64];
	positions_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f)) {
		int x, y, off = 0;
		line[strcspn(line, "\n")] = 0;
		if (sscanf(line, "%d %d %n", &x, &y, &off) < 2 || !off)
			continue;
		for (int i = 0; i < desk_nitems; i++)
			if (!desk_items[i].placed && !strcmp(desk_items[i].name, line + off)) {
				desk_items[i].x = x + desk_wa_x, desk_items[i].y = y + desk_wa_y;
				desk_items[i].placed = 1;
				/* (off the screen now, a smaller one: placed again below) */
				if (desk_items[i].x > desk_wa_x + desk_wa_w - CELL_W / 2 ||
				    desk_items[i].y > desk_wa_y + desk_wa_h - CELL_H / 2 || desk_items[i].x < desk_wa_x - CELL_W / 2 ||
				    desk_items[i].y < desk_wa_y - CELL_H / 2)
					desk_items[i].placed = 0;
			}
	}
	if (f)
		fclose(f);
}

/* ---------- the icons ---------- */

int desk_sort_key;   /* (SORT_*: Arrange Icons' last) */

static int by_key(const void *a, const void *b)
{
	const Item *x = a, *y = b;
	if (x->kind != y->kind)   /* (the special ones first, in their order; then folders, then files) */
		return x->kind - y->kind;
	if (x->dir != y->dir)
		return y->dir - x->dir;
	int c = 0;
	if (desk_sort_key == SORT_TYPE)
		c = strcmp(x->type, y->type);
	else if (desk_sort_key == SORT_SIZE)
		c = x->size < y->size ? -1 : x->size > y->size;
	else if (desk_sort_key == SORT_DATE)
		c = x->mtime < y->mtime ? 1 : x->mtime > y->mtime ? -1 : 0;   /* (the newest first) */
	return c ? c : i18n_collate(x->label, y->label);
}

void desk_arrange(int by)
{
	desk_sort_key = by;
	qsort(desk_items, (size_t)desk_nitems, sizeof *desk_items, by_key);
	for (int i = 0; i < desk_nitems; i++) {
		slot_xy(i, &desk_items[i].x, &desk_items[i].y);
		desk_items[i].placed = 1;
	}
	desk_focus = -1;
}

static void add_special(int kind, const char *key, const char *label, const char *icon)
{
	if (desk_nitems >= MAX_ITEMS)
		return;
	Item *it = &desk_items[desk_nitems++];
	memset(it, 0, sizeof *it);
	it->kind = kind;
	snprintf(it->name, sizeof it->name, "%s", key);
	snprintf(it->label, sizeof it->label, "%s", label);
	snprintf(it->icon, sizeof it->icon, "%s", icon);
	it->dir = kind != D_COMPUTER;
	snprintf(it->type, sizeof it->type, "%s", "inode/directory");
}

static void trash_poll(void *arg)
{
	(void)arg;
	int full = fs_trash_has_files();
	if (full != desk_trash_full) {
		desk_trash_full = full;
		for (int i = 0; i < desk_nitems; i++)
			if (desk_items[i].kind == D_TRASH) {
				snprintf(desk_items[i].icon, sizeof desk_items[i].icon, "%s", full ? "user-trash-full" : "user-trash");
				desk_redraw();
				break;
			}
	}
	ui_timer(3000, trash_poll, NULL);
}

void desk_reload(void)
{
	/* what was selected and focused, by name: still so after */
	char focus_name[NAME_MAX + 1] = "";
	if (desk_focus >= 0 && desk_focus < desk_nitems)
		snprintf(focus_name, sizeof focus_name, "%s", desk_items[desk_focus].name);
	static Item keep[MAX_ITEMS];   /* (places of the ones there now, and which are selected: kept as they are) */
	int nkeep = desk_nitems;
	memcpy(keep, desk_items, sizeof *desk_items * (size_t)desk_nitems);
	desk_settings();
	workarea();
	desk_nitems = 0;
	desk_focus = -1;
	desk_trash_full = fs_trash_has_files();
	/* (the special ones, by their own names when they've been renamed) */
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	if (desk_cfg.docs)
		add_special(D_DOCS, "::documents", config_get(c, "desktop", "documents_name", _("My Documents")), "folder-documents");
	if (desk_cfg.computer)
		add_special(D_COMPUTER, "::computer", config_get(c, "desktop", "computer_name", _("My Computer")), "computer");
	if (desk_cfg.trash)
		add_special(D_TRASH, "::trash", config_get(c, "desktop", "trash_name", _("Recycle Bin")),
		            desk_trash_full ? "user-trash-full" : "user-trash");
	config_free(c);
	Entry *ents = NULL;
	int n = fs_list(desk_dir, 0, &ents);
	for (int i = 0; i < n && desk_nitems < MAX_ITEMS; i++) {
		Item *it = &desk_items[desk_nitems];
		memset(it, 0, sizeof *it);
		it->kind = D_FILE;
		snprintf(it->name, sizeof it->name, "%s", ents[i].name);
		snprintf(it->label, sizeof it->label, "%s", ents[i].name);
		snprintf(it->icon, sizeof it->icon, "%s", ents[i].icon ? ents[i].icon : "");
		it->exe = windows_kind(ents[i].type, ents[i].name) == WIN_EXE;
		snprintf(it->type, sizeof it->type, "%s", ents[i].type ? ents[i].type : "");
		it->dir = ents[i].dir;
		it->size = ents[i].size;
		it->mtime = ents[i].mtime;
		it->shortcut = ents[i].link;
		char p[PATH_MAX + NAME_MAX + 2];
		snprintf(p, sizeof p, "%s/%s", desk_dir, ents[i].name);
		Launcher l;
		if (!it->dir && launcher_is(p) && launcher_read(p, &l) == 0) {   /* (Windows' shortcuts: by their names) */
			if (l.hidden)
				continue;
			it->launcher = it->shortcut = 1;
			it->app = !strcmp(l.type, "Application");
			if (*l.name)
				snprintf(it->label, sizeof it->label, "%s", l.name);
			if (*l.icon)
				snprintf(it->icon, sizeof it->icon, "%s", l.icon);
			else if (!strcmp(l.type, "Link"))
				snprintf(it->icon, sizeof it->icon, "%s", "text-html");
			const char *ext = strrchr(l.icon, '.');
			if (*l.icon == '/' && ext && !strcasecmp(ext, ".exe")) {   /* (a game's, made by 3D Graphics) */
				it->exe = 1;
				setf(it->exe_at, sizeof it->exe_at, "%s", l.icon), setf(it->icon, sizeof it->icon, "application-x-executable");
			}
		}
		if (it->exe) {   /* (a Windows program: its own icon, once it's read) */
			const char *key = exeicon_get(*it->exe_at ? it->exe_at : p);
			if (key)
				snprintf(it->icon, sizeof it->icon, "%s", key);
		}
		desk_nitems++;
	}
	fs_free(ents, n > 0 ? n : 0);
	/* places: those kept from before, those saved, those just dropped or made, then the first free cells */
	for (int i = 0; i < desk_nitems; i++)
		for (int k = 0; k < nkeep; k++)
			if (keep[k].placed && !strcmp(keep[k].name, desk_items[i].name)) {
				desk_items[i].x = keep[k].x, desk_items[i].y = keep[k].y;
				desk_items[i].placed = 1;
				break;
			}
	int first_time = 0;
	if (!nkeep) {
		char pp[PATH_MAX];
		positions_path(pp, sizeof pp);
		first_time = access(pp, F_OK) != 0;   /* (never arranged: by name, as Windows started) */
		load_positions();
	}
	for (int p = 0; p < desk_npending; p++)
		for (int i = 0; i < desk_nitems; i++)
			if (!desk_items[i].placed && !strcmp(desk_items[i].name, desk_pending[p].name)) {
				if (desk_cfg.grid || desk_taken(desk_pending[p].x, desk_pending[p].y, i))
					desk_free_slot(desk_pending[p].x, desk_pending[p].y, i, &desk_items[i].x, &desk_items[i].y);
				else
					desk_items[i].x = desk_pending[p].x, desk_items[i].y = desk_pending[p].y;
				desk_items[i].placed = 1;
			}
	int added = 0;
	if (desk_cfg.auto_arrange || first_time) {
		desk_arrange(desk_sort_key);
		added = !desk_cfg.auto_arrange;
	} else
		for (int i = 0; i < desk_nitems; i++)
			if (!desk_items[i].placed) {
				desk_free_slot(-1, -1, i, &desk_items[i].x, &desk_items[i].y);
				desk_items[i].placed = 1;
				added = 1;
			}
	if (added || desk_npending)
		desk_save_positions();
	desk_npending = 0;
	for (int i = 0; i < desk_nitems; i++) {
		for (int k = 0; k < nkeep && desk_cfg.icons; k++)   /* (none, when they're not shown) */
			if (keep[k].sel && !strcmp(desk_items[i].name, keep[k].name))
				desk_items[i].sel = 1;
		if (!strcmp(desk_items[i].name, focus_name))
			desk_focus = i;
		if (desk_renaming >= 0 && !strcmp(desk_items[i].name, desk_rename_name))
			desk_renaming = i;
	}
	desk_drop_target = -1;
	desk_redraw();
}

int desk_item_at(int x, int y)
{
	if (!desk_cfg.icons)
		return -1;
	for (int i = desk_nitems - 1; i >= 0; i--) {   /* (the icon itself, or its label) */
		const Item *it = &desk_items[i];
		int ix = it->x + (CELL_W - ICON) / 2, iy = it->y + 2;
		if ((x >= ix && x < ix + ICON && y >= iy && y < iy + ICON) ||
		    (x >= it->x + (CELL_W - LABEL_W) / 2 && x < it->x + (CELL_W + LABEL_W) / 2 && y >= iy + ICON + 2 &&
		     y < it->y + CELL_H - 2))
			return i;
	}
	return -1;
}

/* ---------- changes ---------- */

static void reload_soon(void *arg)
{
	(void)arg;
	desk_reload();
}

static void watched(void *arg)
{
	(void)arg;
	char buf[8192];
	while (read(desk_ino, buf, sizeof buf) > 0)
		;
	ui_timer_cancel(reload_soon, NULL);
	ui_timer(200, reload_soon, NULL);
}

static void watch(void)
{
	if (desk_ino < 0)
		return;
	uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_CLOSE_WRITE | IN_DELETE_SELF |
	                IN_MOVE_SELF;
	inotify_add_watch(desk_ino, desk_dir, mask);
	inotify_add_watch(desk_ino, desk_trash_files, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
}

static void resized(void)
{
	int w, h;
	ui_screen_size(&w, &h);
	if (w == desk_scr_w && h == desk_scr_h)
		return;
	desk_scr_w = w, desk_scr_h = h;
	XMoveResizeWindow(desk_dpy, desk_win->xwin, 0, 0, (unsigned)dpx(w), (unsigned)dpx(h));
	desk_canvas->w = w, desk_canvas->h = h;
	desk_read_rootpm();
	desk_reload();
}

static int hook(XEvent *e)
{
	if (e->type == PropertyNotify && e->xproperty.window == desk_root) {
		if (e->xproperty.atom == desk_a_rootpm) {   /* (a new wallpaper) */
			desk_read_rootpm();
			desk_redraw();
		} else if (e->xproperty.atom == desk_a_workarea) {   /* (the taskbar moved, or grew) */
			int was_x = desk_wa_x, was_y = desk_wa_y;
			workarea();
			if (desk_wa_x != was_x || desk_wa_y != was_y)
				for (int i = 0; i < desk_nitems; i++)
					desk_items[i].x += desk_wa_x - was_x, desk_items[i].y += desk_wa_y - was_y;
			desk_reload();
		}
		return 0;
	}
	if (e->type == ConfigureNotify && e->xconfigure.window == desk_root) {
		resized();
		return 0;
	}
	if (e->type == ClientMessage && e->xclient.message_type == desk_a_me) {   /* (Display Properties: settings changed) */
		desk_reload();
		return 1;
	}
	return 0;
}

static void on_resize(UiWindow *uw)
{
	desk_canvas->w = uw->w, desk_canvas->h = uw->h;
}

static void ignore_close(UiWindow *uw)
{
	(void)uw;   /* (the desktop window is never closed by Esc or WM_DELETE_WINDOW) */
}

static void undone(void)
{
	desk_save_positions();   /* (under the names they have again) */
	desk_reload();
}

int desktop_main(void)
{
	desk_dpy = ui_display();
	undo_reload = undone, undo_renamed = desk_renamed;
	desk_root = DefaultRootWindow(desk_dpy);
	desk_a_me = XInternAtom(desk_dpy, "_DESKPAD_DESKTOP", False);
	if (XGetSelectionOwner(desk_dpy, desk_a_me) != None)
		return 0;   /* (one's running) */
	desk_a_rootpm = XInternAtom(desk_dpy, "_XROOTPMAP_ID", False);
	desk_a_workarea = XInternAtom(desk_dpy, "_NET_WORKAREA", False);
	options_load();
	if (!config_user_dir("DESKTOP", "Desktop", desk_dir, sizeof desk_dir))
		snprintf(desk_dir, sizeof desk_dir, "%s/Desktop", getenv("HOME") ? getenv("HOME") : "");
	mkdir(desk_dir, 0755);
	char real[PATH_MAX];
	if (realpath(desk_dir, real))
		snprintf(desk_dir, sizeof desk_dir, "%s", real);
	char t[PATH_MAX];
	fs_trash_dir(t, sizeof t);
	snprintf(desk_trash_files, sizeof desk_trash_files, "%s/files", t);
	ui_screen_size(&desk_scr_w, &desk_scr_h);
	desk_win = ui_window(_("Desktop"), desk_scr_w, desk_scr_h, 0);
	if (!desk_win)
		return 1;
	ui_window_ground(desk_win, -1);   /* (any program's menu or window that goes from over it: no blink before the wallpaper's back) */
	XSetSelectionOwner(desk_dpy, desk_a_me, desk_win->xwin, CurrentTime);
	Atom type = XInternAtom(desk_dpy, "_NET_WM_WINDOW_TYPE", False), desktop = XInternAtom(desk_dpy,
	                                                                                       "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	XChangeProperty(desk_dpy, desk_win->xwin, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&desktop, 1);
	XMoveWindow(desk_dpy, desk_win->xwin, 0, 0);
	desk_win->on_key = desk_on_key;
	desk_win->on_resize = on_resize;
	desk_win->on_close = ignore_close;
	desk_canvas = ui_add(desk_win, UI_CUSTOM, 0, 0, desk_scr_w, desk_scr_h, "");
	desk_canvas->draw = desk_draw_canvas;
	desk_canvas->event = desk_canvas_event;
	desk_edit = ui_add(desk_win, UI_EDIT, 0, 0, 96, 21, "");
	desk_edit->hidden = 1;
	desk_edit->on_activate = desk_rename_enter;
	desk_edit->on_escape = desk_rename_escape;
	desk_edit->on_blur = desk_rename_blur;
	desk_edit->on_change = desk_rename_typed;
	desk_edit->wrap = 1;
	desk_win->focus = desk_canvas;
	XRenderColor blue = {0x0000, 0x0000, 0x8000 / 2, 0x8000};   /* (premultiplied: navy at half) */
	desk_tint = XRenderCreateSolidFill(desk_dpy, &blue);
	XRenderColor ga = {0x8800, 0x8800, 0x8800, 0x8800};   /* (~53% alpha: dragged icon ghosts) */
	desk_ghost_alpha = XRenderCreateSolidFill(desk_dpy, &ga);
	XWindowAttributes ra;   /* (the root's changes: the wallpaper, the work area, its size) */
	XGetWindowAttributes(desk_dpy, desk_root, &ra);
	XSelectInput(desk_dpy, desk_root, ra.your_event_mask | PropertyChangeMask | StructureNotifyMask);
	xsel_init(desk_win->xwin, &desk_hooks, hook);   /* (its hook takes X's events first; ours gets the rest) */
	exeicon_init(desk_exe_icons_arrived);
	desk_ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (desk_ino >= 0) {
		mkdir(t, 0700);
		mkdir(desk_trash_files, 0700);
		watch();
		ui_watch(desk_ino, watched, NULL);
	}
	desk_read_rootpm();
	desk_reload();
	ui_timer(3000, trash_poll, NULL);
	ui_show(desk_win);
	fm1_start();
	ui_run();
	xsel_handoff();
	return 0;
}
