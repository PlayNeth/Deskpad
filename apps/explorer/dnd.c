/* The Explorer window's drag and drop: files dragged out with their ghost, and dropped on the list, the tabs
 * and the Folders bar. */
#include "window.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

void draw_drag_overlay(UiWindow *uw, Surface *s)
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

void start_drag(Widget *wd, int x_root, int y_root)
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
int more_events(XEvent *e)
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

const XselHooks xsel_hooks = {drop_over, drop_leave, drop_files, clip_lost};
