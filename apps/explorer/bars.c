/* The Explorer window's bars: the status bar, the details pane describing the selection, and the toolbar. */
#define _GNU_SOURCE
#include "window.h"
#include "toolband.h"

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
	drect(s->pm, draw_gc(), x, y, w - 1, 5);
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
		if (n == 1) {
			int i = sel[0];
			icon = ents[i].icon ? ents[i].icon : "drive-harddisk", title = ents[i].name;
			snprintf(sub, sizeof sub, "%s", ents[i].desc ? ents[i].desc : "");
			if (imager_of(i))   /* (a scanner or a camera: its name and kind, no more) */
				;
			else if (i < MAX_VOLUMES && vol_mounted[i] && vol_total[i]) {
				disk_size_text(vol_free[i], sz, sizeof sz);
				pair_add(pr, &np, _("Free space:"), sz);
				disk_size_text(vol_total[i], sz, sizeof sz);
				pair_add(pr, &np, _("Total size:"), sz);
				used = (double)(vol_total[i] - vol_free[i]) / (double)vol_total[i];
			} else
				pair_add(pr, &np, _("Status:"), i < MAX_VOLUMES && !*vol_obj[i] ? _("No disk in the drive.")
				                              : _("Not mounted: open it to mount it."));
		} else if (!disks_ready())
			snprintf(sub, sizeof sub, "%s", _("The disks can't be listed: UDisks isn't running (the udisks2 package)."));
		else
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

void draw_toolbar(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	band_draw(s, wd->x, wd->y, wd->w, wd->h);
	int bx = wd->x + 6, by = wd->y + (wd->h - 1 - BAND_BTN_H) / 2;
	for (int i = 0; i < NTB; i++) {
		int w = tb_width(i);
		if (i == TB_SEP1 || i == TB_SEP2)
			band_sep(pm, bx + 5, by + 3, 22);
		else {
			int on = tb_enabled(i), down = on && i == tb_down && i == tb_hover;
			if (down || (on && i == tb_hover))   /* (flat until the pointer is over it) */
				band_button(s, bx, by, w, BAND_BTN_H, down);
			static const int which[NTB] = {BAND_BACK, BAND_FWD, BAND_UP, 0, BAND_CUT, BAND_COPY, BAND_PASTE, BAND_DELETE, 0,
			                               BAND_VIEWS};
			band_glyph(which[i], pm, bx + 6, by + 4, on);
			if (i == TB_BACK) {
				BFont *f = ui_font(0);
				int base = by + (BAND_BTN_H - font_height(f)) / 2 + font_ascent(f);
				font_draw(f, s, bx + 31, base, on ? C_TEXT : band_text_off(), _("Back"), -1);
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
			int rx, ry, bx = 6;
			for (int i = 0; i < TB_VIEWS; i++)
				bx += tb_width(i);
			ui_root_point(wd->win, wd->x + bx, wd->y + wd->h, &rx, &ry);
			tb_down = tb_hover = -1;
			wd->win->pressed = NULL;   /* (the menu takes the pointer; the release goes there) */
			views_menu(rx, ry);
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
