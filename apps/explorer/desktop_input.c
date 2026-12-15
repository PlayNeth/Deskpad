/* The desktop's icons: the menus, dragging and dropping, the mouse and the keyboard. */
#include "desktop_internal.h"
#include "evsound.h"
#include "openwith.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#define DRAG_START 4

/* ---------- the menus ---------- */

#define MAX_TEMPLATES 30
static char *tmpl_path[MAX_TEMPLATES];
static char *tmpl_label[MAX_TEMPLATES];
static int ntmpl;

enum {
	M_OPEN = 1, M_EXPLORE, M_OPENWITH, M_CUT, M_COPY, M_COPY_PATH, M_LINK, M_DELETE, M_RENAME, M_PROPS, M_EMPTY,
	M_BY_NAME, M_BY_TYPE, M_BY_SIZE, M_BY_DATE, M_AUTO, M_GRID, M_LINEUP, M_SHOW, M_REFRESH, M_PASTE, M_PASTE_LINK, M_UNDO_LAST,
	M_NEW_FOLDER, M_NEW_SHORTCUT, M_NEW_TEXT, M_DESK_PROPS, M_EXTRACT_HERE, M_EXTRACT_TO, M_ARCHIVE, M_SCAN, M_TEMPLATE = 100
};

static int cmp_coll(const void *a, const void *b)
{
	return i18n_collate(*(char *const *)a, *(char *const *)b);
}

static void read_templates(void)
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
		char p[PATH_MAX + NAME_MAX + 2];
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
		char p[PATH_MAX + NAME_MAX + 2];
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		const char *dot = strrchr(names[i], '.');
		tmpl_path[ntmpl] = strdup(p);
		tmpl_label[ntmpl] = strndup(names[i], dot && dot != names[i] ? (size_t)(dot - names[i]) : strlen(names[i]));
		free(names[i]);
		if (tmpl_path[ntmpl] && tmpl_label[ntmpl])
			ntmpl++;
		else {
			free(tmpl_path[ntmpl]);
			free(tmpl_label[ntmpl]);
		}
	}
}

static int menu_item = -1;   /* (the icon the menu's for; -1: the desktop's) */

static void line_up(void)
{
	/* (each, in turn, to the nearest free grid cell) */
	for (int i = 0; i < desk_nitems; i++)
		desk_items[i].placed = 0;
	for (int i = 0; i < desk_nitems; i++) {
		int x, y;
		desk_free_slot(desk_items[i].x, desk_items[i].y, i, &x, &y);
		desk_items[i].x = x, desk_items[i].y = y, desk_items[i].placed = 1;
	}
	desk_save_positions();
	desk_redraw();
}

static void chosen(UiWindow *uw, int id)
{
	(void)uw;
	int i = menu_item;
	switch (id) {
	case M_OPEN:
		desk_open_selected();
		break;
	case M_EXTRACT_HERE:
	case M_EXTRACT_TO:
	case M_SCAN:
	case M_ARCHIVE: {
		char **v;
		int n = desk_selected_paths(&v);
		archive_run(id == M_EXTRACT_HERE ? "--extract-here" : id == M_EXTRACT_TO ? "--extract-to" : id == M_SCAN ? "--scan"
		                                                                                               : "--add", v, n);
		xsel_free_paths(v, n);
		break;
	}
	case M_EXPLORE:
		if (i >= 0)
			desk_open_item(i);
		break;
	case M_OPENWITH:
		if (i >= 0 && desk_items[i].kind == D_FILE) {
			char p[PATH_MAX + NAME_MAX + 2];
			desk_item_path(&desk_items[i], p, sizeof p);
			const char *files[] = {p};
			openwith_open(desk_items[i].type, files, 1, NULL);
		}
		break;
	case M_CUT: desk_cut_copy(1); break;
	case M_COPY: desk_cut_copy(0); break;
	case M_COPY_PATH: {
		char **v;
		int n = desk_selected_paths(&v);
		if (n > 0) {
			size_t cap = (size_t)n * 128 + 64, len = 0;
			char *buf = malloc(cap);
			if (buf) {
				for (int k = 0; k < n; k++) {
					size_t pl = strlen(v[k]);
					if (len + pl + 4 >= cap) {
						size_t ncap = (cap + pl + 64) * 2;
						char *nb = realloc(buf, ncap);
						if (!nb)
							break;
						buf = nb, cap = ncap;
					}
					if (len)
						buf[len++] = '\n';
					buf[len++] = '"';
					memcpy(buf + len, v[k], pl);
					len += pl;
					buf[len++] = '"';
				}
				buf[len] = 0;
				if (len)
					ui_clip_copy_text(buf);
				free(buf);
			}
		}
		xsel_free_paths(v, n);
		break;
	}
	case M_LINK: {
		char **v;
		int n = desk_selected_paths(&v);
		desk_paste_x = i >= 0 ? desk_items[i].x + CELL_W : -1, desk_paste_y = i >= 0 ? desk_items[i].y : -1;
		desk_make_links(v, n, desk_dir);
		xsel_free_paths(v, n);
		desk_paste_x = -1;
		desk_reload();
		break;
	}
	case M_DELETE: desk_delete_selected(0); break;
	case M_RENAME: desk_start_rename(i); break;
	case M_PROPS: desk_properties(i); break;
	case M_EMPTY: desk_empty_trash(); break;
	case M_BY_NAME: case M_BY_TYPE: case M_BY_SIZE: case M_BY_DATE:
		desk_arrange(id == M_BY_NAME ? SORT_NAME : id == M_BY_TYPE ? SORT_TYPE : id == M_BY_SIZE ? SORT_SIZE : SORT_DATE);
		desk_save_positions();
		desk_redraw();
		break;
	case M_AUTO:
		desk_setting_set("auto_arrange", !desk_cfg.auto_arrange);
		desk_reload();
		if (!desk_cfg.auto_arrange)
			desk_save_positions();
		break;
	case M_GRID:
		desk_setting_set("align_to_grid", !desk_cfg.grid);
		desk_settings();
		if (desk_cfg.grid)
			line_up();
		break;
	case M_LINEUP: line_up(); break;
	case M_SHOW:
		desk_setting_set("icons", !desk_cfg.icons);
		desk_reload();
		break;
	case M_REFRESH: desk_reload(); break;
	case M_UNDO_LAST: undo_do(); break;
	case M_PASTE: desk_paste(0, desk_new_x, desk_new_y); break;
	case M_PASTE_LINK: desk_paste(1, desk_new_x, desk_new_y); break;
	case M_NEW_FOLDER: desk_new_folder(); break;
	case M_NEW_SHORTCUT: desk_new_shortcut(); break;
	case M_NEW_TEXT: desk_new_file(NULL); break;
	case M_DESK_PROPS: desk_properties(-1); break;
	default:
		if (id >= M_TEMPLATE && id < M_TEMPLATE + ntmpl)
			desk_new_file(tmpl_path[id - M_TEMPLATE]);
	}
}

static int can_paste(void)
{
	char **p;
	int cut;
	return !fs_busy() && (xsel_clip_mine(&p, &cut) > 0 || xsel_clip_has_owner());
}

static void desktop_menu(int x_root, int y_root)
{
	static UiMenuItem arr[8], nw[4 + MAX_TEMPLATES];
	int na = 0, nn = 0, n = 0;
	arr[na++] = (UiMenuItem){.label = _("by Name"), .id = M_BY_NAME};
	arr[na++] = (UiMenuItem){.label = _("by Type"), .id = M_BY_TYPE};
	arr[na++] = (UiMenuItem){.label = _("by Size"), .id = M_BY_SIZE};
	arr[na++] = (UiMenuItem){.label = _("by Date"), .id = M_BY_DATE};
	arr[na++] = (UiMenuItem){.separator = 1};
	arr[na++] = (UiMenuItem){.label = _("Auto Arrange"), .id = M_AUTO, .checked = desk_cfg.auto_arrange};
	arr[na++] = (UiMenuItem){.label = _("Align to Grid"), .id = M_GRID, .checked = desk_cfg.grid};
	arr[na++] = (UiMenuItem){.label = _("Show Desktop Icons"), .id = M_SHOW, .checked = desk_cfg.icons};
	read_templates();
	nw[nn++] = (UiMenuItem){.label = _("Folder"), .id = M_NEW_FOLDER};
	nw[nn++] = (UiMenuItem){.label = _("Shortcut"), .id = M_NEW_SHORTCUT};
	nw[nn++] = (UiMenuItem){.separator = 1};
	nw[nn++] = (UiMenuItem){.label = _("Text Document"), .id = M_NEW_TEXT};
	for (int i = 0; i < ntmpl; i++)
		nw[nn++] = (UiMenuItem){.label = tmpl_label[i], .id = M_TEMPLATE + i};
	UiMenuItem m[12];
	int paste_ok = can_paste();
	m[n++] = (UiMenuItem){.label = _("Arrange Icons"), .sub = arr, .nsub = na};
	m[n++] = (UiMenuItem){.label = _("Line Up Icons"), .id = M_LINEUP, .disabled = desk_cfg.auto_arrange || !desk_cfg.icons};
	m[n++] = (UiMenuItem){.label = _("Refresh"), .id = M_REFRESH};
	m[n++] = (UiMenuItem){.separator = 1};
	if (undo_label())
		m[n++] = (UiMenuItem){.label = undo_label(), .id = M_UNDO_LAST};
	m[n++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE, .disabled = !paste_ok};
	m[n++] = (UiMenuItem){.label = _("Paste Shortcut"), .id = M_PASTE_LINK, .disabled = !paste_ok};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("New"), .sub = nw, .nsub = nn};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("Properties"), .id = M_DESK_PROPS};
	menu_item = -1;
	ui_menu(desk_win, m, n, x_root, y_root, chosen);
}

static void item_menu(int i, int x_root, int y_root, int extended)
{
	UiMenuItem m[24];
	int n = 0, files = 0, arcs = 1;
	for (int k = 0; k < desk_nitems; k++) {
		files += desk_items[k].sel && desk_items[k].kind == D_FILE;
		if (desk_items[k].sel)   /* (archives alone: Extract) */
			arcs &= desk_items[k].kind == D_FILE && !desk_items[k].dir && !desk_items[k].launcher && archive_is(desk_items[k].name);
	}
	const Item *it = &desk_items[i];
	m[n++] = (UiMenuItem){.label = _("Open"), .id = M_OPEN, .bold = 1};
	if (it->dir || it->kind != D_FILE)
		m[n++] = (UiMenuItem){.label = _("Explore"), .id = M_EXPLORE};
	if (it->kind == D_FILE && !it->dir && !it->launcher)
		m[n++] = (UiMenuItem){.label = _("Open With..."), .id = M_OPENWITH};
	if (it->kind == D_TRASH)
		m[n++] = (UiMenuItem){.label = _("Empty Recycle Bin"), .id = M_EMPTY, .disabled = !desk_trash_full};
	m[n++] = (UiMenuItem){.separator = 1};
	if (it->kind == D_FILE && files) {
		if (arcs) {
			m[n++] = (UiMenuItem){.label = _("Extract Here"), .id = M_EXTRACT_HERE};
			m[n++] = (UiMenuItem){.label = _("Extract To..."), .id = M_EXTRACT_TO};
		}
		m[n++] = (UiMenuItem){.label = _("Add to Archive..."), .id = M_ARCHIVE};
		m[n++] = (UiMenuItem){.label = _("Scan for Viruses"), .id = M_SCAN};
		m[n++] = (UiMenuItem){.separator = 1};
	}
	if (it->kind == D_FILE) {
		m[n++] = (UiMenuItem){.label = _("Cut"), .id = M_CUT};
		m[n++] = (UiMenuItem){.label = _("Copy"), .id = M_COPY};
		if (extended && files)
			m[n++] = (UiMenuItem){.label = _("Copy as path"), .id = M_COPY_PATH};
		m[n++] = (UiMenuItem){.separator = 1};
		m[n++] = (UiMenuItem){.label = _("Create Shortcut"), .id = M_LINK, .disabled = !files};
		m[n++] = (UiMenuItem){.label = _("Delete"), .id = M_DELETE, .disabled = !files};
	}
	m[n++] = (UiMenuItem){.label = _("Rename"), .id = M_RENAME, .disabled = desk_nselected() > 1};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS, .disabled = it->kind == D_TRASH};
	menu_item = i;
	ui_menu(desk_win, m, n, x_root, y_root, chosen);
}

/* ---------- dragging and dropping ---------- */

/* what's under a drop: a folder's path, "trash:", "launch:<launcher>", the desktop folder; 0: nothing takes it */
static int drop_over(int x, int y, char *dir, size_t n)
{
	char **mine;
	int own = xsel_dragging(&mine);
	int i = desk_item_at(x, y);
	int old_dt = desk_drop_target, new_dt = -1, ok = 1;
	desk_ghosts = own > 0;
	if (desk_ghosts) {
		desk_ghost_dx = x - desk_press_x, desk_ghost_dy = y - desk_press_y;
		xsel_drag_ghost_visible(0);
	}
	if (i >= 0 && !(own && desk_items[i].sel)) {
		const Item *it = &desk_items[i];
		char p[PATH_MAX + NAME_MAX + 2];
		desk_item_path(it, p, sizeof p);
		if (it->kind == D_TRASH) {
			snprintf(dir, n, "trash:");
			new_dt = i;
		} else if (it->kind == D_COMPUTER) {
			ok = 0;
		} else if (it->app) {
			snprintf(dir, n, "launch:%s", p);
			new_dt = i;
		} else if (it->dir) {
			snprintf(dir, n, "%s", p);
			new_dt = i;
		} else
			snprintf(dir, n, "%s", desk_dir);
	} else
		snprintf(dir, n, "%s", desk_dir);
	desk_drop_target = new_dt;
	if (desk_ghosts || desk_drop_target != old_dt)
		desk_redraw();
	return ok;
}

static void drop_leave(void)
{
	int had = desk_ghosts || desk_drop_target >= 0;
	desk_ghosts = 0;
	desk_drop_target = -1;
	xsel_drag_ghost_visible(1);
	if (had)
		desk_redraw();
}

/* the desktop's own icons dropped on it: moved there */
static void move_selected(int dx, int dy)
{
	for (int i = 0; i < desk_nitems; i++)
		if (desk_items[i].sel)
			desk_items[i].placed = 0;
	for (int i = 0; i < desk_nitems; i++) {
		if (!desk_items[i].sel)
			continue;
		int x = desk_items[i].x + dx, y = desk_items[i].y + dy;
		/* (kept on the screen) */
		x = x < desk_wa_x ? desk_wa_x : x > desk_wa_x + desk_wa_w - CELL_W ? desk_wa_x + desk_wa_w - CELL_W : x;
		y = y < desk_wa_y ? desk_wa_y : y > desk_wa_y + desk_wa_h - CELL_H ? desk_wa_y + desk_wa_h - CELL_H : y;
		if (desk_cfg.grid || desk_taken(x, y, i))
			desk_free_slot(x, y, i, &x, &y);
		desk_items[i].x = x, desk_items[i].y = y, desk_items[i].placed = 1;
	}
	if (desk_cfg.auto_arrange)   /* (auto: they go back in line; only the order changes, by where they were put) */
		desk_arrange(desk_sort_key);
	desk_save_positions();
	desk_redraw();
}

static int last_drop_x, last_drop_y;

static int drop_files(char **paths, int n, const char *dir, int move)
{
	char **mine;
	int own = xsel_dragging(&mine);
	desk_ghosts = 0;
	desk_drop_target = -1;
	if (!strcmp(dir, "trash:")) {
		int failed = 0;
		undo_begin(UNDO_DELETE);
		for (int i = 0; i < n; i++) {
			int went = fs_trash(paths[i]) == 0;
			if (went)
				undo_add(paths[i], fs_last_trashed());
			failed |= !went;
		}
		undo_end();
		if (failed)
			ui_message(_("Desktop"), _("Some of the files couldn't be moved to the Recycle Bin."));
		else
			sound_event("recycle");
		desk_reload();
		return 0;
	}
	if (!strncmp(dir, "launch:", 7)) {   /* (onto a program's shortcut: opened with it) */
		Launcher l;
		if (launcher_read(dir + 7, &l) == 0 && *l.exec) {
			MimeApp a = {.id = "", .name = l.name, .exec = l.exec, .icon = l.icon, .categories = "", .terminal = l.terminal};
			mime_launch(&a, (const char *const *)paths, n);
		}
		return 0;
	}
	if (own && !strcmp(dir, desk_dir)) {   /* (moved about on the desktop) */
		move_selected(desk_ghost_dx, desk_ghost_dy);
		return 0;
	}
	if (move == 2) {   /* (as Windows did: moved on the same disk, copied to another) */
		struct stat a, b;
		move = lstat(paths[0], &a) == 0 && stat(dir, &b) == 0 && a.st_dev == b.st_dev;
	}
	if (!strcmp(dir, desk_dir))
		desk_remember_place(paths, n, last_drop_x, last_drop_y);
	undo_transfer(paths, n, dir, move);
	if (xfer_start(paths, n, dir, move, 0, desk_xfer_after) == 0)
		return 0;
	undo_transfer_done();
	return -1;
}

static int drop_over_at(int x, int y, char *dir, size_t n)
{
	last_drop_x = x, last_drop_y = y;
	return drop_over(x, y, dir, n);
}

static void clip_lost(void)
{
}

const XselHooks desk_hooks = {drop_over_at, drop_leave, drop_files, clip_lost};

static void drag_finished(void)
{
	desk_ghosts = 0;
	desk_drop_target = -1;
	desk_redraw();
}

/* ---------- the mouse ---------- */

static void activate_me(Time t)
{
	/* (the window manager: no window's active now, the desktop has the keyboard) */
	XClientMessageEvent m = {.type = ClientMessage, .window = desk_win->xwin, .format = 32,
	                         .message_type = XInternAtom(desk_dpy, "_NET_ACTIVE_WINDOW", False)};
	m.data.l[0] = 2, m.data.l[1] = (long)t;
	XSendEvent(desk_dpy, desk_root, False, SubstructureRedirectMask | SubstructureNotifyMask, (XEvent *)&m);
}

int desk_canvas_event(Widget *wd, XEvent *e)
{
	(void)wd;
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (desk_renaming >= 0)
			desk_end_rename(1);
		activate_me(b->time);
		int i = desk_item_at(b->x, b->y), ctrl = (b->state & ControlMask) != 0, shift = (b->state & ShiftMask) != 0;
		if (b->button == Button1) {
			if (i >= 0 && i == desk_last_click_item && b->time - desk_last_click < 500 && !ctrl) {   /* (a double-click) */
				desk_last_click = 0;
				desk_open_selected();
				return 1;
			}
			desk_last_click = b->time, desk_last_click_item = i;
			desk_press_x = b->x, desk_press_y = b->y, desk_pressing = 1, desk_moving = 0, desk_banding = 0;
			if (i < 0) {
				if (!ctrl && !shift)
					desk_select_none();
				desk_banding = 1;
				desk_band_x = b->x, desk_band_y = b->y;
			} else if (ctrl)
				desk_items[i].sel = !desk_items[i].sel;
			else if (!desk_items[i].sel) {
				desk_select_none();
				desk_items[i].sel = 1;
			}
			if (i >= 0)
				desk_focus = i;
			desk_redraw();
		} else if (b->button == Button3) {
			if (i >= 0 && !desk_items[i].sel) {
				desk_select_none();
				desk_items[i].sel = 1;
			}
			if (i >= 0)
				desk_focus = i;
			desk_redraw();
			desk_new_x = b->x - CELL_W / 2, desk_new_y = b->y - ICON / 2;
			if (i >= 0)
				item_menu(i, b->x_root, b->y_root, shift);
			else
				desktop_menu(b->x_root, b->y_root);
		}
		return 1;
	}
	if (e->type == MotionNotify && desk_pressing) {
		XMotionEvent *m = &e->xmotion;
		if (desk_banding) {
			desk_band_x = m->x, desk_band_y = m->y;
			desk_band_select((m->state & ControlMask) != 0);
			desk_redraw();
		} else if (!desk_moving && (abs(m->x - desk_press_x) > DRAG_START || abs(m->y - desk_press_y) > DRAG_START)) {
			desk_moving = 1;
			char **v;
			int n = desk_selected_paths(&v);
			if (n) {
				int pi = desk_focus >= 0 && desk_focus < desk_nitems && desk_items[desk_focus].sel && desk_items[desk_focus].kind == D_FILE ? desk_focus : -1;
				for (int k = 0; pi < 0 && k < desk_nitems; k++)
					if (desk_items[k].sel && desk_items[k].kind == D_FILE)
						pi = k;
				if (pi >= 0)
					xsel_drag_preview(desk_items[pi].icon, desk_items[pi].label, n);
				if (xsel_drag(v, n, drag_finished) == 0)   /* (files: out to Explorer too) */
					desk_pressing = 0;
			}
			xsel_free_paths(v, n);
		}
		if (desk_moving && desk_pressing) {   /* (the special icons alone: moved about here) */
			desk_ghosts = 1;
			desk_ghost_dx = m->x - desk_press_x, desk_ghost_dy = m->y - desk_press_y;
			desk_redraw();
		}
		return 1;
	}
	if (e->type == ButtonRelease && desk_pressing) {
		XButtonEvent *b = &e->xbutton;
		desk_pressing = 0;
		if (desk_banding) {
			desk_banding = 0;
			desk_redraw();
		} else if (desk_moving) {
			desk_ghosts = 0;
			move_selected(b->x - desk_press_x, b->y - desk_press_y);
		} else {
			int i = desk_item_at(b->x, b->y);   /* (a click on one of several selected: it alone) */
			if (i >= 0 && !(b->state & (ControlMask | ShiftMask)) && desk_nselected() > 1) {
				desk_select_none();
				desk_items[i].sel = 1;
				desk_redraw();
			}
		}
		return 1;
	}
	return 0;
}

/* ---------- the keyboard ---------- */

/* the nearest icon that way (dx, dy: -1, 0, 1) */
static int neighbour(int from, int dx, int dy)
{
	if (from < 0)
		return desk_nitems ? 0 : -1;
	int best = -1;
	long best_d = 0;
	for (int i = 0; i < desk_nitems; i++) {
		if (i == from)
			continue;
		int ddx = desk_items[i].x - desk_items[from].x, ddy = desk_items[i].y - desk_items[from].y;
		if ((dx && (ddx * dx <= 0 || abs(ddy) > abs(ddx))) || (dy && (ddy * dy <= 0 || abs(ddx) > abs(ddy))))
			continue;
		long d = (long)ddx * ddx + (long)ddy * ddy;
		if (best < 0 || d < best_d)
			best = i, best_d = d;
	}
	return best;
}

int desk_on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (desk_renaming >= 0)
		return 0;   /* (the name's box has it) */
	int ctrl = (state & ControlMask) != 0, shift = (state & ShiftMask) != 0, alt = (state & Mod1Mask) != 0;
	int to = -1;
	switch (sym) {
	case XK_Left: to = neighbour(desk_focus, -1, 0); break;
	case XK_Right: to = neighbour(desk_focus, 1, 0); break;
	case XK_Up: to = neighbour(desk_focus, 0, -1); break;
	case XK_Down: to = neighbour(desk_focus, 0, 1); break;
	case XK_Home: to = desk_nitems ? 0 : -1; break;
	case XK_End: to = desk_nitems - 1; break;
	case XK_Return:
	case XK_KP_Enter:
		if (alt)
			desk_properties(desk_focus);
		else
			desk_open_selected();
		return 1;
	case XK_Delete:
	case XK_KP_Delete:
		desk_delete_selected(shift);
		return 1;
	case XK_Escape:
		if (desk_banding || desk_pressing) {
			desk_banding = desk_pressing = desk_moving = desk_ghosts = 0;
			desk_redraw();
		} else if (desk_nselected()) {
			desk_select_none();
			desk_redraw();
		}
		return 1;
	case XK_F2:
		if (desk_focus >= 0 && desk_nselected() == 1)
			desk_start_rename(desk_focus);
		return 1;
	case XK_F5:
		desk_reload();
		return 1;
	case XK_F10:
		if (!shift)
			return 0;
		/* fall through */
	case XK_Menu: {
		int x, y;
		ui_root_pos(desk_canvas, &x, &y);
		if (desk_focus >= 0 && desk_items[desk_focus].sel)
			item_menu(desk_focus, x + desk_items[desk_focus].x + CELL_W / 2, y + desk_items[desk_focus].y + CELL_H / 2, 0);
		else
			desktop_menu(x + desk_wa_x + desk_wa_w / 2, y + desk_wa_y + desk_wa_h / 2);
		return 1;
	}
	default:
		if (ctrl && (sym == XK_a || sym == XK_A)) {
			for (int i = 0; i < desk_nitems; i++)
				desk_items[i].sel = 1;
			desk_redraw();
			return 1;
		}
		if (ctrl && (sym == XK_c || sym == XK_C || sym == XK_x || sym == XK_X)) {
			desk_cut_copy(sym == XK_x || sym == XK_X);
			return 1;
		}
		if (ctrl && (sym == XK_v || sym == XK_V)) {
			desk_paste(0, -1, -1);
			return 1;
		}
		if (ctrl && (sym == XK_z || sym == XK_Z)) {
			undo_do();
			return 1;
		}
		/* (a letter: the next icon whose name starts with what's been typed in the last second) */
		if (!ctrl && !alt && sym > 0x20 && sym < 0x7f) {
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			long now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
			size_t l = now - desk_typed_at > 1000 ? 0 : strlen(desk_typed);
			desk_typed_at = now;
			if (l + 1 < sizeof desk_typed)
				desk_typed[l++] = (char)tolower((int)sym), desk_typed[l] = 0;
			/* (one letter: from the one after the focused; more: from the focused, as it may match still) */
			int start = desk_focus < 0 ? 0 : l == 1 ? desk_focus + 1 : desk_focus;
			for (int k = 0; k < desk_nitems; k++) {
				int i = (start + k) % desk_nitems;
				if (!strncasecmp(desk_items[i].label, desk_typed, l)) {
					to = i;
					break;
				}
			}
			if (to < 0)
				return 1;
			break;
		}
		return 0;
	}
	if (to >= 0) {
		if (!ctrl)
			desk_select_none();
		desk_items[to].sel = 1;
		desk_focus = to;
		desk_redraw();
	}
	return 1;
}
