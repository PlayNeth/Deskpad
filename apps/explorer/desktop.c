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
#include "explorer.h"
#include "evsound.h"
#include "openwith.h"
#include "browse.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CELL_W 76
#define CELL_H 74
#define ICON 32
#define LABEL_W 72
#define MAX_ITEMS 1024
#define DRAG_START 4

enum { D_DOCS, D_COMPUTER, D_TRASH, D_FILE };

typedef struct {
	int kind;
	char name[NAME_MAX + 1];   /* (a file's name; the special ones: "::documents" and the like) */
	char label[512], icon[512], type[128];
	int glyph, dir, shortcut, launcher, app;   /* (app: a launcher that starts a program: files can be dropped on it) */
	int exe;                   /* (a Windows program: its own icon, read in the background) */
	off_t size;
	time_t mtime;
	int x, y;                  /* (its cell's top left, in the window) */
	int placed, sel;
} Item;

static Display *dpy;
static Window root;
static UiWindow *win;
static Widget *canvas, *edit;
static Item items[MAX_ITEMS];
static int nitems, focus = -1, scr_w, scr_h;
static char desk[PATH_MAX], trash_files[PATH_MAX + 8];
static int ino = -1, trash_full;
static Atom a_rootpm, a_workarea, a_me;
static Pixmap rootpm;
static int wa_x, wa_y, wa_w, wa_h;
static struct { int icons, docs, computer, trash, auto_arrange, grid; } cfg;
static Picture tint;   /* (the selection's blue, half see-through: over a selected icon) */
static Picture ghost_alpha;   /* (~53% alpha mask: dragged icons drawn translucent) */

/* pressing, dragging, the box */
static int press_x, press_y, pressing, moving, banding, band_x, band_y, ghost_dx, ghost_dy, ghosts;
static int drop_target = -1;   /* (a folder, app shortcut, or Recycle Bin lit as a drop target) */
static Time last_click;
static int last_click_item = -1;
static int renaming = -1;
static char rename_name[NAME_MAX + 1];
/* new files' places: where they were dropped or made, once they turn up */
static struct { char name[NAME_MAX + 1]; int x, y; } pending[64];
static int npending;
static char typed[64];
static long typed_at;

static void reload(void);
static void redraw(void);
static void exe_icons_arrived(void);
static void start_rename(int i);

/* ---------- where things are ---------- */

static void item_path(const Item *it, char *out, size_t n)
{
	out[0] = 0;
	if (it->kind == D_FILE)
		snprintf(out, n, "%s/%s", desk, it->name);
	else if (it->kind == D_DOCS && !config_user_dir("DOCUMENTS", "Documents", out, n))
		out[0] = 0;
	else if (it->kind == D_TRASH)
		snprintf(out, n, "%s", trash_files);
}

static void positions_path(char *out, size_t n)
{
	config_path(out, n, "desktop-icons");
}

static void settings(void)
{
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	cfg.icons = config_bool(c, "desktop", "icons", 1);
	cfg.docs = config_bool(c, "desktop", "show_documents", 1);
	cfg.computer = config_bool(c, "desktop", "show_computer", 1);
	cfg.trash = config_bool(c, "desktop", "show_trash", 1);
	cfg.auto_arrange = config_bool(c, "desktop", "auto_arrange", 0);
	cfg.grid = config_bool(c, "desktop", "align_to_grid", 1);
	config_free(c);
}

static void setting_set(const char *key, int v)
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
	wa_x = 0, wa_y = 0, wa_w = scr_w, wa_h = scr_h;
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, root, a_workarea, 0, 4, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success &&
	    data && fmt == 32 && n >= 4) {
		long *v = (long *)data;
		if (v[2] > CELL_W && v[3] > CELL_H)
			wa_x = (int)v[0], wa_y = (int)v[1], wa_w = (int)v[2], wa_h = (int)v[3];
	}
	if (data)
		XFree(data);
}

static int cols(void)
{
	int c = (wa_w - 4) / CELL_W;
	return c > 0 ? c : 1;
}

static int rows(void)
{
	int r = (wa_h - 4) / CELL_H;
	return r > 0 ? r : 1;
}

static void slot_xy(int slot, int *x, int *y)   /* (column by column, from the top left: Windows' order) */
{
	*x = wa_x + 2 + slot / rows() * CELL_W;
	*y = wa_y + 4 + slot % rows() * CELL_H;
}

/* is a cell taken (by a placed icon other than `skip`)? */
static int taken(int x, int y, int skip)
{
	for (int i = 0; i < nitems; i++)
		if (i != skip && items[i].placed && abs(items[i].x - x) < CELL_W / 2 && abs(items[i].y - y) < CELL_H / 2)
			return 1;
	return 0;
}

/* the free grid cell nearest a place (or the first free one, for -1) */
static void free_slot(int want_x, int want_y, int skip, int *x, int *y)
{
	int total = cols() * rows(), best = -1;
	long best_d = 0;
	for (int s = 0; s < total; s++) {
		int sx, sy;
		slot_xy(s, &sx, &sy);
		if (taken(sx, sy, skip))
			continue;
		long d = want_x < 0 ? s : (long)(sx - want_x) * (sx - want_x) + (long)(sy - want_y) * (sy - want_y);
		if (best < 0 || d < best_d)
			best = s, best_d = d;
	}
	if (best < 0)   /* (the screen's full: piled up at the end) */
		best = total - 1;
	slot_xy(best, x, y);
}

static void save_positions(void)
{
	char path[PATH_MAX], tmp[PATH_MAX + 8];
	positions_path(path, sizeof path);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	/* (relative to the work area: the taskbar moving doesn't move them) */
	for (int i = 0; i < nitems; i++)
		if (items[i].placed)
			fprintf(f, "%d %d %s\n", items[i].x - wa_x, items[i].y - wa_y, items[i].name);
	if (fclose(f) == 0)
		rename(tmp, path);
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
		for (int i = 0; i < nitems; i++)
			if (!items[i].placed && !strcmp(items[i].name, line + off)) {
				items[i].x = x + wa_x, items[i].y = y + wa_y;
				items[i].placed = 1;
				/* (off the screen now, a smaller one: placed again below) */
				if (items[i].x > wa_x + wa_w - CELL_W / 2 || items[i].y > wa_y + wa_h - CELL_H / 2 || items[i].x < wa_x - CELL_W / 2 ||
				    items[i].y < wa_y - CELL_H / 2)
					items[i].placed = 0;
			}
	}
	if (f)
		fclose(f);
}

/* ---------- the icons ---------- */

static int sort_key;   /* (SORT_*: Arrange Icons' last) */

static int by_key(const void *a, const void *b)
{
	const Item *x = a, *y = b;
	if (x->kind != y->kind)   /* (the special ones first, in their order; then folders, then files) */
		return x->kind - y->kind;
	if (x->dir != y->dir)
		return y->dir - x->dir;
	int c = 0;
	if (sort_key == SORT_TYPE)
		c = strcmp(x->type, y->type);
	else if (sort_key == SORT_SIZE)
		c = x->size < y->size ? -1 : x->size > y->size;
	else if (sort_key == SORT_DATE)
		c = x->mtime < y->mtime ? 1 : x->mtime > y->mtime ? -1 : 0;   /* (the newest first) */
	return c ? c : i18n_collate(x->label, y->label);
}

static void arrange(int by)
{
	sort_key = by;
	qsort(items, (size_t)nitems, sizeof *items, by_key);
	for (int i = 0; i < nitems; i++) {
		slot_xy(i, &items[i].x, &items[i].y);
		items[i].placed = 1;
	}
	focus = -1;
}

static void add_special(int kind, const char *key, const char *label, const char *icon)
{
	if (nitems >= MAX_ITEMS)
		return;
	Item *it = &items[nitems++];
	memset(it, 0, sizeof *it);
	it->kind = kind;
	snprintf(it->name, sizeof it->name, "%s", key);
	snprintf(it->label, sizeof it->label, "%s", label);
	snprintf(it->icon, sizeof it->icon, "%s", icon);
	it->glyph = kind == D_COMPUTER ? K_EXEC : K_FOLDER;
	it->dir = kind != D_COMPUTER;
	snprintf(it->type, sizeof it->type, "%s", "inode/directory");
}

static int trash_has_files(void)
{
	return fs_trash_has_files();
}

static void trash_poll(void *arg)
{
	(void)arg;
	int full = fs_trash_has_files();
	if (full != trash_full) {
		trash_full = full;
		for (int i = 0; i < nitems; i++)
			if (items[i].kind == D_TRASH) {
				snprintf(items[i].icon, sizeof items[i].icon, "%s", full ? "user-trash-full" : "user-trash");
				redraw();
				break;
			}
	}
	ui_timer(3000, trash_poll, NULL);
}

static void reload(void)
{
	/* what was selected and focused, by name: still so after */
	char sel_names[64][NAME_MAX + 1], focus_name[NAME_MAX + 1] = "";
	int nsel = 0;
	for (int i = 0; i < nitems && nsel < 64; i++)
		if (items[i].sel)
			snprintf(sel_names[nsel++], NAME_MAX + 1, "%s", items[i].name);
	if (focus >= 0 && focus < nitems)
		snprintf(focus_name, sizeof focus_name, "%s", items[focus].name);
	static Item keep[MAX_ITEMS];   /* (places of the ones there now: kept as they are) */
	int nkeep = nitems;
	memcpy(keep, items, sizeof *items * (size_t)nitems);
	settings();
	workarea();
	nitems = 0;
	focus = -1;
	trash_full = trash_has_files();
	/* (the special ones, by their own names when they've been renamed) */
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	if (cfg.docs)
		add_special(D_DOCS, "::documents", config_get(c, "desktop", "documents_name", _("My Documents")), "folder-documents");
	if (cfg.computer)
		add_special(D_COMPUTER, "::computer", config_get(c, "desktop", "computer_name", _("My Computer")), "computer");
	if (cfg.trash)
		add_special(D_TRASH, "::trash", config_get(c, "desktop", "trash_name", _("Recycle Bin")),
		            trash_full ? "user-trash-full" : "user-trash");
	config_free(c);
	Entry *ents = NULL;
	int n = fs_list(desk, 0, &ents);
	for (int i = 0; i < n && nitems < MAX_ITEMS; i++) {
		Item *it = &items[nitems];
		memset(it, 0, sizeof *it);
		it->kind = D_FILE;
		snprintf(it->name, sizeof it->name, "%s", ents[i].name);
		snprintf(it->label, sizeof it->label, "%s", ents[i].name);
		snprintf(it->icon, sizeof it->icon, "%s", ents[i].icon ? ents[i].icon : "");
		it->exe = windows_kind(ents[i].type, ents[i].name) == WIN_EXE;
		snprintf(it->type, sizeof it->type, "%s", ents[i].type ? ents[i].type : "");
		it->glyph = ents[i].kind;
		it->dir = ents[i].dir;
		it->size = ents[i].size;
		it->mtime = ents[i].mtime;
		it->shortcut = ents[i].link;
		char p[PATH_MAX + NAME_MAX + 2];
		snprintf(p, sizeof p, "%s/%s", desk, ents[i].name);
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
		}
		if (it->exe) {   /* (a Windows program: its own icon, once it's read) */
			const char *key = exeicon_get(p);
			if (key)
				snprintf(it->icon, sizeof it->icon, "%s", key);
		}
		nitems++;
	}
	fs_free(ents, n > 0 ? n : 0);
	/* places: those kept from before, those saved, those just dropped or made, then the first free cells */
	for (int i = 0; i < nitems; i++)
		for (int k = 0; k < nkeep; k++)
			if (keep[k].placed && !strcmp(keep[k].name, items[i].name)) {
				items[i].x = keep[k].x, items[i].y = keep[k].y;
				items[i].placed = 1;
				break;
			}
	int first_time = 0;
	if (!nkeep) {
		char pp[PATH_MAX];
		positions_path(pp, sizeof pp);
		first_time = access(pp, F_OK) != 0;   /* (never arranged: by name, as Windows started) */
		load_positions();
	}
	for (int p = 0; p < npending; p++)
		for (int i = 0; i < nitems; i++)
			if (!items[i].placed && !strcmp(items[i].name, pending[p].name)) {
				if (cfg.grid || taken(pending[p].x, pending[p].y, i))
					free_slot(pending[p].x, pending[p].y, i, &items[i].x, &items[i].y);
				else
					items[i].x = pending[p].x, items[i].y = pending[p].y;
				items[i].placed = 1;
			}
	int added = 0;
	if (cfg.auto_arrange || first_time) {
		arrange(sort_key);
		added = !cfg.auto_arrange;
	} else
		for (int i = 0; i < nitems; i++)
			if (!items[i].placed) {
				free_slot(-1, -1, i, &items[i].x, &items[i].y);
				items[i].placed = 1;
				added = 1;
			}
	if (added || npending)
		save_positions();
	npending = 0;
	for (int i = 0; i < nitems; i++) {
		for (int k = 0; k < nsel; k++)
			if (!strcmp(items[i].name, sel_names[k]))
				items[i].sel = 1;
		if (!strcmp(items[i].name, focus_name))
			focus = i;
	}
	drop_target = -1;
	redraw();
}

static int item_at(int x, int y)
{
	if (!cfg.icons)
		return -1;
	for (int i = nitems - 1; i >= 0; i--) {   /* (the icon itself, or its label) */
		const Item *it = &items[i];
		int ix = it->x + (CELL_W - ICON) / 2, iy = it->y + 2;
		if ((x >= ix && x < ix + ICON && y >= iy && y < iy + ICON) ||
		    (x >= it->x + (CELL_W - LABEL_W) / 2 && x < it->x + (CELL_W + LABEL_W) / 2 && y >= iy + ICON + 2 &&
		     y < it->y + CELL_H - 2))
			return i;
	}
	return -1;
}

/* ---------- drawing ---------- */

/* a label's lines: up to `max`, the last cut with "..." when there's more */
static int wrap(BFont *f, const char *s, int maxw, char lines[][256], int max)
{
	int n = 0;
	const char *p = s;
	while (*p && n < max) {
		/* the most that fits: up to the last space that fits, else as many characters as fit */
		int len = (int)strlen(p), fit = 0, last_space = -1;
		for (int k = 1; k <= len; k++) {
			if ((p[k - 1] & 0xc0) == 0x80 && k < len)   /* (not inside a character) */
				continue;
			if (font_width(f, p, k) > maxw)
				break;
			fit = k;
			if (p[k - 1] == ' ')
				last_space = k;
		}
		if (!fit)
			fit = 1;
		int take = fit < len && last_space > 0 ? last_space : fit;
		if (n == max - 1 && take < len) {   /* (the last line: cut, with "...") */
			int k = fit;
			while (k > 0 && font_width(f, p, k) + font_width(f, "...", 3) > maxw)
				k--;
			while (k > 0 && (p[k] & 0xc0) == 0x80)
				k--;
			snprintf(lines[n++], 256, "%.*s...", k, p);
			return n;
		}
		snprintf(lines[n], 256, "%.*s", take, p);
		size_t l = strlen(lines[n]);
		while (l && lines[n][l - 1] == ' ')
			lines[n][--l] = 0;
		n++;
		p += take;
		while (*p == ' ')
			p++;
	}
	return n;
}

static void draw_arrow(Drawable d, int x, int y)   /* (a shortcut's: the little box with the bent arrow) */
{
	fill(d, x, y, 11, 11, C_WINDOW);
	XSetForeground(dpy, draw_gc(), pixel(C_TEXT));
	XDrawRectangle(dpy, d, draw_gc(), x, y, 10, 10);
	XDrawLine(dpy, d, draw_gc(), x + 3, y + 8, x + 3, y + 5);
	XDrawLine(dpy, d, draw_gc(), x + 3, y + 5, x + 4, y + 4);
	XDrawLine(dpy, d, draw_gc(), x + 4, y + 4, x + 7, y + 4);
	XDrawLine(dpy, d, draw_gc(), x + 5, y + 2, x + 7, y + 4);
	XDrawLine(dpy, d, draw_gc(), x + 5, y + 6, x + 7, y + 4);
}

static void draw_item(Surface *s, const Item *it, int dx, int dy, int ghost)
{
	BFont *f = ui_font(0);
	int x = it->x + dx, y = it->y + dy, ix = x + (CELL_W - ICON) / 2, iy = y + 2;
	Picture p = icons_lookup(it->icon, ICON);
	if (ghost) {   /* (being dragged: translucent icon + label where it would go) */
		if (p && ghost_alpha)
			XRenderComposite(dpy, PictOpOver, p, ghost_alpha, s->pic, 0, 0, 0, 0, ix, iy, ICON, ICON);
		else {
			Surface tmp = {0};
			surface_ensure(&tmp, ICON, ICON);
			fill(tmp.pm, 0, 0, ICON, ICON, C_DESKTOP);
			file_glyph(it->glyph, tmp.pm, 0, 0, ICON);
			if (ghost_alpha)
				XRenderComposite(dpy, PictOpOver, tmp.pic, ghost_alpha, s->pic, 0, 0, 0, 0, ix, iy, ICON, ICON);
			else
				XCopyArea(dpy, tmp.pm, s->pm, draw_gc(), 0, 0, ICON, ICON, ix, iy);
			surface_free(&tmp);
		}
		char lines[2][256];
		int nl = wrap(f, it->label, LABEL_W, lines, 2);
		int lh = font_height(f), ty = iy + ICON + 3, tw = 0;
		if (nl > 1)
			font_paragraph(it->label, -1);
		for (int k = 0; k < nl; k++) {
			int w = font_width(f, lines[k], -1);
			tw = w > tw ? w : tw;
		}
		int bx = x + (CELL_W - tw) / 2 - 2, bw = tw + 4, bh = nl * lh + 2;
		XRenderColor gpill = {0x0000, 0x0000, 0x8000 / 3, 0x5800};
		XRenderFillRectangle(dpy, PictOpOver, s->pic, &gpill, bx, ty, (unsigned)bw, (unsigned)bh);
		for (int k = 0; k < nl; k++) {
			int w = font_width(f, lines[k], -1), tx = x + (CELL_W - w) / 2, by = ty + 1 + k * lh + font_ascent(f);
			font_draw(f, s, tx, by, (RGB){230, 236, 255}, lines[k], -1);
		}
		font_paragraph(NULL, 0);
		return;
	}
	int lit = it->sel || (drop_target >= 0 && drop_target < nitems && it == &items[drop_target]);
	if (p) {
		icons_draw(s, p, ix, iy, ICON);
		if (lit)   /* (selected or drop target: tinted with the selection's blue, as Windows did) */
			XRenderComposite(dpy, PictOpOver, tint, p, s->pic, 0, 0, 0, 0, ix, iy, ICON, ICON);
	} else
		file_glyph(it->glyph, s->pm, ix, iy, ICON);
	if (it->shortcut)
		draw_arrow(s->pm, ix, iy + ICON - 11);
	if (renaming >= 0 && it == &items[renaming])   /* (its name is in the box over it: only the icon) */
		return;
	int focused = focus >= 0 && it == &items[focus] && renaming < 0;
	char lines[6][256];
	int nl = wrap(f, it->label, LABEL_W, lines, it->sel && focused ? 6 : 2);
	int lh = font_height(f), ty = iy + ICON + 3, tw = 0;
	if (nl > 1)   /* (its lines: laid out as parts of the name) */
		font_paragraph(it->label, -1);
	for (int k = 0; k < nl; k++) {
		int w = font_width(f, lines[k], -1);
		tw = w > tw ? w : tw;
	}
	int bx = x + (CELL_W - tw) / 2 - 2, bw = tw + 4, bh = nl * lh + 2;
	if (lit)
		fill(s->pm, bx, ty, bw, bh, C_SELECT);
	for (int k = 0; k < nl; k++) {
		int w = font_width(f, lines[k], -1), tx = x + (CELL_W - w) / 2, by = ty + 1 + k * lh + font_ascent(f);
		if (!lit)   /* (a shadow: readable on any wallpaper) */
			font_draw(f, s, tx + 1, by + 1, (RGB){0, 0, 0}, lines[k], -1);
		font_draw(f, s, tx, by, (RGB){255, 255, 255}, lines[k], -1);
	}
	font_paragraph(NULL, 0);
	if (focused && it->sel) {   /* (the keyboard's: dotted round the label) */
		XSetForeground(dpy, draw_gc(), pixel((RGB){255, 255, 128}));
		XSetLineAttributes(dpy, draw_gc(), 1, LineOnOffDash, CapButt, JoinMiter);
		XDrawRectangle(dpy, s->pm, draw_gc(), bx, ty, (unsigned)bw - 1, (unsigned)bh - 1);
		XSetLineAttributes(dpy, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
	}
}

/* the wallpaper: the picture Deskpad hangs on the root (else the desktop's color) */
static void read_rootpm(void)
{
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	rootpm = None;
	if (XGetWindowProperty(dpy, root, a_rootpm, 0, 1, False, XA_PIXMAP, &type, &fmt, &n, &after, &data) == Success &&
	    data && fmt == 32 && n) {
		Pixmap p = (Pixmap)((unsigned long *)data)[0];
		Window r;
		int x, y;
		unsigned w, h, bw, depth;
		if (p && XGetGeometry(dpy, p, &r, &x, &y, &w, &h, &bw, &depth) && (int)depth == DefaultDepth(dpy, DefaultScreen(dpy)))
			rootpm = p;
	}
	if (data)
		XFree(data);
}

static void draw_canvas(Widget *wd, Surface *s)
{
	if (rootpm)
		XCopyArea(dpy, rootpm, s->pm, draw_gc(), wd->x, wd->y, (unsigned)wd->w, (unsigned)wd->h, wd->x, wd->y);
	else
		fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_DESKTOP);
	if (!cfg.icons)
		return;
	for (int i = 0; i < nitems; i++)   /* (the focused one last: its whole name, over those below it) */
		if (i != focus)
			draw_item(s, &items[i], 0, 0, 0);
	if (focus >= 0 && focus < nitems)
		draw_item(s, &items[focus], 0, 0, 0);
	if (ghosts)
		for (int i = 0; i < nitems; i++)
			if (items[i].sel)
				draw_item(s, &items[i], ghost_dx, ghost_dy, 1);
	if (banding) {   /* (the box: see-through blue, with its edge) */
		int x0 = band_x < press_x ? band_x : press_x, y0 = band_y < press_y ? band_y : press_y;
		int w = abs(band_x - press_x), h = abs(band_y - press_y);
		XRenderColor fillc = {0x3000 / 2, 0x6000 / 2, 0xc000 / 2, 0x6000};
		XRenderFillRectangle(dpy, PictOpOver, s->pic, &fillc, x0, y0, (unsigned)w, (unsigned)h);
		XSetForeground(dpy, draw_gc(), pixel(C_SELECT));
		XDrawRectangle(dpy, s->pm, draw_gc(), x0, y0, (unsigned)w, (unsigned)h);
	}
}

static void redraw(void)
{
	if (win)
		ui_damage(canvas);
}

/* Windows programs' icons came in (read in the background): they take the plain ones' place */
static void exe_icons_arrived(void)
{
	for (int i = 0; i < nitems; i++) {
		Item *it = &items[i];
		if (it->kind != D_FILE || !it->exe || it->icon[0] == '#')
			continue;
		char p[PATH_MAX];
		item_path(it, p, sizeof p);
		const char *key = exeicon_get(p);
		if (key)
			snprintf(it->icon, sizeof it->icon, "%s", key);
	}
	redraw();
}

/* ---------- selecting ---------- */

static void select_none(void)
{
	for (int i = 0; i < nitems; i++)
		items[i].sel = 0;
}

static int nselected(void)
{
	int n = 0;
	for (int i = 0; i < nitems; i++)
		n += items[i].sel;
	return n;
}

/* the selected files' paths (the special icons left out); how many (the caller frees them: xsel_free_paths) */
static int selected_paths(char ***out)
{
	char **v = calloc((size_t)(nitems ? nitems : 1), sizeof *v);
	int n = 0;
	for (int i = 0; v && i < nitems; i++)
		if (items[i].sel && items[i].kind == D_FILE) {
			char p[PATH_MAX + NAME_MAX + 2];
			item_path(&items[i], p, sizeof p);
			if ((v[n] = strdup(p)))
				n++;
		}
	*out = v;
	return n;
}

static void band_select(int add)
{
	int x0 = band_x < press_x ? band_x : press_x, y0 = band_y < press_y ? band_y : press_y;
	int x1 = band_x < press_x ? press_x : band_x, y1 = band_y < press_y ? press_y : band_y;
	for (int i = 0; i < nitems; i++) {
		const Item *it = &items[i];
		int ix = it->x + (CELL_W - ICON) / 2, iy = it->y + 2;
		int in = ix + ICON > x0 && ix < x1 && iy + ICON + 16 > y0 && iy < y1;
		items[i].sel = in || (add && items[i].sel);
	}
}

/* ---------- doing ---------- */

static void spawn_explorer(const char *a, const char *b)
{
	char *argv[] = {"deskpad-explorer", (char *)a, (char *)b, NULL};
	explorer_launch(argv, NULL);
}

static void open_item(int i)
{
	Item *it = &items[i];
	char p[PATH_MAX + NAME_MAX + 2];
	item_path(it, p, sizeof p);
	if (it->kind == D_COMPUTER)
		spawn_explorer(COMPUTER, NULL);
	else if (it->kind != D_FILE)
		spawn_explorer(p, NULL);
	else if (it->dir)
		spawn_explorer(p, NULL);
	else
		explorer_open(p);
}

static void open_selected(void)
{
	for (int i = 0; i < nitems; i++)
		if (items[i].sel)
			open_item(i);
}

static void properties(int i)
{
	if (i >= 0 && items[i].kind == D_COMPUTER) {   /* (My Computer's: System Properties, as Windows had) */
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
	if (items[i].kind != D_FILE) {
		item_path(&items[i], paths[0], sizeof paths[0]);
		argv[n++] = paths[0];
	} else
		for (int k = 0; k < nitems && n < 65; k++)
			if (items[k].sel && items[k].kind == D_FILE) {
				item_path(&items[k], paths[n - 2], sizeof paths[0]);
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
	for (int i = 0; yes && i < del_n; i++)
		failed |= (del_forever ? fs_delete(del_paths[i]) : fs_trash(del_paths[i])) != 0;
	if (yes && !del_forever && del_n)
		sound_event("recycle");
	xsel_free_paths(del_paths, del_n);
	del_paths = NULL, del_n = 0;
	if (failed)
		ui_message(_("Desktop"), del_forever ? _("Some of the files couldn't be deleted.")
		                                     : _("Some of the files couldn't be moved to the Recycle Bin."));
	reload();
}

static void delete_selected(int forever)
{
	if (del_paths)
		return;
	del_n = selected_paths(&del_paths);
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
		snprintf(msg, sizeof msg, forever ? _("Are you sure you want to delete these %d items for good?")
		                                  : _("Are you sure you want to send these %d items to the Recycle Bin?"), del_n);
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
	reload();
}

static void empty_trash(void)
{
	ui_confirm(_("Confirm Multiple File Delete"), _("Are you sure you want to delete everything in the Recycle Bin for good?"),
	           "dialog-warning", _("Yes"), _("No"), emptied, NULL);
}

static void cut_copy(int cut)
{
	char **v;
	int n = selected_paths(&v);
	if (n)
		xsel_clip_set(v, n, cut);
	xsel_free_paths(v, n);
}

/* the files pasted or dropped: where they're to go (their names known once they're there) */
static void remember_place(char **paths, int n, int x, int y)
{
	for (int i = 0; i < n && npending < 64; i++) {
		const char *b = strrchr(paths[i], '/');
		snprintf(pending[npending].name, sizeof pending[0].name, "%s", b ? b + 1 : paths[i]);
		/* (several: one after the other down the column) */
		pending[npending].x = x - CELL_W / 2, pending[npending].y = y - ICON / 2 + i * CELL_H;
		npending++;
	}
}

static void xfer_after(int ok)
{
	(void)ok;
	reload();
}

static int paste_x = -1, paste_y = -1, paste_links;

/* links to them, here: "Shortcut to X" (Paste Shortcut, Create Shortcut) */
static void make_links(char **paths, int n, const char *dir)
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
		if (paste_x >= 0 && npending < 64) {
			snprintf(pending[npending].name, sizeof pending[0].name, "%s", name);
			pending[npending].x = paste_x + i * 0, pending[npending].y = paste_y + i * CELL_H;
			npending++;
		}
	}
}

static void got_clipboard(char **paths, int n, int cut)
{
	if (!n) {
		ui_message(_("Desktop"), _("There are no files on the clipboard to paste."));
		return;
	}
	if (paste_links) {
		make_links(paths, n, desk);
		reload();
		return;
	}
	if (paste_x >= 0)
		remember_place(paths, n, paste_x + CELL_W / 2, paste_y + ICON / 2);
	if (xfer_start(paths, n, desk, cut, cut, xfer_after) != 0)
		ui_message(_("Desktop"), _("The files couldn't be pasted."));
}

static void paste(int links, int x, int y)
{
	paste_x = x, paste_y = y, paste_links = links;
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

static void end_rename(int commit)
{
	if (renaming < 0)
		return;
	int i = -1;
	for (int k = 0; k < nitems; k++)
		if (!strcmp(items[k].name, rename_name))
			i = k;
	renaming = -1;
	edit->hidden = 1;
	win->focus = canvas;
	if (commit && i >= 0 && *edit->text && strcmp(edit->text, items[i].label)) {
		Item *it = &items[i];
		const char *want = edit->text;
		char from[PATH_MAX + NAME_MAX + 2], to[PATH_MAX + NAME_MAX + 2];
		item_path(it, from, sizeof from);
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
		else if (snprintf(to, sizeof to, "%s/%s", desk, want) >= (int)sizeof to)
			ui_message(_("Rename"), _("That name is too long."));
		else if (access(to, F_OK) == 0)
			ui_message(_("Rename"), _("There is already a file by that name."));
		else if (rename(from, to) != 0)
			ui_message(_("Rename"), _("The file couldn't be renamed."));
		else
			snprintf(it->name, sizeof it->name, "%s", want);   /* (its place goes with it) */
		save_positions();
		reload();
	}
	ui_redraw(win);
}

static void rename_enter(Widget *w) { (void)w; end_rename(1); }
static void rename_escape(Widget *w) { (void)w; end_rename(0); }
static void rename_blur(Widget *w) { (void)w; end_rename(1); }

/* the box as big as the name in it, as Windows' was: wider as it's typed, up to a little more than the names'
   width, then a line more at a time; centred under the icon, and kept on the screen */
#define RENAME_MAX_W (LABEL_W + 24)
static void rename_fit(void)
{
	if (renaming < 0 || renaming >= nitems)
		return;
	const Item *it = &items[renaming];
	int w, h, ox = edit->x, oy = edit->y, ow = edit->w, oh = edit->h;
	ui_edit_fit(edit, 20, RENAME_MAX_W, &w, &h);
	int x = it->x + (CELL_W - w) / 2, y = it->y + 2 + ICON + 2;
	x = x + w > scr_w ? scr_w - w : x;
	x = x < 0 ? 0 : x;
	if (y + h > scr_h)   /* (at the bottom: it grows upwards instead) */
		y = scr_h - h > 0 ? scr_h - h : 0;
	edit->x = x, edit->y = y, edit->w = w, edit->h = h;
	if (!edit->hidden && (ox != x || oy != y || ow != w || oh != h)) {   /* (what the old box covered, uncovered) */
		int x0 = ox < x ? ox : x, y0 = oy < y ? oy : y;
		int x1 = ox + ow > x + w ? ox + ow : x + w, y1 = oy + oh > y + h ? oy + oh : y + h;
		ui_damage_rect(win, x0 - 3, y0 - 3, x1 - x0 + 6, y1 - y0 + 6);
	}
}

static void rename_typed(Widget *w)
{
	(void)w;
	rename_fit();
}

static void start_rename(int i)
{
	if (i < 0 || i >= nitems)
		return;
	Item *it = &items[i];
	renaming = i;
	snprintf(rename_name, sizeof rename_name, "%s", it->name);
	ui_set_text(edit, it->label);
	edit->hidden = 1;   /* (sized before it's shown: nothing to uncover yet) */
	rename_fit();
	edit->hidden = 0;
	/* (a file's name without its extension selected, as Windows did; a shortcut's, all of it) */
	const char *dot = it->kind == D_FILE && !it->dir && !strcmp(it->label, it->name) ? strrchr(it->label, '.') : NULL;
	if (dot && dot > it->label)
		ui_edit_select(edit, 0, (int)(dot - it->label));
	else
		edit->all_selected = 1;
	win->focus = edit;
	ui_redraw(win);
}

/* ---------- new things ---------- */

static int new_x = -1, new_y = -1;

static void place_new(const char *name)
{
	if (new_x >= 0 && npending < 64) {
		snprintf(pending[npending].name, sizeof pending[0].name, "%s", name);
		pending[npending].x = new_x, pending[npending].y = new_y;
		npending++;
	}
	reload();
	for (int k = 0; k < nitems; k++)
		if (!strcmp(items[k].name, name)) {
			select_none();
			items[k].sel = 1;
			focus = k;
			start_rename(k);
		}
}

static void new_folder(void)
{
	char name[NAME_MAX + 1], p[PATH_MAX + NAME_MAX + 2];
	fs_unique(desk, _("New Folder"), 0, name, sizeof name);
	snprintf(p, sizeof p, "%s/%s", desk, name);
	if (mkdir(p, 0755) != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, _("The folder couldn't be made.\n\n%s."), strerror(errno));
		ui_message(_("Desktop"), msg);
		return;
	}
	place_new(name);
}

static void new_file(const char *tmpl)
{
	char want[NAME_MAX + 1], name[NAME_MAX + 1];
	if (tmpl) {
		const char *b = strrchr(tmpl, '/');
		snprintf(want, sizeof want, "%s", b ? b + 1 : tmpl);
	} else
		snprintf(want, sizeof want, "%s.txt", _("New Text Document"));
	if (fs_new_file(desk, want, tmpl, name, sizeof name) != 0) {
		char msg[512];
		snprintf(msg, sizeof msg, _("The file couldn't be made.\n\n%s."), strerror(errno));
		ui_message(_("Desktop"), msg);
		return;
	}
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
		fs_unique(desk, name, 0, file, sizeof file);
		snprintf(path, sizeof path, "%s/%s", desk, file);
		if (symlink(t, path) != 0) {
			ui_message(_("Create Shortcut"), _("The shortcut couldn't be made."));
			return;
		}
	} else {   /* (an address, or a command: a launcher, trusted: it's the user's own) */
		int url = strstr(t, "://") != NULL;
		char want[NAME_MAX + 1];
		snprintf(want, sizeof want, "%.240s.desktop", name);
		fs_unique(desk, want, 0, file, sizeof file);
		snprintf(path, sizeof path, "%s/%s", desk, file);
		FILE *f = fopen(path, "w");
		if (!f) {
			ui_message(_("Create Shortcut"), _("The shortcut couldn't be made."));
			return;
		}
		fprintf(f, "[Desktop Entry]\nType=%s\nName=%s\n%s=%s\nIcon=%s\n", url ? "Link" : "Application", name,
		        url ? "URL" : "Exec", t, url ? "text-html" : "application-x-executable");
		fclose(f);
		chmod(path, 0755);
	}
	ui_close(sc_win);
	place_new(file);
	end_rename(0);   /* (named already) */
}

static void sc_cancel(Widget *w)
{
	ui_close(w->win);
}

static void new_shortcut(void)
{
	if (sc_win) {
		XRaiseWindow(dpy, sc_win->xwin);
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

/* ---------- the menus ---------- */

#define MAX_TEMPLATES 30
static char *tmpl_path[MAX_TEMPLATES];
static char *tmpl_label[MAX_TEMPLATES];
static int ntmpl;

enum {
	M_OPEN = 1, M_EXPLORE, M_OPENWITH, M_CUT, M_COPY, M_COPY_PATH, M_LINK, M_DELETE, M_RENAME, M_PROPS, M_EMPTY,
	M_BY_NAME, M_BY_TYPE, M_BY_SIZE, M_BY_DATE, M_AUTO, M_GRID, M_LINEUP, M_SHOW, M_REFRESH, M_PASTE, M_PASTE_LINK,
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
	for (int i = 0; i < nitems; i++)
		items[i].placed = 0;
	for (int i = 0; i < nitems; i++) {
		int x, y;
		free_slot(items[i].x, items[i].y, i, &x, &y);
		items[i].x = x, items[i].y = y, items[i].placed = 1;
	}
	save_positions();
	redraw();
}

static void chosen(UiWindow *uw, int id)
{
	(void)uw;
	int i = menu_item;
	switch (id) {
	case M_OPEN:
		open_selected();
		break;
	case M_EXTRACT_HERE:
	case M_EXTRACT_TO:
	case M_SCAN:
	case M_ARCHIVE: {
		char **v;
		int n = selected_paths(&v);
		archive_run(id == M_EXTRACT_HERE ? "--extract-here" : id == M_EXTRACT_TO ? "--extract-to" : id == M_SCAN ? "--scan"
		                                                                                               : "--add", v, n);
		xsel_free_paths(v, n);
		break;
	}
	case M_EXPLORE:
		if (i >= 0)
			open_item(i);
		break;
	case M_OPENWITH:
		if (i >= 0 && items[i].kind == D_FILE) {
			char p[PATH_MAX + NAME_MAX + 2];
			item_path(&items[i], p, sizeof p);
			const char *files[] = {p};
			openwith_open(items[i].type, files, 1, NULL);
		}
		break;
	case M_CUT: cut_copy(1); break;
	case M_COPY: cut_copy(0); break;
	case M_COPY_PATH: {
		char **v;
		int n = selected_paths(&v);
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
		int n = selected_paths(&v);
		paste_x = i >= 0 ? items[i].x + CELL_W : -1, paste_y = i >= 0 ? items[i].y : -1;
		make_links(v, n, desk);
		xsel_free_paths(v, n);
		paste_x = -1;
		reload();
		break;
	}
	case M_DELETE: delete_selected(0); break;
	case M_RENAME: start_rename(i); break;
	case M_PROPS: properties(i); break;
	case M_EMPTY: empty_trash(); break;
	case M_BY_NAME: case M_BY_TYPE: case M_BY_SIZE: case M_BY_DATE:
		arrange(id == M_BY_NAME ? SORT_NAME : id == M_BY_TYPE ? SORT_TYPE : id == M_BY_SIZE ? SORT_SIZE : SORT_DATE);
		save_positions();
		redraw();
		break;
	case M_AUTO:
		setting_set("auto_arrange", !cfg.auto_arrange);
		reload();
		if (!cfg.auto_arrange)
			save_positions();
		break;
	case M_GRID:
		setting_set("align_to_grid", !cfg.grid);
		settings();
		if (cfg.grid)
			line_up();
		break;
	case M_LINEUP: line_up(); break;
	case M_SHOW:
		setting_set("icons", !cfg.icons);
		reload();
		break;
	case M_REFRESH: reload(); break;
	case M_PASTE: paste(0, new_x, new_y); break;
	case M_PASTE_LINK: paste(1, new_x, new_y); break;
	case M_NEW_FOLDER: new_folder(); break;
	case M_NEW_SHORTCUT: new_shortcut(); break;
	case M_NEW_TEXT: new_file(NULL); break;
	case M_DESK_PROPS: properties(-1); break;
	default:
		if (id >= M_TEMPLATE && id < M_TEMPLATE + ntmpl)
			new_file(tmpl_path[id - M_TEMPLATE]);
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
	arr[na++] = (UiMenuItem){.label = _("Auto Arrange"), .id = M_AUTO, .checked = cfg.auto_arrange};
	arr[na++] = (UiMenuItem){.label = _("Align to Grid"), .id = M_GRID, .checked = cfg.grid};
	arr[na++] = (UiMenuItem){.label = _("Show Desktop Icons"), .id = M_SHOW, .checked = cfg.icons};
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
	m[n++] = (UiMenuItem){.label = _("Line Up Icons"), .id = M_LINEUP, .disabled = cfg.auto_arrange || !cfg.icons};
	m[n++] = (UiMenuItem){.label = _("Refresh"), .id = M_REFRESH};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("Paste"), .id = M_PASTE, .disabled = !paste_ok};
	m[n++] = (UiMenuItem){.label = _("Paste Shortcut"), .id = M_PASTE_LINK, .disabled = !paste_ok};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("New"), .sub = nw, .nsub = nn};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("Properties"), .id = M_DESK_PROPS};
	menu_item = -1;
	ui_menu(win, m, n, x_root, y_root, chosen);
}

static void item_menu(int i, int x_root, int y_root, int extended)
{
	UiMenuItem m[24];
	int n = 0, files = 0, arcs = 1;
	for (int k = 0; k < nitems; k++) {
		files += items[k].sel && items[k].kind == D_FILE;
		if (items[k].sel)   /* (archives alone: Extract) */
			arcs &= items[k].kind == D_FILE && !items[k].dir && !items[k].launcher && archive_is(items[k].name);
	}
	const Item *it = &items[i];
	m[n++] = (UiMenuItem){.label = _("Open"), .id = M_OPEN, .bold = 1};
	if (it->dir || it->kind != D_FILE)
		m[n++] = (UiMenuItem){.label = _("Explore"), .id = M_EXPLORE};
	if (it->kind == D_FILE && !it->dir && !it->launcher)
		m[n++] = (UiMenuItem){.label = _("Open With..."), .id = M_OPENWITH};
	if (it->kind == D_TRASH)
		m[n++] = (UiMenuItem){.label = _("Empty Recycle Bin"), .id = M_EMPTY, .disabled = !trash_full};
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
	m[n++] = (UiMenuItem){.label = _("Rename"), .id = M_RENAME, .disabled = nselected() > 1};
	m[n++] = (UiMenuItem){.separator = 1};
	m[n++] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS, .disabled = it->kind == D_TRASH};
	menu_item = i;
	ui_menu(win, m, n, x_root, y_root, chosen);
}

/* ---------- dragging and dropping ---------- */

/* what's under a drop: a folder's path, "trash:", "launch:<launcher>", the desktop folder; 0: nothing takes it */
static int drop_over(int x, int y, char *dir, size_t n)
{
	char **mine;
	int own = xsel_dragging(&mine);
	int i = item_at(x, y);
	int old_dt = drop_target, new_dt = -1, ok = 1;
	ghosts = own > 0;
	if (ghosts) {
		ghost_dx = x - press_x, ghost_dy = y - press_y;
		xsel_drag_ghost_visible(0);
	}
	if (i >= 0 && !(own && items[i].sel)) {
		const Item *it = &items[i];
		char p[PATH_MAX + NAME_MAX + 2];
		item_path(it, p, sizeof p);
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
			snprintf(dir, n, "%s", desk);
	} else
		snprintf(dir, n, "%s", desk);
	drop_target = new_dt;
	if (ghosts || drop_target != old_dt)
		redraw();
	return ok;
}

static void drop_leave(void)
{
	int had = ghosts || drop_target >= 0;
	ghosts = 0;
	drop_target = -1;
	xsel_drag_ghost_visible(1);
	if (had)
		redraw();
}

/* the desktop's own icons dropped on it: moved there */
static void move_selected(int dx, int dy)
{
	for (int i = 0; i < nitems; i++)
		if (items[i].sel)
			items[i].placed = 0;
	for (int i = 0; i < nitems; i++) {
		if (!items[i].sel)
			continue;
		int x = items[i].x + dx, y = items[i].y + dy;
		/* (kept on the screen) */
		x = x < wa_x ? wa_x : x > wa_x + wa_w - CELL_W ? wa_x + wa_w - CELL_W : x;
		y = y < wa_y ? wa_y : y > wa_y + wa_h - CELL_H ? wa_y + wa_h - CELL_H : y;
		if (cfg.grid || taken(x, y, i))
			free_slot(x, y, i, &x, &y);
		items[i].x = x, items[i].y = y, items[i].placed = 1;
	}
	if (cfg.auto_arrange)   /* (auto: they go back in line; only the order changes, by where they were put) */
		arrange(sort_key);
	save_positions();
	redraw();
}

static int last_drop_x, last_drop_y;

static int drop_files(char **paths, int n, const char *dir, int move)
{
	char **mine;
	int own = xsel_dragging(&mine);
	ghosts = 0;
	drop_target = -1;
	if (!strcmp(dir, "trash:")) {
		int failed = 0;
		for (int i = 0; i < n; i++)
			failed |= fs_trash(paths[i]) != 0;
		if (failed)
			ui_message(_("Desktop"), _("Some of the files couldn't be moved to the Recycle Bin."));
		else
			sound_event("recycle");
		reload();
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
	if (own && !strcmp(dir, desk)) {   /* (moved about on the desktop) */
		move_selected(ghost_dx, ghost_dy);
		return 0;
	}
	if (move == 2) {   /* (as Windows did: moved on the same disk, copied to another) */
		struct stat a, b;
		move = lstat(paths[0], &a) == 0 && stat(dir, &b) == 0 && a.st_dev == b.st_dev;
	}
	if (!strcmp(dir, desk))
		remember_place(paths, n, last_drop_x, last_drop_y);
	return xfer_start(paths, n, dir, move, 0, xfer_after) == 0 ? 0 : -1;
}

static int drop_over_at(int x, int y, char *dir, size_t n)
{
	last_drop_x = x, last_drop_y = y;
	return drop_over(x, y, dir, n);
}

static void clip_lost(void)
{
}

static const XselHooks hooks = {drop_over_at, drop_leave, drop_files, clip_lost};

static void drag_finished(void)
{
	ghosts = 0;
	drop_target = -1;
	redraw();
}

/* ---------- the mouse ---------- */

static void activate_me(Time t)
{
	/* (the window manager: no window's active now, the desktop has the keyboard) */
	XClientMessageEvent m = {.type = ClientMessage, .window = win->xwin, .format = 32,
	                         .message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False)};
	m.data.l[0] = 2, m.data.l[1] = (long)t;
	XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, (XEvent *)&m);
}

static int canvas_event(Widget *wd, XEvent *e)
{
	(void)wd;
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (renaming >= 0)
			end_rename(1);
		activate_me(b->time);
		int i = item_at(b->x, b->y), ctrl = (b->state & ControlMask) != 0, shift = (b->state & ShiftMask) != 0;
		if (b->button == Button1) {
			if (i >= 0 && i == last_click_item && b->time - last_click < 500 && !ctrl) {   /* (a double-click) */
				last_click = 0;
				open_selected();
				return 1;
			}
			last_click = b->time, last_click_item = i;
			press_x = b->x, press_y = b->y, pressing = 1, moving = 0, banding = 0;
			if (i < 0) {
				if (!ctrl && !shift)
					select_none();
				banding = 1;
				band_x = b->x, band_y = b->y;
			} else if (ctrl)
				items[i].sel = !items[i].sel;
			else if (!items[i].sel) {
				select_none();
				items[i].sel = 1;
			}
			if (i >= 0)
				focus = i;
			redraw();
		} else if (b->button == Button3) {
			if (i >= 0 && !items[i].sel) {
				select_none();
				items[i].sel = 1;
			}
			if (i >= 0)
				focus = i;
			redraw();
			new_x = b->x - CELL_W / 2, new_y = b->y - ICON / 2;
			if (i >= 0)
				item_menu(i, b->x_root, b->y_root, shift);
			else
				desktop_menu(b->x_root, b->y_root);
		}
		return 1;
	}
	if (e->type == MotionNotify && pressing) {
		XMotionEvent *m = &e->xmotion;
		if (banding) {
			band_x = m->x, band_y = m->y;
			band_select((m->state & ControlMask) != 0);
			redraw();
		} else if (!moving && (abs(m->x - press_x) > DRAG_START || abs(m->y - press_y) > DRAG_START)) {
			moving = 1;
			char **v;
			int n = selected_paths(&v);
			if (n) {
				int pi = focus >= 0 && focus < nitems && items[focus].sel && items[focus].kind == D_FILE ? focus : -1;
				for (int k = 0; pi < 0 && k < nitems; k++)
					if (items[k].sel && items[k].kind == D_FILE)
						pi = k;
				if (pi >= 0)
					xsel_drag_preview(items[pi].icon, items[pi].label, n);
				if (xsel_drag(v, n, drag_finished) == 0)   /* (files: out to Explorer too) */
					pressing = 0;
			}
			xsel_free_paths(v, n);
		}
		if (moving && pressing) {   /* (the special icons alone: moved about here) */
			ghosts = 1;
			ghost_dx = m->x - press_x, ghost_dy = m->y - press_y;
			redraw();
		}
		return 1;
	}
	if (e->type == ButtonRelease && pressing) {
		XButtonEvent *b = &e->xbutton;
		pressing = 0;
		if (banding) {
			banding = 0;
			redraw();
		} else if (moving) {
			ghosts = 0;
			move_selected(b->x - press_x, b->y - press_y);
		} else {
			int i = item_at(b->x, b->y);   /* (a click on one of several selected: it alone) */
			if (i >= 0 && !(b->state & (ControlMask | ShiftMask)) && nselected() > 1) {
				select_none();
				items[i].sel = 1;
				redraw();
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
		return nitems ? 0 : -1;
	int best = -1;
	long best_d = 0;
	for (int i = 0; i < nitems; i++) {
		if (i == from)
			continue;
		int ddx = items[i].x - items[from].x, ddy = items[i].y - items[from].y;
		if ((dx && (ddx * dx <= 0 || abs(ddy) > abs(ddx))) || (dy && (ddy * dy <= 0 || abs(ddx) > abs(ddy))))
			continue;
		long d = (long)ddx * ddx + (long)ddy * ddy;
		if (best < 0 || d < best_d)
			best = i, best_d = d;
	}
	return best;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (renaming >= 0)
		return 0;   /* (the name's box has it) */
	int ctrl = (state & ControlMask) != 0, shift = (state & ShiftMask) != 0, alt = (state & Mod1Mask) != 0;
	int to = -1;
	switch (sym) {
	case XK_Left: to = neighbour(focus, -1, 0); break;
	case XK_Right: to = neighbour(focus, 1, 0); break;
	case XK_Up: to = neighbour(focus, 0, -1); break;
	case XK_Down: to = neighbour(focus, 0, 1); break;
	case XK_Home: to = nitems ? 0 : -1; break;
	case XK_End: to = nitems - 1; break;
	case XK_Return:
	case XK_KP_Enter:
		if (alt)
			properties(focus);
		else
			open_selected();
		return 1;
	case XK_Delete:
	case XK_KP_Delete:
		delete_selected(shift);
		return 1;
	case XK_Escape:
		if (banding || pressing) {
			banding = pressing = moving = ghosts = 0;
			redraw();
		} else if (nselected()) {
			select_none();
			redraw();
		}
		return 1;
	case XK_F2:
		if (focus >= 0 && nselected() == 1)
			start_rename(focus);
		return 1;
	case XK_F5:
		reload();
		return 1;
	case XK_F10:
		if (!shift)
			return 0;
		/* fall through */
	case XK_Menu: {
		int x, y;
		ui_root_pos(canvas, &x, &y);
		if (focus >= 0 && items[focus].sel)
			item_menu(focus, x + items[focus].x + CELL_W / 2, y + items[focus].y + CELL_H / 2, 0);
		else
			desktop_menu(x + wa_x + wa_w / 2, y + wa_y + wa_h / 2);
		return 1;
	}
	default:
		if (ctrl && (sym == XK_a || sym == XK_A)) {
			for (int i = 0; i < nitems; i++)
				items[i].sel = 1;
			redraw();
			return 1;
		}
		if (ctrl && (sym == XK_c || sym == XK_C || sym == XK_x || sym == XK_X)) {
			cut_copy(sym == XK_x || sym == XK_X);
			return 1;
		}
		if (ctrl && (sym == XK_v || sym == XK_V)) {
			paste(0, -1, -1);
			return 1;
		}
		/* (a letter: the next icon whose name starts with what's been typed in the last second) */
		if (!ctrl && !alt && sym > 0x20 && sym < 0x7f) {
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			long now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
			size_t l = now - typed_at > 1000 ? 0 : strlen(typed);
			typed_at = now;
			if (l + 1 < sizeof typed)
				typed[l++] = (char)tolower((int)sym), typed[l] = 0;
			/* (one letter: from the one after the focused; more: from the focused, as it may match still) */
			int start = focus < 0 ? 0 : l == 1 ? focus + 1 : focus;
			for (int k = 0; k < nitems; k++) {
				int i = (start + k) % nitems;
				if (!strncasecmp(items[i].label, typed, l)) {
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
			select_none();
		items[to].sel = 1;
		focus = to;
		redraw();
	}
	return 1;
}

/* ---------- changes ---------- */

static void reload_soon(void *arg)
{
	(void)arg;
	reload();
}

static void watched(void *arg)
{
	(void)arg;
	char buf[8192];
	while (read(ino, buf, sizeof buf) > 0)
		;
	ui_timer_cancel(reload_soon, NULL);
	ui_timer(200, reload_soon, NULL);
}

static void watch(void)
{
	if (ino < 0)
		return;
	uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_CLOSE_WRITE | IN_DELETE_SELF |
	                IN_MOVE_SELF;
	inotify_add_watch(ino, desk, mask);
	inotify_add_watch(ino, trash_files, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
}

static void resized(void)
{
	int w, h;
	ui_screen_size(&w, &h);
	if (w == scr_w && h == scr_h)
		return;
	scr_w = w, scr_h = h;
	XMoveResizeWindow(dpy, win->xwin, 0, 0, (unsigned)w, (unsigned)h);
	canvas->w = w, canvas->h = h;
	read_rootpm();
	reload();
}

static int hook(XEvent *e)
{
	if (e->type == PropertyNotify && e->xproperty.window == root) {
		if (e->xproperty.atom == a_rootpm) {   /* (a new wallpaper) */
			read_rootpm();
			redraw();
		} else if (e->xproperty.atom == a_workarea) {   /* (the taskbar moved, or grew) */
			int was_x = wa_x, was_y = wa_y;
			workarea();
			if (wa_x != was_x || wa_y != was_y)
				for (int i = 0; i < nitems; i++)
					items[i].x += wa_x - was_x, items[i].y += wa_y - was_y;
			reload();
		}
		return 0;
	}
	if (e->type == ConfigureNotify && e->xconfigure.window == root) {
		resized();
		return 0;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_me) {   /* (Display Properties: settings changed) */
		reload();
		return 1;
	}
	return 0;
}

static void on_resize(UiWindow *uw)
{
	canvas->w = uw->w, canvas->h = uw->h;
}

static void ignore_close(UiWindow *uw)
{
	(void)uw;   /* (the desktop window is never closed by Esc or WM_DELETE_WINDOW) */
}

int desktop_main(void)
{
	dpy = ui_display();
	root = DefaultRootWindow(dpy);
	a_me = XInternAtom(dpy, "_DESKPAD_DESKTOP", False);
	if (XGetSelectionOwner(dpy, a_me) != None)
		return 0;   /* (one's running) */
	a_rootpm = XInternAtom(dpy, "_XROOTPMAP_ID", False);
	a_workarea = XInternAtom(dpy, "_NET_WORKAREA", False);
	options_load();
	if (!config_user_dir("DESKTOP", "Desktop", desk, sizeof desk))
		snprintf(desk, sizeof desk, "%s/Desktop", getenv("HOME") ? getenv("HOME") : "");
	mkdir(desk, 0755);
	char real[PATH_MAX];
	if (realpath(desk, real))
		snprintf(desk, sizeof desk, "%s", real);
	char t[PATH_MAX];
	fs_trash_dir(t, sizeof t);
	snprintf(trash_files, sizeof trash_files, "%s/files", t);
	ui_screen_size(&scr_w, &scr_h);
	win = ui_window(_("Desktop"), scr_w, scr_h, 0);
	if (!win)
		return 1;
	XSetSelectionOwner(dpy, a_me, win->xwin, CurrentTime);
	Atom type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	XChangeProperty(dpy, win->xwin, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&desktop, 1);
	XMoveWindow(dpy, win->xwin, 0, 0);
	win->on_key = on_key;
	win->on_resize = on_resize;
	win->on_close = ignore_close;
	canvas = ui_add(win, UI_CUSTOM, 0, 0, scr_w, scr_h, "");
	canvas->draw = draw_canvas;
	canvas->event = canvas_event;
	edit = ui_add(win, UI_EDIT, 0, 0, 96, 21, "");
	edit->hidden = 1;
	edit->on_activate = rename_enter;
	edit->on_escape = rename_escape;
	edit->on_blur = rename_blur;
	edit->on_change = rename_typed;
	edit->wrap = 1;
	win->focus = canvas;
	XRenderColor blue = {0x0000, 0x0000, 0x8000 / 2, 0x8000};   /* (premultiplied: navy at half) */
	tint = XRenderCreateSolidFill(dpy, &blue);
	XRenderColor ga = {0x8800, 0x8800, 0x8800, 0x8800};   /* (~53% alpha: dragged icon ghosts) */
	ghost_alpha = XRenderCreateSolidFill(dpy, &ga);
	XWindowAttributes ra;   /* (the root's changes: the wallpaper, the work area, its size) */
	XGetWindowAttributes(dpy, root, &ra);
	XSelectInput(dpy, root, ra.your_event_mask | PropertyChangeMask | StructureNotifyMask);
	xsel_init(win->xwin, &hooks, hook);   /* (its hook takes X's events first; ours gets the rest) */
	exeicon_init(exe_icons_arrived);
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino >= 0) {
		mkdir(t, 0700);
		mkdir(trash_files, 0700);
		watch();
		ui_watch(ino, watched, NULL);
	}
	read_rootpm();
	reload();
	ui_timer(3000, trash_poll, NULL);
	ui_show(win);
	fm1_start();
	ui_run();
	xsel_handoff();
	return 0;
}
