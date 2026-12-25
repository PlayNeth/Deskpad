/* The file dialogs' folder tree, down their left as Explorer's Folders bar is: Quick access (the usual folders and
 * GTK's bookmarks, as Explorer pins them), the home folder, My Computer (the whole file system and the disks
 * mounted), each folder's subfolders read as it's opened; and a History tab of the folders gone to lately (the
 * list Explorer keeps, shared). A click goes there in the dialog. */
#define _GNU_SOURCE
#include "browse_internal.h"
#include "config.h"
#include "i18n.h"
#include "recent.h"
#include "sys.h"
#include "toolband.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#define ROW 22
#define INDENT 14
#define GAP 8
#define MAX_VIS 4096

typedef struct TNode {
	char *path, *name;
	const char *icon;
	int open, loaded, maybe_kids, pin, disk, depth;
	double used;
	struct TNode **kids;
	int nkids;
} TNode;

enum { T_QUICK, T_HOME, T_COMPUTER, NT };
static TNode roots[NT];
static TNode *vis[MAX_VIS];
static int nvis, first, hover = -1, tab, hist_first, hist_hover = -1;
static TNode *chosen;
static char *hist[FOLDER_HISTORY_MAX];
static int nhist;
static Widget *tw;

static TNode *node_new(const char *path, const char *name, const char *icon)
{
	TNode *n = calloc(1, sizeof *n);
	if (!n)
		return NULL;
	n->path = strdup(path);
	n->name = strdup(name);
	n->icon = icon;
	n->used = -1;
	if (!n->path || !n->name) {
		free(n->path), free(n->name), free(n);
		return NULL;
	}
	return n;
}

static void kid_add(TNode *p, TNode *k)
{
	if (!k)
		return;
	TNode **nv = realloc(p->kids, (size_t)(p->nkids + 1) * sizeof *nv);
	if (!nv) {
		free(k->path), free(k->name), free(k);
		return;
	}
	p->kids = nv;
	k->depth = p->depth + 1;
	p->kids[p->nkids++] = k;
}

static void kids_free(TNode *n)
{
	for (int i = 0; i < n->nkids; i++) {
		kids_free(n->kids[i]);
		if (chosen == n->kids[i])
			chosen = NULL;
		free(n->kids[i]->path);
		free(n->kids[i]->name);
		free(n->kids[i]);
	}
	free(n->kids);
	n->kids = NULL;
	n->nkids = 0;
	n->loaded = 0;
}

static int by_name(const void *a, const void *b)
{
	return i18n_natural((*(TNode *const *)a)->name, (*(TNode *const *)b)->name);
}

static void load(TNode *n)
{
	if (n->loaded || n->path[0] != '/')
		return;
	n->loaded = 1;
	DIR *d = opendir(n->path);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (de->d_name[0] == '.' && (!b_hidden || !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")))
			continue;
		if (de->d_type != DT_DIR && de->d_type != DT_LNK && de->d_type != DT_UNKNOWN)
			continue;
		char p[2048];
		struct stat st;
		if (snprintf(p, sizeof p, "%s/%s", strcmp(n->path, "/") ? n->path : "", de->d_name) >= (int)sizeof p ||
		    stat(p, &st) != 0 || !S_ISDIR(st.st_mode))
			continue;
		TNode *k = node_new(p, de->d_name, NULL);
		if (k)
			k->maybe_kids = 1;
		kid_add(n, k);
	}
	if (d)
		closedir(d);
	if (n->nkids > 1)
		qsort(n->kids, (size_t)n->nkids, sizeof *n->kids, by_name);
	n->maybe_kids = n->nkids > 0;
}

static void flatten(TNode *n)
{
	if (nvis >= MAX_VIS)
		return;
	vis[nvis++] = n;
	if (n->open)
		for (int i = 0; i < n->nkids; i++)
			flatten(n->kids[i]);
}

static void rebuild(void)
{
	nvis = 0;
	for (int r = 0; r < NT; r++)
		flatten(&roots[r]);
}

/* ---- the roots ---- */

static void quick_fill(void)
{
	static const struct { const char *key, *fallback, *icon; } usual[] = {
	    {"DESKTOP", "Desktop", "user-desktop"}, {"DOWNLOAD", "Downloads", "folder-download"},
	    {"DOCUMENTS", "Documents", "folder-documents"}, {"PICTURES", "Pictures", "folder-pictures"},
	    {"MUSIC", "Music", "folder-music"}, {"VIDEOS", "Videos", "folder-videos"}};
	TNode *q = &roots[T_QUICK];
	const char *home = getenv("HOME");
	for (size_t i = 0; i < sizeof usual / sizeof *usual; i++) {
		char d[1024];
		struct stat st;
		if (!config_user_dir(usual[i].key, usual[i].fallback, d, sizeof d) || stat(d, &st) || !S_ISDIR(st.st_mode) ||
		    (home && !strcmp(d, home)))
			continue;
		const char *b = strrchr(d, '/');
		TNode *k = node_new(d, b && b[1] ? b + 1 : d, usual[i].icon);
		if (k)
			k->pin = 1;
		kid_add(q, k);
	}
	char bm[1024], line[2048];   /* (GTK's bookmarks: other file managers' pins, and Explorer's) */
	snprintf(bm, sizeof bm, "%s/.config/gtk-3.0/bookmarks", home ? home : "");
	FILE *f = fopen(bm, "r");
	while (f && q->nkids < 32 && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (strncmp(line, "file://", 7))
			continue;
		char *label = strchr(line, ' '), path[1024];
		if (label)
			*label++ = 0;
		size_t o = 0;
		for (const char *c = line + 7; *c && o + 1 < sizeof path; c++) {   /* (%xx undone) */
			if (*c == '%' && c[1] && c[2]) {
				char hx[3] = {c[1], c[2], 0};
				path[o++] = (char)strtol(hx, NULL, 16);
				c += 2;
			} else
				path[o++] = *c;
		}
		path[o] = 0;
		struct stat st;
		int dup = 0;
		for (int i = 0; i < q->nkids; i++)
			dup |= !strcmp(q->kids[i]->path, path);
		if (dup || stat(path, &st) || !S_ISDIR(st.st_mode))
			continue;
		const char *b = strrchr(path, '/');
		TNode *k = node_new(path, label && *label ? label : b && b[1] ? b + 1 : path, "folder");
		if (k)
			k->pin = 1;
		kid_add(q, k);
	}
	if (f)
		fclose(f);
}

static void computer_fill(void)
{
	TNode *c = &roots[T_COMPUTER];
	TNode *k = node_new("/", _("File System"), "drive-harddisk");
	if (k)
		k->disk = k->maybe_kids = 1;
	kid_add(c, k);
	FILE *fp = fopen("/proc/mounts", "r");
	char line[2048];
	while (fp && c->nkids < 32 && fgets(line, sizeof line, fp)) {
		char dev[256], raw[1024], fs[128], mnt[1024];
		if (sscanf(line, "%255s %1023s %127s", dev, raw, fs) != 3)
			continue;
		mount_unescape(raw, mnt, sizeof mnt);
		if (!strcmp(mnt, "/") || !b_is_real_fs(fs, mnt))
			continue;
		int dup = 0;
		for (int i = 0; i < c->nkids; i++)
			dup |= !strcmp(c->kids[i]->path, mnt);
		if (dup)
			continue;
		const char *b = strrchr(mnt, '/');
		int removable = !strncmp(mnt, "/run/media/", 11) || !strncmp(mnt, "/media/", 7);
		k = node_new(mnt, b && b[1] ? b + 1 : mnt, removable ? "drive-removable-media" : "drive-harddisk");
		if (k)
			k->disk = k->maybe_kids = 1;
		kid_add(c, k);
	}
	if (fp)
		fclose(fp);
}

/* ---- drawing ---- */

static int row_y(int r)   /* (row r from the top one shown: its y in the widget) */
{
	int y = TREE_TAB_H + 4;
	for (int k = 0; k < r; k++)
		y += ROW + (first + k + 1 < nvis && !vis[first + k + 1]->depth ? GAP : 0);
	return y;
}

static int row_at(int y)
{
	for (int r = 0; first + r < nvis; r++) {
		int ry = row_y(r);
		if (ry > tw->h)
			break;
		if (y >= ry && y < ry + ROW)
			return first + r;
	}
	return -1;
}

static void clamp(void)
{
	int fit = (tw->h - TREE_TAB_H - 6) / (ROW + 2);
	if (first > nvis - fit)
		first = nvis - fit;
	if (first < 0)
		first = 0;
}

static double used_of(TNode *n)
{
	if (n->used < 0) {
		struct statvfs vs;
		n->used = statvfs(n->path, &vs) == 0 && vs.f_blocks ? 1.0 - (double)vs.f_bavail / (double)vs.f_blocks : -2;
	}
	return n->used;
}

static void draw_history(Widget *wd, Surface *s)
{
	BFont *f = ui_font(0);
	int y = wd->y + TREE_TAB_H + 4, right = wd->x + wd->w - 3;
	if (!nhist)
		font_draw_fit(f, s, wd->x + 10, y + 14, wd->w - 20, C_GRAYTEXT, _("The folders you go to show here."));
	const char *home = getenv("HOME");
	size_t hl = home ? strlen(home) : 0;
	for (int i = hist_first; i < nhist && y + ROW <= wd->y + wd->h - 2; i++, y += ROW) {
		const char *b = strrchr(hist[i], '/'), *name = b && b[1] ? b + 1 : hist[i];
		int sel = !strcmp(b_dir, hist[i]);
		if (sel)
			fill(s->pm, wd->x + 2, y, wd->w - 4, ROW, C_SELECT);
		else if (i == hist_hover)
			nav_hover(s->pm, wd->x + 3, y, wd->w - 6, ROW);
		Picture p = icons_lookup("folder", 16);
		if (p)
			icons_draw(s, p, wd->x + 8, y + (ROW - 16) / 2, 16);
		int tx = wd->x + 30, base = y + (ROW - font_height(f)) / 2 + font_ascent(f), nw = font_width(f, name, -1);
		font_draw_fit(f, s, tx, base, right - tx - 4, sel ? C_SELTEXT : C_TEXT, name);
		char parent[2048];
		snprintf(parent, sizeof parent, "%.*s", b && b > hist[i] ? (int)(b - hist[i]) : 1, hist[i]);
		if (hl > 1 && !strncmp(parent, home, hl) && (parent[hl] == '/' || !parent[hl])) {   /* (the home folder: ~) */
			memmove(parent + 1, parent + hl, strlen(parent + hl) + 1);
			parent[0] = '~';
		}
		if (tx + nw + 40 < right)
			font_draw_fit(f, s, tx + nw + 10, base, right - (tx + nw + 10) - 4, sel ? C_SELTEXT : C_GRAYTEXT, parent);
	}
}

static void draw_tree(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	nav_tabs(s, wd->x + 2, wd->y + 2, wd->w - 4, tab);
	draw_clip(s, wd->x + 2, wd->y + TREE_TAB_H + 1, wd->w - 4, wd->h - TREE_TAB_H - 3);
	if (tab == 1)
		draw_history(wd, s);
	else {
		clamp();
		BFont *f = ui_font(0), *bf = ui_font(1);
		int right_edge = wd->x + wd->w - 2;
		for (int r = 0; first + r < nvis; r++) {
			int i = first + r, y = wd->y + row_y(r);
			if (y >= wd->y + wd->h - 2)
				break;
			TNode *n = vis[i];
			int cy = y + ROW / 2, ax = wd->x + 5 + n->depth * INDENT, ix = ax + 12, sel = n == chosen;
			if (sel)
				fill(pm, wd->x + 2, y, wd->w - 4, ROW, C_SELECT);
			else if (i == hover)
				nav_hover(pm, wd->x + 3, y, wd->w - 6, ROW);
			if (!n->pin && (n->maybe_kids || n->nkids))
				nav_arrow(pm, ax, cy, n->open, sel ? C_SELTEXT : (RGB){0x60, 0x60, 0x60});
			Picture p = icons_lookup(n->icon ? n->icon : sel ? "folder-open" : "folder", 16);
			if (!p)
				p = icons_lookup("folder", 16);
			if (p)
				icons_draw(s, p, ix, cy - 8, 16);
			int right = right_edge - 2;
			if (n->pin) {
				nav_pin(pm, right - 10, cy - 6, sel, sel ? C_SELTEXT : C_TEXT);
				right -= 14;
			}
			BFont *nf = n->depth ? f : bf;
			int tx = ix + 21, room = right - tx - 2;
			double used = n->disk ? used_of(n) : -1;
			int base = used >= 0 ? y + 2 + font_ascent(nf) : y + (ROW - font_height(nf)) / 2 + font_ascent(nf);
			if (room > 8)
				font_draw_fit(nf, s, tx, base, room, sel ? C_SELTEXT : C_TEXT, n->name);
			if (used >= 0 && room > 20)
				nav_usage(pm, tx, y + ROW - 7, room < 110 ? room : 110, used, sel);
		}
	}
	draw_unclip(s);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

/* ---- input ---- */

static void toggle(TNode *n)
{
	if (n->pin || n == &roots[T_COMPUTER] || n == &roots[T_QUICK]) {   /* (the roots of their own: open or not) */
		if (!n->pin)
			n->open = !n->open;
	} else if (n->open)
		n->open = 0;
	else {
		load(n);
		n->open = n->nkids > 0;
	}
	rebuild();
	ui_damage(tw);
}

static int tree_event(Widget *wd, XEvent *e)
{
	if (e->type == MotionNotify || e->type == LeaveNotify) {
		int y = e->type == MotionNotify ? e->xmotion.y - wd->y : -1, h = -1, hh = -1;
		if (y >= TREE_TAB_H + 4) {
			if (tab == 0)
				h = row_at(y);
			else if ((hh = hist_first + (y - TREE_TAB_H - 4) / ROW) >= nhist)
				hh = -1;
		}
		if (h != hover || hh != hist_hover) {
			hover = h, hist_hover = hh;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type != ButtonPress)
		return e->type == ButtonRelease;
	XButtonEvent *b = &e->xbutton;
	int y = b->y - wd->y;
	if (b->button == Button1 && y >= 2 && y < 2 + TREE_TAB_H) {
		int t = nav_tab_at(wd->x + 2, b->x, tab);
		if (t >= 0 && t != tab) {
			tab = t;
			hover = hist_hover = -1;
			if (tab == 1) {
				for (int i = 0; i < nhist; i++)
					free(hist[i]);
				nhist = folder_history(hist, FOLDER_HISTORY_MAX);
				hist_first = 0;
			}
			ui_damage(wd);
		}
		return 1;
	}
	if (b->button == Button4 || b->button == Button5) {
		int d = b->button == Button4 ? -3 : 3;
		if (tab == 0)
			first += d, clamp();
		else {
			hist_first += d;
			int fit = (wd->h - TREE_TAB_H - 6) / ROW;
			if (hist_first > nhist - fit)
				hist_first = nhist - fit;
			if (hist_first < 0)
				hist_first = 0;
		}
		ui_damage(wd);
		return 1;
	}
	if (b->button != Button1)
		return 1;
	if (tab == 1) {
		int i = hist_first + (y - TREE_TAB_H - 4) / ROW;
		if (y >= TREE_TAB_H + 4 && i >= 0 && i < nhist) {
			char p[2048];
			snprintf(p, sizeof p, "%s", hist[i]);
			b_end_rename(0);
			b_navigate_to(p, 1);
		}
		return 1;
	}
	int i = row_at(y);
	if (i < 0)
		return 1;
	TNode *n = vis[i];
	int ax = wd->x + 5 + n->depth * INDENT;
	if (b->x >= ax - 3 && b->x < ax + 11 && !n->pin) {
		toggle(n);
		return 1;
	}
	b_end_rename(0);
	if (n == &roots[T_QUICK])
		toggle(n);
	else
		b_navigate_to(n == &roots[T_COMPUTER] ? COMPUTER_DIR : n->path, 1);
	return 1;
}

/* ---- the dialog's side ---- */

Widget *b_tree_create(UiWindow *uw)
{
	const char *home = getenv("HOME");
	roots[T_QUICK] = (TNode){.path = strdup("quick:"), .name = strdup(_("Quick access")), .icon = "user-bookmarks",
	                         .open = 1, .loaded = 1, .used = -1};
	roots[T_HOME] = (TNode){.path = strdup(home && *home ? home : "/"), .name = strdup(_("Home")), .icon = "user-home",
	                        .maybe_kids = 1, .used = -1};
	roots[T_COMPUTER] = (TNode){.path = strdup(COMPUTER_DIR), .name = strdup(_("My Computer")), .icon = "computer",
	                            .open = 1, .loaded = 1, .used = -1};
	quick_fill();
	computer_fill();
	nhist = folder_history(hist, FOLDER_HISTORY_MAX);
	first = hist_first = 0, hover = hist_hover = -1, chosen = NULL;
	rebuild();
	tw = ui_add(uw, UI_CUSTOM, 0, 0, 190, 300, "");
	tw->draw = draw_tree;
	tw->event = tree_event;
	return tw;
}

/* the dialog went to dir: it's chosen in the tree (the folders on the way opened), and noted in History */
void b_tree_show(const char *dir)
{
	if (!tw)
		return;
	if (dir[0] == '/')
		folder_history_note(dir);
	chosen = NULL;
	if (!strcmp(dir, COMPUTER_DIR))
		chosen = &roots[T_COMPUTER];
	for (int i = 0; i < roots[T_QUICK].nkids && !chosen; i++)   /* (a pinned one: chosen there) */
		if (!strcmp(roots[T_QUICK].kids[i]->path, dir))
			chosen = roots[T_QUICK].kids[i];
	if (!chosen) {   /* (under home, or a disk: the nearest, then down to it) */
		TNode *n = NULL;
		size_t best = 0;
		TNode *cand[33];
		int nc = 0;
		cand[nc++] = &roots[T_HOME];
		for (int i = 0; i < roots[T_COMPUTER].nkids && nc < 33; i++)
			cand[nc++] = roots[T_COMPUTER].kids[i];
		for (int i = 0; i < nc; i++) {
			size_t l = strcmp(cand[i]->path, "/") ? strlen(cand[i]->path) : 0;
			if ((!l || (!strncmp(dir, cand[i]->path, l) && (dir[l] == '/' || !dir[l]))) && (!n || l > best))
				n = cand[i], best = l;
		}
		const char *rest = dir + best;
		while (n && *rest) {
			while (*rest == '/')
				rest++;
			size_t l = strcspn(rest, "/");
			if (!l)
				break;
			load(n);
			TNode *k = NULL;
			for (int i = 0; i < n->nkids && !k; i++)
				if (strlen(n->kids[i]->name) == l && !strncmp(n->kids[i]->name, rest, l))
					k = n->kids[i];
			if (!k)
				break;
			n->open = 1;
			n = k;
			rest += l;
		}
		chosen = n;
	}
	rebuild();
	for (int i = 0; i < nvis; i++)   /* (scrolled into view) */
		if (vis[i] == chosen) {
			int fit = (tw->h - TREE_TAB_H - 6) / (ROW + 2);
			if (i < first)
				first = i;
			else if (fit > 0 && i >= first + fit)
				first = i - fit + 1;
		}
	ui_damage(tw);
}

void b_tree_free(void)
{
	for (int r = 0; r < NT; r++) {
		kids_free(&roots[r]);
		free(roots[r].path);
		free(roots[r].name);
		roots[r] = (TNode){0};
	}
	for (int i = 0; i < nhist; i++)
		free(hist[i]);
	nhist = nvis = 0;
	chosen = NULL;
	tw = NULL;
}
