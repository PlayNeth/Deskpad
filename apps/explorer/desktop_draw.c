/* The desktop's icons: drawn over the wallpaper, and selected. */
#include "desktop_internal.h"

#include <X11/Xatom.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
			if (p[k - 1] == ' ' || font_break_before(p, k))   /* (or between Chinese/Japanese characters) */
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
	XSetForeground(desk_dpy, draw_gc(), pixel(C_TEXT));
	drect(d, draw_gc(), x, y, 10, 10);
	dline(d, draw_gc(), x + 3, y + 8, x + 3, y + 5);
	dline(d, draw_gc(), x + 3, y + 5, x + 4, y + 4);
	dline(d, draw_gc(), x + 4, y + 4, x + 7, y + 4);
	dline(d, draw_gc(), x + 5, y + 2, x + 7, y + 4);
	dline(d, draw_gc(), x + 5, y + 6, x + 7, y + 4);
}

static void draw_item(Surface *s, const Item *it, int dx, int dy, int ghost)
{
	BFont *f = ui_icon_font();   /* (Appearance > Advanced's Icon) */
	int x = it->x + dx, y = it->y + dy, ix = x + (CELL_W - ICON) / 2, iy = y + 2;
	Picture p = icons_lookup(it->icon, ICON);
	if (ghost) {   /* (being dragged: translucent icon + label where it would go) */
		if (p && desk_ghost_alpha)
			draw_composite_upright(s, p, desk_ghost_alpha, ix, iy, ICON, ICON);
		else {
			Surface tmp = {0};
			surface_ensure(&tmp, ICON, ICON);
			fill(tmp.pm, 0, 0, ICON, ICON, C_DESKTOP);
			file_glyph(it->glyph, tmp.pm, 0, 0, ICON);
			if (desk_ghost_alpha)
				dcomposite(PictOpOver, tmp.pic, desk_ghost_alpha, s->pic, 0, 0, 0, 0, ix, iy, ICON, ICON);
			else
				dcopy(tmp.pm, s->pm, draw_gc(), 0, 0, ICON, ICON, ix, iy);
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
		dfillrender(s->pic, PictOpOver, &gpill, bx, ty, bw, bh);
		for (int k = 0; k < nl; k++) {
			int w = font_width(f, lines[k], -1), tx = x + (CELL_W - w) / 2, by = ty + 1 + k * lh + font_ascent(f);
			font_draw(f, s, tx, by, (RGB){230, 236, 255}, lines[k], -1);
		}
		font_paragraph(NULL, 0);
		return;
	}
	int lit = it->sel || (desk_drop_target >= 0 && desk_drop_target < desk_nitems && it == &desk_items[desk_drop_target]);
	if (p) {
		icons_draw(s, p, ix, iy, ICON);
		if (lit)   /* (selected or drop target: tinted with the selection's blue, as Windows did) */
			draw_composite_upright(s, desk_tint, p, ix, iy, ICON, ICON);
	} else
		file_glyph(it->glyph, s->pm, ix, iy, ICON);
	if (it->shortcut)
		draw_arrow(s->pm, ix, iy + ICON - 11);
	if (desk_renaming >= 0 && it == &desk_items[desk_renaming])   /* (its name is in the box over it: only the icon) */
		return;
	int focused = desk_focus >= 0 && it == &desk_items[desk_focus] && desk_renaming < 0;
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
		XSetForeground(desk_dpy, draw_gc(), pixel((RGB){255, 255, 128}));
		XSetLineAttributes(desk_dpy, draw_gc(), 1, LineOnOffDash, CapButt, JoinMiter);
		drect(s->pm, draw_gc(), bx, ty, bw - 1, bh - 1);
		XSetLineAttributes(desk_dpy, draw_gc(), 0, LineSolid, CapButt, JoinMiter);
	}
}

/* (the wallpaper as a picture, for a desktop laid out right to left: made again for each new one) */
static Picture root_pic;
static Pixmap root_pic_of;

/* the wallpaper: the picture Deskpad hangs on the root (else the desktop's color) */
void desk_read_rootpm(void)
{
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	desk_rootpm = None;
	root_pic_of = None;
	if (XGetWindowProperty(desk_dpy, desk_root, desk_a_rootpm, 0, 1, False, XA_PIXMAP, &type, &fmt, &n, &after,
	                       &data) == Success &&
	    data && fmt == 32 && n) {
		Pixmap p = (Pixmap)((unsigned long *)data)[0];
		Window r;
		int x, y;
		unsigned w, h, bw, depth;
		if (p && XGetGeometry(desk_dpy, p, &r, &x, &y, &w, &h, &bw, &depth) && (int)depth == DefaultDepth(desk_dpy,
		                                                                                                  DefaultScreen(desk_dpy)))
			desk_rootpm = p;
	}
	if (data)
		XFree(data);
}

void desk_draw_canvas(Widget *wd, Surface *s)
{
	if (desk_rootpm && s->mirror) {   /* (laid out right to left: flipped in, so it's on the screen as it is) */
		if (root_pic_of != desk_rootpm) {
			if (root_pic)
				XRenderFreePicture(desk_dpy, root_pic);
			root_pic = XRenderCreatePicture(desk_dpy, desk_rootpm,
			                                XRenderFindVisualFormat(desk_dpy, DefaultVisual(desk_dpy, DefaultScreen(desk_dpy))), 0,
			                                NULL);
			root_pic_of = desk_rootpm;
		}
		int pw = dpw(wd->x, wd->w);
		draw_flipped_part(s, root_pic, dpx(desk_win->w) - dpx(wd->x) - pw, dpx(wd->y), dpx(wd->x), dpx(wd->y), pw,
		                  dpw(wd->y, wd->h));
	} else if (desk_rootpm)
		dcopy(desk_rootpm, s->pm, draw_gc(), wd->x, wd->y, wd->w, wd->h, wd->x, wd->y);
	else
		fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_DESKTOP);
	if (!desk_cfg.icons)
		return;
	for (int i = 0; i < desk_nitems; i++)   /* (the focused one last: its whole name, over those below it) */
		if (i != desk_focus)
			draw_item(s, &desk_items[i], 0, 0, 0);
	if (desk_focus >= 0 && desk_focus < desk_nitems)
		draw_item(s, &desk_items[desk_focus], 0, 0, 0);
	if (desk_ghosts)
		for (int i = 0; i < desk_nitems; i++)
			if (desk_items[i].sel)
				draw_item(s, &desk_items[i], desk_ghost_dx, desk_ghost_dy, 1);
	if (desk_banding) {   /* (the box: see-through blue, with its edge) */
		int x0 = desk_band_x < desk_press_x ? desk_band_x : desk_press_x, y0 = desk_band_y < desk_press_y ? desk_band_y : desk_press_y;
		int w = abs(desk_band_x - desk_press_x), h = abs(desk_band_y - desk_press_y);
		XRenderColor fillc = {0x3000 / 2, 0x6000 / 2, 0xc000 / 2, 0x6000};
		dfillrender(s->pic, PictOpOver, &fillc, x0, y0, w, h);
		XSetForeground(desk_dpy, draw_gc(), pixel(C_SELECT));
		drect(s->pm, draw_gc(), x0, y0, w, h);
	}
}

void desk_redraw(void)
{
	if (desk_win)
		ui_damage(desk_canvas);
}

/* Windows programs' icons came in (read in the background): they take the plain ones' place */
void desk_exe_icons_arrived(void)
{
	for (int i = 0; i < desk_nitems; i++) {
		Item *it = &desk_items[i];
		if (it->kind != D_FILE || !it->exe || it->icon[0] == '#')
			continue;
		char p[PATH_MAX];
		desk_item_path(it, p, sizeof p);
		const char *key = exeicon_get(p);
		if (key)
			snprintf(it->icon, sizeof it->icon, "%s", key);
	}
	desk_redraw();
}

/* ---------- selecting ---------- */

void desk_select_none(void)
{
	for (int i = 0; i < desk_nitems; i++)
		desk_items[i].sel = 0;
}

int desk_nselected(void)
{
	int n = 0;
	for (int i = 0; i < desk_nitems; i++)
		n += desk_items[i].sel;
	return n;
}

/* the selected files' paths (the special icons left out); how many (the caller frees them: xsel_free_paths) */
int desk_selected_paths(char ***out)
{
	char **v = calloc((size_t)(desk_nitems ? desk_nitems : 1), sizeof *v);
	int n = 0;
	for (int i = 0; v && i < desk_nitems; i++)
		if (desk_items[i].sel && desk_items[i].kind == D_FILE) {
			char p[PATH_MAX + NAME_MAX + 2];
			desk_item_path(&desk_items[i], p, sizeof p);
			if ((v[n] = strdup(p)))
				n++;
		}
	*out = v;
	return n;
}

void desk_band_select(int add)
{
	int x0 = desk_band_x < desk_press_x ? desk_band_x : desk_press_x, y0 = desk_band_y < desk_press_y ? desk_band_y : desk_press_y;
	int x1 = desk_band_x < desk_press_x ? desk_press_x : desk_band_x, y1 = desk_band_y < desk_press_y ? desk_press_y : desk_band_y;
	for (int i = 0; i < desk_nitems; i++) {
		const Item *it = &desk_items[i];
		int ix = it->x + (CELL_W - ICON) / 2, iy = it->y + 2;
		int in = ix + ICON > x0 && ix < x1 && iy + ICON + 16 > y0 && iy < y1;
		desk_items[i].sel = in || (add && desk_items[i].sel);
	}
}
