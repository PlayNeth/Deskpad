/* The Explorer window's bars: the status bar, the web view pane describing the selection, and the toolbar. */
#include "window.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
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
void draw_pane(Widget *wd, Surface *s)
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

void draw_toolbar(Widget *wd, Surface *s)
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
