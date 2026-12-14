/* deskpad-explorer: the file explorer, Windows 2000 style: menu bar, toolbar, address bar, the web view
 * pane describing the selection, and the folder in Large Icons, Small Icons, List or Details.
 * `deskpad-explorer [folder or file]`. */
#define _GNU_SOURCE         /* (nftw, pipe2) */
#include "evsound.h"
#include "explorer.h"
#include "browse.h"
#include "folderopts.h"
#include "mime.h"
#include "input.h"
#include "openwith.h"
#include "recent.h"

#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <unistd.h>

#define PANE_W 190
#define TREE_W 210       /* the Folders bar */
#define BAND_H 26        /* the toolbar */
#define ADDR_H 26        /* the address bar */
#define TABS_H 24        /* the tabs (only with two or more) */
#define MAX_TABS 16
#define STATUS_H 20
#define MAX_HISTORY 64
#define MAX_SEL 4096

static UiWindow *win;
static Widget *menubar, *toolbar, *addr, *go_btn, *addr_label, *pane, *list, *status, *rename_edit, *tree, *tabbar, *sbox;
static BFont *title_font;

static char cwd[PATH_MAX];
static Entry *ents;
static int nents;
static int in_trash;   /* looking at the Trash: its own columns, Restore and Empty Trash */
/* searching (the box beside the address): the files found under the folder, in the list in its place */
static int in_search, search_pending;
static int in_quick;   /* (the results are Quick access's: its folders, and what was opened lately) */   /* (search_pending: the list's refresh is on its way) */
static Entry *sres;           /* (what's been found, each with its path) */
static int nsres, csres;
static char search_hint[NAME_MAX + 64];
static void search_end(int reload);
static void search_go(void);
static void search_hint_set(void);
static void search_refresh(void *arg);
static int in_computer;   /* looking at My Computer: the disks, from UDisks (cwd is COMPUTER then) */
static char vol_obj[MAX_VOLUMES][256], vol_mount[MAX_VOLUMES][4096], vol_icon[MAX_VOLUMES][64];   /* (its entries') */
static unsigned long long vol_total[MAX_VOLUMES], vol_free[MAX_VOLUMES];
static int vol_mounted[MAX_VOLUMES];
static char cwd_vol[256], cwd_vol_mount[4096];   /* (a removable disk the folder shown is on: gone, My Computer then) */
static int view = UI_VIEW_ICONS, show_hidden, sort_by = SORT_NAME, sort_desc, show_pane = 1, show_tree;
static char *back_hist[MAX_HISTORY], *fwd_hist[MAX_HISTORY];
static int nback, nfwd;
static int ino = -1, ino_wd = -1;
static int renaming = -1;            /* 1 while a name is being typed in place (else -1) */
static char rename_path[PATH_MAX];   /* (what's being renamed: by path, since a reload reorders the list) */
static char status_left[256], status_right[128];

static void load(int keep_selection);
static void disk_size_text(unsigned long long bytes, char *out, size_t n);
static void apply_dims(void);
static int navigate(const char *path, int remember);
static void start_rename(int i);
static int ntabs = 1;

/* ---------- small helpers ---------- */

/* the entry's full path; an empty string if it wouldn't fit (so nothing acts on a cut-short path) */
static void path_of(int i, char *out, size_t n)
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

static const char *path_label(const char *path)
{
	const Volume *v = disks_for_path(path);
	if (v && v->mtp && !strcmp(v->mount, path))
		return v->name;
	const char *b = strrchr(path, '/');
	return b && b[1] ? b + 1 : path;
}

/* the folder's name, as shown (the Trash by that name, not "files") */
static const char *folder_name(void)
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

static int selected(int *out, int max)
{
	return ui_list_selected(list, out, max);
}

/* something to paste: files we copied or cut, or whatever another program has on the clipboard (its
 * kind only shows when asked for) */
static int can_paste(void)
{
	char **p;
	int cut;
	return !in_trash && !in_computer && !fs_busy() && (xsel_clip_mine(&p, &cut) > 0 || xsel_clip_has_owner());
}

static void save_prefs(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	static const char *views[] = {"icons", "small", "list", "details", "thumbnails"}, *sorts[] = {"name", "size", "type", "date"};
	config_set(c, "view", "mode", views[view]);
	config_set_bool(c, "view", "hidden", show_hidden);
	config_set(c, "view", "sort", sorts[sort_by]);
	config_set_bool(c, "view", "descending", sort_desc);
	config_set_bool(c, "view", "pane", show_pane);
	config_set_bool(c, "view", "folders", show_tree);
	config_save(c, path);
	config_free(c);
}

static void load_prefs(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	const char *v = config_get(c, "view", "mode", "icons"), *s = config_get(c, "view", "sort", "name");
	view = !strcmp(v, "small") ? UI_VIEW_SMALL : !strcmp(v, "list") ? UI_VIEW_LIST : !strcmp(v, "details") ? UI_VIEW_DETAILS
	     : !strcmp(v, "thumbnails") ? UI_VIEW_THUMBS : UI_VIEW_ICONS;
	sort_by = !strcmp(s, "size") ? SORT_SIZE : !strcmp(s, "type") ? SORT_TYPE : !strcmp(s, "date") ? SORT_DATE : SORT_NAME;
	show_hidden = config_bool(c, "view", "hidden", 0);
	sort_desc = config_bool(c, "view", "descending", 0);
	show_pane = config_bool(c, "view", "pane", 1);
	show_tree = config_bool(c, "view", "folders", 1);
	config_free(c);
}

/* ---------- the status bar and the pane ---------- */

static off_t selection_size(const int *sel, int n, int *counting);

static void update_status(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), counting = 0;
	off_t total = n ? selection_size(sel, n, &counting) : 0;
	if (fs_busy())
		snprintf(status_left, sizeof status_left, _("Copying..."));
	else if (n)
		snprintf(status_left, sizeof status_left, P_("%d object selected", "%d objects selected", n), n);
	else if (in_search && !in_quick)
		snprintf(status_left, sizeof status_left, search_running() ? P_("Searching... %d found", "Searching... %d found", nents)
		                                                         : P_("%d object found", "%d objects found", nents), nents);
	else
		snprintf(status_left, sizeof status_left, P_("%d object", "%d objects", nents), nents);
	if (!n)
		for (int i = 0; i < nents; i++)
			total += ents[i].size;
	fs_size_text(total, status_right, sizeof status_right);
	if (counting)   /* (folders' sizes still being added up) */
		strncat(status_right, "...", sizeof status_right - strlen(status_right) - 1);
	if (in_computer)   /* (as Windows said where it was, there) */
		snprintf(status_right, sizeof status_right, "%s", _("My Computer"));
	ui_damage(status);
	ui_damage(pane);
}

static void draw_status(Widget *wd, Surface *s)
{
	int rw = 150;
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w - rw - 2, wd->h, BEVEL_THIN_IN);
	bevel(s->pm, wd->x + wd->w - rw, wd->y, rw, wd->h, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	int base = wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f);
	font_draw_fit(f, s, wd->x + 4, base, wd->w - rw - 10, C_TEXT, status_left);
	font_draw_fit(f, s, wd->x + wd->w - rw + 4, base, rw - 8, C_TEXT, status_right);
}

/* word-wrapped text in the pane; returns the y after it */
static int pane_text(Surface *s, BFont *f, int x, int y, int maxw, RGB c, const char *text)
{
	const char *p = text;
	while (*p) {
		int take = 0, last_sp = -1;
		while (p[take] && p[take] != '\n' && font_width(f, p, take + 1) <= maxw) {
			if (p[take] == ' ')
				last_sp = take;
			take++;
		}
		if (p[take] && p[take] != '\n' && last_sp > 0)
			take = last_sp;
		else if (!take && p[take] && p[take] != '\n')
			take = 1;
		font_draw(f, s, x, y + font_ascent(f), c, p, take);
		y += font_height(f) + 2;
		p += take;
		while (*p == ' ' || *p == '\n')
			p++;
	}
	return y;
}

/* My Computer's pane: the selected disk, with Windows 2000's pie of used and free space */
static void pie(Surface *s, int x, int y, int d, double used)
{
	Display *dp = draw_display();
	GC gc = draw_gc();
	int a = (int)(used * 360 * 64 + 0.5);
	for (int k = 6; k >= 0; k -= 6) {   /* (the rim below, then the top: a disc with some depth) */
		XSetForeground(dp, gc, pixel(k ? (RGB){0, 0, 128} : (RGB){0, 0, 255}));
		XFillArc(dp, s->pm, gc, x, y + k, (unsigned)d, (unsigned)(d / 2), 90 * 64, a);
		XSetForeground(dp, gc, pixel(k ? (RGB){128, 0, 128} : (RGB){255, 0, 255}));
		XFillArc(dp, s->pm, gc, x, y + k, (unsigned)d, (unsigned)(d / 2), 90 * 64 + a, 360 * 64 - a);
		if (k)
			fill(s->pm, x, y + d / 4, d, k, C_WINDOW), XSetForeground(dp, gc, pixel((RGB){0, 0, 128})),
			    XFillRectangle(dp, s->pm, gc, x, y + d / 4, (unsigned)d, 6);
	}
	XSetForeground(dp, gc, pixel(C_TEXT));
	XDrawArc(dp, s->pm, gc, x, y, (unsigned)d, (unsigned)(d / 2), 0, 360 * 64);
}

static void draw_computer_pane(Surface *s, int x, int y, int mw)
{
	Picture p = icons_lookup("computer", 32);
	if (p)
		icons_draw(s, p, x, y, 32);
	else
		file_glyph(K_FOLDER, s->pm, x, y, 32);
	y = pane_text(s, title_font, x, y + 38, mw, C_TEXT, _("My Computer")) + 2;
	gradient(s, x, y, mw, 2, C_ACTIVE1, C_WINDOW, 0);
	y += 12;
	BFont *f = ui_font(0), *b = ui_font(1);
	int sel[2], n = selected(sel, 2);
	char t[256], a[64], c[64];
	if (!disks_ready()) {
		pane_text(s, f, x, y, mw, C_TEXT, _("The disks can't be listed: UDisks isn't running (the udisks2 package)."));
		return;
	}
	if (n != 1) {
		pane_text(s, f, x, y, mw, C_TEXT, _("Select an item to view its description. Double-click a disk to open it; "
		                                  "right-click it to eject it or to remove it safely."));
		return;
	}
	int i = sel[0];
	y = pane_text(s, b, x, y, mw, C_TEXT, ents[i].name) + 2;
	y = pane_text(s, f, x, y, mw, C_TEXT, ents[i].desc) + 8;
	if (!vol_mounted[i]) {
		const char *note = i < MAX_VOLUMES && *vol_mount[i] ? _("Mounted.")
		                 : i < MAX_VOLUMES && !*vol_obj[i] ? _("No disk in the drive.")
		                 : _("Not mounted: open it to mount it.");
		pane_text(s, f, x, y, mw, C_GRAYTEXT, note);
		return;
	}
	disk_size_text(vol_total[i], a, sizeof a);
	snprintf(t, sizeof t, _("Capacity: %s"), a);
	y = pane_text(s, f, x, y, mw, C_TEXT, t);
	disk_size_text(vol_total[i] - vol_free[i], a, sizeof a);
	snprintf(t, sizeof t, _("Used: %s"), a);
	fill(s->pm, x, y + 3, 10, 10, (RGB){0, 0, 255});
	y = pane_text(s, f, x + 14, y, mw - 14, C_TEXT, t);
	disk_size_text(vol_free[i], c, sizeof c);
	snprintf(t, sizeof t, _("Free: %s"), c);
	fill(s->pm, x, y + 3, 10, 10, (RGB){255, 0, 255});
	y = pane_text(s, f, x + 14, y, mw - 14, C_TEXT, t) + 10;
	int d = mw < 120 ? mw : 120;
	pie(s, x, y, d, vol_total[i] ? (double)(vol_total[i] - vol_free[i]) / (double)vol_total[i] : 0);
}

/* the web view: the folder's name big, then what's selected (or the free space) */
static void draw_pane(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	int x = wd->x + 12, y = wd->y + 14, mw = wd->w - 24;
	if (in_computer) {
		draw_computer_pane(s, x, y, mw);
		return;
	}
	const Volume *cv = disks_for_path(cwd);
	const char *pane_ic = (cv && cv->mtp && !strcmp(cv->mount, cwd)) ? "phone" : "folder";
	Picture p = icons_lookup(pane_ic, 32);
	if (p)
		icons_draw(s, p, x, y, 32);
	else
		file_glyph(K_FOLDER, s->pm, x, y, 32);
	y = pane_text(s, title_font, x, y + 38, mw, C_TEXT, folder_name()) + 2;
	gradient(s, x, y, mw, 2, C_ACTIVE1, C_WINDOW, 0);
	y += 12;
	BFont *f = ui_font(0), *b = ui_font(1);
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	char t[256], sz[64];
	if (n == 1) {
		Entry *e = &ents[sel[0]];
		y = pane_text(s, b, x, y, mw, C_TEXT, e->name) + 2;
		y = pane_text(s, f, x, y, mw, C_TEXT, e->desc) + 8;
		char orig[PATH_MAX], when[64], p[PATH_MAX];
		path_of(sel[0], p, sizeof p);
		if (in_trash && fs_trash_info(p, orig, sizeof orig, when, sizeof when) == 0) {
			char *sl = strrchr(orig, '/');
			if (sl)
				*(sl == orig ? sl + 1 : sl) = 0;
			snprintf(t, sizeof t, _("Original location: %.200s"), orig);
			y = pane_text(s, f, x, y, mw, C_TEXT, t);
			snprintf(t, sizeof t, _("Deleted: %s"), when);
			y = pane_text(s, f, x, y, mw, C_TEXT, t) + 6;
		}
		fs_date_text(e->mtime, sz, sizeof sz);
		snprintf(t, sizeof t, _("Modified: %s"), sz);
		y = pane_text(s, f, x, y, mw, C_TEXT, t);
		int counting = 0;   /* (a folder's: what's in it, added up) */
		fs_size_text(selection_size(sel, 1, &counting), sz, sizeof sz);
		if (counting)
			strncat(sz, "...", sizeof sz - strlen(sz) - 1);
		snprintf(t, sizeof t, _("Size: %s"), sz);
		y = pane_text(s, f, x, y, mw, C_TEXT, t);
	} else if (n > 1) {
		int counting = 0;
		off_t total = selection_size(sel, n, &counting);
		snprintf(t, sizeof t, P_("%d item selected.", "%d items selected.", n), n);
		y = pane_text(s, f, x, y, mw, C_TEXT, t) + 4;
		fs_size_text(total, sz, sizeof sz);
		if (counting)
			strncat(sz, "...", sizeof sz - strlen(sz) - 1);
		snprintf(t, sizeof t, _("Total file size: %s"), sz);
		y = pane_text(s, f, x, y, mw, C_TEXT, t);
	} else if (in_trash) {
		y = pane_text(s, f, x, y, mw, C_TEXT, nents ? _("What you've deleted, until the Trash is emptied. Select an "
		                                              "item to see where it came from; Restore puts it back.") :
		                                              _("The Trash is empty.")) + 8;
	} else {
		y = pane_text(s, f, x, y, mw, C_TEXT, _("Select an item to view its description.")) + 8;
		struct statvfs vs;
		if (statvfs(cwd, &vs) == 0) {
			double gb = (double)vs.f_bavail * vs.f_frsize / (1024.0 * 1024 * 1024);
			char num[32];
			snprintf(t, sizeof t, _("Free space: %s GB"), i18n_number(num, sizeof num, gb, 1));
			y = pane_text(s, f, x, y, mw, C_GRAYTEXT, t);
		}
	}
	(void)y;
}

/* ---------- the toolbar ---------- */

enum { TB_BACK, TB_FWD, TB_UP, TB_SEP1, TB_CUT, TB_COPY, TB_PASTE, TB_DELETE, TB_SEP2, TB_VIEWS, NTB };
static int tb_hover = -1, tb_down = -1;

static int tb_width(int i)
{
	if (i == TB_SEP1 || i == TB_SEP2)
		return 8;
	if (i == TB_BACK)
		return 24 + font_width(ui_font(0), _("Back"), -1) + 6;
	if (i == TB_VIEWS)
		return 36;
	return 24;
}

static int tb_enabled(int i)
{
	int sel[1];
	int any = selected(sel, 1) > 0;
	switch (i) {
	case TB_BACK: return nback > 0;
	case TB_FWD: return nfwd > 0;
	case TB_UP: return !in_computer && (strcmp(cwd, "/") != 0 || disks_ready());
	case TB_CUT: case TB_COPY: case TB_DELETE: return any && !in_computer;
	case TB_PASTE: return can_paste();
	case TB_SEP1: case TB_SEP2: return 0;
	}
	return 1;
}

static int tb_at(Widget *wd, int x)
{
	int bx = wd->x + 4;
	for (int i = 0; i < NTB; i++) {
		int w = tb_width(i);
		if (x >= bx && x < bx + w)
			return i == TB_SEP1 || i == TB_SEP2 ? -1 : i;
		bx += w;
	}
	return -1;
}

static void tb_glyph(int i, Drawable d, int x, int y, int on)
{
	const RGB green = {0, 150, 60}, dkgreen = {0, 90, 30}, red = {200, 20, 20}, gray = {128, 128, 128};
	RGB c = on ? green : gray, e = on ? dkgreen : gray;
	switch (i) {
	case TB_BACK:
	case TB_FWD: {   /* a fat arrow: the head, then the shaft */
		int m = i == TB_BACK ? 1 : -1, ox = i == TB_BACK ? x : x + 15;   /* (forward: Back's, mirrored) */
		XPoint pt[] = {{ox + m * 1, y + 8}, {ox + m * 8, y + 1}, {ox + m * 8, y + 5}, {ox + m * 14, y + 5},
		               {ox + m * 14, y + 11}, {ox + m * 8, y + 11}, {ox + m * 8, y + 15}, {ox + m * 1, y + 8}};
		XSetForeground(draw_display(), draw_gc(), pixel(c));
		XFillPolygon(draw_display(), d, draw_gc(), pt, 8, Nonconvex, CoordModeOrigin);
		XSetForeground(draw_display(), draw_gc(), pixel(e));
		XDrawLines(draw_display(), d, draw_gc(), pt, 8, CoordModeOrigin);
		break;
	}
	case TB_UP:      /* a folder with an arrow up */
		file_glyph(K_FOLDER, d, x, y + 2, 16);
		for (int k = 0; k < 4; k++)
			line(d, x + 11 - k, y + k, x + 11 + k, y + k, on ? (RGB){0, 0, 0} : gray);
		fill(d, x + 10, y + 4, 3, 5, on ? (RGB){0, 0, 0} : gray);
		break;
	case TB_CUT:     /* scissors */
		line(d, x + 4, y + 2, x + 11, y + 10, on ? (RGB){0, 0, 0} : gray);
		line(d, x + 11, y + 2, x + 4, y + 10, on ? (RGB){0, 0, 0} : gray);
		XSetForeground(draw_display(), draw_gc(), pixel(on ? (RGB){0, 0, 160} : gray));
		XDrawArc(draw_display(), d, draw_gc(), x + 1, y + 10, 5, 5, 0, 360 * 64);
		XDrawArc(draw_display(), d, draw_gc(), x + 9, y + 10, 5, 5, 0, 360 * 64);
		break;
	case TB_COPY:    /* two pages */
		fill(d, x + 1, y + 1, 9, 11, C_WINDOW);
		bevel(d, x + 1, y + 1, 9, 11, BEVEL_THIN_OUT);
		fill(d, x + 6, y + 5, 9, 11, C_WINDOW);
		line(d, x + 6, y + 5, x + 14, y + 5, on ? (RGB){0, 0, 0} : gray);
		line(d, x + 6, y + 5, x + 6, y + 15, on ? (RGB){0, 0, 0} : gray);
		line(d, x + 14, y + 5, x + 14, y + 15, on ? (RGB){0, 0, 0} : gray);
		line(d, x + 6, y + 15, x + 14, y + 15, on ? (RGB){0, 0, 0} : gray);
		break;
	case TB_PASTE:   /* a clipboard */
		fill(d, x + 2, y + 2, 11, 13, on ? (RGB){170, 120, 50} : C_FACE);
		line(d, x + 2, y + 2, x + 2, y + 14, gray);
		fill(d, x + 5, y + 1, 5, 3, gray);
		fill(d, x + 7, y + 6, 8, 9, C_WINDOW);
		line(d, x + 7, y + 6, x + 7, y + 14, gray);
		break;
	case TB_DELETE:  /* a red cross */
		for (int k = -1; k <= 1; k++) {
			line(d, x + 3 + k, y + 3, x + 12 + k, y + 12, on ? red : gray);
			line(d, x + 12 + k, y + 3, x + 3 + k, y + 12, on ? red : gray);
		}
		break;
	case TB_VIEWS:   /* four little icons, and the drop-down arrow */
		for (int k = 0; k < 4; k++)
			fill(d, x + 1 + (k % 2) * 7, y + 2 + (k / 2) * 7, 5, 5, on ? (RGB){0, 90, 200} : gray);
		for (int k = 0; k < 3; k++)
			line(d, x + 18 + k, y + 7 + k, x + 22 - k, y + 7 + k, C_TEXT);
		break;
	}
}

static void draw_toolbar(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int bx = wd->x + 4;
	for (int i = 0; i < NTB; i++) {
		int w = tb_width(i);
		if (i == TB_SEP1 || i == TB_SEP2) {
			line(pm, bx + 3, wd->y + 3, bx + 3, wd->y + wd->h - 4, C_SHADOW);
			line(pm, bx + 4, wd->y + 3, bx + 4, wd->y + wd->h - 4, C_HILIGHT);
		} else {
			int on = tb_enabled(i), down = on && i == tb_down && i == tb_hover;
			if (down)
				bevel(pm, bx, wd->y + 1, w, wd->h - 2, BEVEL_THIN_IN);
			else if (on && i == tb_hover)   /* flat until the pointer is over it */
				bevel(pm, bx, wd->y + 1, w, wd->h - 2, BEVEL_THIN_OUT);
			tb_glyph(i, pm, bx + 4 + down, wd->y + (wd->h - 16) / 2 + down, on);
			if (i == TB_BACK) {
				BFont *f = ui_font(0);
				int base = wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f) + down;
				if (on)
					font_draw(f, s, bx + 24 + down, base, C_TEXT, _("Back"), -1);
				else {
					font_draw(f, s, bx + 25, base + 1, C_HILIGHT, _("Back"), -1);
					font_draw(f, s, bx + 24, base, C_GRAYTEXT, _("Back"), -1);
				}
			}
		}
		bx += w;
	}
	line(pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w - 1, wd->y + wd->h - 1, C_SHADOW);
}

static void go_up(void);
static void go_back(void);
static void go_forward(void);
static void do_cut_copy(int cut);
static void do_paste(void);
static void do_delete(int forever);
#define MI(l, i, d) {.label = l, .id = i, .disabled = d}
#define MB(l, i, d) {.label = l, .id = i, .disabled = d, .bold = 1}
#define MR(l, i, c) {.label = l, .id = i, .checked = c, .radio = 1}
#define MC(l, i, c) {.label = l, .id = i, .checked = c}
#define SEP {.separator = 1}
#define VIEW_ITEMS MR(_("Large Icons"), M_V_ICONS, view == UI_VIEW_ICONS), MR(_("Small Icons"), M_V_SMALL, view == UI_VIEW_SMALL), \
                   MR(_("List"), M_V_LIST, view == UI_VIEW_LIST), MR(_("Details"), M_V_DETAILS, view == UI_VIEW_DETAILS), \
                   MR(_("Thumbnails"), M_V_THUMBS, view == UI_VIEW_THUMBS)

static void views_menu(int x_root, int y_root);

static int toolbar_event(Widget *wd, XEvent *e)
{
	switch (e->type) {
	case MotionNotify: {
		int h = tb_at(wd, e->xmotion.x);
		if (h != tb_hover) {
			tb_hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	case LeaveNotify:
		if (tb_hover >= 0) {
			tb_hover = -1;
			ui_damage(wd);
		}
		return 1;
	case ButtonPress:
		if (e->xbutton.button != Button1)
			return 1;
		tb_down = tb_at(wd, e->xbutton.x);
		if (tb_down >= 0 && !tb_enabled(tb_down))
			tb_down = -1;
		tb_hover = tb_down;
		if (tb_down == TB_VIEWS) {   /* (Views opens its menu at once) */
			int rx, ry;
			ui_root_pos(wd, &rx, &ry);
			int bx = 4;
			for (int i = 0; i < TB_VIEWS; i++)
				bx += tb_width(i);
			tb_down = tb_hover = -1;
			wd->win->pressed = NULL;   /* (the menu takes the pointer; the release goes there) */
			views_menu(rx + bx, ry + wd->h);
		}
		ui_damage(wd);
		return 1;
	case ButtonRelease: {
		int b = tb_down, at = tb_at(wd, e->xbutton.x);
		tb_down = -1;
		ui_damage(wd);
		if (b < 0 || b != at)
			return 1;
		switch (b) {
		case TB_BACK: go_back(); break;
		case TB_FWD: go_forward(); break;
		case TB_UP: go_up(); break;
		case TB_CUT: do_cut_copy(1); break;
		case TB_COPY: do_cut_copy(0); break;
		case TB_PASTE: do_paste(); break;
		case TB_DELETE: do_delete(0); break;
		}
		return 1;
	}
	}
	return 0;
}

/* ---------- layout ---------- */

static void layout(UiWindow *uw)
{
	int w = uw->w, h = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = w, menubar->h = 20;
	toolbar->x = 0, toolbar->y = 21, toolbar->w = w, toolbar->h = BAND_H;
	int ay = 21 + BAND_H + 1;
	addr_label->x = 6, addr_label->y = ay + 6;
	int sw = w / 4 < 120 ? 120 : w / 4 > 240 ? 240 : w / 4;   /* (the search box: a quarter of the width) */
	addr->x = 58, addr->y = ay + 2, addr->w = w - 58 - 46 - sw - 6, addr->h = 21;
	go_btn->x = w - 42 - sw - 6, go_btn->y = ay + 1, go_btn->w = 38, go_btn->h = 23;
	sbox->x = w - sw - 4, sbox->y = ay + 2, sbox->w = sw, sbox->h = 21;
	int top = ay + ADDR_H + 1, bottom = h - STATUS_H - 1;
	tabbar->hidden = ntabs < 2;
	tabbar->x = 0, tabbar->y = top, tabbar->w = w, tabbar->h = TABS_H;
	if (ntabs >= 2)
		top += TABS_H;
	int pw = (show_tree || show_pane) && w >= 520 ? show_tree ? TREE_W : PANE_W : 0;
	pane->hidden = !pw || show_tree;
	tree->hidden = !pw || !show_tree;
	pane->x = 0, pane->y = top, pane->w = pw, pane->h = bottom - top;
	tree->x = 0, tree->y = top, tree->w = pw - 2, tree->h = bottom - top;
	list->x = pw, list->y = top, list->w = w - pw, list->h = bottom - top;
	status->x = 0, status->y = h - STATUS_H, status->w = w, status->h = STATUS_H;
	if (!rename_edit->hidden)   /* (a resize ends a rename: the box would be in the wrong place) */
		rename_edit->hidden = 1, renaming = -1, list->editing = -1;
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

/* a disk's size, as My Computer gave it: "37.2 GB", "512 MB" */
static void disk_size_text(unsigned long long bytes, char *out, size_t n)
{
	char num[32];
	if (bytes >= 1000ull * 1024 * 1024)
		snprintf(out, n, _("%s GB"), i18n_number(num, sizeof num, (double)bytes / (1024.0 * 1024 * 1024), 1));
	else
		snprintf(out, n, _("%s MB"), i18n_number(num, sizeof num, (double)bytes / (1024.0 * 1024), bytes < 10ull << 20));
}

/* My Computer's entries: the disks (and what's known of them kept beside, by entry) */
static int list_volumes(Entry **out)
{
	const Volume *v;
	int n = disks_list(&v);
	if (n > MAX_VOLUMES)
		n = MAX_VOLUMES;
	Entry *e = calloc((size_t)(n ? n : 1), sizeof *e);
	if (!e) {
		errno = ENOMEM;
		return -1;
	}
	for (int i = 0; i < n; i++) {
		e[i].name = strdup(v[i].name);
		if (!e[i].name) {
			fs_free(e, i);
			errno = ENOMEM;
			return -1;
		}
		e[i].dir = 1;
		e[i].size = (off_t)v[i].size;
		e[i].type = "inode/mount-point";
		e[i].desc = v[i].desc;
		snprintf(vol_icon[i], sizeof vol_icon[i], "%s", v[i].icon);
		e[i].icon = vol_icon[i];
		e[i].kind = K_FOLDER;
		snprintf(vol_obj[i], sizeof vol_obj[i], "%s", v[i].empty ? "" : v[i].obj);
		snprintf(vol_mount[i], sizeof vol_mount[i], "%s", v[i].mount);
		vol_mounted[i] = disks_space(&v[i], &vol_total[i], &vol_free[i]) == 0;
	}
	*out = e;
	return n;
}

/* View > Thumbnails, and Large Icons as Windows' since Vista: the picture's or the film's own little picture (in a
   frame, or in the icon's place), once it's made */
static int shows_thumbs(int v)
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
static void thumb_icons(void)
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

static const char *folder_name_of(const char *path)
{
	return path_label(path);
}

/* the search's results as entries of their own (the ones gone since, deleted or moved, dropped) */
static int search_list(Entry **out)
{
	Entry *e = calloc((size_t)(nsres ? nsres : 1), sizeof *e);
	if (!e) {
		errno = ENOMEM;
		return -1;
	}
	int n = 0, w = 0;
	for (int i = 0; i < nsres; i++) {
		struct stat st;
		if (lstat(sres[i].path, &st) != 0) {   /* (gone: off the results too) */
			free(sres[i].name);
			free(sres[i].path);
			continue;
		}
		sres[w++] = sres[i];
		Entry *x = &e[n];
		*x = sres[i];
		x->name = strdup(sres[i].name);
		x->path = strdup(sres[i].path);
		if (!x->name || !x->path) {
			free(x->name), free(x->path);
			continue;
		}
		n++;
	}
	nsres = w;
	*out = e;
	return n;
}

/* reads the folder again; keep_selection: the same names stay selected, the view where it was */
static void load(int keep_selection)
{
	char **was = NULL, focus_name[NAME_MAX + 1] = "";
	int nwas = 0, scroll = list->scroll, hscroll = list->hscroll;
	if (show_tree)   /* (the Trash's icon: full or empty, as things are thrown away or it's emptied) */
		tree_trash_check();
	if (keep_selection && nents) {
		int sel[MAX_SEL], n = selected(sel, MAX_SEL);
		was = calloc((size_t)(n ? n : 1), sizeof *was);
		for (int i = 0; was && i < n; i++)
			was[nwas++] = strdup(ents[sel[i]].name);
		if (list->value >= 0 && list->value < nents)
			snprintf(focus_name, sizeof focus_name, "%s", ents[list->value].name);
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
		fs_date_text(ents[i].mtime, date, sizeof date);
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
				const char *top = folder_name_of(cwd);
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
	for (int i = 0; i < nwas; i++) {   /* the same names selected again */
		for (int k = 0; k < nents; k++)
			if (!strcmp(ents[k].name, was[i]))
				ui_list_select(list, k, 1);
		free(was[i]);
	}
	free(was);
	for (int k = 0; *focus_name && k < nents; k++)
		if (!strcmp(ents[k].name, focus_name))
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
}

static void set_title(void)
{
	const char *name = folder_name();
	XStoreName(ui_display(), win->xwin, name);
	XChangeProperty(ui_display(), win->xwin, XInternAtom(ui_display(), "_NET_WM_NAME", False),
	                XInternAtom(ui_display(), "UTF8_STRING", False), 8, PropModeReplace, (const unsigned char *)name,
	                (int)strlen(name));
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
static void set_columns(int mode)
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

static int nav_quiet;   /* (another tab shown: its folder isn't gone into) */

static int navigate(const char *path, int remember)
{
	char real[PATH_MAX];
	int to_computer = is_computer(path);
	{   /* (the Trash, from the folders pane or the desktop, with nothing deleted at home yet: made, so it opens
	       and shows what's in the other disks' Trash) */
		char tr[PATH_MAX], trf[PATH_MAX + 8];
		fs_trash_dir(tr, sizeof tr);
		snprintf(trf, sizeof trf, "%s/files", tr);
		if (!strcmp(path, trf))
			fs_trash_make();
	}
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
	char trash[PATH_MAX], tf[PATH_MAX + 8];
	fs_trash_dir(trash, sizeof trash);
	snprintf(tf, sizeof tf, "%s/files", trash);
	in_trash = !strcmp(cwd, tf);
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
	ui_set_text(addr, in_computer ? _("My Computer") : cwd);
	set_title();
	search_hint_set();
	if (tabbar)
		ui_damage(tabbar);
	watch_dir();
	if (show_tree)
		tree_show_path(cwd);
	list->scroll = list->hscroll = 0;
	exeicon_forget_pending();
	thumbs_forget_pending();
	load(0);
	for (int k = 0; *from && k < nents; k++)
		if (!strcmp(ents[k].name, from)) {
			ui_list_select(list, k, 1);
			list->value = list->anchor = k;
			ui_list_show(list, k);
			update_status();
			ui_redraw(win);
		}
	return 0;
}

/* ---------- searching ---------- */

static void search_hint_set(void)
{
	if (!sbox)
		return;
	snprintf(search_hint, sizeof search_hint, _("Search %s"), in_computer ? _("My Computer") : folder_name_of(cwd));
	sbox->hint = search_hint;
	sbox->disabled = in_computer || in_trash;   /* (files are searched for in folders) */
	ui_damage(sbox);
}

static void search_free(void)
{
	fs_free(sres, nsres);
	sres = NULL;
	nsres = csres = 0;
}

/* back to the folder itself (reload: shown again now; not when another is about to be) */
static void search_end(int reload)
{
	search_stop();
	ui_timer_cancel(search_refresh, NULL);
	search_pending = 0;
	search_free();
	in_search = 0;
	if (in_quick) {   /* (the address again: the folder's) */
		in_quick = 0;
		ui_set_text(addr, in_computer ? _("My Computer") : cwd);
		search_hint_set();
	}
	if (sbox && *sbox->text) {
		ui_set_text(sbox, "");
		ui_damage(sbox);
	}
	set_columns(in_computer ? 2 : in_trash ? 1 : 0);
	set_title();
	if (reload) {
		list->scroll = list->hscroll = 0;
		load(0);
	}
}

static void search_refresh(void *arg)
{
	(void)arg;
	search_pending = 0;
	if (in_search)
		load(1);
}

/* results came in (or the search ended): to the list, a few times a second at most */
static void search_found(void)
{
	char **paths;
	int n = search_take(&paths);
	if (!in_search) {   /* (a search ended meanwhile: nothing to show them in) */
		for (int i = 0; i < n; i++)
			free(paths[i]);
		free(paths);
		return;
	}
	for (int i = 0; i < n; i++) {
		struct stat st, lst;
		int ok = lstat(paths[i], &lst) == 0;
		if (ok && stat(paths[i], &st) != 0)
			st = lst;
		if (ok && nsres == csres) {
			int c = csres ? csres * 2 : 256;
			Entry *ne = realloc(sres, (size_t)c * sizeof *ne);
			if (ne)
				sres = ne, csres = c;
		}
		const char *b = strrchr(paths[i], '/');
		char *name = ok && nsres < csres ? strdup(b ? b + 1 : paths[i]) : NULL;
		if (!name) {
			free(paths[i]);
			continue;
		}
		Entry *x = &sres[nsres++];
		memset(x, 0, sizeof *x);
		x->name = name;
		x->path = paths[i];
		x->dir = S_ISDIR(st.st_mode);
		x->link = S_ISLNK(lst.st_mode);
		x->hidden = name[0] == '.';
		x->size = x->dir ? 0 : st.st_size;
		x->mtime = st.st_mtime;
		fs_describe(x->path, x->dir, x);
	}
	free(paths);
	if (n && !search_pending) {   /* (the list again in a moment, the ones after these with it; not put off for ever) */
		search_pending = 1;
		ui_timer(150, search_refresh, NULL);
	} else if (!n)
		update_status();   /* (done: "Searching..." no more) */
}

/* the box's words, looked for in the folder and under it (a new search each time they change) */
static void search_go(void)
{
	const char *q = sbox->text;
	while (*q == ' ')
		q++;
	if (in_quick)   /* (typed in Quick access: the folder it was opened from is searched) */
		search_end(0);
	if (!*q || in_computer || in_trash) {
		if (in_search)
			search_end(1);
		return;
	}
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	ui_timer_cancel(search_refresh, NULL);
	search_pending = 0;
	search_free();
	in_search = 1;
	set_columns(3);
	set_title();
	search_start(cwd, q, show_hidden, search_found);
	list->scroll = list->hscroll = 0;
	load(0);
}

static void search_later(void *arg)
{
	(void)arg;
	search_go();
}

static void search_typed(Widget *wd)   /* (as it's typed: once the typing pauses) */
{
	(void)wd;
	ui_timer_cancel(search_later, NULL);
	ui_timer(300, search_later, NULL);
}

static void search_enter(Widget *wd)
{
	(void)wd;
	ui_timer_cancel(search_later, NULL);
	search_go();
}

static void search_escape(Widget *wd)
{
	(void)wd;
	ui_timer_cancel(search_later, NULL);
	if (in_search)
		search_end(1);
	else
		ui_set_text(sbox, "");
	win->focus = list;
	ui_redraw(win);
}

/* Quick access, as Windows 10 opens it: its folders, then what was opened lately (newest first) */
static void entry_add(const char *path)
{
	struct stat st, lst;
	if (lstat(path, &lst) != 0)
		return;
	if (stat(path, &st) != 0)
		st = lst;
	if (nsres == csres) {
		int c = csres ? csres * 2 : 64;
		Entry *ne = realloc(sres, (size_t)c * sizeof *ne);
		if (!ne)
			return;
		sres = ne, csres = c;
	}
	const char *b = strrchr(path, '/');
	Entry *x = &sres[nsres];
	memset(x, 0, sizeof *x);
	x->name = strdup(b && b[1] ? b + 1 : path);
	x->path = strdup(path);
	if (!x->name || !x->path) {
		free(x->name), free(x->path);
		return;
	}
	x->dir = S_ISDIR(st.st_mode);
	x->link = S_ISLNK(lst.st_mode);
	x->size = x->dir ? 0 : st.st_size;
	x->mtime = st.st_mtime;
	fs_describe(x->path, x->dir, x);
	nsres++;
}

static void quick_show(void)
{
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	if (in_search)
		search_end(0);
	ui_timer_cancel(search_later, NULL);
	const char *pins[64];
	int np = tree_pins(pins, 64);
	for (int i = 0; i < np; i++)
		entry_add(pins[i]);
	Recent rec[20];
	int nr = recent_list(rec, 20);
	for (int i = 0; i < nr; i++)
		entry_add(rec[i].path);
	in_search = in_quick = 1;
	set_columns(3);
	set_title();
	ui_set_text(addr, _("Quick access"));
	ui_set_text(sbox, "");
	sbox->disabled = 1;
	ui_damage(sbox);
	if (show_tree)
		tree_show_quick();
	list->scroll = list->hscroll = 0;
	load(0);
}

/* a result's own folder, with it selected (Windows' "Open file location") */
static void open_location(int i)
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
	for (int k = 0; k < nents; k++)
		if (!strcmp(ents[k].name, name)) {
			ui_list_select(list, k, 1);
			list->value = list->anchor = k;
			ui_list_show(list, k);
		}
	update_status();
	ui_redraw(win);
}

static void go_up(void)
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

static void go_back(void)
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

static void go_forward(void)
{
	if (!nfwd)
		return;
	char *to = fwd_hist[--nfwd];
	push(back_hist, &nback, cwd);
	if (navigate(to, 0) != 0)
		free(back_hist[--nback]);
	free(to);
}

/* ---------- the disks ---------- */

static void disk_opened(int ok, const char *text, void *arg)
{
	int mtp = (int)(intptr_t)arg;
	if (!ok) {
		char msg[700];
		snprintf(msg, sizeof msg, mtp ? _("The device couldn't be opened.\n\n%s") : _("The disk couldn't be opened.\n\n%s"), text);
		ui_message(_("Explorer"), msg);
		return;
	}
	navigate(text, 1);
}

static void disk_done(int ok, const char *text, void *arg)
{
	int bits = (int)(intptr_t)arg, what = bits & 0xff, mtp = (bits & 0x100) != 0;
	if (!ok) {
		char msg[700];
		const char *fmt = what == DISK_UNMOUNT ? (mtp ? _("The device couldn't be unmounted.\n\n%s") :
		                                                _("The disk couldn't be unmounted.\n\n%s")) :
		                                         _("The disk couldn't be removed.\n\n%s");
		snprintf(msg, sizeof msg, fmt, text);
		ui_message(_("Explorer"), msg);
	} else if (what == DISK_POWEROFF || what == DISK_EJECT)   /* (as Windows said it) */
		ui_message(_("Safe to Remove Hardware"), _("The device can now be safely removed from the system."));
}

static const Volume *volume_of(int i)   /* (entry i of My Computer, as UDisks has it now) */
{
	const Volume *v;
	int n = disks_list(&v);
	for (int k = 0; in_computer && i >= 0 && i < nents && k < n; k++)
		if (!strcmp(v[k].name, ents[i].name) && !strcmp(v[k].obj, *vol_obj[i] ? vol_obj[i] : v[k].obj))
			return &v[k];
	return NULL;
}

/* a disk opened: its folder, mounted first if it isn't (UDisks asks for a password if it must) */
static void open_volume(int i)
{
	const Volume *v = volume_of(i);
	if (!v || v->empty) {
		ui_message(_("Explorer"), _("There's no disk in the drive. Insert a disk and try again."));
		return;
	}
	if (*v->mount)
		navigate(v->mount, 1);
	else if (disks_do(v, DISK_MOUNT, disk_opened, (void *)(intptr_t)v->mtp) != 0)
		ui_message(_("Explorer"), v->mtp ? _("The device couldn't be opened.") : _("The disk couldn't be opened."));
}

static void volume_action(int what)
{
	int sel[2];
	if (selected(sel, 2) != 1)
		return;
	const Volume *v = volume_of(sel[0]);
	if (v && disks_do(v, what, disk_done, (void *)(intptr_t)(what | (v->mtp ? 0x100 : 0))) != 0)
		ui_message(_("Explorer"), v->mtp ? _("The device couldn't be reached.") : _("The disk couldn't be reached."));
}

static void tab_disks_changed(void);

/* removable disks plugged in while Explorer runs: mounted, when Folder Options says so (the ones that were
 * there already, or unmounted by hand, are left as they are) */
static char seen[MAX_VOLUMES][256];
static int nseen = -1;   /* (-1: not looked yet: what's there at the start isn't new) */

static void automount(void)
{
	const Volume *v;
	int n = disks_list(&v);
	if (n > MAX_VOLUMES)
		n = MAX_VOLUMES;
	for (int i = 0; nseen >= 0 && i < n; i++) {
		int known = 0;
		for (int k = 0; k < nseen && !known; k++)
			known = !strcmp(seen[k], v[i].obj);
		if (!known && options_automount() && v[i].removable && v[i].mountable && !*v[i].mount && !v[i].empty)
			disks_do(&v[i], DISK_MOUNT, NULL, NULL);
	}
	for (int i = 0; i < n; i++)   /* (what's there now: a disk unplugged and plugged back is new again) */
		snprintf(seen[i], sizeof seen[i], "%s", v[i].obj);
	nseen = n;
}

/* UDisks says the disks changed: My Computer and the Folders bar shown again; the folder shown, if its disk
 * went (unplugged, unmounted), swapped for My Computer */
static void disks_changed(void)
{
	const Volume *v;
	int n = disks_list(&v);
	const char *names[MAX_VOLUMES], *paths[MAX_VOLUMES], *icons[MAX_VOLUMES];
	static char disk_paths[MAX_VOLUMES][300];
	int still = !*cwd_vol;
	for (int i = 0; i < n && i < MAX_VOLUMES; i++) {
		names[i] = v[i].name;
		icons[i] = v[i].icon;
		if (*v[i].mount)
			paths[i] = v[i].mount;
		else {
			snprintf(disk_paths[i], sizeof disk_paths[i], "disk:%s", v[i].obj);
			paths[i] = disk_paths[i];
		}
		if (*cwd_vol && !strcmp(v[i].obj, cwd_vol) && !strcmp(v[i].mount, cwd_vol_mount))
			still = 1;
	}
	tree_set_volumes(names, paths, icons, n < MAX_VOLUMES ? n : MAX_VOLUMES);
	automount();
	if (in_computer || in_trash)
		load(1);
	else {
		if (!still)
			navigate(COMPUTER, 0);
		if (show_tree)
			tree_trash_check();
	}
	tab_disks_changed();
}

static void open_selected(void)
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

/* ---------- tabs ---------- */

/* Each tab has its own folder, history, view, selection and scroll position. The one shown lives in the
 * globals above (cwd, back_hist...); the others wait here, and trade places with it when picked. */
typedef struct {
	char cwd[PATH_MAX];
	char *back[MAX_HISTORY], *fwd[MAX_HISTORY];
	int nback, nfwd, view, scroll, hscroll, nsel;
	char **sel, focus[NAME_MAX + 1];
} Tab;

static Tab tab[MAX_TABS];
static int cur;
static int tab_lit = -1;   /* (a drag over a tab: that one shown as the drop target) */
static int bg_after = -1;  /* (the last tab opened behind the shown one: the next goes after it) */

static void tab_free(Tab *t)
{
	for (int i = 0; i < t->nback; i++)
		free(t->back[i]);
	for (int i = 0; i < t->nfwd; i++)
		free(t->fwd[i]);
	for (int i = 0; i < t->nsel; i++)
		free(t->sel[i]);
	free(t->sel);
	memset(t, 0, sizeof *t);
}

/* the shown tab's state into tab[cur] (the history moves: the globals give it up) */
static void tab_save(void)
{
	Tab *t = &tab[cur];
	tab_free(t);
	snprintf(t->cwd, sizeof t->cwd, "%s", cwd);
	memcpy(t->back, back_hist, sizeof back_hist);
	memcpy(t->fwd, fwd_hist, sizeof fwd_hist);
	t->nback = nback, t->nfwd = nfwd;
	nback = nfwd = 0;
	t->view = view;
	t->scroll = list->scroll, t->hscroll = list->hscroll;
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	t->sel = calloc((size_t)(n ? n : 1), sizeof *t->sel);
	for (int i = 0; t->sel && i < n; i++)
		if ((t->sel[t->nsel] = strdup(ents[sel[i]].name)))
			t->nsel++;
	if (list->value >= 0 && list->value < nents)
		snprintf(t->focus, sizeof t->focus, "%s", ents[list->value].name);
}

/* tab[k] shown: its folder read again, its selection and scroll put back */
static void tab_restore(int k)
{
	Tab *t = &tab[k];
	cur = k;
	bg_after = -1;
	memcpy(back_hist, t->back, sizeof back_hist);
	memcpy(fwd_hist, t->fwd, sizeof fwd_hist);
	nback = t->nback, nfwd = t->nfwd;
	t->nback = t->nfwd = 0;   /* (the globals have them now) */
	view = t->view;
	list->view = view;
	nav_quiet = 1;
	if (navigate(t->cwd, 0) != 0) {   /* (gone meanwhile, a disk unplugged say: the home folder instead) */
		const char *home = getenv("HOME");
		navigate(home && *home ? home : "/", 0);
	}
	nav_quiet = 0;
	if (!strcmp(cwd, t->cwd)) {
		ui_list_select_all(list, 0);
		for (int i = 0; i < t->nsel; i++)
			for (int e = 0; e < nents; e++)
				if (!strcmp(ents[e].name, t->sel[i]))
					ui_list_select(list, e, 1);
		for (int e = 0; *t->focus && e < nents; e++)
			if (!strcmp(ents[e].name, t->focus))
				list->value = list->anchor = e;
		list->scroll = t->scroll, list->hscroll = t->hscroll;
	}
	update_status();
	ui_redraw(win);
}

static void tab_switch(int k)
{
	if (k < 0 || k >= ntabs || k == cur)
		return;
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	tab_save();
	tab_restore(k);
	ui_damage(tabbar);
}

/* a new tab with `path` in it, after the shown one; shown at once, or (show 0) left behind it */
static void tab_open(const char *path, int show)
{
	char real[PATH_MAX];
	struct stat st;
	if (!strcmp(path, COMPUTER))
		snprintf(real, sizeof real, "%s", COMPUTER);
	else if (!realpath(path, real) || stat(real, &st) != 0 || !S_ISDIR(st.st_mode))
		return;
	if (ntabs == MAX_TABS) {
		ui_message(_("Explorer"), _("No more tabs can be opened in this window. Close one first."));
		return;
	}
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	/* (right after the shown one; more opened behind it go after each other, in the order they were opened) */
	int at = (show || bg_after <= cur || bg_after >= ntabs ? cur : bg_after) + 1;
	memmove(&tab[at + 1], &tab[at], (size_t)(ntabs - at) * sizeof *tab);
	Tab *t = &tab[at];
	memset(t, 0, sizeof *t);
	snprintf(t->cwd, sizeof t->cwd, "%s", real);
	t->view = view;
	ntabs++;
	bg_after = at;
	if (show)
		tab_switch(at);
	layout(win);
	ui_redraw(win);
}

static void tab_close(int k)
{
	if (k < 0 || k >= ntabs)
		return;
	if (ntabs == 1) {   /* (the last one: the window goes, as it always did) */
		ui_quit();
		return;
	}
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	if (k == cur) {   /* the shown one: its history goes, and the one beside it is shown */
		while (nback)
			free(back_hist[--nback]);
		while (nfwd)
			free(fwd_hist[--nfwd]);
		tab_free(&tab[k]);
		memmove(&tab[k], &tab[k + 1], (size_t)(ntabs - k - 1) * sizeof *tab);
		ntabs--;
		memset(&tab[ntabs], 0, sizeof *tab);
		tab_restore(k < ntabs ? k : ntabs - 1);
	} else {
		tab_free(&tab[k]);
		memmove(&tab[k], &tab[k + 1], (size_t)(ntabs - k - 1) * sizeof *tab);
		ntabs--;
		memset(&tab[ntabs], 0, sizeof *tab);
		if (k < cur)
			cur--;
		if (k <= bg_after)
			bg_after--;
	}
	layout(win);
	ui_redraw(win);
}

/* a tab's name: its folder's (the shown one's from what's shown) */
static const char *tab_name(int k)
{
	if (k == cur)
		return folder_name();
	char trash[PATH_MAX], tf[PATH_MAX + 8];
	fs_trash_dir(trash, sizeof trash);
	snprintf(tf, sizeof tf, "%s/files", trash);
	if (!strcmp(tab[k].cwd, tf))
		return _("Trash");
	if (!strcmp(tab[k].cwd, COMPUTER))
		return _("My Computer");
	return path_label(tab[k].cwd);
}

static int tab_w(int w)
{
	int tw = (w - 8) / (ntabs ? ntabs : 1);
	return tw > 180 ? 180 : tw;
}

static int tab_at(Widget *wd, int x, int y)
{
	if (y < wd->y + 2 || y >= wd->y + wd->h)
		return -1;
	int tw = tab_w(wd->w), k = (x - wd->x - 4) / (tw > 0 ? tw : 1);
	return x >= wd->x + 4 && k < ntabs ? k : -1;
}

/* a tab's close button (its x, as on a window's title bar) */
#define TABX_W 14
#define TABX_H 12
static void tab_x_rect(Widget *wd, int k, int *x, int *y)
{
	int tw = tab_w(wd->w), ty = wd->y + (k == cur ? 1 : 3);
	*x = wd->x + 4 + k * tw + tw - TABX_W - 5 + (k == cur ? 2 : 0);
	*y = ty + (wd->y + wd->h - 1 - ty - TABX_H) / 2;
}

static int tab_x_at(Widget *wd, int x, int y)
{
	int k = tab_at(wd, x, y), bx, by;
	if (k < 0)
		return -1;
	tab_x_rect(wd, k, &bx, &by);
	return x >= bx && x < bx + TABX_W && y >= by && y < by + TABX_H ? k : -1;
}

static int tabx_down = -1, tabx_in;   /* (a close button held: which, and whether the pointer is still on it) */

/* Windows 2000's tabs (as its property sheets had them): the shown one raised and joined to the folder below */
static void draw_tabbar(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int tw = tab_w(wd->w), base = wd->y + wd->h - 1;
	line(pm, wd->x, base, wd->x + wd->w - 1, base, C_HILIGHT);
	BFont *f = ui_font(0);
	for (int k = 0; k < ntabs; k++) {
		int sel = k == cur, tx = wd->x + 4 + k * tw, w = tw, ty = wd->y + (sel ? 1 : 3);
		if (sel)
			tx -= 2, w += 4;
		fill(pm, tx + 1, ty + 1, w - 2, base - ty + (sel ? 1 : 0), k == tab_lit ? C_SELECT : C_FACE);
		line(pm, tx, ty + 2, tx, base - (sel ? 0 : 1), C_HILIGHT);
		line(pm, tx + 1, ty + 1, tx + 1, ty + 1, C_HILIGHT);
		line(pm, tx + 2, ty, tx + w - 3, ty, C_HILIGHT);
		line(pm, tx + w - 2, ty + 1, tx + w - 2, ty + 1, C_DKSHADOW);
		line(pm, tx + w - 1, ty + 2, tx + w - 1, base - 1, C_DKSHADOW);
		line(pm, tx + w - 2, ty + 2, tx + w - 2, base - 1, C_SHADOW);
		int comp = k == cur ? in_computer : !strcmp(tab[k].cwd, COMPUTER);
		const char *tp = k == cur ? cwd : tab[k].cwd;
		const Volume *tv = !comp ? disks_for_path(tp) : NULL;
		const char *tic = k == cur && in_trash ? "user-trash" : comp ? "computer"
		                : (tv && tv->mtp && !strcmp(tv->mount, tp)) ? "phone" : "folder";
		Picture p = icons_lookup(tic, 16);
		int ix = tx + 6, cy = ty + (base - ty) / 2;
		if (p)
			icons_draw(s, p, ix, cy - 8, 16);
		else
			file_glyph(K_FOLDER, pm, ix, cy - 8, 16);
		font_draw_fit(f, s, ix + 20, cy - font_height(f) / 2 + font_ascent(f), w - 32 - TABX_W - 4,
		              k == tab_lit ? C_SELTEXT : C_TEXT, tab_name(k));
		int bx, by, down = k == tabx_down && tabx_in;
		tab_x_rect(wd, k, &bx, &by);
		fill(pm, bx, by, TABX_W, TABX_H, C_FACE);
		bevel(pm, bx, by, TABX_W, TABX_H, down ? BEVEL_SUNKEN : BEVEL_RAISED);
		for (int d = 0; d < 2; d++) {   /* the x: two strokes, two pixels thick */
			line(pm, bx + 4 + d + down, by + 3 + down, bx + 8 + d + down, by + 7 + down, C_TEXT);
			line(pm, bx + 8 + d + down, by + 3 + down, bx + 4 + d + down, by + 7 + down, C_TEXT);
		}
	}
}

static Time tab_click_time;

static int tabbar_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify && tabx_down >= 0) {
		int in = tab_x_at(wd, e->xmotion.x, e->xmotion.y) == tabx_down;
		if (in != tabx_in) {
			tabx_in = in;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonRelease && tabx_down >= 0) {   /* (let go on the x it was pressed on: that tab closes) */
		int k = tabx_down, go = tabx_in && tab_x_at(wd, e->xbutton.x, e->xbutton.y) == k;
		tabx_down = -1;
		ui_damage(wd);
		if (go)
			tab_close(k);
		return 1;
	}
	if (e->type != ButtonPress)
		return 1;
	XButtonEvent *b = &e->xbutton;
	int k = tab_at(wd, b->x, b->y);
	if (b->button == Button2) {   /* the middle button closes a tab, as browsers do */
		if (k >= 0)
			tab_close(k);
	} else if (b->button == Button1) {
		if (k >= 0 && tab_x_at(wd, b->x, b->y) == k) {
			tabx_down = k;
			tabx_in = 1;
			ui_damage(wd);
		} else if (k >= 0) {
			tab_switch(k);
			tab_click_time = 0;
		} else if (tab_click_time && b->time - tab_click_time < (Time)input_double_click()) {   /* (a double-click beside them: a new one) */
			tab_open(cwd, 1);
			tab_click_time = 0;
		} else
			tab_click_time = b->time;
	} else if (b->button == Button4 || b->button == Button5)
		tab_switch(cur + (b->button == Button4 ? -1 : 1));
	return 1;
}

/* the disks changed: a tab behind whose disk went shows My Computer when picked (its folder is gone: it goes
 * home otherwise) */
static void tab_disks_changed(void)
{
	if (tabbar)
		ui_damage(tabbar);
}

/* a drag over the tabs: the tab under it is where the drop goes (its folder) */
static int tab_drop_at(int x, int y, char *dir, size_t n)
{
	int was = tab_lit;
	tab_lit = -1;
	if (!tabbar->hidden && x >= tabbar->x && x < tabbar->x + tabbar->w && y >= tabbar->y && y < tabbar->y + tabbar->h)
		tab_lit = tab_at(tabbar, x, y);
	if (tab_lit != was)
		ui_damage(tabbar);
	if (tab_lit < 0)
		return 0;
	snprintf(dir, n, "%s", tab_lit == cur ? cwd : tab[tab_lit].cwd);
	if (*dir != '/') {   /* (My Computer's tab: nowhere to drop into) */
		ui_damage(tabbar);
		tab_lit = -1;
		return 0;
	}
	return 1;
}

static void tree_middle(const char *path)   /* (the folders pane's: the same, behind the shown one) */
{
	tab_open(path, 0);
}

static void list_middle(Widget *wd, int item)   /* a middle-click on a folder opens it in a new tab */
{
	(void)wd;
	if (item < 0 || item >= nents || !ents[item].dir || in_trash)
		return;
	char p[PATH_MAX];
	path_of(item, p, sizeof p);
	if (*p)
		tab_open(p, 0);
}

/* ---------- file operations ---------- */

/* cut items show ghosted, while they're on the clipboard */
static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void apply_dims(void)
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

static void clip_lost(void)
{
	apply_dims();
	ui_damage(list);
	ui_damage(toolbar);
}

/* the selected paths (malloc'd, each too); how many */
static int selected_paths(char ***out)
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

static void do_cut_copy(int cut)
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
	load(1);
	ui_damage(toolbar);
}

/* copies or moves into dir; was_cut: from the clipboard, cut */
static int transfer(char **paths, int n, const char *dir, int move, int was_cut)
{
	if (xfer_start(paths, n, dir, move, was_cut, transfer_after) != 0)
		return -1;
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

static void do_paste(void)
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

/* ---------- drag and drop ---------- */

#define DRAG_CELL_W 84
#define DRAG_ICON 32
#define DRAG_LABEL_W 76

static struct {
	int on, in, ok, count, kind;
	int x, y;          /* pointer position in win */
	int rx, ry, rw, rh;/* last painted bounding box (for clean damage erasure) */
	char icon[512];
	char lines[2][256];
	int nlines;
	Picture alpha_pic;
} dghost;

static int drag_wrap_label(BFont *f, const char *s, int maxw, char lines[2][256])
{
	int n = 0;
	const char *p = s;
	while (*p && n < 2) {
		int len = (int)strlen(p);
		if (font_width(f, p, len) <= maxw) {
			snprintf(lines[n++], 256, "%s", p);
			return n;
		}
		int fit = 0, last_space = -1;
		for (int k = 1; k <= len; k++) {
			if (((unsigned char)p[k] & 0xc0) == 0x80)
				continue;
			if (font_width(f, p, k) > maxw)
				break;
			fit = k;
			if (p[k - 1] == ' ')
				last_space = k - 1;
		}
		if (!fit)
			fit = 1;
		if (n == 1) {
			int k = fit, ell = font_width(f, "...", 3);
			while (k > 0 && font_width(f, p, k) + ell > maxw)
				k--;
			while (k > 0 && ((unsigned char)p[k] & 0xc0) == 0x80)
				k--;
			snprintf(lines[n++], 256, "%.*s...", k, p);
			return n;
		}
		int take = last_space > 0 ? last_space : fit;
		snprintf(lines[n++], 256, "%.*s", take, p);
		p += take;
		while (*p == ' ')
			p++;
	}
	return n;
}

static void drag_ghost_rect(int px, int py, int *ox, int *oy, int *ow, int *oh)
{
	BFont *f = ui_font(0);
	int lh = font_height(f);
	int bh = dghost.nlines > 0 ? dghost.nlines * lh + 2 : 0;
	*ow = DRAG_CELL_W;
	*oh = 2 + DRAG_ICON + 3 + bh + 4;
	*ox = px - DRAG_CELL_W / 2;
	*oy = py - DRAG_ICON / 2;
}

static void drag_ghost_clear(void)
{
	if (!dghost.in)
		return;
	int rx = dghost.rx, ry = dghost.ry, rw = dghost.rw, rh = dghost.rh;
	dghost.in = 0;
	if (win && rw > 0 && rh > 0)
		ui_damage_rect(win, rx - 2, ry - 2, rw + 4, rh + 4);
}

static void draw_drag_overlay(UiWindow *uw, Surface *s)
{
	(void)uw;
	if (!dghost.on || !dghost.in)
		return;
	Display *d = ui_display();
	if (!dghost.alpha_pic) {
		XRenderColor ga = {0x8800, 0x8800, 0x8800, 0x8800};   /* (~53% alpha, identical to Desktop) */
		dghost.alpha_pic = XRenderCreateSolidFill(d, &ga);
	}
	int ox, oy, ow, oh;
	drag_ghost_rect(dghost.x, dghost.y, &ox, &oy, &ow, &oh);
	int ix = ox + (DRAG_CELL_W - DRAG_ICON) / 2, iy = oy + 2;
	Picture p = icons_lookup(dghost.icon, DRAG_ICON);
	if (p && dghost.alpha_pic) {
		XRenderComposite(d, PictOpOver, p, dghost.alpha_pic, s->pic, 0, 0, 0, 0, ix, iy, DRAG_ICON, DRAG_ICON);
	} else {
		Surface tmp = {0};
		surface_ensure(&tmp, DRAG_ICON, DRAG_ICON);
		fill(tmp.pm, 0, 0, DRAG_ICON, DRAG_ICON, C_WINDOW);
		file_glyph(dghost.kind, tmp.pm, 0, 0, DRAG_ICON);
		if (dghost.alpha_pic)
			XRenderComposite(d, PictOpOver, tmp.pic, dghost.alpha_pic, s->pic, 0, 0, 0, 0, ix, iy, DRAG_ICON, DRAG_ICON);
		else
			XCopyArea(d, tmp.pm, s->pm, draw_gc(), 0, 0, DRAG_ICON, DRAG_ICON, ix, iy);
		surface_free(&tmp);
	}
	/* action badge at bottom-right of icon when copying or invalid target */
	int badge = !dghost.ok ? 2 : xsel_drag_is_copy() ? 1 : 0;
	if (badge) {
		int bx = ix + DRAG_ICON - 11, by = iy + DRAG_ICON - 11;
		fill(s->pm, bx, by, 11, 11, C_WINDOW);
		XSetForeground(d, draw_gc(), pixel(C_TEXT));
		XDrawRectangle(d, s->pm, draw_gc(), bx, by, 10, 10);
		if (badge == 1) {
			XSetForeground(d, draw_gc(), pixel((RGB){0, 112, 0}));
			XDrawLine(d, s->pm, draw_gc(), bx + 5, by + 2, bx + 5, by + 8);
			XDrawLine(d, s->pm, draw_gc(), bx + 2, by + 5, bx + 8, by + 5);
		} else {
			XSetForeground(d, draw_gc(), pixel((RGB){192, 0, 0}));
			XDrawArc(d, s->pm, draw_gc(), bx + 2, by + 2, 6, 6, 0, 360 * 64);
			XDrawLine(d, s->pm, draw_gc(), bx + 3, by + 7, bx + 7, by + 3);
		}
	}
	/* multi-item count badge at top-right of icon */
	if (dghost.count > 1) {
		BFont *bf = ui_font(1);
		char num[32];
		snprintf(num, sizeof num, "%d", dghost.count);
		int cbw = font_width(bf, num, -1) + 8;
		if (cbw < 16)
			cbw = 16;
		int cbh = font_height(bf) + 2;
		int cbx = ix + DRAG_ICON - cbw / 2, cby = iy - 2;
		fill(s->pm, cbx, cby, cbw, cbh, C_SELECT);
		XSetForeground(d, draw_gc(), pixel(C_HILIGHT));
		XDrawRectangle(d, s->pm, draw_gc(), cbx, cby, (unsigned)cbw - 1, (unsigned)cbh - 1);
		int ntw = font_width(bf, num, -1);
		int nty = cby + (cbh - font_height(bf)) / 2 + font_ascent(bf);
		font_draw(bf, s, cbx + (cbw - ntw) / 2, nty, C_SELTEXT, num, -1);
	}
	/* translucent navy label pill + soft ghost-white text (identical to Desktop) */
	BFont *f = ui_font(0);
	int lh = font_height(f), ty = iy + DRAG_ICON + 3, tw = 0;
	for (int k = 0; k < dghost.nlines; k++) {
		int w = font_width(f, dghost.lines[k], -1);
		if (w > tw)
			tw = w;
	}
	if (tw > 0) {
		int bx = ox + (DRAG_CELL_W - tw) / 2 - 2, bw = tw + 4, bh = dghost.nlines * lh + 2;
		XRenderColor gpill = {0x0000, 0x0000, 0x8000 / 3, 0x5800};
		XRenderFillRectangle(d, PictOpOver, s->pic, &gpill, bx, ty, (unsigned)bw, (unsigned)bh);
		for (int k = 0; k < dghost.nlines; k++) {
			int w = font_width(f, dghost.lines[k], -1);
			int tx = ox + (DRAG_CELL_W - w) / 2;
			int by = ty + 1 + k * lh + font_ascent(f);
			font_draw(f, s, tx, by, (RGB){230, 236, 255}, dghost.lines[k], -1);
		}
	}
}

static void drag_ghost_update(int x, int y, int ok)
{
	char **mine;
	if (!dghost.on || !xsel_dragging(&mine))
		return;
	xsel_drag_ghost_visible(0);
	int had = dghost.in;
	int old_x = dghost.rx, old_y = dghost.ry, old_w = dghost.rw, old_h = dghost.rh;
	dghost.x = x, dghost.y = y, dghost.ok = ok, dghost.in = 1;
	drag_ghost_rect(x, y, &dghost.rx, &dghost.ry, &dghost.rw, &dghost.rh);
	if (had) {
		int x0 = old_x < dghost.rx ? old_x : dghost.rx;
		int y0 = old_y < dghost.ry ? old_y : dghost.ry;
		int x1 = (old_x + old_w) > (dghost.rx + dghost.rw) ? (old_x + old_w) : (dghost.rx + dghost.rw);
		int y1 = (old_y + old_h) > (dghost.ry + dghost.rh) ? (old_y + old_h) : (dghost.ry + dghost.rh);
		ui_damage_rect(win, x0 - 2, y0 - 2, x1 - x0 + 4, y1 - y0 + 4);
	} else
		ui_damage_rect(win, dghost.rx - 2, dghost.ry - 2, dghost.rw + 4, dghost.rh + 4);
}

static void drag_finished(void)
{
	drag_ghost_clear();
	dghost.on = 0;
	load(1);
}

static void start_drag(Widget *wd, int x_root, int y_root)
{
	(void)wd, (void)x_root, (void)y_root;
	if (in_computer)   /* (a disk isn't dragged anywhere) */
		return;
	char **v;
	int n = selected_paths(&v);
	if (n) {
		int sel[MAX_SEL], ns = selected(sel, MAX_SEL);
		int primary = list->value >= 0 && list->value < nents ? list->value : (ns > 0 ? sel[0] : -1);
		dghost.on = 0;
		dghost.in = 0;
		if (primary >= 0 && primary < nents) {
			const char *ic = (list->item_icons && primary < list->nitems && list->item_icons[primary])
			                     ? list->item_icons[primary]
			                     : ents[primary].icon;
			snprintf(dghost.icon, sizeof dghost.icon, "%s", ic ? ic : "");
			dghost.nlines = drag_wrap_label(ui_font(0), ents[primary].name, DRAG_LABEL_W, dghost.lines);
			dghost.count = n;
			dghost.kind = ents[primary].kind;
			dghost.on = 1;
			xsel_drag_preview(ic, ents[primary].name, n);
		}
		if (xsel_drag(v, n, drag_finished) != 0)
			dghost.on = 0;
	}
	xsel_free_paths(v, n);
}

static int being_dragged(const char *path)   /* (ours: a folder can't take itself) */
{
	char **v;
	int n = xsel_dragging(&v);
	for (int i = 0; i < n; i++)
		if (!strcmp(v[i], path))
			return 1;
	return 0;
}

/* a drag resting on a folder (in the list, in the tree) or on a tab for a second: as Windows did, it opens, so the
   drop can go deeper. Moving on starts the wait again. */
#define SPRING_MS 1000
enum { SPRING_NONE, SPRING_LIST, SPRING_TREE, SPRING_TAB };
static int spring_kind, spring_tab;
static char spring_path[PATH_MAX];

static void tab_switch(int k);

static void spring_fire(void *arg)
{
	(void)arg;
	int kind = spring_kind;
	spring_kind = SPRING_NONE;
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", spring_path);
	if (kind == SPRING_TAB) {
		if (spring_tab >= 0 && spring_tab < ntabs && spring_tab != cur)
			tab_switch(spring_tab);
		return;
	}
	if (kind == SPRING_TREE && tree_drop_expand(p))
		return;
	if (kind == SPRING_LIST || kind == SPRING_TREE) {
		list->highlight = -1;
		navigate(p, 1);
	}
}

/* where the drag is now (kind, its folder or tab): the wait goes on if it's the same place, else starts again */
static void spring_at(int kind, const char *path, int tab_i)
{
	if (kind == spring_kind && (kind == SPRING_NONE || (kind == SPRING_TAB ? tab_i == spring_tab
	                                                                      : path && !strcmp(path, spring_path))))
		return;
	ui_timer_cancel(spring_fire, NULL);
	spring_kind = kind, spring_tab = tab_i;
	snprintf(spring_path, sizeof spring_path, "%s", path ? path : "");
	if (kind != SPRING_NONE)
		ui_timer(SPRING_MS, spring_fire, NULL);
}

static void drop_leave(void)
{
	spring_at(SPRING_NONE, NULL, -1);
	drag_ghost_clear();
	xsel_drag_ghost_visible(1);
	if (tab_lit >= 0) {
		tab_lit = -1;
		ui_damage(tabbar);
	}
	if (list->highlight >= 0) {
		list->highlight = -1;
		ui_damage(list);
	}
	tree_drop_off();
}

static int drop_over(int x, int y, char *dir, size_t n)
{
	if (tab_drop_at(x, y, dir, n)) {
		if (list->highlight >= 0) {
			list->highlight = -1;
			ui_damage(list);
		}
		spring_at(tab_lit != cur ? SPRING_TAB : SPRING_NONE, NULL, tab_lit);
		int ok = !being_dragged(dir);
		drag_ghost_update(x, y, ok);
		return ok;
	}
	if (tree_drop_at(x, y, dir, n)) {
		if (list->highlight >= 0) {
			list->highlight = -1;
			ui_damage(list);
		}
		spring_at(*dir == '/' && !being_dragged(dir) ? SPRING_TREE : SPRING_NONE, dir, -1);
		int ok = !being_dragged(dir);
		drag_ghost_update(x, y, ok);
		return ok;
	}
	if (x < list->x || y < list->y || x >= list->x + list->w || y >= list->y + list->h || renaming >= 0) {
		spring_at(SPRING_NONE, NULL, -1);
		if (tab_lit >= 0) {
			tab_lit = -1;
			ui_damage(tabbar);
		}
		if (list->highlight >= 0) {
			list->highlight = -1;
			ui_damage(list);
		}
		tree_drop_off();
		drag_ghost_update(x, y, 0);
		return 0;
	}
	int i = ui_list_item_at(list, x, y), hl = -1;
	char p[PATH_MAX] = "";
	if (i >= 0 && ents[i].dir) {   /* onto a folder: into it (in My Computer: onto a mounted disk) */
		path_of(i, p, sizeof p);
		if (*p && !being_dragged(p))
			hl = i;
	}
	if ((in_computer || in_search) && hl < 0) {   /* (onto My Computer, or search results: only into a folder) */
		spring_at(SPRING_NONE, NULL, -1);
		if (list->highlight >= 0) {
			list->highlight = -1;
			ui_damage(list);
		}
		drag_ghost_update(x, y, 0);
		return 0;
	}
	if (hl != list->highlight) {
		list->highlight = hl;
		ui_damage(list);
	}
	spring_at(hl >= 0 && *p == '/' ? SPRING_LIST : SPRING_NONE, p, -1);
	snprintf(dir, n, "%s", hl >= 0 ? p : cwd);
	drag_ghost_update(x, y, 1);
	return 1;
}

static int drop_files(char **paths, int n, const char *dir, int move)
{
	spring_at(SPRING_NONE, NULL, -1);   /* (dropped: nothing opens a moment later) */
	char trash[PATH_MAX], tf[PATH_MAX + 8];
	fs_trash_dir(trash, sizeof trash);
	snprintf(tf, sizeof tf, "%s/files", trash);
	if (!strcmp(dir, "quick:")) {   /* (dropped on Quick access: the folders pinned, nothing moved) */
		for (int i = 0; i < n; i++) {
			struct stat st;
			char real[PATH_MAX];
			if (stat(paths[i], &st) == 0 && S_ISDIR(st.st_mode) && realpath(paths[i], real) && !tree_pinned(real))
				tree_pin(real, 1);
		}
		return 0;
	}
	if (!strcmp(dir, tf)) {   /* (dropped on the Trash: thrown away, as Delete does) */
		int failed = 0;
		for (int i = 0; i < n; i++)
			failed |= fs_trash(paths[i]) != 0;
		load(1);
		if (failed)
			ui_message(_("Explorer"), _("Some of the items couldn't be moved to the Trash."));
		return 0;
	}
	if (move == 2) {   /* (as Windows did: move on the same disk, copy to another) */
		struct stat a, b;
		move = stat(paths[0], &a) == 0 && stat(dir, &b) == 0 && a.st_dev == b.st_dev;
	}
	char **v = calloc((size_t)n, sizeof *v);
	int k = 0;
	for (int i = 0; v && i < n; i++)
		if ((v[k] = strdup(paths[i])))
			k++;
	int r = v ? transfer(v, k, dir, move, 0) : -1;
	xsel_free_paths(v, k);
	if (r != 0)
		ui_message(_("Explorer"), fs_busy() ? _("Explorer is still busy copying. Try again when it's done.") :
		                                   _("The files couldn't be dropped here."));
	return r;
}

/* the mouse's side buttons: back (or up, with nowhere to go back to), and forward */
static void go_back(void);
static void go_forward(void);
static void go_up(void);

static int more_events(XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.window == win->xwin && (e->xbutton.button == 8 || e->xbutton.button == 9)) {
		if (e->xbutton.button == 9)
			go_forward();
		else if (nback)
			go_back();
		else
			go_up();
		return 1;
	}
	if (e->type == ButtonRelease && (e->xbutton.button == 8 || e->xbutton.button == 9))
		return 1;
	return 0;
}

static const XselHooks xsel_hooks = {drop_over, drop_leave, drop_files, clip_lost};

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
	for (int i = 0; i < npending; i++) {
		if (fs_trash(pending[i]) == 0)
			free(pending[i]);
		else
			pending[left++] = pending[i];
	}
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

static void do_delete(int forever)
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

enum {
	M_NEWFOLDER = 1, M_OPEN, M_DELETE, M_RENAME, M_PROPS, M_CLOSE, M_CUT, M_COPY, M_COPY_PATH, M_PASTE, M_SELALL, M_INVERT,
	M_V_ICONS, M_V_SMALL, M_V_LIST, M_V_DETAILS, M_V_THUMBS, M_S_NAME, M_S_SIZE, M_S_TYPE, M_S_DATE, M_HIDDEN, M_PANE,
	M_REFRESH, M_FOLDERS, M_BACK, M_FWD, M_UP, M_HOME, M_TRASH, M_TERMINAL, M_MAP_DRIVE, M_ABOUT, M_DELETE_FOREVER, M_RESTORE, M_EMPTY, M_SEND_DESKTOP,
	M_NEWTEXT, M_OPTIONS, M_NEWTAB, M_CLOSETAB, M_OPENTAB, M_COMPUTER, M_UNMOUNT, M_EJECT, M_POWEROFF,
	M_EXTRACT_HERE, M_EXTRACT_TO, M_ARCHIVE, M_SCAN,
	M_LOCATION, M_PIN, M_UNPIN, M_T_OPEN, M_T_TAB, M_T_WINDOW, M_T_PROPS, M_T_UNMOUNT, M_T_EJECT, M_T_POWEROFF, M_FORMAT, M_T_FORMAT,
	M_TEMPLATE = 100,   /* (M_TEMPLATE + i: the i-th template) */
	M_CHOOSE = 299, M_OPENWITH = 300   /* (Open With: M_OPENWITH + i, the i-th program offered) */
};

static char pin_target[PATH_MAX];   /* (the folder a menu's Pin or Unpin is for) */
static void tree_action(int id);
static void tree_picked(const char *path);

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

static void new_folder(void)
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
	select_and_rename(name);
}

/* File > New: a folder, a text document, or one of the files in the Templates folder (copied) */
#define MAX_TEMPLATES 30
static char *tmpl_path[MAX_TEMPLATES], *tmpl_label[MAX_TEMPLATES];
static int ntmpl;
static UiMenuItem new_items[3 + MAX_TEMPLATES];

static int cmp_coll(const void *a, const void *b)
{
	return i18n_collate(*(char *const *)a, *(char *const *)b);
}

static void new_file(const char *tmpl)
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
	select_and_rename(name);
}

/* the New menu's items, the templates read again each time it opens; how many */
static int new_menu(void)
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
	int n = 0;
	new_items[n++] = (UiMenuItem){.label = _("Folder"), .id = M_NEWFOLDER};
	new_items[n++] = (UiMenuItem){.separator = 1};
	new_items[n++] = (UiMenuItem){.label = _("Text Document"), .id = M_NEWTEXT};
	for (int i = 0; i < ntmpl; i++)
		new_items[n++] = (UiMenuItem){.label = tmpl_label[i], .id = M_TEMPLATE + i};
	return n;
}

/* ---------- renaming, in place ---------- */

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
		} else if (access(to, F_OK) == 0) {
			char msg[sizeof want + 64];
			snprintf(msg, sizeof msg, _("There is already a file named '%s'."), want);
			ui_message(_("Rename"), msg);
		} else if (rename(rename_path, to) != 0) {
			char msg[NAME_MAX + 128];
			snprintf(msg, sizeof msg, "'%.*s' couldn't be renamed.\n\n%s.", NAME_MAX, old, strerror(errno));
			ui_message(_("Rename"), msg);
		} else {   /* (it keeps its selection under the new name) */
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
	load(1);
}

static void rename_enter(Widget *wd) { (void)wd; end_rename(1); }
static void rename_escape(Widget *wd) { (void)wd; end_rename(0); }
static void rename_blur(Widget *wd) { (void)wd; end_rename(1); }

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

static void rename_typed(Widget *wd)
{
	(void)wd;
	rename_fit();
}

static void start_rename(int i)
{
	int x, y, w, h;
	if (in_trash || in_computer || i < 0 || i >= nents || !ui_list_item_rect(list, i, &x, &y, &w, &h))
		return;
	path_of(i, rename_path, sizeof rename_path);
	if (!*rename_path)
		return;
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

/* ---------- properties ---------- */

/* sizes of folders, counted in a child process (a big tree mustn't hold the window up): it writes
 * "bytes files folders" lines as it goes, and "... done" at the end. Two at once: Properties' (the sheet shows
 * the count rising) and the selection's (the status bar and the pane, for folders selected). */
typedef struct Du {
	int fd;
	pid_t pid;
	char line[128];
	size_t len;
	long long bytes;
	long files, dirs;
	int done;
	void (*show)(struct Du *d);
} Du;

static off_t du_total;   /* (the child's counts) */
static long du_files, du_dirs, du_seen;

static void du_report(int done)
{
	char t[96];
	int l = snprintf(t, sizeof t, "%lld %ld %ld%s\n", (long long)du_total, du_files, du_dirs, done ? " done" : "");
	if (write(1, t, (size_t)l) < 0)
		_exit(1);
}

static int du_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)p;
	if (flag == FTW_F || flag == FTW_SL)
		du_total += st->st_size, du_files++;
	else if (flag == FTW_D && f->level > 0)
		du_dirs++;
	if (++du_seen % 4096 == 0)
		du_report(0);
	return 0;
}

static void du_stop(Du *d)
{
	if (d->fd >= 0) {
		ui_unwatch(d->fd);
		close(d->fd);
		d->fd = -1;
	}
	if (d->pid > 0) {
		kill(d->pid, SIGKILL);
		while (waitpid(d->pid, NULL, 0) < 0 && errno == EINTR)
			;
		d->pid = -1;
	}
}

static void du_readable(void *arg)
{
	Du *d = arg;
	char buf[512];
	ssize_t r = read(d->fd, buf, sizeof buf);
	if (r < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (r <= 0) {   /* (the end, or it failed: what we have stands) */
		du_stop(d);
		if (!d->done) {
			d->done = 1;
			d->show(d);
		}
		return;
	}
	for (ssize_t i = 0; i < r; i++) {
		if (buf[i] != '\n') {
			if (d->len < sizeof d->line - 1)
				d->line[d->len++] = buf[i];
			continue;
		}
		d->line[d->len] = 0;
		d->len = 0;
		char tail[8] = "";
		if (sscanf(d->line, "%lld %ld %ld %7s", &d->bytes, &d->files, &d->dirs, tail) >= 3) {
			d->done = !strcmp(tail, "done");
			d->show(d);
		}
	}
}

static void du_start(Du *d, char **paths, int n)
{
	du_stop(d);
	d->bytes = 0, d->files = d->dirs = 0, d->done = 0, d->len = 0;
	int fds[2];
	pid_t p = -1;
	if (pipe2(fds, O_CLOEXEC) == 0 && (p = fork()) < 0)
		close(fds[0]), close(fds[1]);
	if (p < 0) {
		d->done = 1;   /* (it can't be counted: what's known stands) */
		return;
	}
	if (p == 0) {
		close(fds[0]);
		dup2(fds[1], 1);
		if (fds[1] > 2)
			close(fds[1]);
		du_total = 0, du_files = du_dirs = du_seen = 0;
		for (int i = 0; i < n; i++)
			nftw(paths[i], du_one, 32, FTW_PHYS);
		du_report(1);
		_exit(0);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	d->pid = p;
	d->fd = fds[0];
	ui_watch(d->fd, du_readable, d);
}

/* Properties' count: its Size and Contains lines */
static Widget *size_label, *contains_label;

static void props_du_show(Du *d)
{
	char sz[64], t[160];
	fs_size_text((off_t)d->bytes, sz, sizeof sz);
	if (size_label) {
		snprintf(t, sizeof t, _("%s (%lld bytes)%s"), sz, d->bytes, d->done ? "" : "...");
		ui_set_text(size_label, t);
		ui_damage(size_label);
	}
	if (contains_label) {
		char fl[48], dl[48];
		snprintf(fl, sizeof fl, P_("%ld File", "%ld Files", d->files), d->files);
		snprintf(dl, sizeof dl, P_("%ld Folder", "%ld Folders", d->dirs), d->dirs);
		snprintf(t, sizeof t, _("%s, %s%s"), fl, dl, d->done ? "" : "...");
		ui_set_text(contains_label, t);
		ui_damage(contains_label);
	}
}

static Du props_du = {.fd = -1, .pid = -1, .show = props_du_show};

/* the selection's count: the folders selected, added up for the status bar and the pane */
static void sel_du_show(Du *d)
{
	(void)d;
	update_status();
}

static Du sel_du = {.fd = -1, .pid = -1, .show = sel_du_show};
static uint64_t sel_key;   /* (which folders it's counting: started again only when they change) */

static off_t selection_size(const int *sel, int n, int *counting)
{
	off_t files = 0;
	uint64_t key = 1469598103934665603ull;
	int dirs = 0;
	for (int i = 0; i < n; i++) {
		if (!ents[sel[i]].dir) {
			files += ents[sel[i]].size;
			continue;
		}
		dirs++;
		for (const char *c = ents[sel[i]].name; *c; c++)
			key = (key ^ (unsigned char)*c) * 1099511628211ull;
		key = (key ^ '/') * 1099511628211ull;
	}
	*counting = 0;
	if (!dirs || in_computer) {
		du_stop(&sel_du);
		sel_key = 0;
		return files;
	}
	for (const char *c = cwd; *c; c++)
		key = (key ^ (unsigned char)*c) * 1099511628211ull;
	if (key != sel_key) {
		sel_key = key;
		char **paths = calloc((size_t)dirs, sizeof *paths);
		int np = 0;
		for (int i = 0; paths && i < n; i++) {
			char p[PATH_MAX];
			if (ents[sel[i]].dir && (path_of(sel[i], p, sizeof p), *p) && (paths[np] = strdup(p)))
				np++;
		}
		if (np)
			du_start(&sel_du, paths, np);
		else
			du_stop(&sel_du), sel_du.bytes = 0, sel_du.done = 1;
		for (int i = 0; i < np; i++)
			free(paths[i]);
		free(paths);
	}
	*counting = !sel_du.done;
	return files + (off_t)sel_du.bytes;
}

static UiSheet *props;
static Widget *ro_check, *exec_check, *name_edit;
static int ro_was, exec_was;
static char props_path[PATH_MAX];

/* OK / Apply: the new name, the read-only box (each only if it changed) */
static void props_apply(UiWindow *uw)
{
	(void)uw;
	const char *base = strrchr(props_path, '/');
	base = base ? base + 1 : props_path;
	if (name_edit && !name_edit->disabled && *name_edit->text && strcmp(name_edit->text, base)) {
		const char *want = name_edit->text;
		char to[PATH_MAX];
		int dl = (int)(base - props_path);
		if (strlen(want) > NAME_MAX || strchr(want, '/') || !strcmp(want, ".") || !strcmp(want, ".."))
			ui_message(_("Properties"), _("A file name can't be '.' or '..', or contain a '/'."));
		else if (snprintf(to, sizeof to, "%.*s%s", dl, props_path, want) >= (int)sizeof to)
			ui_message(_("Properties"), _("That name is too long."));
		else if (access(to, F_OK) == 0)
			ui_message(_("Properties"), _("There is already a file by that name."));
		else if (rename(props_path, to) != 0)
			ui_message(_("Properties"), _("The file couldn't be renamed."));
		else
			snprintf(props_path, sizeof props_path, "%s", to);
	}
	struct stat st;
	if (ro_check && ro_check->value != ro_was && stat(props_path, &st) == 0) {
		mode_t m = ro_check->value ? st.st_mode & ~(mode_t)(S_IWUSR | S_IWGRP | S_IWOTH) : st.st_mode | S_IWUSR;
		if (chmod(props_path, m & 07777) != 0)
			ui_message(_("Properties"), _("The attributes couldn't be changed."));
		else
			ro_was = ro_check->value;
	}
	if (exec_check && exec_check->value != exec_was && stat(props_path, &st) == 0) {
		/* (on: run by whoever may read it, as chmod +x; off: by nobody) */
		mode_t x = S_IXUSR | (st.st_mode & S_IRGRP ? S_IXGRP : 0) | (st.st_mode & S_IROTH ? S_IXOTH : 0);
		mode_t m = exec_check->value ? st.st_mode | x : st.st_mode & ~(mode_t)(S_IXUSR | S_IXGRP | S_IXOTH);
		if (chmod(props_path, m & 07777) != 0)
			ui_message(_("Properties"), _("The attributes couldn't be changed."));
		else
			exec_was = exec_check->value;
	}
	load(1);
}

static void props_changed(Widget *wd)
{
	(void)wd;
	if (props)
		ui_sheet_changed(props);
}

static int props_only;   /* (deskpad-explorer --properties: that window alone, and done when it closes) */

static void props_gone(UiWindow *uw)
{
	(void)uw;
	if (props_only)
		ui_quit();
	du_stop(&props_du);
	size_label = contains_label = NULL;
	props = NULL;
	ro_check = exec_check = name_edit = NULL;
}

/* an etched line across a page (Windows' separators in property sheets) */
static void draw_etched(Widget *wd, Surface *s)
{
	line(s->pm, wd->x, wd->y, wd->x + wd->w - 1, wd->y, C_SHADOW);
	line(s->pm, wd->x, wd->y + 1, wd->x + wd->w - 1, wd->y + 1, C_HILIGHT);
}

static int props_kind;
static char props_icon[128];

static void draw_props_icon(Widget *wd, Surface *s)
{
	Picture p = icons_lookup(props_icon, 32);
	if (p)
		icons_draw(s, p, wd->x, wd->y, 32);
	else
		file_glyph(props_kind, s->pm, wd->x, wd->y, 32);
}

static void show_properties(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	if (in_computer) {   /* (a disk's own) */
		const Volume *v = n == 1 ? volume_of(sel[0]) : NULL;
		char key[300];
		if (v) {
			snprintf(key, sizeof key, "disk:%s", v->obj);
			drive_properties(key);
		}
		return;
	}
	if (props)
		ui_close(props->win);   /* (its on_destroy forgets the widgets) */
	du_stop(&props_du);
	ro_check = exec_check = name_edit = NULL;
	Entry e = {0};
	if (n == 1) {
		path_of(sel[0], props_path, sizeof props_path);
		e = ents[sel[0]];
	} else if (n == 0) {   /* nothing selected: the folder itself */
		snprintf(props_path, sizeof props_path, "%s", cwd);
		fs_describe(cwd, 1, &e);
		const char *b = strrchr(cwd, '/');
		e.name = (char *)(b && b[1] ? b + 1 : cwd);
		e.dir = 1;
	}
	const char *const tabs[] = {_("General")};
	char title[NAME_MAX + 64];
	const char *tnm = n > 1 ? _("Multiple Items") : (e.name ? e.name : "");
	snprintf(title, sizeof title, _("%s Properties"), tnm);
	props = ui_sheet(title, tabs, 1, 360, 400, n > 1 ? NULL : props_apply);
	if (!props)
		return;
	UiWindow *uw = props->win;
	uw->on_destroy = props_gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(props, &px, &py, &pw, &ph);
	char t[PATH_MAX + 64], sz[64], sz2[64];
	Widget *ic = ui_add(uw, UI_CUSTOM, px, py, 32, 32, "");
	ic->draw = draw_props_icon;
	props_kind = n > 1 ? K_FILE : e.kind;
	snprintf(props_icon, sizeof props_icon, "%s", n > 1 ? "" : (e.icon ? e.icon : ""));
	if (n > 1)
		snprintf(t, sizeof t, "%d items", n);
	else
		snprintf(t, sizeof t, "%s", e.name ? e.name : "");
	name_edit = ui_add(uw, UI_EDIT, px + 70, py + 6, pw - 70, 21, t);
	name_edit->disabled = n != 1;   /* (several, or the folder we're in: not renamed from here) */
	name_edit->on_change = props_changed;
	int y = py + 46;
	struct stat st;
	int have = n <= 1 && stat(props_path, &st) == 0;
	const char *labels[8];
	char values[8][PATH_MAX + 64];
	int nl = 0, size_row = -1, contains_row = -1, count = 0;   /* count: sizes to add up in the background */
	if (n > 1) {
		int files = 0, dirs = 0;
		for (int i = 0; i < n; i++) {
			files += !ents[sel[i]].dir;
			dirs += ents[sel[i]].dir;
		}
		labels[nl] = _("Type:"), snprintf(values[nl++], sizeof values[0], "%d files, %d folders", files, dirs);
		labels[nl] = _("Location:"), snprintf(values[nl++], sizeof values[0], "%s", cwd);
		size_row = nl;
		labels[nl] = _("Size:"), snprintf(values[nl++], sizeof values[0], "%s", _("Calculating..."));
		contains_row = nl;
		labels[nl] = _("Contains:"), snprintf(values[nl++], sizeof values[0], "%s", _("Calculating..."));
		count = 1;
	} else if (have) {
		labels[nl] = _("Type:"), snprintf(values[nl++], sizeof values[0], "%s", e.desc);
		char loc[PATH_MAX];
		snprintf(loc, sizeof loc, "%s", props_path);
		char *slash = strrchr(loc, '/');
		if (slash)
			*(slash == loc ? slash + 1 : slash) = 0;
		labels[nl] = _("Location:"), snprintf(values[nl++], sizeof values[0], "%s", loc);
		size_row = nl;
		if (S_ISDIR(st.st_mode)) {   /* a folder: what's in it, added up (in the background) */
			labels[nl] = _("Size:"), snprintf(values[nl++], sizeof values[0], "%s", _("Calculating..."));
			contains_row = nl;
			labels[nl] = _("Contains:"), snprintf(values[nl++], sizeof values[0], "%s", _("Calculating..."));
			count = 1;
		} else {
			fs_size_text(st.st_size, sz, sizeof sz);
			snprintf(sz2, sizeof sz2, "%lld", (long long)st.st_size);
			labels[nl] = _("Size:"), snprintf(values[nl++], sizeof values[0], "%s (%s bytes)", sz, sz2);
		}
		fs_date_text(st.st_mtime, sz, sizeof sz);
		labels[nl] = _("Modified:"), snprintf(values[nl++], sizeof values[0], "%s", sz);
		fs_date_text(st.st_atime, sz, sizeof sz);
		labels[nl] = _("Accessed:"), snprintf(values[nl++], sizeof values[0], "%s", sz);
	}
	ui_add(uw, UI_CUSTOM, px, y - 6, pw, 2, "")->draw = draw_etched;
	y += 6;
	for (int i = 0; i < nl; i++) {   /* (a long location takes two lines) */
		int two = font_width(ui_font(0), values[i], -1) > pw - 70;
		ui_add(uw, UI_LABEL, px, y, 66, 16, labels[i]);
		Widget *v = ui_add(uw, UI_LABEL, px + 70, y, pw - 70, two ? 30 : 16, values[i]);
		if (i == size_row)
			size_label = v;
		else if (i == contains_row)
			contains_label = v;
		y += two ? 32 : 20;
	}
	if (count) {
		char **paths = calloc((size_t)(n > 1 ? n : 1), sizeof *paths);
		int np = 0;
		for (int i = 0; paths && i < (n > 1 ? n : 1); i++) {
			char p[PATH_MAX];
			if (n > 1)
				path_of(sel[i], p, sizeof p);
			else
				snprintf(p, sizeof p, "%s", props_path);
			if (*p && (paths[np] = strdup(p)))
				np++;
		}
		if (np)
			du_start(&props_du, paths, np);
		for (int i = 0; i < np; i++)
			free(paths[i]);
		free(paths);
	}
	if (have) {
		ui_add(uw, UI_CUSTOM, px, y + 2, pw, 2, "")->draw = draw_etched;
		y += 14;
		ui_add(uw, UI_LABEL, px, y + 2, 66, 16, _("Attributes:"));
		ro_check = ui_add(uw, UI_CHECK, px + 70, y, 100, 18, _("Read-only"));
		ro_check->value = ro_was = access(props_path, W_OK) != 0;
		ro_check->on_change = props_changed;
		Widget *hid = ui_add(uw, UI_CHECK, px + 180, y, 80, 18, _("Hidden"));
		hid->value = e.hidden;
		hid->disabled = 1;   /* (on Linux, hidden is a name starting with '.': rename it to change) */
		if (S_ISREG(st.st_mode)) {   /* (a script, an AppImage, a program: allowed to run, or not) */
			exec_check = ui_add(uw, UI_CHECK, px + 70, y + 22, pw - 70, 18, _("Allow running as a program"));
			exec_check->value = exec_was = (st.st_mode & S_IXUSR) != 0;
			exec_check->disabled = st.st_uid != geteuid();   /* (only its owner can change it) */
			exec_check->on_change = props_changed;
		}
	}
	uw->focus = props->ok;
	ui_show(uw);
}

/* ---------- the Trash ---------- */

static void restore_selected(void)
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

static void empty_trash(void)
{
	ui_confirm(_("Confirm Multiple File Delete"), _("Are you sure you want to delete all of the items in the Trash?"),
	           "dialog-warning", _("Yes"), _("No"), emptied, NULL);
}

/* ---------- menus ---------- */


/* hidden files shown or not (View > Hidden Files, Ctrl+H, Folder Options) */
static void hidden_set(int on)
{
	if (on == show_hidden)
		return;
	show_hidden = on;
	save_prefs();
	tree_set_hidden(show_hidden);
	load(1);
}

/* Folder Options applied: its settings read again (it saved them) */
static void options_applied(void)
{
	char path[1024];
	config_path(path, sizeof path, "explorer.conf");
	Config *c = config_load(path);
	int hid = config_bool(c, "view", "hidden", show_hidden);
	config_free(c);
	options_load();
	hidden_set(hid);
	load(1);   /* (which program opens a file shows in its Type column's neighbours: read again) */
}

/* Open With: the programs for the selected files' type (the one set first), then Choose Program... */
#define MAX_WITH 12
static UiMenuItem with_items[MAX_WITH + 2];
static char with_ids[MAX_WITH][256], with_names[MAX_WITH][256], with_type[256];
static int nwith;

static int dirs_any(const int *sel, int n)
{
	for (int i = 0; i < n; i++)
		if (ents[sel[i]].dir)
			return 1;
	return 0;
}

static int with_menu(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	nwith = 0;
	if (n < 1)
		return 0;
	snprintf(with_type, sizeof with_type, "%s", ents[sel[0]].type ? ents[sel[0]].type : "application/octet-stream");
	const MimeApp *const *apps, *def = mime_default(with_type);
	int na = mime_apps(&apps);
	if (def) {
		snprintf(with_ids[nwith], sizeof with_ids[0], "%s", def->id);
		snprintf(with_names[nwith++], sizeof with_names[0], "%s", def->name);
	}
	for (int i = 0; i < na && nwith < MAX_WITH; i++)
		if (apps[i] != def && mime_opens(apps[i], with_type)) {
			snprintf(with_ids[nwith], sizeof with_ids[0], "%s", apps[i]->id);
			snprintf(with_names[nwith++], sizeof with_names[0], "%s", apps[i]->name);
		}
	int k = 0;
	for (int i = 0; i < nwith; i++)
		with_items[k++] = (UiMenuItem){.label = with_names[i], .id = M_OPENWITH + i, .bold = i == 0 && def};
	if (nwith)
		with_items[k++] = (UiMenuItem){.separator = 1};
	with_items[k++] = (UiMenuItem){.label = _("Choose Program..."), .id = M_CHOOSE};
	return k;
}

/* the selected files with a program (id), or (NULL) the Open With dialog */
static void open_with(const char *id)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), k = 0;
	char *files[256];   /* (as many as a program is given at once) */
	for (int i = 0; i < n && k < 256; i++) {
		char p[PATH_MAX];
		if (!ents[sel[i]].dir && (path_of(sel[i], p, sizeof p), (files[k] = strdup(p))))
			k++;
	}
	const MimeApp *a = id ? mime_app(id) : NULL;
	if (k && !id)
		openwith_open(with_type, (const char *const *)files, k, NULL);
	else if (k && a && mime_launch(a, (const char *const *)files, k) != 0) {
		char msg[600];
		snprintf(msg, sizeof msg, _("%s couldn't be started: its command isn't installed."), a->name);
		ui_message(_("Explorer"), msg);
	}
	for (int i = 0; i < k; i++)
		free(files[i]);
}

/* a launcher copied (small: in one go), keeping whether it's trusted (its x bit) */
static int copy_launcher(const char *from, const char *to)
{
	struct stat st;
	FILE *in = fopen(from, "r");
	if (!in || fstat(fileno(in), &st) != 0 || st.st_size > 1 << 20) {
		if (in)
			fclose(in);
		return -1;
	}
	int fd = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st.st_mode & 0777);
	FILE *out = fd >= 0 ? fdopen(fd, "w") : NULL;
	char buf[8192];
	size_t n;
	int ok = out != NULL;
	while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
		ok = fwrite(buf, 1, n, out) == n;
	fclose(in);
	if (out)
		ok &= fclose(out) == 0;
	else if (fd >= 0)
		close(fd);
	if (!ok && fd >= 0)
		unlink(to);
	return ok ? 0 : -1;
}

/* Send To > Desktop (create shortcut): a shortcut to each selected item on the desktop. A launcher is copied
   (a link to it would show as the file, not as the program); anything else gets "Shortcut to X" */
static void send_to_desktop(void)
{
	char desk[PATH_MAX];
	if (!config_user_dir("DESKTOP", "Desktop", desk, sizeof desk))
		return;
	mkdir(desk, 0755);
	int sel[MAX_SEL], n = selected(sel, MAX_SEL), failed = 0;
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX], name[NAME_MAX + 1], want[NAME_MAX + 1], to[PATH_MAX + NAME_MAX + 2];
		path_of(sel[i], p, sizeof p);
		if (!*p)
			continue;
		if (launcher_is(p)) {
			fs_unique(desk, ents[sel[i]].name, 0, name, sizeof name);
			snprintf(to, sizeof to, "%s/%s", desk, name);
			failed |= copy_launcher(p, to) != 0;
		} else {
			snprintf(want, sizeof want, _("Shortcut to %s"), ents[sel[i]].name);
			fs_unique(desk, want, 0, name, sizeof name);
			snprintf(to, sizeof to, "%s/%s", desk, name);
			failed |= symlink(p, to) != 0;
		}
	}
	if (failed)
		ui_message(_("Explorer"), _("The shortcut couldn't be made."));
}

static void do_copy_path(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	if (!n)
		return;
	size_t cap = (size_t)n * 128 + 64, len = 0;
	char *buf = malloc(cap);
	if (!buf)
		return;
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX];
		path_of(sel[i], p, sizeof p);
		size_t pl = strlen(p);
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
		memcpy(buf + len, p, pl);
		len += pl;
		buf[len++] = '"';
	}
	buf[len] = 0;
	if (len)
		ui_clip_copy_text(buf);
	free(buf);
}

static void net_mounted(const char *path)
{
	if (path && *path)
		navigate(path, 1);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	char home[PATH_MAX];
	switch (id) {
	case M_NEWFOLDER: new_folder(); break;
	case M_NEWTEXT: new_file(NULL); break;
	case M_OPEN: open_selected(); break;
	case M_DELETE: do_delete(0); break;
	case M_DELETE_FOREVER: do_delete(1); break;
	case M_RENAME: if (list->value >= 0) start_rename(list->value); break;
	case M_PROPS: show_properties(); break;
	case M_CLOSE: ui_quit(); break;
	case M_CUT: do_cut_copy(1); break;
	case M_COPY: do_cut_copy(0); break;
	case M_COPY_PATH: do_copy_path(); break;
	case M_PASTE: do_paste(); break;
	case M_SELALL: ui_list_select_all(list, 1); update_status(); ui_damage(list); ui_damage(toolbar); break;
	case M_INVERT:
		for (int i = 0; list->sel && i < nents; i++)
			list->sel[i] = !list->sel[i];
		update_status();
		ui_damage(list);
		ui_damage(toolbar);
		break;
	case M_V_ICONS: case M_V_SMALL: case M_V_LIST: case M_V_DETAILS: case M_V_THUMBS: {
		int was = view;
		view = id == M_V_ICONS ? UI_VIEW_ICONS : id == M_V_SMALL ? UI_VIEW_SMALL : id == M_V_LIST ? UI_VIEW_LIST
		     : id == M_V_DETAILS ? UI_VIEW_DETAILS : UI_VIEW_THUMBS;
		list->view = view;
		list->scroll = list->hscroll = 0;
		if (shows_thumbs(was) != shows_thumbs(view))
			thumb_icons();   /* (the pictures in place of the icons, or back) */
		ui_list_show(list, list->value);
		save_prefs();
		ui_redraw(win);
		break;
	}
	case M_S_NAME: case M_S_SIZE: case M_S_TYPE: case M_S_DATE: {
		int by = id - M_S_NAME;
		sort_desc = by == sort_by ? !sort_desc : 0;
		sort_by = by;
		save_prefs();
		load(1);
		break;
	}
	case M_HIDDEN: hidden_set(!show_hidden); break;
	case M_PANE:
		show_pane = show_tree ? 1 : !show_pane;   /* (the pane, or the Folders: one or the other, as in Windows) */
		show_tree = 0;
		save_prefs();
		layout(win);
		ui_redraw(win);
		break;
	case M_FOLDERS:
		show_tree = !show_tree;
		if (show_tree)
			tree_show_path(cwd);
		save_prefs();
		layout(win);
		ui_redraw(win);
		break;
	case M_REFRESH:
		if (in_quick)
			quick_show();
		else if (in_search)
			search_go();   /* (found again: what's changed since) */
		else {
			if (in_computer)
				disks_refresh();
			load(1);
		}
		break;
	case M_BACK: go_back(); break;
	case M_FWD: go_forward(); break;
	case M_UP: go_up(); break;
	case M_HOME:
		snprintf(home, sizeof home, "%s", getenv("HOME") ? getenv("HOME") : "/");
		navigate(home, 1);
		break;
	case M_TRASH: {
		char t[PATH_MAX - 8];
		fs_trash_dir(t, sizeof t);
		snprintf(home, sizeof home, "%s/files", t);
		navigate(home, 1);   /* (made there if it isn't yet) */
		break;
	}
	case M_MAP_DRIVE:
		network_open_dialog(win, net_mounted);
		break;
	case M_TERMINAL: {
		if (in_computer)
			break;
		char t[1024];   /* (Default Programs' terminal: a command line, read by the shell) */
		mime_terminal(t, sizeof t);
		char *argv[] = {"/bin/sh", "-c", t, NULL};
		explorer_launch(argv, cwd);
		break;
	}
	case M_RESTORE: restore_selected(); break;
	case M_SEND_DESKTOP: send_to_desktop(); break;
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
	case M_OPTIONS: folderopts_open(0, options_applied); break;
	case M_NEWTAB: tab_open(cwd, 1); break;
	case M_COMPUTER: navigate(COMPUTER, 1); break;
	case M_UNMOUNT: volume_action(DISK_UNMOUNT); break;
	case M_EJECT: volume_action(DISK_EJECT); break;
	case M_POWEROFF: volume_action(DISK_POWEROFF); break;
	case M_CLOSETAB: tab_close(cur); break;
	case M_OPENTAB: {   /* (the selected folders, each in a tab of its own) */
		int sel[MAX_SEL], n = selected(sel, MAX_SEL);
		for (int i = n - 1; i >= 0; i--)   /* (backwards: each goes right after the shown one) */
			list_middle(list, sel[i]);
		break;
	}
	case M_EMPTY: empty_trash(); break;
	case M_PIN: case M_UNPIN: tree_pin(pin_target, id == M_PIN); break;
	case M_LOCATION: {
		int sel[2];
		if (selected(sel, 2) == 1)
			open_location(sel[0]);
		break;
	}
	case M_FORMAT: {   /* (Disk Management, its Format dialog open for the disk) */
		int sel[2];
		const Volume *v = selected(sel, 2) == 1 ? volume_of(sel[0]) : NULL;
		if (v && !v->mtp) {
			char *argv[] = {"deskpad-disks", "--format", (char *)v->obj, NULL};
			explorer_launch(argv, NULL);
		}
		break;
	}
	case M_T_OPEN: case M_T_TAB: case M_T_WINDOW: case M_T_PROPS: case M_T_UNMOUNT: case M_T_EJECT: case M_T_POWEROFF:
	case M_T_FORMAT:
		tree_action(id);
		break;
	case M_ABOUT:
		ui_message(_("About Explorer"), _("Deskpad Explorer\n\nPart of Deskpad, the Windows 2000-style desktop."));
		break;
	default:
		if (id >= M_TEMPLATE && id < M_TEMPLATE + ntmpl)
			new_file(tmpl_path[id - M_TEMPLATE]);
		else if (id == M_CHOOSE || (id >= M_OPENWITH && id < M_OPENWITH + nwith))
			open_with(id == M_CHOOSE ? NULL : with_ids[id - M_OPENWITH]);
	}
}

static void views_menu(int x_root, int y_root)
{
	UiMenuItem items[] = {VIEW_ITEMS};
	ui_menu(win, items, (int)(sizeof items / sizeof *items), x_root, y_root, menu_chosen);
}

#define OPEN_MENU(m) ui_menubar_open(wd, m, (int)(sizeof m / sizeof *m), menu_chosen)

static void menubar_clicked(Widget *wd)
{
	int s2[2], n = selected(s2, 2), any = n > 0, one = n == 1;
	int paste = can_paste();
	switch (wd->value) {
	case 0:
		if (in_computer) {
			int sel[2], one1 = selected(sel, 2) == 1;
			const Volume *v = one1 ? volume_of(sel[0]) : NULL;
			UiMenuItem m[] = {MB(_("Open"), M_OPEN, !v || v->empty), MI(_("Open in New Tab"), M_OPENTAB, !v || !*v->mount), SEP,
			                  MI(_("Unmount"), M_UNMOUNT, !v || !*v->mount || v->system),
			                  MI(_("Eject"), M_EJECT, !v || !v->ejectable),
			                  MI(_("Safely Remove"), M_POWEROFF, !v || !v->can_poweroff), SEP,
			                  MI(_("New Tab"), M_NEWTAB, 0), MI(_("Close Tab"), M_CLOSETAB, ntabs < 2), MI(_("Close"), M_CLOSE, 0)};
			OPEN_MENU(m);
		} else if (in_trash) {
			UiMenuItem m[] = {MB(_("Restore"), M_RESTORE, !any), MI(_("Delete"), M_DELETE, !any), SEP,
			                  MI(_("Empty Trash"), M_EMPTY, !nents), SEP, MI(_("Properties"), M_PROPS, 0), SEP,
			                  MI(_("Close Tab"), M_CLOSETAB, ntabs < 2), MI(_("Close"), M_CLOSE, 0)};
			OPEN_MENU(m);
		} else {
			UiMenuItem m[] = {{.label = _("New"), .sub = new_items, .nsub = new_menu()}, MI(_("New Tab"), M_NEWTAB, 0), SEP,
			                  MB(_("Open"), M_OPEN, !any), SEP,
			                  MI(_("Delete"), M_DELETE, !any), MI(_("Rename"), M_RENAME, !one), MI(_("Properties"), M_PROPS, 0),
			                  SEP, MI(_("Close Tab"), M_CLOSETAB, ntabs < 2), MI(_("Close"), M_CLOSE, 0)};
			OPEN_MENU(m);
		}
		break;
	case 1: {
		UiMenuItem m[] = {MI(_("Cut"), M_CUT, !any), MI(_("Copy"), M_COPY, !any), MI(_("Paste"), M_PASTE, !paste), SEP,
		                  MI(_("Select All"), M_SELALL, !nents), MI(_("Invert Selection"), M_INVERT, !nents)};
		OPEN_MENU(m);
		break;
	}
	case 2: {
		UiMenuItem m[] = {VIEW_ITEMS, SEP,
		                  MR(_("Arrange by Name"), M_S_NAME, sort_by == SORT_NAME), MR(_("Arrange by Size"), M_S_SIZE, sort_by == SORT_SIZE),
		                  MR(_("Arrange by Type"), M_S_TYPE, sort_by == SORT_TYPE), MR(_("Arrange by Date"), M_S_DATE, sort_by == SORT_DATE),
		                  SEP, MC(_("Hidden Files"), M_HIDDEN, show_hidden), MC(_("Folders"), M_FOLDERS, show_tree), MC(_("Description Pane"), M_PANE, show_pane && !show_tree),
		                  SEP, MI(_("Refresh"), M_REFRESH, 0)};
		OPEN_MENU(m);
		break;
	}
	case 3: {
		UiMenuItem m[] = {MI(_("Back"), M_BACK, !nback), MI(_("Forward"), M_FWD, !nfwd), MI(_("Up One Level"), M_UP, !tb_enabled(TB_UP)),
		                  SEP, MI(_("Home Folder"), M_HOME, 0), MI(_("My Computer"), M_COMPUTER, 0), MI(_("Trash"), M_TRASH, 0)};
		OPEN_MENU(m);
		break;
	}
	case 4: {
		UiMenuItem m[] = {MI(_("Map Network Drive..."), M_MAP_DRIVE, 0), SEP,
		                  MI(_("Open Terminal Here"), M_TERMINAL, 0), SEP, MI(_("Folder Options..."), M_OPTIONS, 0)};
		OPEN_MENU(m);
		break;
	}
	case 5: {
		UiMenuItem m[] = {MI(_("About Explorer"), M_ABOUT, 0)};
		OPEN_MENU(m);
		break;
	}
	}
}

static void list_context(Widget *wd, int item, int x_root, int y_root)
{
	int paste = can_paste();
	if (in_computer) {
		const Volume *v = item >= 0 ? volume_of(item) : NULL;
		if (v) {
			UiMenuItem m[] = {MB(_("Open"), M_OPEN, v->empty), MI(_("Open in New Tab"), M_OPENTAB, !*v->mount), SEP,
			                  MI(_("Format..."), M_FORMAT, v->system || v->optical || v->empty || v->mtp), SEP,
			                  MI(_("Unmount"), M_UNMOUNT, !*v->mount || v->system), MI(_("Eject"), M_EJECT, !v->ejectable),
			                  MI(_("Safely Remove"), M_POWEROFF, !v->can_poweroff), SEP, MI(_("Properties"), M_PROPS, 0)};
			ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
		} else {
			UiMenuItem m[] = {VIEW_ITEMS, SEP, MI(_("Refresh"), M_REFRESH, 0)};
			ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
		}
		return;
	}
	if (in_trash) {
		UiMenuItem t[] = {MB(_("Restore"), M_RESTORE, item < 0), SEP, MI(_("Delete"), M_DELETE, item < 0), SEP,
		                  MI(_("Empty Trash"), M_EMPTY, !nents), SEP, MI(_("Properties"), M_PROPS, 0)};
		ui_menu(wd->win, t, (int)(sizeof t / sizeof *t), x_root, y_root, menu_chosen);
		return;
	}
	if (item >= 0 && (ui_context_mods() & ShiftMask)) {
		if (wd->multi && wd->sel)
			memset(wd->sel, 0, (size_t)wd->nitems);
		wd->value = -1;
		ui_damage(wd);
		item = -1;
	}
	if (item >= 0) {
		int sel[MAX_SEL], n = selected(sel, MAX_SEL), one = n == 1, dirs = n > 0;
		for (int i = 0; i < n; i++)
			dirs &= ents[sel[i]].dir;
		int files = n > 0 && !dirs_any(sel, n), nw = files ? with_menu() : 0;
		static UiMenuItem send[1];
		send[0] = (UiMenuItem){.label = _("Desktop (create shortcut)"), .id = M_SEND_DESKTOP};
		int arcs = files;   /* (archives alone: Extract; anything: Add to Archive) */
		for (int i = 0; i < n; i++)
			arcs &= archive_is(ents[sel[i]].name);
		UiMenuItem m[24];
		int k = 0;
		m[k++] = (UiMenuItem)MB(_("Open"), M_OPEN, 0);
		if (in_search && one)
			m[k++] = (UiMenuItem)MI(_("Open File Location"), M_LOCATION, 0);
		m[k++] = dirs ? (UiMenuItem)MI(_("Open in New Tab"), M_OPENTAB, 0) :
		         (UiMenuItem){.label = _("Open With"), .sub = with_items, .nsub = nw, .disabled = !files};
		if (one && dirs) {   /* (a folder: to Quick access, or off it) */
			path_of(sel[0], pin_target, sizeof pin_target);
			int pinned = tree_pinned(pin_target);
			m[k++] = (UiMenuItem)MI(pinned ? _("Unpin from Quick access") : _("Pin to Quick access"), pinned ? M_UNPIN : M_PIN, 0);
		}
		m[k++] = (UiMenuItem)SEP;
		if (arcs) {
			m[k++] = (UiMenuItem)MI(_("Extract Here"), M_EXTRACT_HERE, 0);
			m[k++] = (UiMenuItem)MI(_("Extract To..."), M_EXTRACT_TO, 0);
		}
		m[k++] = (UiMenuItem)MI(_("Add to Archive..."), M_ARCHIVE, 0);
		m[k++] = (UiMenuItem)MI(_("Scan for Viruses"), M_SCAN, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem){.label = _("Send To"), .sub = send, .nsub = 1};
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Cut"), M_CUT, 0);
		m[k++] = (UiMenuItem)MI(_("Copy"), M_COPY, 0);
		m[k++] = (UiMenuItem)MI(_("Copy as path"), M_COPY_PATH, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Delete"), M_DELETE, 0);
		m[k++] = (UiMenuItem)MI(_("Rename"), M_RENAME, !one);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Properties"), M_PROPS, 0);
		ui_menu(wd->win, m, k, x_root, y_root, menu_chosen);
	} else if (in_search) {   /* (results: nothing's made or pasted among them) */
		UiMenuItem m[] = {VIEW_ITEMS, SEP, MI(_("Refresh"), M_REFRESH, 0)};
		ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
	} else {
		UiMenuItem m[] = {VIEW_ITEMS, SEP, MI(_("Refresh"), M_REFRESH, 0), SEP, MI(_("Paste"), M_PASTE, !paste),
		                  {.label = _("New"), .sub = new_items, .nsub = new_menu()}, SEP,
		                  MI(_("Open Terminal Here"), M_TERMINAL, 0), SEP,
		                  MI(_("Properties"), M_PROPS, 0)};
		ui_menu(wd->win, m, (int)(sizeof m / sizeof *m), x_root, y_root, menu_chosen);
	}
}

/* ---------- the Folders bar's menu ---------- */

/* what was right-clicked in it, as Windows 10's navigation pane offers: Quick access's folders (pinned and
   unpinned), a folder's tab or window, a disk's unmounting and ejecting, the Trash emptied */
static char tctx_path[PATH_MAX];
static int tctx_kind;

static const Volume *tree_volume(const char *path)
{
	const Volume *v;
	int n = disks_list(&v);
	for (int i = 0; i < n; i++)
		if ((!strncmp(path, "disk:", 5) && !strcmp(v[i].obj, path + 5)) || (*v[i].mount && !strcmp(v[i].mount, path)))
			return &v[i];
	return NULL;
}

static void tree_context(const char *path, int kind, int x_root, int y_root)
{
	snprintf(tctx_path, sizeof tctx_path, "%s", path);
	tctx_kind = kind;
	UiMenuItem m[16];
	int k = 0;
	if (kind == TREE_QUICK) {   /* (its view: the folders, and what was opened lately) */
		m[k++] = (UiMenuItem)MB(_("Open"), M_T_OPEN, 0);
		ui_menu(win, m, k, x_root, y_root, menu_chosen);
		return;
	}
	if (kind == TREE_TRASH) {
		m[k++] = (UiMenuItem)MB(_("Open"), M_T_OPEN, 0);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Empty Trash"), M_EMPTY, !tree_trash_check());
		ui_menu(win, m, k, x_root, y_root, menu_chosen);
		return;
	}
	const Volume *v = kind == TREE_DRIVE ? tree_volume(path) : NULL;
	int mounted = path[0] == '/' || kind == TREE_COMPUTER;
	m[k++] = (UiMenuItem)MB(_("Open"), M_T_OPEN, 0);
	m[k++] = (UiMenuItem)MI(_("Open in New Tab"), M_T_TAB, !mounted);
	m[k++] = (UiMenuItem)MI(_("Open in New Window"), M_T_WINDOW, !mounted);
	if (path[0] == '/') {
		snprintf(pin_target, sizeof pin_target, "%s", path);
		int pinned = tree_pinned(path);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(pinned ? _("Unpin from Quick access") : _("Pin to Quick access"), pinned ? M_UNPIN : M_PIN, 0);
	}
	if (v) {
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Format..."), M_T_FORMAT, v->system || v->optical || v->empty || v->mtp);
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Unmount"), M_T_UNMOUNT, !*v->mount || v->system);
		m[k++] = (UiMenuItem)MI(_("Eject"), M_T_EJECT, !v->ejectable);
		m[k++] = (UiMenuItem)MI(_("Safely Remove"), M_T_POWEROFF, !v->can_poweroff);
	}
	if (path[0] == '/' || kind == TREE_DRIVE) {
		m[k++] = (UiMenuItem)SEP;
		m[k++] = (UiMenuItem)MI(_("Properties"), M_T_PROPS, 0);
	}
	ui_menu(win, m, k, x_root, y_root, menu_chosen);
}

static void tree_action(int id)
{
	const char *p = tctx_path;
	switch (id) {
	case M_T_OPEN: tree_picked(p); break;
	case M_T_TAB: tab_open(p, 1); break;
	case M_T_WINDOW: {
		char *argv[] = {"deskpad-explorer", (char *)p, NULL};
		explorer_launch(argv, NULL);
		break;
	}
	case M_T_PROPS: {
		if (tctx_kind == TREE_DRIVE) {   /* (a disk's own: how full, its tools) */
			drive_properties(p);
			break;
		}
		char *argv[] = {"deskpad-explorer", "--properties", (char *)p, NULL};
		explorer_launch(argv, NULL);
		break;
	}
	case M_T_FORMAT: {
		const Volume *v = tree_volume(p);
		if (v && !v->mtp) {
			char *argv[] = {"deskpad-disks", "--format", (char *)v->obj, NULL};
			explorer_launch(argv, NULL);
		}
		break;
	}
	default: {
		int what = id == M_T_UNMOUNT ? DISK_UNMOUNT : id == M_T_EJECT ? DISK_EJECT : DISK_POWEROFF;
		const Volume *v = tree_volume(p);
		if (!v || disks_do(v, what, disk_done, (void *)(intptr_t)(what | (v->mtp ? 0x100 : 0))) != 0)
			ui_message(_("Explorer"), v && v->mtp ? _("The device couldn't be reached.") : _("The disk couldn't be reached."));
	}
	}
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
	ui_set_text(wd, cwd);   /* (back to where we are) */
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
	else if (sym == XK_F2 && list->value >= 0)
		start_rename(list->value);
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

static void tree_picked(const char *path)
{
	if (!strcmp(path, "quick:")) {
		quick_show();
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

static void closed(UiWindow *uw)
{
	(void)uw;
	ui_quit();
}

static void draw_window_icon(Drawable d, int x, int y, int arg)
{
	file_glyph(arg, d, x, y, 32);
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

/* the list's stand-in icons (when the theme has none): drawn for the item's kind */
static void draw_list_icon(Widget *wd, Surface *s)
{
	if (wd->value >= 0 && wd->value < nents)
		file_glyph(ents[wd->value].kind, s->pm, wd->x, wd->y, wd->icon_size);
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

static int pick_dialog_main(int mode, const char *start, const char *name, const char *title)
{
	pick_result = 1;
	if (title && *title)
		file_dialog_set_title(title);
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

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-explorer");
	if (ui_init()) {
		fprintf(stderr, "deskpad-explorer: can't open the display\n");
		return 1;
	}
	if (argc > 1 && !strcmp(argv[1], "--desktop"))
		return desktop_main();
	if (argc > 1 && (!strcmp(argv[1], "--pick-file") || !strcmp(argv[1], "--pick-folder") || !strcmp(argv[1], "--save-file"))) {
		int mode = !strcmp(argv[1], "--pick-file") ? 0 : !strcmp(argv[1], "--pick-folder") ? 1 : 2;
		const char *title = NULL, *pos[2] = {NULL, NULL};
		int np = 0, opts = 1;
		for (int i = 2; i < argc; i++) {
			if (opts && !strcmp(argv[i], "--"))
				opts = 0;
			else if (opts && !strcmp(argv[i], "--title") && i + 1 < argc)
				title = argv[++i];
			else if (np < 2)
				pos[np++] = argv[i];
		}
		return pick_dialog_main(mode, pos[0], pos[1], title);
	}
	if (argc > 2 && !strcmp(argv[1], "--properties"))   /* (files of one folder: their Properties alone) */
		props_only = 1, argv++, argc--;
	load_prefs();
	options_load();
	exeicon_init(exe_icons_arrived);
	thumbs_init(thumb_icons);
	title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	if (!title_font)
		title_font = ui_font(1);
	win = ui_window(_("Explorer"), 640, 460, 0);
	ui_window_icon(win, draw_window_icon, K_FOLDER);
	win->on_resize = layout;
	win->on_close = closed;
	win->on_overlay = draw_drag_overlay;
	win->on_key = on_key;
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
	go_btn = ui_add(win, UI_BUTTON, 0, 0, 0, 0, _("Go"));
	go_btn->on_change = address_go;
	sbox = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");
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
	status = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	status->draw = draw_status;
	rename_edit = ui_add(win, UI_EDIT, 0, 0, 0, 0, "");   /* (on top of the list, while renaming) */
	rename_edit->hidden = 1;
	rename_edit->on_activate = rename_enter;
	rename_edit->on_escape = rename_escape;
	rename_edit->on_blur = rename_blur;
	rename_edit->on_change = rename_typed;
	layout(win);

	tree_set_hidden(show_hidden);
	if (disks_init(disks_changed) == 0)
		disks_changed();
	xsel_init(win->xwin, &xsel_hooks, more_events);
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino >= 0)
		ui_watch(ino, dir_changed, NULL);
	const char *start = argc > 1 ? argv[1] : getenv("HOME");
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
	for (int k = 0; *select_name && k < nents; k++)
		if (!strcmp(ents[k].name, select_name)) {
			ui_list_select(list, k, 1);
			list->value = list->anchor = k;
			ui_list_show(list, k);
		}
	win->focus = list;
	for (int i = 2; *select_name && i < argc; i++) {   /* (the others, selected too: "Show in Folder" with several) */
		const char *b = strrchr(argv[i], '/');
		for (int k = 0; k < nents; k++)
			if (!strcmp(ents[k].name, b ? b + 1 : argv[i]))
				ui_list_select(list, k, 1);
	}
	update_status();
	if (props_only) {
		show_properties();
		if (!props)
			return 1;
	} else
		ui_show(win);
	ui_run();
	xsel_handoff();
	return 0;
}
