/* The Explorer window's bars: the status bar, the details pane describing the selection, and the toolbar. */
#define _GNU_SOURCE
#include "window.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

/* ---------- the status bar and the pane ---------- */

void update_status(void)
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

void draw_status(Widget *wd, Surface *s)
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

/* ---------- the details pane, under the files (as Windows 7's) ---------- */

#define NPAIRS 6
typedef struct { const char *label; char value[300]; } Pair;

static void pair_add(Pair *p, int *n, const char *label, const char *value)
{
	if (*n < NPAIRS) {
		p[*n].label = label;
		snprintf(p[*n].value, sizeof p[*n].value, "%.299s", value);
		(*n)++;
	}
}

/* the pane's pairs, two to a column, the columns as wide as they need (left out where there's no room) */
static int draw_pairs(Surface *s, int x, int y, int right, const Pair *p, int n, int lh)
{
	BFont *f = ui_font(0);
	for (int c = 0; c < n; c += 2) {
		int lw = 0, vw = 0;
		for (int k = c; k < c + 2 && k < n; k++) {
			int a = font_width(f, p[k].label, -1), b = font_width(f, p[k].value, -1);
			lw = a > lw ? a : lw, vw = b > vw ? b : vw;
		}
		if (vw > 220)
			vw = 220;
		if (x + lw + 8 + 40 > right)
			break;
		if (x + lw + 8 + vw > right)
			vw = right - x - lw - 8;
		for (int k = c; k < c + 2 && k < n; k++) {
			int base = y + (k - c) * lh + font_ascent(f);
			font_draw(f, s, x, base, (RGB){0x40, 0x40, 0x40}, p[k].label, -1);
			font_draw_fit(f, s, x + lw + 8, base, vw, C_TEXT, p[k].value);
		}
		x += lw + 8 + vw + 22;
	}
	return x;
}

static void usage_bar(Surface *s, int x, int y, int w, double used)
{
	fill(s->pm, x, y, w, 6, (RGB){0xe6, 0xe3, 0xdc});
	int u = (int)(used * (w - 2) + 0.5);
	fill(s->pm, x + 1, y + 1, u, 4, used > 0.9 ? (RGB){0xb8, 0x32, 0x2a} : (RGB){0x3a, 0x6e, 0xa5});
	XSetForeground(draw_display(), draw_gc(), pixel((RGB){0xa0, 0xa0, 0xa0}));
	XDrawRectangle(draw_display(), s->pm, draw_gc(), x, y, (unsigned)w - 1, 5);
}

void draw_pane(Widget *wd, Surface *s)
{
	gradient(s, wd->x, wd->y + 1, wd->w, wd->h - 1, (RGB){0xf4, 0xf6, 0xfa}, (RGB){0xe6, 0xec, 0xf5}, 1);
	line(s->pm, wd->x, wd->y, wd->x + wd->w - 1, wd->y, C_FACE);
	BFont *f = ui_font(0), *b = ui_font(1);
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	int x = wd->x + 14, right = wd->x + wd->w - 10, lh = font_height(f) + 3;
	const char *icon = "folder", *title = folder_name();
	char sub[256] = "", t[256], sz[64];
	Pair pr[NPAIRS];
	int np = 0;
	double used = -1;
	if (in_computer) {
		icon = "computer", title = _("My Computer");
		if (!disks_ready())
			snprintf(sub, sizeof sub, "%s", _("The disks can't be listed: UDisks isn't running (the udisks2 package)."));
		else if (n == 1) {
			int i = sel[0];
			icon = ents[i].icon ? ents[i].icon : "drive-harddisk", title = ents[i].name;
			snprintf(sub, sizeof sub, "%s", ents[i].desc ? ents[i].desc : "");
			if (i < MAX_VOLUMES && vol_mounted[i] && vol_total[i]) {
				disk_size_text(vol_free[i], sz, sizeof sz);
				pair_add(pr, &np, _("Free space:"), sz);
				disk_size_text(vol_total[i], sz, sizeof sz);
				pair_add(pr, &np, _("Total size:"), sz);
				used = (double)(vol_total[i] - vol_free[i]) / (double)vol_total[i];
			} else
				pair_add(pr, &np, _("Status:"), i < MAX_VOLUMES && !*vol_obj[i] ? _("No disk in the drive.")
				                              : _("Not mounted: open it to mount it."));
		} else
			snprintf(sub, sizeof sub, P_("%d item", "%d items", nents), nents);
	} else if (n == 1) {
		Entry *e = &ents[sel[0]];
		char p[PATH_MAX];
		path_of(sel[0], p, sizeof p);
		icon = e->icon ? e->icon : e->dir ? "folder" : "text-x-generic", title = e->name;
		snprintf(sub, sizeof sub, "%s", e->desc ? e->desc : "");
		char orig[PATH_MAX], when[64];
		if (in_trash && fs_trash_info(p, orig, sizeof orig, when, sizeof when) == 0) {
			char *sl = strrchr(orig, '/');
			if (sl)
				*(sl == orig ? sl + 1 : sl) = 0;
			pair_add(pr, &np, _("Original location:"), orig);
			pair_add(pr, &np, _("Date deleted:"), when);
		}
		fs_date_text(e->mtime, sz, sizeof sz);
		pair_add(pr, &np, _("Modified:"), sz);
		int counting = 0;   /* (a folder's: what's in it, added up) */
		fs_size_text(selection_size(sel, 1, &counting), sz, sizeof sz);
		if (counting)
			strncat(sz, "...", sizeof sz - strlen(sz) - 1);
		pair_add(pr, &np, _("Size:"), sz);
		struct statx sx;
		if (!in_trash && statx(AT_FDCWD, p, 0, STATX_BTIME, &sx) == 0 && (sx.stx_mask & STATX_BTIME)) {
			fs_date_text((time_t)sx.stx_btime.tv_sec, sz, sizeof sz);
			pair_add(pr, &np, _("Created:"), sz);
		}
		const MimeApp *app = !e->dir && e->type ? mime_default(e->type) : NULL;
		if (app && app->name)
			pair_add(pr, &np, _("Opens with:"), app->name);
		else if (e->path) {   /* (a search's result: where it is) */
			char d[PATH_MAX];
			snprintf(d, sizeof d, "%s", e->path);
			char *sl = strrchr(d, '/');
			if (sl)
				*(sl == d ? sl + 1 : sl) = 0;
			pair_add(pr, &np, _("In folder:"), d);
		}
	} else if (n > 1) {
		int counting = 0;
		off_t total = selection_size(sel, n, &counting);
		icon = "edit-copy";
		snprintf(t, sizeof t, P_("%d item selected", "%d items selected", n), n);
		title = t;
		fs_size_text(total, sz, sizeof sz);
		if (counting)
			strncat(sz, "...", sizeof sz - strlen(sz) - 1);
		pair_add(pr, &np, _("Total size:"), sz);
	} else {
		if (in_trash)
			icon = nents ? "user-trash-full" : "user-trash";
		else if (in_quick)
			icon = "user-bookmarks";
		if (in_trash && !nents)
			snprintf(sub, sizeof sub, "%s", _("The Trash is empty."));
		else
			snprintf(sub, sizeof sub, P_("%d item", "%d items", nents), nents);
		struct statvfs vs;
		if (!in_trash && !in_quick && statvfs(cwd, &vs) == 0 && vs.f_blocks) {
			disk_size_text((unsigned long long)vs.f_bavail * vs.f_frsize, sz, sizeof sz);
			pair_add(pr, &np, _("Free space:"), sz);
			disk_size_text((unsigned long long)vs.f_blocks * vs.f_frsize, sz, sizeof sz);
			pair_add(pr, &np, _("Total size:"), sz);
			used = 1.0 - (double)vs.f_bavail / (double)vs.f_blocks;
		}
	}
	int big = wd->h >= 52 ? 32 : 16;
	Picture ip = icons_lookup(icon, big);
	if (!ip)
		ip = icons_lookup("text-x-generic", big);
	if (ip)
		icons_draw(s, ip, x, wd->y + (wd->h - big) / 2, big);
	else
		file_glyph(K_FILE, s->pm, x, wd->y + (wd->h - big) / 2, big);
	x += big + 12;
	int ty = wd->y + (wd->h - 2 * lh) / 2, tw = font_width(b, title, -1), sw = font_width(f, sub, -1);
	int col = (tw > sw ? tw : sw) + 4, maxc = (right - x) / 2 > 150 ? (right - x) / 2 : right - x;
	if (col > maxc)
		col = maxc;
	if (col < 60)
		col = 60;
	font_draw_fit(b, s, x, ty + font_ascent(b), col, C_TEXT, title);
	font_draw_fit(f, s, x, ty + lh + font_ascent(f), col, (RGB){0x40, 0x40, 0x40}, sub);
	x += col + 22;
	x = draw_pairs(s, x, ty, right, pr, np, lh);
	if (used >= 0 && np && x + 120 <= right)   /* (a disk's, or the folder's disk's: how full it is) */
		usage_bar(s, x, ty + lh / 2 + 2, 120, used);
}

/* ---------- the toolbar ---------- */

static int tb_hover = -1, tb_down = -1;

static int tb_width(int i)
{
	if (i == TB_SEP1 || i == TB_SEP2)
		return 12;
	if (i == TB_BACK)
		return 6 + 20 + 5 + font_width(ui_font(0), _("Back"), -1) + 7;
	if (i == TB_VIEWS)
		return 6 + 20 + 4 + 7 + 6;
	return 6 + 20 + 6;
}

int tb_enabled(int i)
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
	int bx = wd->x + 6;
	for (int i = 0; i < NTB; i++) {
		int w = tb_width(i);
		if (x >= bx && x < bx + w)
			return i == TB_SEP1 || i == TB_SEP2 ? -1 : i;
		bx += w;
	}
	return -1;
}

/* the band's colours (Windows 2000's grey, lit from above as later Windows' bars were) */
static const RGB band_top = {0xf3, 0xf2, 0xee}, band_bottom = {0xdc, 0xd8, 0xcf}, band_line = {0xa8, 0xa5, 0x9c},
                 lit_top = {0xff, 0xff, 0xff}, lit_bottom = {0xe3, 0xec, 0xf8}, lit_edge = {0xa6, 0xca, 0xf0},
                 down_top = {0xd6, 0xe3, 0xf4}, down_bottom = {0xe9, 0xf0, 0xfa}, down_edge = {0x7d, 0xa2, 0xce};

static void poly(Drawable d, const XPoint *pt, int n, RGB in, RGB edge)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(in));
	XFillPolygon(dp, d, draw_gc(), (XPoint *)pt, n, Nonconvex, CoordModeOrigin);
	XSetForeground(dp, draw_gc(), pixel(edge));
	XDrawLines(dp, d, draw_gc(), (XPoint *)pt, n, CoordModeOrigin);
}

static void thick(Drawable d, int x1, int y1, int x2, int y2, int w, RGB c)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(c));
	XSetLineAttributes(dp, draw_gc(), (unsigned)w, LineSolid, CapRound, JoinRound);
	XDrawLine(dp, d, draw_gc(), x1, y1, x2, y2);
	XSetLineAttributes(dp, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
}

static void frame(Drawable d, int x, int y, int w, int h, RGB c)
{
	Display *dp = draw_display();
	XSetForeground(dp, draw_gc(), pixel(c));
	XDrawRectangle(dp, d, draw_gc(), x, y, (unsigned)w - 1, (unsigned)h - 1);
}

/* the buttons' pictures, 20 pixels square; greyed when they can't be used */
static void tb_glyph(int i, Drawable d, int x, int y, int on)
{
	const RGB navy = {0x0a, 0x24, 0x6a}, blue = {0x3a, 0x6e, 0xa5}, pale = {0xa6, 0xca, 0xf0}, gold = {0xf2, 0xd3, 0x6e},
	          brown = {0x8a, 0x6d, 0x1a}, red = {0xb8, 0x32, 0x2a}, dark = {0x40, 0x40, 0x40}, mid = {0x60, 0x60, 0x60},
	          gfill = {0xa0, 0xa0, 0xa0}, gedge = {0x70, 0x70, 0x70}, white = {0xff, 0xff, 0xff};
	switch (i) {
	case TB_BACK:
	case TB_FWD: {   /* a block arrow (Forward: Back's, mirrored) */
		int m = i == TB_BACK ? 1 : -1, ox = i == TB_BACK ? x : x + 19;
		XPoint pt[] = {{ox + m * 2, y + 10}, {ox + m * 9, y + 3}, {ox + m * 9, y + 7}, {ox + m * 17, y + 7},
		               {ox + m * 17, y + 13}, {ox + m * 9, y + 13}, {ox + m * 9, y + 17}, {ox + m * 2, y + 10}};
		poly(d, pt, 8, on ? blue : gfill, on ? navy : gedge);
		break;
	}
	case TB_UP: {    /* a folder, an arrow up on it */
		XPoint f[] = {{x + 2, y + 5}, {x + 8, y + 5}, {x + 10, y + 7}, {x + 18, y + 7}, {x + 18, y + 17}, {x + 2, y + 17},
		              {x + 2, y + 5}};
		poly(d, f, 7, on ? gold : C_FACE, on ? brown : gedge);
		RGB a = on ? navy : gedge;
		thick(d, x + 10, y + 15, x + 10, y + 10, 2, a);
		thick(d, x + 7, y + 12, x + 10, y + 9, 2, a);
		thick(d, x + 13, y + 12, x + 10, y + 9, 2, a);
		break;
	}
	case TB_CUT:     /* scissors */
		line(d, x + 6, y + 3, x + 14, y + 13, on ? dark : gedge);
		line(d, x + 7, y + 3, x + 15, y + 13, on ? dark : gedge);
		line(d, x + 14, y + 3, x + 6, y + 13, on ? dark : gedge);
		line(d, x + 13, y + 3, x + 5, y + 13, on ? dark : gedge);
		XSetForeground(draw_display(), draw_gc(), pixel(on ? blue : gedge));
		XSetLineAttributes(draw_display(), draw_gc(), 2, LineSolid, CapButt, JoinMiter);
		XDrawArc(draw_display(), d, draw_gc(), x + 3, y + 13, 5, 5, 0, 360 * 64);
		XDrawArc(draw_display(), d, draw_gc(), x + 12, y + 13, 5, 5, 0, 360 * 64);
		XSetLineAttributes(draw_display(), draw_gc(), 0, LineSolid, CapButt, JoinMiter);
		break;
	case TB_COPY:    /* two pages */
		fill(d, x + 3, y + 2, 8, 11, white);
		frame(d, x + 3, y + 2, 9, 12, on ? mid : gedge);
		fill(d, x + 8, y + 6, 9, 12, white);
		frame(d, x + 8, y + 6, 10, 13, on ? navy : gedge);
		line(d, x + 10, y + 10, x + 15, y + 10, on ? pale : C_FACE);
		line(d, x + 10, y + 13, x + 15, y + 13, on ? pale : C_FACE);
		break;
	case TB_PASTE:   /* a clipboard, a page on it */
		fill(d, x + 3, y + 4, 12, 14, on ? (RGB){0xc8, 0xa4, 0x6a} : C_FACE);
		frame(d, x + 3, y + 4, 13, 15, on ? (RGB){0x7a, 0x5a, 0x2a} : gedge);
		fill(d, x + 6, y + 2, 6, 4, C_FACE);
		frame(d, x + 6, y + 2, 7, 5, on ? mid : gedge);
		fill(d, x + 9, y + 8, 9, 10, white);
		frame(d, x + 9, y + 8, 10, 11, on ? navy : gedge);
		break;
	case TB_DELETE:  /* a red cross */
		thick(d, x + 5, y + 5, x + 15, y + 15, 3, on ? red : gedge);
		thick(d, x + 15, y + 5, x + 5, y + 15, 3, on ? red : gedge);
		break;
	case TB_VIEWS:   /* a list, little squares and lines; then the drop-down arrow */
		for (int k = 0; k < 3; k++) {
			fill(d, x + 3, y + 4 + k * 5, 4, 4, on ? pale : C_FACE);
			frame(d, x + 3, y + 4 + k * 5, 4, 4, on ? navy : gedge);
			line(d, x + 9, y + 5 + k * 5, x + 17, y + 5 + k * 5, on ? navy : gedge);
		}
		for (int k = 0; k < 4; k++)
			line(d, x + 24 + k, y + 9 + k, x + 30 - k, y + 9 + k, on ? dark : gedge);
		break;
	}
}

/* a button lit (or pressed): a soft blue face, its corners rounded off */
static void tb_face(Surface *s, int x, int y, int w, int h, int down)
{
	gradient(s, x + 1, y + 1, w - 2, h - 2, down ? down_top : lit_top, down ? down_bottom : lit_bottom, 1);
	RGB e = down ? down_edge : lit_edge;
	line(s->pm, x + 2, y, x + w - 3, y, e);
	line(s->pm, x + 2, y + h - 1, x + w - 3, y + h - 1, e);
	line(s->pm, x, y + 2, x, y + h - 3, e);
	line(s->pm, x + w - 1, y + 2, x + w - 1, y + h - 3, e);
	fill(s->pm, x + 1, y + 1, 1, 1, e);
	fill(s->pm, x + w - 2, y + 1, 1, 1, e);
	fill(s->pm, x + 1, y + h - 2, 1, 1, e);
	fill(s->pm, x + w - 2, y + h - 2, 1, 1, e);
}

void draw_toolbar(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	gradient(s, wd->x, wd->y, wd->w, wd->h - 1, band_top, band_bottom, 1);
	line(pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w - 1, wd->y + wd->h - 1, band_line);
	int bx = wd->x + 6, by = wd->y + (wd->h - 1 - 28) / 2;
	for (int i = 0; i < NTB; i++) {
		int w = tb_width(i);
		if (i == TB_SEP1 || i == TB_SEP2) {
			line(pm, bx + 5, by + 3, bx + 5, by + 24, band_line);
			line(pm, bx + 6, by + 3, bx + 6, by + 24, C_HILIGHT);
		} else {
			int on = tb_enabled(i), down = on && i == tb_down && i == tb_hover;
			if (down || (on && i == tb_hover))   /* (flat until the pointer is over it) */
				tb_face(s, bx, by, w, 28, down);
			tb_glyph(i, pm, bx + 6, by + 4, on);
			if (i == TB_BACK) {
				BFont *f = ui_font(0);
				int base = by + (28 - font_height(f)) / 2 + font_ascent(f);
				font_draw(f, s, bx + 31, base, on ? C_TEXT : (RGB){0x90, 0x90, 0x90}, _("Back"), -1);
			}
		}
		bx += w;
	}
}

int toolbar_event(Widget *wd, XEvent *e)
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
			int bx = 6;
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
