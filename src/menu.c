/* Popup menus in the Windows 2000 style: the Start menu and the submenus that cascade from it.
 * Every open level is its own window; the first one holds the pointer and keyboard grabs, so all
 * pointer events arrive there and are matched against the levels by root position. */
#include "deskpad.h"
#include "effects.h"
#include "image.h"
#include "util.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define START_ITEM_H 24  /* Start menu rows */
#define ITEM_H 20        /* submenu rows */
#define SEP_H 8
#define BANNER_W 21
#define ICON_PAD 26      /* room for a 16px icon before the text */
#define ARROW_W 18       /* room for the submenu arrow after it */
#define MAX_COL_W 260    /* longer names end in "..." */
#define MAX_LEVELS 6
#define OPEN_DELAY 300   /* ms the pointer rests on an item before its submenu opens (as in Windows) */
#define FOOT_H 38        /* the Start menu's bottom row: the user's picture, Log Off, Shut Down */
#define FACE 32          /* the picture's size */

typedef struct {
	Window win;
	Surface buf;
	Surface phys;        /* (right to left: buf flipped, as it's shown) */
	const MenuItem *items;
	int n, hover;
	int on_close;        /* (the pointer's on the lit row's X) */
	int x, y, w, h;
	int banner, item_h, col_w;
	int *ix, *iy;        /* each item's place, menu-relative (columns when it's taller than the screen) */
	int *iw, *ih;        /* and size */
	int panel;           /* the Start menu in two columns: the search box over them, the user's row under */
	int top_y, body_y, body_h, foot_y, split_x, inner_w;   /* (its lines' places) */
	int parent;          /* the item in the level before that opened this one */
	int over;            /* an item's context menu, on top of the menu it was right-clicked in (as Windows has it) */
	Fx fx;               /* (its fade, or unrolling, and its shadow: Display Properties > Effects) */
} Level;

static Level lv[MAX_LEVELS];
static int nlv;
static void (*closed)(void);
static void (*context)(const MenuItem *it, int x, int y);   /* right-click on an item */
static struct { long at; int level, item; } pending = {-1, 0, 0};
static int context_from = -1, context_item;   /* (a right-click's: the level and item whose context menu comes next) */
static int swallow_release;                   /* (the click that closed a context menu: not a choice as well) */
/* the Start menu's search: what's typed, and the menu as it was to go back to */
static int (*search)(const char *query, const MenuItem **out);
static char query[128];
static const MenuItem *start_items;
static int search_x, search_y;   /* (its caret's foot, in the menu's window, the screen's pixels) */
static int start_n, start_x, start_y, start_w, start_h;

static void set_hover(int k, int i);

/* x (logical, the screen's) across level l as its items are laid out: from its right, right to left */
static int across(const Level *l, int x)
{
	return wm_rtl ? l->w - 1 - (x - l->x) : x - l->x;
}

/* what's shown of a level: its buffer, or right to left that flipped (phys, made when it's drawn) */
static const Surface *shown(const Level *l)
{
	return wm_rtl ? &l->phys : &l->buf;
}

void menu_set_search(int (*f)(const char *query, const MenuItem **out))
{
	search = f;
}

void menu_set_context(void (*f)(const MenuItem *it, int x, int y))
{
	context = f;
}

int menu_is_open(void)
{
	return nlv > 0;
}

static int row_h(const Level *l, int i)
{
	return l->items[i].separator ? SEP_H : l->item_h;
}

static int item_at(const Level *l, int x, int y)
{
	for (int i = 0; i < l->n; i++)
		if (x >= l->ix[i] && x < l->ix[i] + l->iw[i] && y >= l->iy[i] && y < l->iy[i] + l->ih[i])
			return i;
	return -1;
}

static int selectable(const MenuItem *it)
{
	return !it->separator && !it->disabled && !it->field;
}

/* on row i's X (x: within the menu) */
static int on_close_at(const Level *l, int i, int x)
{
	return i >= 0 && l->items[i].close && selectable(&l->items[i]) && x >= l->ix[i] + l->iw[i] - ARROW_W;
}

/* the context menu open on top (its level, with its own submenus above it), or -1 */
static int over_level(void)
{
	for (int k = nlv - 1; k > 0; k--)
		if (lv[k].over)
			return k;
	return -1;
}

/* the deepest level under a root position, or -1 */
static int level_at(int x, int y)
{
	for (int k = nlv - 1; k >= 0; k--)
		if (x >= lv[k].x && x < lv[k].x + lv[k].w && y >= lv[k].y && y < lv[k].y + lv[k].h)
			return k;
	return -1;
}

/* the item's theme icon when it has one, else the stand-in for its kind */
void menu_draw_icon(const MenuItem *it, Surface *s, int x, int y)
{
	Picture p = it->icon_pic ? it->icon_pic : it->icon_name ? icons_lookup(it->icon_name, 16) : 0;
	if (p)
		icons_draw(s, p, x, y, 16);
	else if (it->icon == MENU_ICON_FOLDER)
		icons_show(s, "folder", x, y, 16);
	else if (it->icon == MENU_ICON_APP)
		icons_show(s, "application-x-executable", x, y, 16);
}

/* the user's picture (~/.face), for the Start menu's bottom row: read once each time the menu opens */
static Pixmap face_pm;
static Picture face_pic;   /* (right to left: laid in flipped, so it comes out the right way round) */
static int face_ok;

static void face_load(void)
{
	if (!face_pm) {
		face_pm = XCreatePixmap(dpy, root, (unsigned)wm_px(FACE), (unsigned)wm_px(FACE), (unsigned)DefaultDepth(dpy, screen));
		face_pic = XRenderCreatePicture(dpy, face_pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen)), 0, NULL);
	}
	face_ok = 0;
	draw_at(0, 0, wm_pct);   /* (logical, as the menu is drawn) */
	const char *home = getenv("HOME");
	char path[1024];
	Image img;
	for (int k = 0; k < 2 && !face_ok; k++) {
		snprintf(path, sizeof path, "%s/%s", home ? home : "", k ? ".face.icon" : ".face");
		if (image_load(path, &img) == 0) {
			draw_scratch_begin();
			fill(face_pm, 0, 0, FACE, FACE, C_WINDOW);
			draw_scratch_end();
			image_draw(dpy, face_pm, &img, FIT_FILL, 0, 0, FACE, FACE);
			free(img.px);
			face_ok = 1;
		}
	}
	draw_at_end();
}

static void draw_face(Level *l, int x, int y)
{
	Pixmap pm = l->buf.pm;
	fill(pm, x, y, FACE + 4, FACE + 4, C_FACE);
	bevel(pm, x, y, FACE + 4, FACE + 4, BEVEL_SUNKEN);
	if (face_ok && l->buf.mirror)
		draw_flipped(&l->buf, face_pic, dpX(x + 2), dpY(y + 2), dpx(FACE), dpx(FACE));
	else if (face_ok)
		dcopy(face_pm, pm, draw_gc(), 0, 0, FACE, FACE, x + 2, y + 2);
	else {
		fill(pm, x + 2, y + 2, FACE, FACE, (RGB){166, 202, 240});
		Picture p = icons_lookup("user-info", FACE);
		if (p)
			icons_draw(&l->buf, p, x + 2, y + 2, FACE);
	}
}

/* one row, into the level's buffer (its background first: it may have been lit before) */
static void draw_item(Level *l, int i)
{
	Pixmap pm = l->buf.pm;
	const MenuItem *it = &l->items[i];
	int x = l->ix[i], y = l->iy[i], cw = l->iw[i], rh = l->ih[i];
	if (it->separator) {
		line(pm, x + 1, y + 3, x + cw - 2, y + 3, C_SHADOW);
		line(pm, x + 1, y + 4, x + cw - 2, y + 4, C_HILIGHT);
		return;
	}
	if (it->field) {   /* the search box: sunken, white, what's typed and the caret after it */
		fill(pm, x, y, cw, rh, C_FACE);
		int bx = x + 4, by = y + 2, bw = cw - 8, bh = rh - 4;
		fill(pm, bx, by, bw, bh, C_WINDOW);
		bevel(pm, bx, by, bw, bh, BEVEL_SUNKEN);
		menu_draw_icon(it, &l->buf, bx + 3, by + (bh - 16) / 2);
		int baseline = by + (bh - font_height(font)) / 2 + font_ascent(font), tx = bx + 22;
		const char *t = it->label;
		int tw = font_width(font, t, -1), room = bw - 22 - 6;
		search_y = dpY(by + bh);
		while (*t && tw > room) {   /* (a long one: its end shown) */
			t++;
			while ((*t & 0xc0) == 0x80)
				t++;
			tw = font_width(font, t, -1);
		}
		if (l->buf.mirror) {   /* (right to left: what's typed drawn the right way round, then laid in flipped, as
			                      the toolkit's edit boxes are; from the right when it's typed right to left) */
			static Surface field;
			int fw = room + 4, fh = bh - 4, rtl = font_text_rtl(*t ? t : it->hint ? it->hint : "", -1);
			surface_ensure(&field, fw, fh);
			field.mirror = 0;
			draw_scratch_begin();
			fill(field.pm, 0, 0, fw, fh, C_WINDOW);
			int fb = baseline - by - 2, at = rtl ? fw - 2 - tw : 0;
			if (!*t && it->hint) {
				int hw = font_width(font, it->hint, -1);
				font_draw_fit(font, &field, rtl && hw < room - 2 ? fw - 4 - hw : 2, fb, room - 2, C_GRAYTEXT, it->hint);
			}
			font_draw(font, &field, at, fb, C_TEXT, t, -1);
			fill(field.pm, rtl ? at - 1 : tw + 1, 1, 1, bh - 6, C_TEXT);
			search_x = wm_px(l->w) - dpX(tx) - dpx(fw) + dpx(rtl ? at : tw + 1);
			draw_scratch_end();
			draw_flipped(&l->buf, field.pic, dpX(tx), dpY(by + 2), dpx(fw), dpx(fh));
			return;
		}
		if (!*t && it->hint)   /* (nothing typed: what it's for, in gray) */
			font_draw_fit(font, &l->buf, tx + 2, baseline, room - 2, C_GRAYTEXT, it->hint);
		font_draw(font, &l->buf, tx, baseline, C_TEXT, t, -1);
		fill(pm, tx + tw + 1, by + 3, 1, bh - 6, C_TEXT);
		search_x = dpX(tx + tw + 1);
		return;
	}
	int hot = i == l->hover && !it->disabled;
	fill(pm, x, y, cw, rh, hot ? C_SELECT : C_FACE);
	int icon_x = x + 4, pad = ICON_PAD;
	if (it->face) {   /* the user's picture, the name beside it */
		draw_face(l, x + 2, y + (rh - FACE - 4) / 2);
		icon_x = -1, pad = FACE + 4 + 8;
	}
	if (icon_x >= 0)
		menu_draw_icon(it, &l->buf, icon_x, y + (rh - 16) / 2);
	RGB tc = hot ? C_SELTEXT : it->disabled ? C_GRAYTEXT : C_TEXT;
	if (it->checked) {   /* Windows' check mark: 7x7, three pixels thick */
		int cx = x + 8, cy = y + rh / 2 - 3;
		for (int k = 0; k < 7; k++) {
			int dy = k < 3 ? k + 2 : 6 - k;   /* (down to the bottom, then up) */
			line(pm, cx + k, cy + dy, cx + k, cy + dy + 2, tc);
		}
	}
	BFont *f = it->bold || it->face ? font_menu_bold : font_menu;   /* (Appearance > Advanced's Menu) */
	int baseline = y + (rh - font_height(f)) / 2 + font_ascent(f);
	int kw = it->keys ? font_width(font_menu, it->keys, -1) : 0;
	int aw = !l->panel || it->sub || it->close ? ARROW_W : 6;   /* (the arrow's room, where there's one) */
	int tx = x + pad, tw = cw - pad - aw - (kw ? kw + 16 : 0);
	int kx = x + cw - aw - kw;
	if (it->disabled && !hot) {   /* engraved gray text */
		font_draw_fit(f, &l->buf, tx + 1, baseline + 1, tw, C_HILIGHT, it->label);
		if (kw)
			font_draw(font_menu, &l->buf, kx + 1, baseline + 1, C_HILIGHT, it->keys, -1);
	}
	font_draw_fit(f, &l->buf, tx, baseline, tw, tc, it->label);
	if (kw)
		font_draw(font_menu, &l->buf, kx, baseline, tc, it->keys, -1);
	if (it->close && !it->disabled && (!it->pin || it->pin == 2 || hot)) {
		/* its X (or pin), where the arrow would go: a button under the pointer */
		int bx = x + cw - ARROW_W + 1, by = y + (rh - 14) / 2;
		RGB c = tc;
		if (hot && l->on_close) {
			fill(pm, bx, by, 16, 14, C_FACE);
			bevel(pm, bx, by, 16, 14, BEVEL_RAISED);
			c = C_TEXT;
		}
		if (it->pin) {   /* a pushpin: its head, its body, its point */
			fill(pm, bx + 5, by + 2, 6, 1, c);
			fill(pm, bx + 6, by + 3, 4, 4, c);
			fill(pm, bx + 4, by + 7, 8, 1, c);
			fill(pm, bx + 7, by + 8, 2, 4, c);
		} else
			for (int k = 0; k < 7; k++) {   /* (the title bar's X: 8 by 7, two pixels thick) */
				fill(pm, bx + 4 + k, by + 3 + k, 2, 1, c);
				fill(pm, bx + 10 - k, by + 3 + k, 2, 1, c);
			}
	}
	if (it->sub) {   /* the submenu arrow: a small solid triangle pointing right */
		RGB c = hot ? C_SELTEXT : it->disabled ? C_GRAYTEXT : C_TEXT;
		int ax = x + cw - 12, ay = y + rh / 2;
		for (int k = 0; k < 4; k++)
			line(pm, ax + k, ay - 3 + k, ax + k, ay + 3 - k, c);
	}
}

/* the banner's words, up its side as Windows 2000 had "Windows 2000 Professional": drawn once, white on
 * black, then laid on the banner turned a quarter (XRender turns the picture; its colors, used as
 * per-channel alpha, keep the edges smooth) */
static Surface banner_txt;
static Picture banner_mask;
static int banner_w, banner_h;   /* (the words' length and height, before turning) */

static void banner_text(Level *l)
{
	if (!banner_mask) {
		BFont *f = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=16:bold");
		if (!f)
			f = font_bold;
		const char *t = "Deskpad";
		banner_w = font_width(f, t, -1) + 2;
		banner_h = font_height(f);
		if (banner_h > BANNER_W)
			banner_h = BANNER_W;
		surface_ensure(&banner_txt, banner_w, banner_h);
		fill(banner_txt.pm, 0, 0, banner_w, banner_h, (RGB){0, 0, 0});
		font_draw(f, &banner_txt, 1, font_ascent(f) - (font_height(f) - banner_h) / 2, (RGB){255, 255, 255}, t, -1);
		XRenderPictureAttributes pa = {.component_alpha = True};
		banner_mask = XRenderCreatePicture(dpy, banner_txt.pm,
		                                   XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen)), CPComponentAlpha, &pa);
		/* (the destination's (u, v) reads the words at (w - v, u): a quarter turn, reading upwards; right to left at
		   (w - v, h - u), turned and flipped across, so the menu's flip to the screen leaves them readable) */
		XTransform m = {{{XDoubleToFixed(0), XDoubleToFixed(-1), XDoubleToFixed(dpx(banner_w))},
		                 {XDoubleToFixed(wm_rtl ? -1 : 1), XDoubleToFixed(0), XDoubleToFixed(wm_rtl ? dpx(banner_h) : 0)},
		                 {XDoubleToFixed(0), XDoubleToFixed(0), XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy, banner_mask, &m);
		if (f != font_bold)
			font_close(f);
	}
	int h = banner_w < l->h - 12 ? banner_w : l->h - 12;   /* (logical; the words' picture is the screen's pixels) */
	XRenderComposite(dpy, PictOpOver, solid_picture((RGB){255, 255, 255}), banner_mask, l->buf.pic, 0, 0,
	                 0, dpx(banner_w) - dpx(h), dpX(3 + (BANNER_W - banner_h) / 2), dpY(l->h - 6 - h), (unsigned)dpx(banner_h),
	                 (unsigned)dpx(h));
}

/* (into its buffer, not onto the screen) */
static void draw_level(Level *l)
{
	draw_at(0, 0, wm_pct);   /* (the menus are drawn and laid out in logical pixels: the text size's) */
	surface_ensure(&l->buf, l->w, l->h);
	l->buf.mirror = wm_rtl;   /* (right to left: drawn as usual, its text flipped, the whole flipped to the screen) */
	Pixmap pm = l->buf.pm;
	fill(pm, 0, 0, l->w, l->h, C_FACE);
	bevel(pm, 0, 0, l->w, l->h, BEVEL_WINDOW);
	if (l->banner)   /* the side banner: dark at the top, the caption blue at the bottom */
	{
		gradient(&l->buf, 3, 3, BANNER_W, l->h - 6, (RGB){0, 0, 0}, C_ACTIVE1, 1);
		banner_text(l);
	}
	if (l->panel) {   /* etched lines: under the search box, between the columns, over the bottom row */
		int left = 3 + BANNER_W, right = left + l->inner_w;
		if (l->top_y) {
			line(pm, left + 2, l->top_y, right - 3, l->top_y, C_SHADOW);
			line(pm, left + 2, l->top_y + 1, right - 3, l->top_y + 1, C_HILIGHT);
		}
		if (l->split_x) {
			line(pm, l->split_x, l->body_y + 2, l->split_x, l->body_y + l->body_h - 3, C_SHADOW);
			line(pm, l->split_x + 1, l->body_y + 2, l->split_x + 1, l->body_y + l->body_h - 3, C_HILIGHT);
		}
		if (l->foot_y) {
			line(pm, left + 2, l->foot_y - 3, right - 3, l->foot_y - 3, C_SHADOW);
			line(pm, left + 2, l->foot_y - 2, right - 3, l->foot_y - 2, C_HILIGHT);
		}
	}
	for (int i = 0; i < l->n; i++)
		draw_item(l, i);
	if (wm_rtl) {   /* (flipped into a second picture, the one shown) */
		surface_ensure(&l->phys, l->w, l->h);
		draw_flipped(&l->phys, l->buf.pic, 0, 0, wm_px(l->w), wm_px(l->h));
	}
	draw_at_end();
}

static void draw(Level *l)
{
	draw_level(l);
	fx_present(&l->fx, l->win, shown(l)->pic, draw_gc(), shown(l)->pm);
}

/* only that row, onto the screen */
static void redraw_item(Level *l, int i)
{
	if (i < 0 || i >= l->n)
		return;
	draw_at(0, 0, wm_pct);
	draw_item(l, i);
	if (wm_rtl) {   /* (its row flipped into what's shown, as far from the right as it's drawn from the left) */
		int sx = dpx(l->ix[i]), w = dpw(l->ix[i], l->iw[i]), y = dpx(l->iy[i]), h = dpw(l->iy[i], l->ih[i]);
		int px = wm_px(l->w) - sx - w;
		draw_flipped_part(&l->phys, l->buf.pic, sx, y, px, y, w, h);
		if (!fx_animating(&l->fx))
			XCopyArea(dpy, l->phys.pm, l->win, draw_gc(), px, y, (unsigned)w, (unsigned)h, px, y);
	} else if (!fx_animating(&l->fx))   /* (else the next frame of its fade shows it) */
		dcopy(l->buf.pm, l->win, draw_gc(), l->ix[i], l->iy[i], l->iw[i], l->ih[i], l->ix[i], l->iy[i]);
	draw_at_end();
}

static void free_rows(Level *l)
{
	free(l->ix);
	free(l->iy);
	free(l->iw);
	free(l->ih);
	l->ix = l->iy = l->iw = l->ih = NULL;
}

static void close_from(int k)
{
	while (nlv > k) {
		Level *l = &lv[--nlv];
		typing_end(l->win);
		clients_uncovering(1);
		fx_close(&l->fx);
		XDestroyWindow(dpy, l->win);
		clients_uncovering(0);
		switcher_uncovered();
		surface_free(&l->buf);
		surface_free(&l->phys);
		free_rows(l);
		memset(l, 0, sizeof *l);
	}
	if (pending.level >= k)
		pending.at = -1;
}

/* the Start menu in two columns (its items say which: MenuItem.column): the search box across the top, the
 * programs on the left and the places on the right with an etched line between, and the user's row along the
 * bottom (the picture and name at the left, Log Off and Shut Down at the right) */
static int text_w(const MenuItem *it)
{
	return it->separator ? 0 : font_width(it->bold || it->face ? font_menu_bold : font_menu, it->label, -1);
}

static void panel_layout(Level *l)
{
	const MenuItem *items = l->items;
	int n = l->n, ih = l->item_h, cw[2] = {196, 168};
	for (int i = 0; i < n; i++)
		if (items[i].column == 0 || items[i].column == 1) {
			int w = ICON_PAD + text_w(&items[i]) + (items[i].sub ? ARROW_W : 6) + 8;
			if (w > MAX_COL_W)
				w = MAX_COL_W;
			if (w > cw[items[i].column])
				cw[items[i].column] = w;
		}
	int has_right = 0, has_top = 0, has_foot = 0, foot_w = 0;
	for (int i = 0; i < n; i++) {
		has_right |= items[i].column == 1, has_top |= items[i].column == 3, has_foot |= items[i].column == 2;
		if (items[i].column == 2)
			foot_w += (items[i].face ? FACE + 4 + 8 : ICON_PAD) + text_w(&items[i]) + 12;
	}
	if (!has_right)
		cw[1] = 0;
	int left = 3 + BANNER_W, inner = cw[0] + (has_right ? 6 + cw[1] : 0);
	if (inner < foot_w + 8)   /* (the bottom row whole) */
		cw[0] += foot_w + 8 - inner, inner = foot_w + 8;
	if (start_w > left + inner + 3)   /* (searching: no narrower than the menu was) */
		cw[0] += start_w - (left + inner + 3), inner = start_w - left - 3;
	l->inner_w = inner;
	l->col_w = cw[0];
	int y = 3;
	if (has_top) {   /* the search box */
		for (int i = 0; i < n; i++)
			if (items[i].column == 3)
				l->ix[i] = left, l->iy[i] = y + 2, l->iw[i] = inner, l->ih[i] = ih;
		y += ih + 6;
		l->top_y = y - 3;
		y += 1;
	}
	l->body_y = y;
	/* each column: what's at its top, then what's pushed to its foot */
	int top_h[2] = {0, 0}, foot_h[2] = {0, 0};
	for (int c = 0; c < 2; c++) {
		int down = 0;
		for (int i = 0; i < n; i++)
			if (items[i].column == c) {
				down |= items[i].push_down;
				int h = items[i].separator ? SEP_H : ih;
				if (down)
					foot_h[c] += h;
				else
					top_h[c] += h;
			}
	}
	int body = top_h[0] + foot_h[0];
	if (top_h[1] + foot_h[1] > body)
		body = top_h[1] + foot_h[1];
	body += 4;
	int min_h = start_h - (y + (has_foot ? FOOT_H + 4 : 0) + 3);
	if (body < min_h)   /* (searching: no shorter than the menu was) */
		body = min_h;
	l->body_h = body;
	for (int c = 0; c < 2; c++) {
		int x = c ? left + cw[0] + 6 : left, ty = y + 2, by = y + body - 2 - foot_h[c], down = 0;
		for (int i = 0; i < n; i++)
			if (items[i].column == c) {
				down |= items[i].push_down;
				int h = items[i].separator ? SEP_H : ih;
				l->ix[i] = x, l->iw[i] = cw[c], l->ih[i] = h;
				if (down)
					l->iy[i] = by, by += h;
				else
					l->iy[i] = ty, ty += h;
			}
	}
	l->split_x = has_right ? left + cw[0] + 2 : 0;
	y += body;
	if (has_foot) {   /* the bottom row: the picture first, the rest to the right */
		y += 4;
		l->foot_y = y;
		int fx = left + 2, rx = left + inner - 2;
		for (int i = n - 1; i >= 0; i--)
			if (items[i].column == 2 && !items[i].face) {
				int w = ICON_PAD + text_w(&items[i]) + 12;
				rx -= w;
				l->ix[i] = rx, l->iy[i] = y + (FOOT_H - ih) / 2, l->iw[i] = w, l->ih[i] = ih;
			}
		for (int i = 0; i < n; i++)
			if (items[i].column == 2 && items[i].face) {
				int w = FACE + 4 + 8 + text_w(&items[i]) + 12;
				if (fx + w > rx - 4)
					w = rx - 4 - fx;
				l->ix[i] = fx, l->iy[i] = y + 1, l->iw[i] = w, l->ih[i] = FOOT_H - 2;
				fx += w;
			}
		y += FOOT_H;
	}
	l->w = left + inner + 3;
	l->h = y + 3;
}

enum { KIND_START, KIND_SUB, KIND_POPUP };

/* where a level can be (logical, the screen's): the monitor a popup's asked for on, or the menu it's a submenu of is on; the
   Start menu, the whole screen, as the taskbar is along all of it */
static void room_for(int kind, int x, int y, int *x0, int *y0, int *x1, int *y1)
{
	int mx = 0, my = 0, mw = sw, mh = sh;
	if (kind == KIND_SUB)
		x = lv[nlv - 1].x + lv[nlv - 1].w / 2, y = lv[nlv - 1].y + lv[nlv - 1].h / 2;
	if (kind != KIND_START)
		monitor_rect(monitor_at(wm_px(x), wm_px(y)), &mx, &my, &mw, &mh);
	*x0 = wm_lg(mx), *y0 = wm_lg(my), *x1 = wm_lg(mx + mw), *y1 = wm_lg(my + mh);
}

/* lay a level out: the Start menu with its bottom-left (Start being at the top: its top-left) at (x, y); a submenu beside its parent at height y; a popup with
 * its top-left at (x, y) */
static int lay_out(Level *l, const MenuItem *items, int n, int x, int y, int kind, int parent)
{
	memset(l, 0, sizeof *l);
	l->items = items;
	l->n = n;
	l->hover = -1;
	l->parent = parent;
	int is_start = kind == KIND_START, x0, y0, x1, y1;
	room_for(kind, x, y, &x0, &y0, &x1, &y1);
	l->banner = is_start;
	int fh = font_height(font_menu) + (is_start ? 11 : 7);   /* (rows as tall as the menus' font asks, at least these) */
	l->item_h = is_start ? (fh > START_ITEM_H ? fh : START_ITEM_H) : (fh > ITEM_H ? fh : ITEM_H);
	l->ix = malloc((size_t)n * sizeof *l->ix);
	l->iy = malloc((size_t)n * sizeof *l->iy);
	l->iw = malloc((size_t)n * sizeof *l->iw);
	l->ih = malloc((size_t)n * sizeof *l->ih);
	if (!l->ix || !l->iy || !l->iw || !l->ih) {
		free_rows(l);
		return 0;
	}
	for (int i = 0; is_start && i < n && !l->panel; i++)
		l->panel = items[i].column != 0;
	if (l->panel)
		panel_layout(l);
	else {
	int textw = 0;
	for (int i = 0; i < n; i++)
		if (!items[i].separator) {
			int w = font_width(items[i].bold ? font_menu_bold : font_menu, items[i].label, -1);
			if (items[i].keys)   /* (its shortcut after it, a gap between) */
				w += 16 + font_width(font_menu, items[i].keys, -1);
			if (w > textw)
				textw = w;
		}
	l->col_w = ICON_PAD + textw + ARROW_W + 8;
	if (l->col_w > MAX_COL_W)
		l->col_w = MAX_COL_W;
	if (l->col_w < (is_start ? 134 : 100))
		l->col_w = is_start ? 134 : 100;
	if (is_start && start_w > l->col_w)   /* (searching: no narrower than the menu was) */
		l->col_w = start_w;
	/* rows top to bottom; a list taller than the monitor continues in another column (as Windows did) */
	int left = 3 + (l->banner ? BANNER_W : 0), limit = y1 - y0 - 3, cx = left, cy = 3, cols = 1, tallest = 3;
	for (int i = 0; i < n; i++) {
		if (cy + row_h(l, i) > limit && cy > 3) {
			cx += l->col_w;
			cy = 3;
			cols++;
		}
		l->ix[i] = cx;
		l->iy[i] = cy;
		cy += row_h(l, i);
		if (cy > tallest)
			tallest = cy;
	}
	l->w = left + cols * l->col_w + 3;
	l->h = tallest + 3;
	for (int i = 0; i < n; i++)
		l->iw[i] = l->col_w, l->ih[i] = row_h(l, i);
	if (is_start && start_h > l->h) {   /* (searching: no shorter either, the banner whole; the rows down by the
		                                   search box, the room left above them) */
		for (int i = 0; i < n; i++)
			l->iy[i] += start_h - l->h;
		l->h = start_h;
	}
	}
	if (is_start) {
		l->x = wm_rtl ? x - l->w : x;   /* (right to left: x is its right corner) */
		l->y = settings.tb_edge == EDGE_BOTTOM ? y - l->h : y;   /* (from the bottom up; Start being at the top, from there down) */
		/* (beside a taskbar down a side, not over it) */
		int first = settings.tb_edge == EDGE_LEFT ? L_TASKBAR_SIDE_W : 0;
		int end = wm_lg(settings.tb_edge == EDGE_RIGHT ? sw - TASKBAR_SIDE_W : sw);
		if (l->x + l->w > end)
			l->x = end - l->w;
		if (l->x < first)
			l->x = first;
	} else if (kind == KIND_POPUP) {   /* down and right of the pointer; up or left when that's off screen */
		if (wm_rtl) {   /* (right to left: down and left of it, x where its right edge goes; right when that's off) */
			l->x = x - l->w < x0 ? x : x - l->w;
			if (l->x + l->w > x1)
				l->x = x1 - l->w;
		} else
			l->x = x + l->w > x1 ? x - l->w : x;
		l->y = y + l->h > y1 ? y - l->h : y;
	} else {   /* a submenu: beside its parent (left to right, at its right; mirrored, at its left), the other side
		      when there's no room, and kept above the taskbar when it fits */
		const Level *p = &lv[nlv - 1];
		if (wm_rtl) {
			l->x = p->x - l->w + 3;
			if (l->x < x0)
				l->x = p->x + p->w - 3;
			if (l->x + l->w > x1)
				l->x = x1 - l->w;
		} else {
			l->x = p->x + p->w - 3;
			if (l->x + l->w > x1)
				l->x = p->x - l->w + 3;
		}
		l->y = y - 3;
		int bottom = y1 - L_TASKBAR_H;
		if (l->h > bottom - y0)
			bottom = y1;
		if (l->y + l->h > bottom)
			l->y = bottom - l->h;
	}
	if (l->x < x0)
		l->x = x0;
	if (l->y < y0)
		l->y = y0;
	return 1;
}

/* a level laid out and put on the screen */
static int open_level(const MenuItem *items, int n, int x, int y, int kind, int parent)
{
	if (nlv == MAX_LEVELS || n <= 0)
		return 0;
	Level *l = &lv[nlv];
	if (!lay_out(l, items, n, x, y, kind, parent))
		return 0;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.save_under = True;
	a.event_mask = ExposureMask;
	/* (its window, and the effects, in the screen's pixels) */
	l->win = XCreateWindow(dpy, root, wm_px(l->x), wm_px(l->y), (unsigned)wm_px(l->w), (unsigned)wm_px(l->h), 0,
	                       CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWSaveUnder | CWEventMask, &a);
	fx_open(&l->fx, dpy, l->win, wm_px(l->x), wm_px(l->y), wm_px(l->w), wm_px(l->h), kind == KIND_START);   /* (the screen under it, before it's there) */
	XMapRaised(dpy, l->win);
	nlv++;
	draw(l);
	return 1;
}

/* level k now shows item i: close what was open past it, and open i's submenu if it has one */
static void show_item(int k, int i)
{
	pending.at = -1;
	Level *l = &lv[k];
	if (nlv > k + 1 && lv[k + 1].parent == i)
		return;   /* already open */
	close_from(k + 1);
	if (i >= 0 && l->items[i].sub && selectable(&l->items[i]))
		open_level(l->items[i].sub, l->items[i].nsub, 0, l->y + l->iy[i], KIND_SUB, i);
}

/* clicks anywhere else close the menu; keys go to it */
static void grab(void)
{
	XGrabPointer(dpy, lv[0].win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	XGrabKeyboard(dpy, lv[0].win, False, GrabModeAsync, GrabModeAsync, CurrentTime);
}

void menu_open(const MenuItem *list, int n, int x, int y, void (*on_close)(void))
{
	x = wm_lx(x), y = wm_lx(y);   /* (the screen's: logical, as the menus are laid out) */
	menu_close();
	closed = on_close;
	query[0] = 0;
	start_items = list, start_n = n, start_x = x, start_y = y, start_w = start_h = 0;
	face_load();
	if (!open_level(list, n, x, y, KIND_START, -1))
		return;
	start_w = lv[0].panel ? lv[0].w : lv[0].col_w, start_h = lv[0].h;
	grab();
}

/* the Start menu again with other items (what's found, or what it had): the same window, laid out anew */
static void start_show(const MenuItem *items, int n)
{
	if (!nlv || n <= 0)
		return;
	close_from(1);
	Level *l = &lv[0], is;
	if (!lay_out(&is, items, n, start_x, start_y, KIND_START, -1)) {
		menu_close();
		return;
	}
	int same = is.x == l->x && is.y == l->y && is.w == l->w && is.h == l->h;
	is.win = l->win, is.buf = l->buf, is.phys = l->phys, is.fx = l->fx;
	free_rows(l);
	*l = is;
	pending.at = -1;
	if (same)
		draw(l);
	else {
		draw_level(l);
		clients_uncovering(1);
		fx_move(&l->fx, wm_px(l->x), wm_px(l->y), wm_px(l->w), wm_px(l->h), draw_gc(), shown(l)->pm);
		clients_uncovering(0);
		switcher_uncovered();
	}
	for (int i = 0; *query && i < n; i++)   /* (the first found lit: Enter opens it) */
		if (selectable(&items[i])) {
			set_hover(0, i);
			break;
		}
}

static void search_now(void)
{
	const MenuItem *items = NULL;
	int n = *query && search ? search(query, &items) : 0;
	if (n > 0)
		start_show(items, n);
	else
		start_show(start_items, start_n);
}

void menu_popup(const MenuItem *list, int n, int x, int y)
{
	x = wm_lx(x), y = wm_lx(y);   /* (the screen's: logical, as the menus are laid out) */
	if (context_from >= 0 && context_from < nlv) {   /* a right-clicked item's: on top of its menu, which stays */
		int k = context_from;
		close_from(k + 1);
		pending.at = -1;
		if (open_level(list, n, x, y, KIND_POPUP, context_item))
			lv[nlv - 1].over = 1;
		return;
	}
	menu_close();
	start_items = NULL;   /* (not the Start menu: nothing's searched) */
	if (!open_level(list, n, x, y, KIND_POPUP, -1))
		return;
	grab();
}

void menu_close(void)
{
	if (!nlv)
		return;
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	close_from(0);
	start_items = NULL;
	query[0] = 0;
	if (closed) {
		void (*f)(void) = closed;
		closed = NULL;
		f();
	}
}

static void choose(int k, int i)
{
	const MenuItem *it = &lv[k].items[i];
	if (!selectable(it))
		return;
	if (it->sub) {   /* a click on a folder opens it straight away */
		show_item(k, i);
		return;
	}
	MenuItem copy = *it;   /* (its array may be a popup's, rebuilt by the next one) */
	menu_close();
	if (copy.command)
		spawn(copy.command);
	if (copy.action)
		copy.action(&copy);
}

static void set_hover(int k, int i);

/* a row's X clicked (or what stands for it): its owner closes what the row is; the menu stays for the others,
   unless none is left */
static void close_item(int k, int i)
{
	Level *l = &lv[k];
	const MenuItem *it = &l->items[i];
	if (!it->close || !selectable(it))
		return;
	const MenuItem *items = l->items;
	it->close(it);
	if (nlv <= k || l->items != items)
		return;   /* (the owner closed the menu, or opened another) */
	int left = 0;
	for (int j = 0; j < l->n; j++)
		left |= l->items[j].close && selectable(&l->items[j]);
	if (!left) {
		menu_close();
		return;
	}
	l->on_close = 0;
	if (l->hover == i)
		l->hover = -1;
	redraw_item(l, i);
}

static void set_hover(int k, int i)   /* (the two rows that change, not the whole menu) */
{
	int old = lv[k].hover;
	if (old != i) {
		lv[k].hover = i;
		redraw_item(&lv[k], old);
		redraw_item(&lv[k], i);
	}
}

static void move_hover(int dir)
{
	Level *l = &lv[nlv - 1];
	int i = l->hover < 0 && dir < 0 ? 0 : l->hover;   /* (from none: up is to the last) */
	for (int k = 0; k < l->n; k++) {
		i = (i + dir + l->n) % l->n;
		if (selectable(&l->items[i]))
			break;
	}
	if (i >= 0 && selectable(&l->items[i]))
		set_hover(nlv - 1, i);
}

/* runs a submenu change that has waited its delay; returns ms until one is due, or -1 */
int menu_tick(void)
{
	int next = fx_tick();
	for (int k = 0; k < nlv; k++)   /* (the levels fading in: their next frame) */
		if (fx_animating(&lv[k].fx)) {
			int t = fx_present(&lv[k].fx, lv[k].win, shown(&lv[k])->pic, draw_gc(), shown(&lv[k])->pm);
			if (t >= 0 && (next < 0 || t < next))
				next = t;
		}
	if (pending.at < 0)
		return next;
	long left = pending.at - now_ms();
	if (left > 0)
		return next >= 0 && next < left ? next : (int)left;
	pending.at = -1;
	if (pending.level < nlv)
		show_item(pending.level, pending.item);
	return next;
}

/* the pointer moved: what's under it lit, and its submenu on the way */
static void on_motion(const XMotionEvent *e)
{
	int x = wm_lx(e->x_root), y = wm_lx(e->y_root);   /* (logical) */
	int k = level_at(x, y);
	if (k < 0 || k < over_level())
		return;   /* (a context menu open: the menus under it stay as they are) */
	int i = item_at(&lv[k], across(&lv[k], x), y - lv[k].y);
	if (i >= 0 && !selectable(&lv[k].items[i]))
		i = -1;
	int open_child = nlv > k + 1 ? lv[k + 1].parent : -1;
	/* a change waiting on another level is moot now that the pointer is here (into the open
	 * submenu, or back to its parent) */
	if (pending.at >= 0 && pending.level != k)
		pending.at = -1;
	/* off the items (the edge, a separator) with a submenu open or about to open: what's lit stays lit (the item
	   on the way to its submenu, or the one the pointer moved on to), not back to the open submenu's item */
	int waiting = pending.at >= 0 && pending.level == k;
	int keep = open_child < 0 && !waiting ? -1 : lv[k].hover >= 0 ? lv[k].hover : waiting ? pending.item : open_child;
	int over = on_close_at(&lv[k], i, across(&lv[k], x)), same = lv[k].hover == (i >= 0 ? i : keep);
	if (over != lv[k].on_close) {
		lv[k].on_close = over;
		if (same)
			redraw_item(&lv[k], lv[k].hover);
	}
	set_hover(k, i >= 0 ? i : keep);
	for (int p = k; p > 0; p--)   /* the path to here stays lit */
		set_hover(p - 1, lv[p].parent);
	if (i >= 0 && i != open_child && (lv[k].items[i].sub || open_child >= 0)) {
		/* another item: its submenu opens (or the open one closes) once the pointer rests */
		if (pending.at < 0 || pending.level != k || pending.item != i) {
			pending.at = now_ms() + OPEN_DELAY;
			pending.level = k;
			pending.item = i;
		}
	} else if (pending.at >= 0 && i >= 0) {
		pending.at = -1;   /* back on the open path: nothing changes */
	}
}

static void on_press(const XButtonEvent *e)
{
	int k = level_at(wm_lx(e->x_root), wm_lx(e->y_root));
	swallow_release = 0;
	if (k < 0)
		menu_close();   /* outside: close (and the click on Start doesn't reopen it) */
	else if (k < over_level()) {   /* beside a context menu, on its menu: just the context menu closes */
		close_from(over_level());
		swallow_release = 1;
	}
}

/* a right-click on an item: its owner's context menu, on top of this one (menu_popup, called from f, sees context_from),
   as Windows has it; choosing from it closes them all */
static void open_context(int k, int i, int x, int y)
{
	if (!context || (!lv[k].items[i].data && !lv[k].items[i].ctx))
		return;   /* (nothing to offer for All Programs' folders and the like: a right-click does nothing) */
	MenuItem it = lv[k].items[i];
	set_hover(k, i);
	context_from = k, context_item = i;
	context(&it, wm_px(x), wm_px(y));   /* (where: the screen's) */
	context_from = -1;
}

static void on_release(const XButtonEvent *e)
{
	int x = wm_lx(e->x_root), y = wm_lx(e->y_root);
	int k = level_at(x, y);
	if (e->button > Button3)   /* (the wheel, turned over it: nothing's chosen) */
		return;
	if (swallow_release) {
		swallow_release = 0;
		return;
	}
	if (k < 0)
		return;
	int i = item_at(&lv[k], across(&lv[k], x), y - lv[k].y);
	if (i >= 0 && e->button == Button3)
		open_context(k, i, x, y);
	else if (i >= 0 && lv[k].items[i].close &&
	         (on_close_at(&lv[k], i, across(&lv[k], x)) || e->button == Button2))
		close_item(k, i);   /* (its X, or a middle-click as on a browser's tab) */
	else if (i >= 0)
		choose(k, i);
}

/* typing with the Start menu open: a search (as Windows has had since Vista). 0: this key isn't one of its */
static int search_key(const Typed *t)
{
	KeySym ks = t->sym;
	size_t ql = strlen(query);
	if (ks == XK_BackSpace && ql) {
		do
			ql--;
		while (ql && (query[ql] & 0xc0) == 0x80);
		query[ql] = 0;
		search_now();
		return 1;
	}
	if (ks == XK_Escape && ql) {   /* (the search cleared: the menu as it was) */
		query[0] = 0;
		search_now();
		return 1;
	}
	if (t->n > 0 && (unsigned char)t->text[0] >= 0x20 && t->text[0] != 0x7f && ql + (size_t)t->n < sizeof query) {
		memcpy(query + ql, t->text, (size_t)t->n + 1);
		search_now();
		return 1;
	}
	return 0;
}

/* Left and Right in a menu of two columns: across to the other one's nearest row */
static void hover_across(const Level *l, KeySym sym)
{
	int i0 = l->hover;
	int from = i0 >= 0 ? l->items[i0].column : 0, to = sym == XK_Left ? 0 : 1, best = -1, bd = 1 << 30;
	if (from == 2)
		to = from;   /* (along the bottom row: left and right through it) */
	for (int i = 0; i < l->n; i++) {
		if (!selectable(&l->items[i]) || l->items[i].column != to || i == i0)
			continue;
		int d = from == 2 ? (sym == XK_Left ? l->ix[i0] - l->ix[i] : l->ix[i] - l->ix[i0])
		                  : abs(l->iy[i] - (i0 >= 0 ? l->iy[i0] : 0));
		if (d >= 0 && d < bd)
			bd = d, best = i;
	}
	if (best >= 0)
		set_hover(0, best);
}

/* Right and Enter: the item chosen, or into its submenu */
static void key_choose(const Level *l, KeySym sym)
{
	int k = nlv - 1, i = l->hover;
	if (sym == XK_Right && !l->items[i].sub)
		return;
	choose(k, i);
	if (menu_is_open() && nlv > k + 1)   /* into the submenu just opened */
		move_hover(1);
}

static int searchable(void) { return nlv && search && start_items && lv[0].items && over_level() < 0; }

/* (t: what a key came to: after accents and an input method, when it's the search's; else as it is) */
static void on_typed(const Typed *t)
{
	if (!nlv)
		return;
	KeySym sym = t->base ? t->base : t->sym;
	Level *l = &lv[nlv - 1];
	if (searchable() && !(t->state & (ControlMask | Mod1Mask | Mod4Mask)) && search_key(t))
		return;
	int i0 = l->hover;
	sym = wm_arrow(sym);   /* (mirrored: the submenus open leftwards) */
	if (sym == XK_Super_L || sym == XK_Super_R)
		menu_close();
	else if (nlv == 1 && l->panel && (sym == XK_Left || sym == XK_Right) &&
	         !(sym == XK_Right && i0 >= 0 && l->items[i0].sub))
		hover_across(l, sym);
	else if (sym == XK_Escape || sym == XK_Left) {   /* one level back; Escape on the last closes it */
		if (nlv > 1)
			close_from(nlv - 1);
		else if (sym == XK_Escape)
			menu_close();
	} else if (sym == XK_Delete && l->hover >= 0)
		close_item(nlv - 1, l->hover);
	else if (sym == XK_Down)
		move_hover(1);
	else if (sym == XK_Up)
		move_hover(-1);
	else if ((sym == XK_Right || sym == XK_Return || sym == XK_KP_Enter) && l->hover >= 0)
		key_choose(l, sym);
}

static void on_key(XKeyEvent *e)
{
	if (searchable()) {
		typing_key(e, lv[0].win, search_x, search_y, on_typed);
		return;
	}
	Typed t = {.is = 1, .state = e->state, .base = XLookupKeysym(e, 0)};
	if (e->type == KeyPress)
		on_typed(&t);
}

int menu_handle(XEvent *e)
{
	if (!nlv)
		return 0;
	if (fx_event(e))
		return 1;
	switch (e->type) {
	case Expose:
		for (int k = 0; k < nlv; k++)
			if (e->xexpose.window == lv[k].win) {
				if (e->xexpose.count == 0)
					draw(&lv[k]);
				return 1;
			}
		return 0;
	case MotionNotify: on_motion(&e->xmotion); return 1;
	case ButtonPress: on_press(&e->xbutton); return 1;
	case ButtonRelease: on_release(&e->xbutton); return 1;
	case KeyPress: on_key(&e->xkey); return 1;
	case KeyRelease:
		if (searchable())
			on_key(&e->xkey);
		return 0;
	}
	return 0;
}
