/* The Folders bar: the tree of folders down the left, as Windows 2000's Explorer had it (View > Explorer Bar >
 * Folders), with what Windows 10 added: Quick access first. Its roots:
 *   Quick access  the folders pinned there: the usual ones (Desktop, Downloads, Documents, Pictures, Music,
 *                 Videos) unless they were unpinned, then GTK's bookmarks (~/.config/gtk-3.0/bookmarks: what
 *                 other file managers and the file dialogs list too), where the ones pinned here are added
 *   the home folder
 *   My Computer   the disks (from UDisks), the whole file system among them
 *   the Trash
 * Folders are read when they're opened; a "+" shows until a folder turns out to have nothing in it. A right-click
 * goes to Explorer, which offers what suits what was clicked (tree_set_context). */
#define _GNU_SOURCE
#include "explorer.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define ROW 18
#define INDENT 19

typedef struct Node {
	char *path, *name;
	int open, loaded, kids_unknown, virt;   /* (virt: My Computer and Quick access, whose "folders" are set here) */
	int pin;            /* (one of Quick access's) */
	struct Node **kids;
	int nkids;
	const char *icon;   /* (the roots' and the disks' own icons; folders: NULL) */
	char *own_icon;     /* (a disk's: icon points to it) */
} Node;

enum { R_QUICK, R_HOME, R_COMPUTER, R_TRASH, NROOTS };
#define QUICK "quick:"
static Node roots[NROOTS];
static Node *vis[8192];
static unsigned long long last_bits[8192];   /* (a row's ancestors that are the last of their siblings: no line below) */
static int depth_of[8192], nvis, show_hidden;
static UiBar bar = {.line = 1};   /* (in rows: bar.first is the top row shown) */
static Node *chosen, *lit, *last_node;   /* (last_node: the one clicked last, for double-clicks) */
static Widget *tw;
static void (*picked)(const char *path);
static void (*context)(const char *path, int kind, int x_root, int y_root);
static void (*middle)(const char *path);   /* (a middle-click on a folder) */

static void rebuild(void);
static void quick_load(void);
static void bookmarks_path(char *out, size_t n);
static void unpinned_path(char *out, size_t n);
static Node *reveal(const char *path);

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

static int rows_vis(void)
{
	return tw ? (tw->h - 4) / ROW : 1;
}

static void clamp(void)
{
	bar.vis = rows_vis();
	bar.total = nvis;
	ui_bar_clamp(&bar);
}

/* ---------- drawing ---------- */

static void dotted_v(Drawable d, int x, int y0, int y1)
{
	for (int y = y0 + ((y0 ^ x) & 1); y <= y1; y += 2)
		fill(d, x, y, 1, 1, C_SHADOW);
}

static void dotted_h(Drawable d, int x0, int x1, int y)
{
	for (int x = x0 + ((x0 ^ y) & 1); x <= x1; x += 2)
		fill(d, x, y, 1, 1, C_SHADOW);
}

static void draw_tree(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	clamp();
	int need_bar = nvis > rows_vis(), row_right = wd->x + wd->w - 2 - (need_bar ? UI_SCROLL_W : 0);
	BFont *f = ui_font(0);
	for (int r = 0; r < rows_vis() && bar.first + r < nvis; r++) {
		int i = bar.first + r;
		Node *n = vis[i];
		int dep = depth_of[i], y = wd->y + 2 + r * ROW, cy = y + ROW / 2;
		int bx = wd->x + 6 + dep * INDENT, ix = bx + 12;
		/* the lines: down past each ancestor that has more below it, and in to this one */
		for (int a = 1; a < dep; a++)
			if (!(last_bits[i] & (1ULL << (a & 63))))
				dotted_v(pm, wd->x + 6 + (a - 1) * INDENT + 4, y, y + ROW - 1);
		if (dep) {
			int lx = wd->x + 6 + (dep - 1) * INDENT + 4;
			dotted_v(pm, lx, y, last_bits[i] & (1ULL << (dep & 63)) ? cy : y + ROW - 1);
			dotted_h(pm, lx, bx + 4, cy);
		}
		int has = n->kids_unknown || n->nkids;
		if (has) {   /* the box: + closed, - open */
			fill(pm, bx, cy - 4, 9, 9, C_WINDOW);
			XSetForeground(draw_display(), draw_gc(), pixel(C_SHADOW));
			XDrawRectangle(draw_display(), pm, draw_gc(), bx, cy - 4, 8, 8);
			line(pm, bx + 2, cy, bx + 6, cy, C_TEXT);
			if (!n->open)
				line(pm, bx + 4, cy - 2, bx + 4, cy + 2, C_TEXT);
		}
		const char *iname = n->icon ? n->icon : n == chosen ? "folder-open" : "folder";
		Picture p = icons_lookup(iname, 16);
		if (!p && n->icon)
			p = icons_lookup("folder", 16);
		if (p)
			icons_draw(s, p, ix, cy - 8, 16);
		else
			file_glyph(K_FOLDER, pm, ix, cy - 8, 16);
		int right = row_right;
		if (n->pin && right - 12 > ix + 40) {   /* (a pin, as Windows marks them: head, then its point) */
			int px = right - 11, py = cy - 5;
			fill(pm, px + 1, py, 5, 4, C_SHADOW);
			line(pm, px, py + 4, px + 6, py + 4, C_SHADOW);
			line(pm, px + 3, py + 5, px + 3, py + 9, C_SHADOW);
			right -= 14;
		}
		int tx = ix + 20, room = right - tx - 2, w = font_width(f, n->name, -1) + 4;
		if (room < 8)
			continue;   /* (deep down a narrow bar: the list, drawn after, covers what spilled) */
		if (w > room + 4)
			w = room + 4;
		int sel = n == chosen || n == lit;
		if (sel)
			fill(pm, tx - 2, y + 1, w, ROW - 2, C_SELECT);
		font_draw_fit(f, s, tx, y + (ROW - font_height(f)) / 2 + font_ascent(f), room, sel ? C_SELTEXT : C_TEXT, n->name);
	}
	if (need_bar)
		ui_scrollbar(pm, wd->x + wd->w - 2 - UI_SCROLL_W, wd->y + 2, wd->h - 4, bar.first, rows_vis(), nvis);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

/* ---------- input ---------- */

static Time last_time;

static void toggle(Node *n)
{
	if (n == &roots[R_TRASH] || n->pin || (!n->kids_unknown && !n->nkids))   /* (the Trash: a place to go, not a tree) */
		return;
	if (n->open)
		n->open = 0;
	else {
		load_kids(n);
		n->open = n->nkids > 0;
	}
	rebuild();
	ui_damage(tw);
}

static int tree_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify && bar.held)
		ui_bar_motion(&bar, e->xmotion.y - wd->y - 2);
	if (e->type == ButtonRelease && bar.held)
		ui_bar_release(&bar);
	if (e->type != ButtonPress)
		return e->type == ButtonRelease || e->type == MotionNotify || e->type == LeaveNotify;
	XButtonEvent *b = &e->xbutton;
	if (b->button == Button4 || b->button == Button5) {
		bar.first += b->button == Button4 ? -3 : 3;
		clamp();
		ui_damage(wd);
		return 1;
	}
	if (b->button != Button1 && b->button != Button2 && b->button != Button3)
		return 1;
	int need_bar = nvis > rows_vis();
	if (need_bar && b->x >= wd->x + wd->w - 2 - UI_SCROLL_W) {   /* the scroll bar: held, it repeats; the thumb drags */
		clamp();
		ui_bar_press(&bar, b->y - wd->y - 2, wd->h - 4);
		return 1;
	}
	int r = (b->y - wd->y - 2) / ROW, i = bar.first + r;
	if (r < 0 || i >= nvis)
		return 1;
	Node *n = vis[i];
	int bx = wd->x + 6 + depth_of[i] * INDENT;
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
	if (b->x >= bx - 2 && b->x < bx + 11) {
		toggle(n);
		return 1;
	}
	if (b->x < bx + 12)
		return 1;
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
	if (tw && !tw->hidden && x >= tw->x && x < tw->x + tw->w && y >= tw->y + 2 && y < tw->y + tw->h - 2) {
		int i = bar.first + (y - tw->y - 2) / ROW;
		if (i < nvis)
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
	if (lit->path[0] != '/') {   /* (My Computer, or a disk that isn't mounted: nowhere to drop into) */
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
	DIR *d = opendir(roots[R_TRASH].path);
	struct dirent *de;
	int full = 0;
	while (d && !full && (de = readdir(d)))
		full = strcmp(de->d_name, ".") && strcmp(de->d_name, "..");
	if (d)
		closedir(d);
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
