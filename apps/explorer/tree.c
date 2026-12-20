/* The Folders bar: the tree of folders down the left, as Windows 2000's Explorer had it (View > Explorer Bar >
 * Folders), with what Windows 10 added: Quick access first. Its roots:
 *   Quick access  the folders pinned there: the usual ones (Desktop, Downloads, Documents, Pictures, Music,
 *                 Videos) unless they were unpinned, then GTK's bookmarks (~/.config/gtk-3.0/bookmarks: what
 *                 other file managers and the file dialogs list too), where the ones pinned here are added
 *   the home folder
 *   My Computer   the disks (from UDisks), the whole file system among them, each with a bar of how full it is
 *   Network       (Map Network Drive)
 *   the Trash
 * Folders are read when they're opened; an arrow shows until a folder turns out to have nothing in it. A right-click
 * goes to Explorer, which offers what suits what was clicked (tree_set_context). A History tab beside Folders lists
 * the folders gone to lately, newest first (kept in ~/.local/share/deskpad/explorer-history). */
#define _GNU_SOURCE
#include "explorer.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define ROW 22
#define INDENT 14
#define GAP 8        /* (before each root but the first: Quick access, Home, My Computer... stand apart) */
#define TAB_H 24     /* Folders | History */
#define MAX_HIST 40

typedef struct Node {
	char *path, *name;
	int open, loaded, kids_unknown, virt;   /* (virt: My Computer and Quick access, whose "folders" are set here) */
	int pin;            /* (one of Quick access's) */
	struct Node **kids;
	int nkids;
	const char *icon;   /* (the roots' and the disks' own icons; folders: NULL) */
	char *own_icon;     /* (a disk's: icon points to it) */
	double used;        /* (a disk's: how full, 0-1; -1 not known) */
	long used_at;       /* (when that was looked at) */
} Node;

enum { R_QUICK, R_HOME, R_COMPUTER, R_NETWORK, R_TRASH, NROOTS };
#define QUICK "quick:"
static Node roots[NROOTS];
static Node *vis[8192];
static unsigned long long last_bits[8192];   /* (a row's ancestors that are the last of their siblings: no line below) */
static int depth_of[8192], nvis, show_hidden;
static UiBar bar = {.line = 1};   /* (in rows: bar.first is the top row shown) */
static Node *chosen, *lit, *last_node;   /* (last_node: the one clicked last, for double-clicks) */
static int hover = -1;                    /* (the row under the pointer: outlined) */
static int tab;                           /* 0 Folders, 1 History */
static char *hist[MAX_HIST];              /* (History's folders, newest first) */
static int nhist, hist_first, hist_hover = -1;
static Widget *tw;
static void (*picked)(const char *path);
static void (*context)(const char *path, int kind, int x_root, int y_root);
static void (*middle)(const char *path);   /* (a middle-click on a folder) */

static void rebuild(void);
static void quick_load(void);
static void bookmarks_path(char *out, size_t n);
static void unpinned_path(char *out, size_t n);
static Node *reveal(const char *path);
static char **read_lines(const char *path, int *n);
static void free_lines(char **lines, int n);

static int cmp_nodes(const void *a, const void *b)
{
	const Node *x = *(Node *const *)a, *y = *(Node *const *)b;
	return i18n_natural(x->name, y->name);   /* (the order of the file list) */
}

static void free_kids(Node *n)
{
	for (int i = 0; i < n->nkids; i++) {
		if (!n->kids[i])
			continue;
		free_kids(n->kids[i]);
		if (chosen == n->kids[i])
			chosen = NULL;
		if (lit == n->kids[i])
			lit = NULL;
		if (last_node == n->kids[i])
			last_node = NULL;
		free(n->kids[i]->path);
		free(n->kids[i]->name);
		free(n->kids[i]->own_icon);
		free(n->kids[i]);
	}
	free(n->kids);
	n->kids = NULL;
	n->nkids = 0;
	n->loaded = 0;
}

/* (re)reads a folder's subfolders, keeping the ones still there (and how they were: open or not) */
static void load_kids(Node *n)
{
	if (n->virt)   /* (My Computer: its disks come from tree_set_volumes) */
		return;
	DIR *d = opendir(n->path);
	Node **fresh = NULL;
	int nf = 0, cap = 0;
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || (de->d_name[0] == '.' && !show_hidden))
			continue;
		char p[4200];
		if (snprintf(p, sizeof p, "%s%s%s", n->path, strcmp(n->path, "/") ? "/" : "", de->d_name) >= (int)sizeof p)
			continue;
		struct stat st;
		if (de->d_type != DT_DIR && (de->d_type != DT_UNKNOWN && de->d_type != DT_LNK))
			continue;
		if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode))
			continue;
		Node *k = NULL;
		for (int i = 0; i < n->nkids && !k; i++)   /* (one we had: kept, with what's open under it) */
			if (n->kids[i] && !strcmp(n->kids[i]->name, de->d_name)) {
				k = n->kids[i];
				n->kids[i] = NULL;
			}
		if (!k) {
			k = calloc(1, sizeof *k);
			if (!k)
				continue;
			k->path = strdup(p);
			k->name = strdup(de->d_name);
			k->kids_unknown = 1;
			if (!k->path || !k->name) {
				free(k->path);
				free(k->name);
				free(k);
				continue;
			}
		}
		if (nf == cap) {
			cap = cap ? cap * 2 : 32;
			Node **nv = realloc(fresh, (size_t)cap * sizeof *nv);
			if (!nv) {
				free_kids(k);
				if (chosen == k)
					chosen = NULL;
				if (lit == k)
					lit = NULL;
				free(k->path);
				free(k->name);
				free(k);
				break;
			}
			fresh = nv;
		}
		fresh[nf++] = k;
	}
	if (d)
		closedir(d);
	free_kids(n);   /* (the ones gone: the kept ones were taken out of the list above) */
	if (nf)
		qsort(fresh, (size_t)nf, sizeof *fresh, cmp_nodes);
	n->kids = fresh;
	n->nkids = nf;
	n->loaded = 1;
	n->kids_unknown = 0;
}

static void flatten(Node *n, int depth, unsigned long long last)
{
	if (nvis >= (int)(sizeof vis / sizeof *vis))
		return;
	depth_of[nvis] = depth;
	last_bits[nvis] = last;
	vis[nvis++] = n;
	if (!n->open)
		return;
	for (int i = 0; i < n->nkids; i++)
		flatten(n->kids[i], depth + 1, last | (i == n->nkids - 1 ? 1ULL << ((depth + 1) & 63) : 0));
}

static void rebuild(void)
{
	nvis = 0;
	for (int r = 0; r < NROOTS; r++)
		flatten(&roots[r], 0, r == NROOTS - 1);
}

/* ---------- drawing ---------- */

static long now_s(void)
{
	return (long)time(NULL);
}

/* where row r (counted from the top one shown) starts, below the tabs */
static int row_y(int r)
{
	int y = TAB_H + 4;
	for (int k = 0; k < r; k++)
		y += ROW + (bar.first + k + 1 < nvis && !depth_of[bar.first + k + 1] ? GAP : 0);
	return y;
}

static int row_at(int y)   /* (y in the widget; -1 none) */
{
	for (int r = 0; bar.first + r < nvis; r++) {
		int ry = row_y(r);
		if (tw && ry > tw->h)
			break;
		if (y >= ry && y < ry + ROW)
			return bar.first + r;
	}
	return -1;
}

static int rows_vis(void)
{
	if (!tw)
		return 1;
	int r = 0;
	while (bar.first + r < nvis && row_y(r + 1) <= tw->h - 2)
		r++;
	return r > 0 ? r : 1;
}

static void clamp(void)
{
	bar.vis = (tw ? tw->h - TAB_H - 6 : ROW) / (ROW + 2);
	bar.total = nvis;
	ui_bar_clamp(&bar);
}

/* a disk's fullness, looked at now and then */
static double disk_used(Node *n)
{
	if (n->path[0] != '/')
		return -1;
	if (!n->used_at || now_s() - n->used_at > 10) {
		struct statvfs vs;
		n->used = statvfs(n->path, &vs) == 0 && vs.f_blocks ? 1.0 - (double)vs.f_bavail / (double)vs.f_blocks : -1;
		n->used_at = now_s();
	}
	return n->used;
}

static void arrow(Drawable d, int x, int cy, int open, RGB c)
{
	if (open)   /* (pointing down) */
		for (int k = 0; k < 5; k++)
			line(d, x + k, cy - 2 + k, x + 8 - k, cy - 2 + k, c);
	else        /* (pointing right) */
		for (int k = 0; k < 5; k++)
			line(d, x + 2 + k, cy - 4 + k, x + 2 + k, cy + 4 - k, c);
}

static RGB faded(RGB c, RGB bg)   /* (a third of the way from the background to c) */
{
	return (RGB){(unsigned char)(bg.r + (c.r - bg.r) * 35 / 100), (unsigned char)(bg.g + (c.g - bg.g) * 35 / 100),
	             (unsigned char)(bg.b + (c.b - bg.b) * 35 / 100)};
}

static void draw_tabs(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x + 2, wd->y + 2, wd->w - 4, TAB_H - 2, C_FACE);
	BFont *f = ui_font(0), *b = ui_font(1);
	const char *names[] = {_("Folders"), _("History")};
	int x = wd->x + 5;
	for (int k = 0; k < 2; k++) {
		int on = k == tab, w = font_width(on ? b : f, names[k], -1) + 20, y = wd->y + (on ? 4 : 6), h = wd->y + TAB_H - y;
		if (on)
			fill(pm, x, y, w, h + 1, C_WINDOW);
		line(pm, x, y, x + w - 2, y, C_HILIGHT);
		line(pm, x, y, x, y + h, C_HILIGHT);
		line(pm, x + w - 1, y + 1, x + w - 1, y + h, on ? C_DKSHADOW : C_SHADOW);
		font_draw(on ? b : f, s, x + 10, y + (h - font_height(f)) / 2 + font_ascent(f) + 1,
		          on ? C_TEXT : (RGB){0x40, 0x40, 0x40}, names[k], -1);
		x += w - 1;
	}
	line(pm, x, wd->y + TAB_H, wd->x + wd->w - 3, wd->y + TAB_H, C_WINDOW);
}

static int tab_at(Widget *wd, int x, int y)
{
	if (y - wd->y >= TAB_H + 1 || y - wd->y < 2)
		return -1;
	BFont *f = ui_font(0), *b = ui_font(1);
	const char *names[] = {_("Folders"), _("History")};
	int tx = wd->x + 5;
	for (int k = 0; k < 2; k++) {
		int w = font_width(k == tab ? b : f, names[k], -1) + 20;
		if (x >= tx && x < tx + w)
			return k;
		tx += w - 1;
	}
	return -1;
}

static void draw_history(Widget *wd, Surface *s)
{
	BFont *f = ui_font(0);
	int y = wd->y + TAB_H + 4, right = wd->x + wd->w - 3;
	if (!nhist) {
		font_draw_fit(f, s, wd->x + 10, y + 14, wd->w - 20, C_GRAYTEXT, _("The folders you go to show here."));
		return;
	}
	for (int i = hist_first; i < nhist && y + ROW <= wd->y + wd->h - 2; i++, y += ROW) {
		const char *b = strrchr(hist[i], '/'), *name = b && b[1] ? b + 1 : hist[i];
		if (i == hist_hover) {
			XSetForeground(draw_display(), draw_gc(), pixel((RGB){0xa6, 0xca, 0xf0}));
			XDrawRectangle(draw_display(), s->pm, draw_gc(), wd->x + 3, y, (unsigned)(wd->w - 7), ROW - 1);
		}
		Picture p = icons_lookup("folder", 16);
		if (p)
			icons_draw(s, p, wd->x + 8, y + (ROW - 16) / 2, 16);
		int tx = wd->x + 30, base = y + (ROW - font_height(f)) / 2 + font_ascent(f);
		int nw = font_width(f, name, -1);
		font_draw_fit(f, s, tx, base, right - tx - 4, C_TEXT, name);
		char parent[4096];
		snprintf(parent, sizeof parent, "%.*s", b && b > hist[i] ? (int)(b - hist[i]) : 1, hist[i]);
		const char *home = getenv("HOME");
		size_t hl = home ? strlen(home) : 0;
		if (hl > 1 && !strncmp(parent, home, hl) && (parent[hl] == '/' || !parent[hl])) {   /* (the home folder: ~) */
			memmove(parent + 1, parent + hl, strlen(parent + hl) + 1);
			parent[0] = '~';
		}
		if (tx + nw + 10 + 30 < right)   /* (where it is, greyed after it) */
			font_draw_fit(f, s, tx + nw + 10, base, right - (tx + nw + 10) - 4, C_GRAYTEXT, parent);
	}
}

static void draw_tree(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	draw_tabs(wd, s);
	if (tab == 1) {
		draw_history(wd, s);
		bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
		return;
	}
	clamp();
	int need_bar = bar.first > 0 || row_y(nvis - bar.first) > wd->h - 2;
	int row_right = wd->x + wd->w - 2 - (need_bar ? UI_SCROLL_W : 0);
	draw_clip(s, wd->x + 2, wd->y + TAB_H + 1, wd->w - 4, wd->h - TAB_H - 3);
	BFont *f = ui_font(0), *bf = ui_font(1);
	const RGB arrow_c = {0x60, 0x60, 0x60};
	for (int r = 0; bar.first + r < nvis; r++) {
		int i = bar.first + r, y = wd->y + row_y(r);
		if (y >= wd->y + wd->h - 2)
			break;
		Node *n = vis[i];
		int dep = depth_of[i], cy = y + ROW / 2, ax = wd->x + 5 + dep * INDENT, ix = ax + 12;
		int sel = n == chosen || n == lit;
		if (sel)
			fill(pm, wd->x + 2, y, row_right - wd->x - 2, ROW, C_SELECT);
		else if (i == hover) {
			XSetForeground(draw_display(), draw_gc(), pixel((RGB){0xa6, 0xca, 0xf0}));
			XDrawRectangle(draw_display(), pm, draw_gc(), wd->x + 3, y, (unsigned)(row_right - wd->x - 4), ROW - 1);
		}
		if ((n->kids_unknown || n->nkids) && n != &roots[R_TRASH] && !n->pin)
			arrow(pm, ax, cy, n->open, sel ? C_SELTEXT : arrow_c);
		const char *iname = n->icon ? n->icon : n == chosen ? "folder-open" : "folder";
		Picture p = icons_lookup(iname, 16);
		if (!p && n->icon)
			p = icons_lookup("folder", 16);
		if (p)
			icons_draw(s, p, ix, cy - 8, 16);
		else
			file_glyph(K_FOLDER, pm, ix, cy - 8, 16);
		int right = row_right;
		if (n->pin && right - 12 > ix + 40) {   /* (a pin, as Windows 10 marks them: faint until it's chosen) */
			RGB pc = sel ? C_SELTEXT : faded(C_TEXT, C_WINDOW);
			int px = right - 12, py = cy - 6;
			line(pm, px + 1, py, px + 6, py, pc);
			line(pm, px + 2, py, px + 2, py + 4, pc);
			line(pm, px + 5, py, px + 5, py + 4, pc);
			line(pm, px, py + 6, px + 7, py + 6, pc);
			line(pm, px + 1, py + 5, px + 6, py + 5, pc);
			line(pm, px + 3, py + 7, px + 3, py + 11, pc);
			line(pm, px + 4, py + 7, px + 4, py + 11, pc);
			right -= 16;
		}
		BFont *nf = dep ? f : bf;
		int tx = ix + 21, room = right - tx - 2;
		if (room < 8)
			continue;
		double used = n->own_icon && !n->pin && dep ? disk_used(n) : -1;
		int base = y + (ROW - font_height(nf)) / 2 + font_ascent(nf);
		if (used >= 0)
			base = y + 2 + font_ascent(nf);
		font_draw_fit(nf, s, tx, base, room, sel ? C_SELTEXT : C_TEXT, n->name);
		if (used >= 0) {   /* (how full it is, under its name) */
			int bw = room < 120 ? room : 120, by = y + ROW - 7;
			fill(pm, tx, by, bw, 5, (RGB){0xe6, 0xe3, 0xdc});
			fill(pm, tx + 1, by + 1, (int)(used * (bw - 2) + 0.5), 3,
			     used > 0.9 ? (RGB){0xb8, 0x32, 0x2a} : (RGB){0x3a, 0x6e, 0xa5});
			XSetForeground(draw_display(), draw_gc(), pixel(sel ? C_SELTEXT : (RGB){0xa0, 0xa0, 0xa0}));
			XDrawRectangle(draw_display(), pm, draw_gc(), tx, by, (unsigned)bw - 1, 4);
		}
	}
	draw_unclip(s);
	if (need_bar)
		ui_scrollbar(pm, wd->x + wd->w - 2 - UI_SCROLL_W, wd->y + TAB_H + 1, wd->h - TAB_H - 3, bar.first, bar.vis, nvis);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

/* ---------- input ---------- */

static Time last_time;

static void toggle(Node *n)
{
	if (n == &roots[R_TRASH] || n == &roots[R_NETWORK] || n->pin || (!n->kids_unknown && !n->nkids))
		return;   /* (the Trash and Network: places to go, not trees) */
	if (n->open)
		n->open = 0;
	else {
		load_kids(n);
		n->open = n->nkids > 0;
	}
	rebuild();
	ui_damage(tw);
}

static int history_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		int h = e->type == LeaveNotify ? -1 : hist_first + (e->xmotion.y - wd->y - TAB_H - 4) / ROW;
		if (e->type == MotionNotify && (e->xmotion.y - wd->y < TAB_H + 4 || h >= nhist))
			h = -1;
		if (h != hist_hover) {
			hist_hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type != ButtonPress)
		return e->type == ButtonRelease;
	XButtonEvent *b = &e->xbutton;
	if (b->button == Button4 || b->button == Button5) {
		hist_first += b->button == Button4 ? -3 : 3;
		int fit = (wd->h - TAB_H - 6) / ROW;
		if (hist_first > nhist - fit)
			hist_first = nhist - fit;
		if (hist_first < 0)
			hist_first = 0;
		ui_damage(wd);
		return 1;
	}
	int i = hist_first + (b->y - wd->y - TAB_H - 4) / ROW;
	if (b->y - wd->y < TAB_H + 4 || i < 0 || i >= nhist)
		return 1;
	char path[4096];
	snprintf(path, sizeof path, "%s", hist[i]);   /* (going there changes the list) */
	if (b->button == Button2 && middle)
		middle(path);
	else if (b->button == Button1 && picked)
		picked(path);
	return 1;
}

static int tree_event(Widget *wd, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int t = tab_at(wd, e->xbutton.x, e->xbutton.y);
		if (t >= 0) {
			if (t != tab) {
				tab = t;
				hover = hist_hover = -1;
				ui_damage(wd);
			}
			return 1;
		}
	}
	if (tab == 1)
		return history_event(wd, e);
	if (e->type == MotionNotify && bar.held)
		ui_bar_motion(&bar, e->xmotion.y - wd->y - TAB_H - 1);
	if (e->type == ButtonRelease && bar.held)
		ui_bar_release(&bar);
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		int h = e->type == LeaveNotify || bar.held ? -1 : row_at(e->xmotion.y - wd->y);
		if (h != hover) {
			hover = h;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type != ButtonPress)
		return e->type == ButtonRelease;
	XButtonEvent *b = &e->xbutton;
	if (b->button == Button4 || b->button == Button5) {
		bar.first += b->button == Button4 ? -3 : 3;
		clamp();
		ui_damage(wd);
		return 1;
	}
	if (b->button != Button1 && b->button != Button2 && b->button != Button3)
		return 1;
	int need_bar = bar.first > 0 || row_y(nvis - bar.first) > wd->h - 2;
	if (need_bar && b->x >= wd->x + wd->w - 2 - UI_SCROLL_W && b->y > wd->y + TAB_H) {   /* (held, it repeats) */
		clamp();
		ui_bar_press(&bar, b->y - wd->y - TAB_H - 1, wd->h - TAB_H - 3);
		return 1;
	}
	int i = row_at(b->y - wd->y);
	if (i < 0)
		return 1;
	Node *n = vis[i];
	int ax = wd->x + 5 + depth_of[i] * INDENT;
	if (n == &roots[R_NETWORK]) {   /* (not a folder: Map Network Drive) */
		if (b->button == Button1 && picked)
			picked(n->path);
		return 1;
	}
	if (b->button == Button2) {   /* (a middle-click: the folder in a new tab, as in the list) */
		if (middle)
			middle(n->path);
		return 1;
	}
	if (b->button == Button3) {   /* (what it is: Explorer offers what suits it) */
		int kind = n == &roots[R_QUICK] ? TREE_QUICK : n->pin ? TREE_PIN : n == &roots[R_COMPUTER] ? TREE_COMPUTER
		         : n == &roots[R_TRASH] ? TREE_TRASH : n->own_icon ? TREE_DRIVE : TREE_FOLDER;
		if (context)
			context(n->path, kind, b->x_root, b->y_root);
		return 1;
	}
	if (b->x >= ax - 3 && b->x < ax + 11) {
		toggle(n);
		return 1;
	}
	if (n == last_node && b->time - last_time < 400) {   /* (a double-click opens or closes it) */
		last_node = NULL;
		toggle(n);
		return 1;
	}
	last_node = n;
	last_time = b->time;
	chosen = n;
	ui_damage(wd);
	if (picked)
		picked(n->path);
	return 1;
}

/* ---------- History ---------- */

static void hist_path(char *out, size_t n)
{
	const char *d = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (d && *d)
		snprintf(out, n, "%s/deskpad/explorer-history", d);
	else
		snprintf(out, n, "%s/.local/share/deskpad/explorer-history", home ? home : ".");
}

static void hist_load(void)
{
	char p[4200];
	hist_path(p, sizeof p);
	int n;
	char **lines = read_lines(p, &n);
	for (int i = 0; i < nhist; i++)
		free(hist[i]);
	nhist = 0;
	for (int i = 0; i < n && nhist < MAX_HIST; i++)
		if (lines[i][0] == '/')
			hist[nhist++] = strdup(lines[i]);
	free_lines(lines, n);
}

/* gone to: first in History (kept for next time, other windows' visits taken in too) */
void tree_visited(const char *path)
{
	if (path[0] != '/' || strchr(path, '\n'))
		return;
	hist_load();
	int at = nhist;
	for (int i = 0; i < nhist; i++)
		if (!strcmp(hist[i], path))
			at = i;
	char *mine = at < nhist ? hist[at] : strdup(path);
	if (!mine)
		return;
	if (at == nhist && nhist == MAX_HIST)
		free(hist[--nhist]), at = nhist;
	memmove(hist + 1, hist, (size_t)(at < nhist ? at : nhist) * sizeof *hist);
	hist[0] = mine;
	if (at == nhist)
		nhist++;
	char p[4200], tmp[4300];
	hist_path(p, sizeof p);
	snprintf(tmp, sizeof tmp, "%s.%d", p, (int)getpid());
	char dir[4200];
	snprintf(dir, sizeof dir, "%s", p);
	for (char *c = dir + 1; *c; c++)   /* (its folders made as needed) */
		if (*c == '/') {
			*c = 0;
			mkdir(dir, 0755);
			*c = '/';
		}
	FILE *f = fopen(tmp, "w");
	if (f) {
		for (int i = 0; i < nhist; i++)
			fprintf(f, "%s\n", hist[i]);
		if (fclose(f) == 0)
			rename(tmp, p);
		else
			unlink(tmp);
	}
	if (tw && tab == 1)
		ui_damage(tw);
}

/* ---------- the explorer's side ---------- */

Widget *tree_create(UiWindow *uw, void (*on_pick)(const char *path))
{
	picked = on_pick;
	const char *home = getenv("HOME");
	char real[4096];   /* (as the explorer's paths are: links resolved) */
	if (!home || !*home || !realpath(home, real))
		snprintf(real, sizeof real, "/");
	roots[R_QUICK] = (Node){.path = strdup(QUICK), .name = strdup(_("Quick access")), .icon = "user-bookmarks", .virt = 1,
	                        .loaded = 1, .open = 1};
	roots[R_HOME] = (Node){.path = strdup(real), .name = strdup(_("Home")), .kids_unknown = 1, .icon = "user-home"};
	roots[R_COMPUTER] = (Node){.path = strdup(COMPUTER), .name = strdup(_("My Computer")), .icon = "computer", .virt = 1,
	                           .loaded = 1, .open = 1};
	char trash[4096], tf[4200];
	fs_trash_dir(trash, sizeof trash);
	snprintf(tf, sizeof tf, "%s/files", trash);
	roots[R_TRASH] = (Node){.path = strdup(tf), .name = strdup(_("Trash")), .icon = "user-trash"};   /* (no folders under it shown) */
	roots[R_NETWORK] = (Node){.path = strdup("network:"), .name = strdup(_("Network")), .icon = "network-workgroup",
	                          .virt = 1, .loaded = 1};
	hist_load();
	tw = ui_add(uw, UI_CUSTOM, 0, 0, 0, 0, "");
	tw->draw = draw_tree;
	tw->event = tree_event;
	bar.owner = tw;
	quick_load();
	tree_set_volumes(NULL, NULL, NULL, 0);   /* (the file system, until UDisks tells of the disks) */
	return tw;
}

void tree_set_context(void (*fn)(const char *path, int kind, int x_root, int y_root))
{
	context = fn;
}

void tree_set_middle(void (*fn)(const char *path))
{
	middle = fn;
}

/* the node for path, opening the folders on the way to it (the root it's under: the home folder if
 * it's in there); NULL if it's not to be found */
static Node *reveal(const char *path)
{
	if (!strcmp(path, roots[R_TRASH].path))
		return &roots[R_TRASH];
	if (!strcmp(path, roots[R_COMPUTER].path)) {   /* (its disks shown, as Windows opened My Computer) */
		roots[R_COMPUTER].open = roots[R_COMPUTER].nkids > 0;
		return &roots[R_COMPUTER];
	}
	if (chosen && chosen->pin && !strcmp(chosen->path, path))   /* (gone to from Quick access: shown there) */
		return chosen;
	/* under the home folder, or a disk (the file system's "/" among them): the one nearest */
	Node *n = NULL;
	size_t best = 0;
	Node *cand[1 + 64];
	int nc = 0;
	cand[nc++] = &roots[R_HOME];
	for (int i = 0; i < roots[R_COMPUTER].nkids && nc < 65; i++)
		if (roots[R_COMPUTER].kids[i]->path[0] == '/')
			cand[nc++] = roots[R_COMPUTER].kids[i];
	for (int i = 0; i < nc; i++) {
		const char *cp = cand[i]->path;
		size_t l = strcmp(cp, "/") ? strlen(cp) : 0;   /* ("/": everything's under it) */
		int under = !l || (!strncmp(path, cp, l) && (path[l] == '/' || !path[l]));
		if (under && (!n || l > best))
			n = cand[i], best = l;
	}
	if (!n)
		return NULL;
	if (n != &roots[R_HOME])
		roots[R_COMPUTER].open = 1;
	const char *rest = path + best;
	while (*rest == '/')
		rest++;
	while (*rest) {
		size_t l = strcspn(rest, "/");
		if (!n->loaded)
			load_kids(n);
		Node *k = NULL;
		for (int i = 0; i < n->nkids && !k; i++)
			if (strlen(n->kids[i]->name) == l && !strncmp(n->kids[i]->name, rest, l))
				k = n->kids[i];
		if (!k)
			return n;   /* (hidden, say: as near as it gets) */
		n->open = 1;
		n = k;
		rest += l;
		while (*rest == '/')
			rest++;
	}
	return n;
}

/* Quick access read again when its files changed (pinned in another window, or another program) */
static void quick_check(void)
{
	static time_t seen[2];
	char p[4200];
	struct stat st;
	time_t now[2] = {0, 0};
	bookmarks_path(p, sizeof p);
	if (stat(p, &st) == 0)
		now[0] = st.st_mtime;
	unpinned_path(p, sizeof p);
	if (stat(p, &st) == 0)
		now[1] = st.st_mtime;
	if (now[0] != seen[0] || now[1] != seen[1]) {
		seen[0] = now[0], seen[1] = now[1];
		quick_load();
	}
}

void tree_show_path(const char *path)
{
	if (!tw)
		return;
	quick_check();
	chosen = reveal(path);
	rebuild();
	for (int i = 0; i < nvis; i++)   /* (scrolled into view) */
		if (vis[i] == chosen) {
			if (i < bar.first)
				bar.first = i;
			else if (i >= bar.first + rows_vis())
				bar.first = i - rows_vis() + 1;
		}
	clamp();
	ui_damage(tw);
}

/* a folder's contents changed: its subfolders read again (if they've been read) */
void tree_refresh(const char *path)
{
	if (!tw)
		return;
	for (int i = 0; i < nvis; i++)
		if (!strcmp(vis[i]->path, path) && vis[i]->loaded) {
			load_kids(vis[i]);
			if (!vis[i]->nkids)
				vis[i]->open = 0;
			break;
		}
	rebuild();
	ui_damage(tw);
}

void tree_set_hidden(int on)
{
	show_hidden = on;
	for (int r = 0; r < NROOTS; r++)
		if (roots[r].loaded && !roots[r].virt && r != R_TRASH) {
			char keep[4200] = "";
			if (chosen)
				snprintf(keep, sizeof keep, "%s", chosen->path);
			load_kids(&roots[r]);
			if (*keep)
				chosen = reveal(keep);
		}
	rebuild();
	if (tw)
		ui_damage(tw);
}

/* a drag over the tree at (x, y) in the window: the folder there (lit up), or 0 */
int tree_drop_at(int x, int y, char *dir, size_t n)
{
	Node *was = lit;
	lit = NULL;
	if (tw && !tw->hidden && tab == 0 && x >= tw->x && x < tw->x + tw->w && y >= tw->y + 2 && y < tw->y + tw->h - 2) {
		int i = row_at(y - tw->y);
		if (i >= 0)
			lit = vis[i];
	}
	if (lit != was && tw)
		ui_damage(tw);
	if (!lit)
		return 0;
	if (lit == &roots[R_QUICK]) {   /* (folders dropped on it: pinned there) */
		snprintf(dir, n, "%s", QUICK);
		return 1;
	}
	if (lit->path[0] != '/') {   /* (My Computer, Network, or a disk that isn't mounted: nowhere to drop into) */
		lit = NULL;
		if (was)
			ui_damage(tw);
		return 0;
	}
	snprintf(dir, n, "%s", lit->path);
	return 1;
}

/* a drag resting on a folder in the tree: it opens (its subfolders shown, to drop deeper). 0 when it has none to
   show (the caller opens the folder itself then) */
int tree_drop_expand(const char *path)
{
	if (!lit || strcmp(lit->path, path) || lit == &roots[R_TRASH] || lit == &roots[R_QUICK])
		return 0;
	if (!lit->open) {
		load_kids(lit);
		if (!lit->nkids)
			return 0;
		toggle(lit);
	}
	return 1;
}

void tree_drop_off(void)
{
	if (lit) {
		lit = NULL;
		ui_damage(tw);
	}
}

/* My Computer's disks: each by its name, the folder it's mounted on (or "disk:<UDisks object>" when it isn't)
 * and its icon. The ones still there keep how they were (open or not). */
void tree_set_volumes(const char *const *names_in, const char *const *paths_in, const char *const *icons_in, int n_in)
{
	Node *mc = &roots[R_COMPUTER];
	/* (the whole file system first, as "File System", unless a disk mounted on "/" stands for it) */
	const char *names[65], *paths[65], *icons[65];
	int n = 0, has_root = 0;
	for (int i = 0; i < n_in; i++)
		has_root |= !strcmp(paths_in[i], "/");
	if (!has_root)
		names[n] = _("File System"), paths[n] = "/", icons[n++] = "drive-harddisk";
	for (int i = 0; i < n_in && n < 65; i++)
		names[n] = names_in[i], paths[n] = paths_in[i], icons[n++] = icons_in[i];
	Node **fresh = calloc((size_t)(n ? n : 1), sizeof *fresh);
	int nf = 0;
	for (int i = 0; fresh && i < n; i++) {
		Node *k = NULL;
		for (int j = 0; j < mc->nkids && !k; j++)
			if (mc->kids[j] && !strcmp(mc->kids[j]->path, paths[i]) && !strcmp(mc->kids[j]->name, names[i])) {
				k = mc->kids[j];
				mc->kids[j] = NULL;
			}
		if (!k && (k = calloc(1, sizeof *k))) {
			k->path = strdup(paths[i]);
			k->name = strdup(names[i]);
			k->kids_unknown = paths[i][0] == '/';
			if (!k->path || !k->name) {
				free(k->path);
				free(k->name);
				free(k);
				continue;
			}
		}
		if (!k)
			continue;
		free(k->own_icon);
		k->own_icon = strdup(icons[i]);
		k->icon = k->own_icon;
		fresh[nf++] = k;
	}
	char keep[4200] = "";   /* (what's chosen, if it's under a disk that went: forgotten with it) */
	if (chosen)
		snprintf(keep, sizeof keep, "%s", chosen->path);
	free_kids(mc);   /* (the disks gone) */
	mc->kids = fresh;
	mc->nkids = nf;
	mc->loaded = 1;
	if (!nf)
		mc->open = 0;
	if (*keep && !chosen)
		chosen = reveal(keep);
	rebuild();
	if (tw)
		ui_damage(tw);
}

/* ---------- the Trash's icon ---------- */

int tree_trash_check(void)
{
	int full = fs_trash_has_files();
	const char *want = full ? "user-trash-full" : "user-trash";
	if (strcmp(roots[R_TRASH].icon, want)) {
		roots[R_TRASH].icon = want;
		if (tw)
			ui_damage(tw);
	}
	return full;
}

/* ---------- Quick access ---------- */

/* the usual folders, pinned unless they were unpinned (as Windows 10 starts out) */
static const struct { const char *key, *fallback, *icon; } usual[] = {
    {"DESKTOP", "Desktop", "user-desktop"}, {"DOWNLOAD", "Downloads", "folder-download"},
    {"DOCUMENTS", "Documents", "folder-documents"}, {"PICTURES", "Pictures", "folder-pictures"},
    {"MUSIC", "Music", "folder-music"}, {"VIDEOS", "Videos", "folder-videos"},
};
#define NUSUAL ((int)(sizeof usual / sizeof *usual))
#define MAX_PINS 64

static void bookmarks_path(char *out, size_t n)
{
	config_user_file(out, n, "gtk-3.0/bookmarks");
}

static void unpinned_path(char *out, size_t n)
{
	config_path(out, n, "quick-access-unpinned");
}

static int hexval(int c)
{
	return isdigit(c) ? c - '0' : tolower(c) - 'a' + 10;
}

/* "file:///a%20b label": the path ("/a b"), or 0 when it isn't a local one */
static int uri_path(const char *line, char *out, size_t n)
{
	if (strncmp(line, "file://", 7))
		return 0;
	const char *p = line + 7;
	if (*p != '/')   /* (file://host/...: not this computer's) */
		return 0;
	size_t k = 0;
	for (; *p && *p != ' ' && *p != '\n' && k + 1 < n; p++) {
		if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
			out[k++] = (char)(hexval((unsigned char)p[1]) * 16 + hexval((unsigned char)p[2]));
			p += 2;
		} else
			out[k++] = *p;
	}
	out[k] = 0;
	return k > 0 && !memchr(out, 0, k);
}

static void path_uri(const char *path, char *out, size_t n)
{
	size_t k = (size_t)snprintf(out, n, "file://");
	for (const unsigned char *p = (const unsigned char *)path; *p && k + 4 < n; p++)
		if (isalnum(*p) || strchr("/-._~!$&'()*+,;=:@", *p))
			out[k++] = (char)*p;
		else
			k += (size_t)snprintf(out + k, n - k, "%%%02X", *p);
	out[k] = 0;
}

/* a file's lines, each malloc'd, with room for one more at the end (NULL when there's none): *n of them */
static char **read_lines(const char *path, int *n)
{
	FILE *f = fopen(path, "r");
	char buf[4300], **v = NULL;
	int cap = 0;
	*n = 0;
	while (f && fgets(buf, sizeof buf, f)) {
		buf[strcspn(buf, "\n")] = 0;
		if (!*buf)
			continue;
		if (*n + 2 > cap) {
			int c = cap ? cap * 2 : 16;
			char **nv = realloc(v, (size_t)c * sizeof *nv);
			if (!nv)
				break;
			v = nv, cap = c;
		}
		if ((v[*n] = strdup(buf)))
			(*n)++;
	}
	if (f)
		fclose(f);
	return v;
}

static void free_lines(char **lines, int n)
{
	for (int i = 0; i < n; i++)
		free(lines[i]);
	free(lines);
}

static int is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* a usual folder (its path as Explorer has paths: links resolved): 0 when it isn't set or isn't there */
static int usual_dir(int i, char *out, size_t n)
{
	char dir[4096];
	if (!config_user_dir(usual[i].key, usual[i].fallback, dir, sizeof dir) || n < 4096 || !realpath(dir, out))
		return 0;
	const char *home = getenv("HOME");
	char rh[4096];   /* (one that isn't set is the home folder itself: not shown) */
	return is_dir(out) && !(home && realpath(home, rh) && !strcmp(rh, out));
}

static void add_pin(Node ***kids, int *nk, const char *path, const char *name, const char *icon)
{
	for (int i = 0; i < *nk; i++)   /* (once) */
		if (!strcmp((*kids)[i]->path, path))
			return;
	Node *k = calloc(1, sizeof *k);
	Node **nv = k ? realloc(*kids, (size_t)(*nk + 1) * sizeof *nv) : NULL;
	if (!nv) {
		free(k);
		return;
	}
	*kids = nv;
	k->path = strdup(path);
	k->name = strdup(name);
	k->own_icon = strdup(icon ? icon : "folder");
	k->icon = k->own_icon;
	k->pin = 1;
	if (!k->path || !k->name || !k->own_icon) {
		free(k->path), free(k->name), free(k->own_icon), free(k);
		return;
	}
	(*kids)[(*nk)++] = k;
}

/* Quick access's folders, read again (the bookmarks may have been changed by another program) */
static void quick_load(void)
{
	Node *q = &roots[R_QUICK];
	char keep[4200] = "";
	int was_pin = chosen && chosen->pin;
	if (was_pin)
		snprintf(keep, sizeof keep, "%s", chosen->path);
	free_kids(q);
	q->loaded = 1;
	Node **kids = NULL;
	int nk = 0;
	char p[4200];
	unpinned_path(p, sizeof p);
	int noff, nm;
	char **off = read_lines(p, &noff);
	for (int i = 0; i < NUSUAL; i++) {
		char dir[4096];
		int skip = !usual_dir(i, dir, sizeof dir);
		for (int k = 0; k < noff && !skip; k++)
			skip = !strcmp(off[k], dir);
		if (!skip) {
			const char *b = strrchr(dir, '/');
			add_pin(&kids, &nk, dir, b && b[1] ? b + 1 : dir, usual[i].icon);
		}
	}
	free_lines(off, noff);
	bookmarks_path(p, sizeof p);
	char **marks = read_lines(p, &nm);
	for (int i = 0; i < nm && nk < MAX_PINS; i++) {
		char raw[4096], path[4096];
		if (!uri_path(marks[i], raw, sizeof raw) || !realpath(raw, path) || !is_dir(path))
			continue;
		const char *label = strchr(marks[i], ' '), *b = strrchr(path, '/');
		add_pin(&kids, &nk, path, label && label[1] ? label + 1 : b && b[1] ? b + 1 : path, "folder");
	}
	free_lines(marks, nm);
	q->kids = kids;
	q->nkids = nk;
	if (was_pin)   /* (the pin chosen, chosen again) */
		for (int i = 0; i < nk; i++)
			if (!strcmp(kids[i]->path, keep))
				chosen = kids[i];
	rebuild();
	if (tw)
		ui_damage(tw);
}

int tree_pins(const char **paths, int max)
{
	int n = 0;
	for (int i = 0; i < roots[R_QUICK].nkids && n < max; i++)
		paths[n++] = roots[R_QUICK].kids[i]->path;
	return n;
}

void tree_show_quick(void)
{
	if (!tw)
		return;
	quick_check();
	chosen = &roots[R_QUICK];
	rebuild();
	ui_damage(tw);
}

int tree_pinned(const char *path)
{
	for (int i = 0; i < roots[R_QUICK].nkids; i++)
		if (!strcmp(roots[R_QUICK].kids[i]->path, path))
			return 1;
	return 0;
}

/* pinned or unpinned: a usual folder by the list of those unpinned, anything else in GTK's bookmarks */
void tree_pin(const char *path, int on)
{
	if (path[0] != '/')   /* (a folder's, nothing else's) */
		return;
	char p[4200];
	int is_usual = 0;
	for (int i = 0; i < NUSUAL && !is_usual; i++) {
		char dir[4096];
		is_usual = usual_dir(i, dir, sizeof dir) && !strcmp(dir, path);
	}
	if (is_usual) {
		unpinned_path(p, sizeof p);
		int n, w = 0;
		char **off = read_lines(p, &n), *one[2];
		if (!off)   /* (none yet: the one) */
			off = one;
		for (int i = 0; i < n; i++)
			if (strcmp(off[i], path))
				off[w++] = off[i];
			else
				free(off[i]);
		if (!on && (off[w] = strdup(path)))
			w++;
		config_save_lines(p, off, w);
		for (int i = 0; i < w; i++)
			free(off[i]);
		if (off != one)
			free(off);
	} else {
		bookmarks_path(p, sizeof p);
		int n, w = 0;
		char **marks = read_lines(p, &n), *one[2];
		if (!marks)
			marks = one;
		for (int i = 0; i < n; i++) {   /* (the others' kept as they are: other programs' too) */
			char mp[4096], rp[4096];
			if (uri_path(marks[i], mp, sizeof mp) && (!strcmp(mp, path) || (realpath(mp, rp) && !strcmp(rp, path))))
				free(marks[i]);
			else
				marks[w++] = marks[i];
		}
		char uri[12600];
		path_uri(path, uri, sizeof uri);
		if (on && (marks[w] = strdup(uri)))
			w++;
		char dir[4200];   /* (gtk-3.0 made if it isn't there) */
		snprintf(dir, sizeof dir, "%s", p);
		char *slash = strrchr(dir, '/');
		if (slash) {
			*slash = 0;
			mkdir(dir, 0755);
		}
		config_save_lines(p, marks, w);
		for (int i = 0; i < w; i++)
			free(marks[i]);
		if (marks != one)
			free(marks);
	}
	quick_load();
}
