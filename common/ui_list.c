/* The toolkit's lists: where the items go in each view, how they're drawn, what's selected, the pointer on them. */
#include "ui_internal.h"
#include "input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CELL_W 75         /* list icon view */
#define CELL_H 70
#define THUMBS_W 112      /* thumbnails view: a 96-pixel frame, its label under it */
#define THUMBS_H 136
#define THUMBS_PX 96

void ui_list_set_icon(Widget *wd, int i, const char *icon)
{
	if (i < 0 || i >= wd->nitems)
		return;
	if (!wd->item_icons && !(wd->item_icons = calloc((size_t)wd->nitems, sizeof *wd->item_icons)))
		return;
	free(wd->item_icons[i]);
	wd->item_icons[i] = icon ? strdup(icon) : NULL;
	XRectangle r;
	if (ui_item_rect(wd, i, &r))
		ui_redraw_rects(wd->win, &r, 1);
}

#define SMALL_W 170        /* small icons: a cell */
#define SMALL_H 18

/* how wide the content is, for scrolling sideways (0: it doesn't) */
int ui_h_total(const Widget *wd, const Lay *L)
{
	return wd->view == UI_VIEW_LIST ? L->total * L->cell_w : wd->view == UI_VIEW_DETAILS ? L->content_w : 0;
}

static const char *item_name(const Widget *wd, int i, int *len)   /* "name\tmore": the name */
{
	const char *t = wd->items[i];
	*len = (int)strcspn(t, "\t");
	return t;
}

static int list_cell_w(Widget *wd)   /* List view: as wide as the longest name needs (within reason) */
{
	if (wd->cell_w_cache)   /* (measured once per set of items) */
		return wd->cell_w_cache;
	int w = 0;
	for (int i = 0; i < wd->nitems && i < 2000; i++) {
		int len;
		const char *t = item_name(wd, i, &len);
		int tw = font_width(ui_plain, t, len);
		if (tw > w)
			w = tw;
	}
	w += 28;
	return wd->cell_w_cache = w < 100 ? 100 : w > 260 ? 260 : w;
}

/* the large icons and the thumbnails: a picture with its label under it, rows of them */
int ui_big_view(const Widget *wd)
{
	return wd->view == UI_VIEW_ICONS || wd->view == UI_VIEW_THUMBS;
}

static void check_box(Drawable d, int x, int y, int on)
{
	fill(d, x, y, CHECK, CHECK, C_WINDOW);
	bevel(d, x, y, CHECK, CHECK, BEVEL_SUNKEN);
	if (on)
		ui_check_mark(d, x + 3, y + 3, C_TEXT);
}

#define INDENT 19   /* (a tree's step in, a level) */
#define EXPANDER 16 /* (the room a tree's +/- box takes) */

/* what comes before an item's icon in the small views: its level's indent, the tree's box, the check box */
static int lead_w(const Widget *wd, int i)
{
	return (wd->levels ? wd->levels[i] * INDENT : 0) + (wd->expand ? EXPANDER : 0) + (wd->checks ? CHECK + 4 : 0);
}

static int big_cell_w(const Widget *wd)
{
	return wd->view == UI_VIEW_THUMBS ? THUMBS_W : CELL_W;
}

static int big_icon(const Widget *wd)   /* (the picture's box: the label starts below it) */
{
	return wd->view == UI_VIEW_THUMBS ? THUMBS_PX + 2 : 32;
}

void ui_list_layout(const Widget *wd, Lay *L)
{
	memset(L, 0, sizeof *L);
	L->ix = wd->x + 2, L->iy = wd->y + 2, L->iw = wd->w - 4, L->ih = wd->h - 4;
	int n = wd->nitems;
	switch (wd->view) {
	case UI_VIEW_ICONS:
	case UI_VIEW_THUMBS:
	case UI_VIEW_SMALL:
		L->cell_w = wd->view == UI_VIEW_ICONS ? CELL_W : wd->view == UI_VIEW_THUMBS ? THUMBS_W : SMALL_W;
		L->cell_h = wd->view == UI_VIEW_ICONS ? CELL_H : wd->view == UI_VIEW_THUMBS ? THUMBS_H : SMALL_H;
		for (int pass = 0; pass < 2; pass++) {   /* (again with the scroll bar's width gone, if it needs one) */
			L->per_row = L->iw / L->cell_w > 0 ? L->iw / L->cell_w : 1;
			L->rows_vis = L->ih / L->cell_h > 0 ? L->ih / L->cell_h : 1;
			L->total = (n + L->per_row - 1) / L->per_row;
			if (pass || L->total <= L->rows_vis)
				break;
			L->vbar = 1;
			L->iw -= SCROLL_W;
		}
		break;
	case UI_VIEW_LIST:
		L->cell_w = list_cell_w((Widget *)wd);
		L->cell_h = ROW_H;
		for (int pass = 0; pass < 2; pass++) {
			L->rows_vis = L->ih / ROW_H > 0 ? L->ih / ROW_H : 1;
			L->total = (n + L->rows_vis - 1) / L->rows_vis;
			L->cols_vis = L->iw / L->cell_w > 0 ? L->iw / L->cell_w : 1;
			if (pass || L->total <= L->cols_vis)
				break;
			L->hbar = 1;
			L->ih -= SCROLL_W;
		}
		break;
	case UI_VIEW_DETAILS:
	case UI_VIEW_PLAIN: {
		int cols = 0, iw = L->iw, ih;   /* (Details: its columns, side by side; wider than the list, they scroll) */
		if (wd->view == UI_VIEW_DETAILS && wd->ncols) {
			L->iy += LIST_HEAD_H(wd), L->ih -= LIST_HEAD_H(wd);
			for (int c = 0; c < wd->ncols; c++)
				cols += wd->col_w[c];
		}
		ih = L->ih;
		L->cell_h = ROW_H;
		L->per_row = 1;
		L->total = n;
		for (int pass = 0; pass < 2; pass++) {   /* (each bar takes room the other may then need) */
			L->rows_vis = L->ih / ROW_H > 0 ? L->ih / ROW_H : 1;
			L->vbar = n > L->rows_vis;
			L->iw = iw - (L->vbar ? SCROLL_W : 0);
			/* (columns that fit the list but for the vertical bar: the last one gives it the room, cut, as
			   before lists scrolled sideways; not a bar for a few pixels) */
			L->hbar = cols > iw;
			L->ih = ih - (L->hbar ? SCROLL_W : 0);
		}
		L->rows_vis = L->ih / ROW_H > 0 ? L->ih / ROW_H : 1;
		L->content_w = cols > iw ? cols : cols < L->iw ? cols : L->iw;
		L->cell_w = cols > L->iw ? cols : L->iw;
		break;
	}
	}
	/* (a list too small to show anything, or a view it doesn't know: nothing here divides by zero) */
	if (L->cell_w < 1)
		L->cell_w = 1;
	if (L->cell_h < 1)
		L->cell_h = 1;
	if (L->per_row < 1)
		L->per_row = 1;
	if (L->rows_vis < 1)
		L->rows_vis = 1;
}

/* item i's cell, if it's in view */
static int cell_rect(const Widget *wd, const Lay *L, int i, int *x, int *y)
{
	if (i < 0 || i >= wd->nitems)
		return 0;
	/* (scrolling is in pixels: a cell may be partly in view, and is drawn cut at the list's edge) */
	if (wd->view == UI_VIEW_LIST) {
		*x = L->ix + i / L->rows_vis * L->cell_w - wd->hscroll;
		*y = L->iy + i % L->rows_vis * L->cell_h;
		return *x + L->cell_w > L->ix && *x < L->ix + L->iw;
	}
	*x = L->ix + i % L->per_row * L->cell_w - (wd->view == UI_VIEW_DETAILS ? wd->hscroll : 0);
	*y = L->iy + i / L->per_row * L->cell_h - wd->scroll;
	return *y + L->cell_h > L->iy && *y < L->iy + L->ih;
}

/* how far it can scroll, in pixels */
static int scroll_max(const Widget *wd, const Lay *L)
{
	int m = wd->view == UI_VIEW_LIST ? L->total * L->cell_w - L->iw : L->total * L->cell_h - L->ih;
	return m > 0 ? m : 0;
}

void ui_clamp_scroll(Widget *wd, const Lay *L)
{
	int maxv = wd->view == UI_VIEW_LIST ? 0 : scroll_max(wd, L);
	int maxh = wd->view == UI_VIEW_LIST ? scroll_max(wd, L) : ui_h_total(wd, L) - L->iw;
	maxh = maxh > 0 ? maxh : 0;
	if (wd->scroll > maxv)
		wd->scroll = maxv;
	if (wd->scroll < 0)
		wd->scroll = 0;
	if (wd->hscroll > maxh)
		wd->hscroll = maxh;
	if (wd->hscroll < 0)
		wd->hscroll = 0;
}

static int is_sel(const Widget *wd, int i)
{
	return wd->multi && wd->sel ? wd->sel[i] : i == wd->value;
}

/* an item's icon: the theme's, else the owner's own drawing (draw callback: value = item, icon_size) */
static void item_icon(Widget *wd, Surface *s, int i, int x, int y, int size)
{
	const char *iname = wd->item_icons ? wd->item_icons[i] : NULL;
	Picture p = icons_lookup(iname, size);
	if (p)
		icons_draw(s, p, x, y, size);
	else if (wd->draw) {
		Widget tmp = *wd;
		tmp.x = x, tmp.y = y, tmp.value = i, tmp.icon_size = size;
		wd->draw(&tmp, s);
	}
}

/* half the selection colour over an icon's own shape (its alpha the mask), not the square around it */
static void tint_icon(Widget *wd, Surface *s, int i, int x, int y, int size)
{
	const char *iname = wd->item_icons ? wd->item_icons[i] : NULL;
	Picture p = icons_lookup(iname, size);
	if (!p || !s->pic)
		return;
	XRenderColor c = {(unsigned short)(C_SELECT.r * 257 / 2), (unsigned short)(C_SELECT.g * 257 / 2),
	                  (unsigned short)(C_SELECT.b * 257 / 2), 0x8000};   /* (premultiplied) */
	Picture veil = XRenderCreateSolidFill(ui_dpy, &c);
	draw_composite_upright(s, veil, p, x, y, size, size);   /* (over the icon as it's drawn: upright, mirrored or not) */
	XRenderFreePicture(ui_dpy, veil);
}

/* a 50% veil of the window colour over an icon: cut items, as Windows ghosted them */
static void ghost(Pixmap pm, int x, int y, int size)
{
	static GC ghost_gc;
	if (!ghost_gc) {
		static const char bits[2] = {0x01, 0x02};
		Pixmap st = XCreateBitmapFromData(ui_dpy, DefaultRootWindow(ui_dpy), bits, 2, 2);
		XGCValues v = {.foreground = pixel(C_WINDOW), .fill_style = FillStippled, .stipple = st};
		ghost_gc = XCreateGC(ui_dpy, pm, GCForeground | GCFillStyle | GCStipple, &v);
		XFreePixmap(ui_dpy, st);
	}
	XSetTSOrigin(ui_dpy, ghost_gc, dpX(x), dpY(y));
	dfillrect(pm, ghost_gc, x, y, size, size);
}

/* an item as it's drawn: where, whether it's chosen (lit: in colour; caret: with the focus's dotted line), its colours, and
   its name (what's before the first tab) */
typedef struct {
	int i, x, y, sel, lit, caret;
	RGB hi, tc;
	const char *name;
} ItemLook;

/* a thumbnail in its frame, as Windows 2000's had; blue when chosen */
static void draw_thumb(Widget *wd, Surface *s, const ItemLook *it, int cy, int box)
{
	Pixmap pm = s->pm;
	int i = it->i, fx = it->x + (big_cell_w(wd) - box) / 2;
	fill(pm, fx, cy, box, box, C_WINDOW);
	RGB edge = it->sel ? (it->lit ? C_SELECT : C_SHADOW) : C_LIGHT;
	for (int k = 0; k < (it->sel ? 2 : 1); k++) {
		fill(pm, fx - k, cy - k, box + 2 * k, 1, edge), fill(pm, fx - k, cy + box - 1 + k, box + 2 * k, 1, edge);
		fill(pm, fx - k, cy - k, 1, box + 2 * k, edge), fill(pm, fx + box - 1 + k, cy - k, 1, box + 2 * k, edge);
	}
	const char *iname = wd->item_icons ? wd->item_icons[i] : NULL;
	Picture p = iname && !strncmp(iname, "#thumb/", 7) ? icons_lookup(iname, THUMBS_PX) : 0;
	if (p)
		icons_draw(s, p, fx + 1, cy + 1, THUMBS_PX);
	else
		item_icon(wd, s, i, fx + (box - 48) / 2, cy + (box - 48) / 2, 48);
	if (wd->dim && wd->dim[i])
		ghost(pm, fx + 1, cy + 1, THUMBS_PX);
}

static void draw_big_icon(Widget *wd, Surface *s, const ItemLook *it, int cy)
{
	int i = it->i, x = it->x;
	item_icon(wd, s, i, x + (CELL_W - 32) / 2, cy, 32);
	if (wd->dim && wd->dim[i])
		ghost(s->pm, x + (CELL_W - 32) / 2, cy, 32);
	if (it->sel)   /* the chosen icon tinted blue, as Windows did: half the selection's colour over its shape */
		tint_icon(wd, s, i, x + (CELL_W - 32) / 2, cy, 32);
}

/* the label under a big icon, up to two lines (in the icons' font: Appearance > Advanced's Icon) */
static void draw_big_label(Widget *wd, Surface *s, const ItemLook *it, int ty)
{
	Pixmap pm = s->pm;
	int x = it->x, CW = big_cell_w(wd);
	char l1[512], l2[512] = "";
	int maxw = CW - 6;
	snprintf(l1, sizeof l1, "%s", it->name);
	if (font_width(ui_icon_plain, it->name, -1) > maxw) {
		int cut = font_line(ui_icon_plain, it->name, -1, maxw);
		snprintf(l1, sizeof l1, "%.*s", cut, it->name);
		snprintf(l2, sizeof l2, "%s", it->name[cut] == ' ' ? it->name + cut + 1 : it->name + cut);
	}
	int lh = font_height(ui_icon_plain), widest = 0;
	if (*l2)   /* (two lines: both laid out as parts of the name) */
		font_paragraph(it->name, -1);
	for (int k = 0; k < 2; k++) {
		const char *lt = k ? l2 : l1;
		if (!*lt)
			break;
		int lw = font_width(ui_icon_plain, lt, -1);
		if (lw > maxw)
			lw = maxw;
		if (lw > widest)
			widest = lw;
		int lx = x + (CW - lw) / 2;
		if (it->sel)
			fill(pm, lx - 1, ty + k * lh, lw + 2, lh, it->hi);
		font_draw_fit(ui_icon_plain, s, lx, ty + k * lh + font_ascent(ui_icon_plain), maxw, it->tc, lt);
	}
	font_paragraph(NULL, 0);
	if (it->caret)
		ui_focus_rect(pm, x + (CW - widest - 2) / 2, ty, widest + 2, (*l2 ? 2 : 1) * lh);
}

/* a list box's item: the name alone, the whole row highlighted */
static void draw_plain_item(Widget *wd, Surface *s, const Lay *L, const ItemLook *it)
{
	Pixmap pm = s->pm;
	int i = it->i, x = it->x, y = it->y;
	int base = y + (L->cell_h - font_height(ui_plain)) / 2 + font_ascent(ui_plain);
	if (it->sel)
		fill(pm, x, y, L->cell_w, L->cell_h, it->hi);
	int lead = wd->checks ? CHECK + 4 : 0;
	if (lead)
		check_box(pm, x + 2, y + (L->cell_h - CHECK) / 2, wd->checks[i]);
	font_draw_fit(ui_plain, s, x + lead + 3, base, L->cell_w - lead - 6, it->tc, it->name);
	if (it->caret)
		ui_focus_rect(pm, x, y, L->cell_w, L->cell_h);
}

/* what opens and closes what's under a row (Windows' box: gray, a minus, and a plus when it's closed) */
static void draw_expander(Pixmap pm, int x, int y, int ch, int closed)
{
	int bx = x + 3, by = y + (ch - 9) / 2;
	fill(pm, bx, by, 9, 9, C_WINDOW);
	XSetForeground(ui_dpy, draw_gc(), pixel(C_SHADOW));
	drect(pm, draw_gc(), bx, by, 8, 8);
	line(pm, bx + 2, by + 4, bx + 6, by + 4, C_TEXT);
	if (closed)
		line(pm, bx + 4, by + 2, bx + 4, by + 6, C_TEXT);
}

/* a group's heading: its name in bold, no picture, nothing beside it */
static void draw_heading(Widget *wd, Surface *s, const ItemLook *it, int x, int ch, int name_w, int whole)
{
	int y = it->y;
	int hb = y + (ch - font_height(ui_bold)) / 2 + font_ascent(ui_bold), hw = name_w;
	if (wd->view == UI_VIEW_DETAILS)   /* (across the columns: they're empty for it) */
		for (int c = 1; c < wd->ncols; c++)
			hw += wd->col_w[c];
	font_draw_fit(ui_bold, s, x + 2, hb, hw - 6, whole ? it->tc : C_TEXT, it->name);
	if (it->caret)
		ui_focus_rect(s->pm, x, y, hw, ch);
}

/* Details' other columns; t: the item's text after its name, cx: where the second one begins */
static void draw_columns(Widget *wd, Surface *s, const Lay *L, const ItemLook *it, const char *t, int cx, int base, int whole)
{
	int i = it->i, y = it->y, ch = L->cell_h;
	for (int c = 1; c < wd->ncols && *t == '\t'; c++) {
		t++;
		int fl = (int)strcspn(t, "\t"), cw = wd->col_w[c];
		char f[256];
		snprintf(f, sizeof f, "%.*s", fl, t);
		int fw = font_width(ui_plain, f, -1);
		int fx = wd->col_right[c] && fw < cw - 12 ? cx + cw - 6 - fw : cx + 6;
		/* (cut at the list's edge when it can't scroll there: nothing spills out, and "..." says there's more;
		   scrolling sideways, the column's own width, the edge clipping it) */
		int room_c = cw - 12, edge = L->ix + L->iw - 2 - fx;
		if (!L->hbar && room_c > edge)
			room_c = edge;
		int cell_w = L->ix + L->iw - cx < cw ? L->ix + L->iw - cx : cw;
		if (wd->draw_cell && cell_w > 8 && wd->draw_cell(wd, s, i, c, cx, y, cell_w, ch))
			;
		else if (room_c > 8)
			font_draw_fit(ui_plain, s, fx, base, room_c, whole ? it->tc : C_TEXT, f);
		cx += cw;
		t += fl;
	}
}

/* an item of the small-icon views: icon, then the name (Details: then the other columns) */
static void draw_row(Widget *wd, Surface *s, const Lay *L, const ItemLook *it, const char *rest)
{
	Pixmap pm = s->pm;
	int i = it->i, x = it->x, y = it->y;
	int ch = L->cell_h, name_w = wd->view == UI_VIEW_DETAILS && wd->ncols ? wd->col_w[0] : L->cell_w;
	int ox = x;   /* (a tree's indent and box, a check box, first, when it has them) */
	int whole = it->sel && wd->row_select && wd->view == UI_VIEW_DETAILS;   /* (the whole row highlighted) */
	if ((wd->tint && wd->tint[i]) || whole) {   /* (the whole row, under the rest) */
		int rw = name_w;
		if (wd->view == UI_VIEW_DETAILS)
			for (int c = 1; c < wd->ncols; c++)
				rw += wd->col_w[c];
		fill(pm, x, y, rw, ch, whole ? it->hi : (RGB){0xff, 0xf8, 0xdc});
	}
	if (wd->levels) {
		x += wd->levels[i] * INDENT, name_w -= wd->levels[i] * INDENT;
	}
	if (wd->expand) {
		if (wd->expand[i])
			draw_expander(pm, x, y, ch, wd->expand[i] == 1);
		x += EXPANDER, name_w -= EXPANDER;
	}
	if (wd->checks) {
		check_box(pm, x + 2, y + (ch - CHECK) / 2, wd->checks[i]);
		x += CHECK + 4, name_w -= CHECK + 4;
	}
	if (wd->heads && wd->heads[i]) {
		draw_heading(wd, s, it, x, ch, name_w, whole);
		return;
	}
	item_icon(wd, s, i, x + 2, y + (ch - 16) / 2, 16);
	if (wd->dim && wd->dim[i])
		ghost(pm, x + 2, y + (ch - 16) / 2, 16);
	int tw = font_width(ui_plain, it->name, -1), room = name_w - 24;
	if (tw > room)
		tw = room;
	int base = y + (ch - font_height(ui_plain)) / 2 + font_ascent(ui_plain);
	if (it->sel && !whole)
		fill(pm, x + 20, y, tw + 4, ch, it->hi);
	font_draw_fit(ui_plain, s, x + 22, base, room, it->tc, it->name);
	if (it->caret)
		ui_focus_rect(pm, x + 20, y, tw + 4, ch);
	if (wd->view == UI_VIEW_DETAILS)
		draw_columns(wd, s, L, it, rest, ox + wd->col_w[0], base, whole);
}

static void draw_item(UiWindow *uw, Widget *wd, Surface *s, const Lay *L, int i)
{
	int x, y;
	if (!cell_rect(wd, L, i, &x, &y))
		return;
	int sel = is_sel(wd, i) || i == wd->highlight, focused = uw->focus == wd, caret = focused && i == wd->value;
	int lit = focused || i == wd->highlight;   /* (a drop target looks chosen, focused or not) */
	RGB hi = lit ? C_SELECT : C_FACE, tc = sel && lit ? C_SELTEXT : C_TEXT;
	int len;
	const char *name = item_name(wd, i, &len);
	char nm[512];
	snprintf(nm, sizeof nm, "%.*s", len, name);
	ItemLook it = {i, x, y, sel, lit, caret, hi, tc, nm};
	if (ui_big_view(wd)) {
		int cy = y + 4, box = big_icon(wd);
		if (wd->view == UI_VIEW_THUMBS)
			draw_thumb(wd, s, &it, cy, box);
		else
			draw_big_icon(wd, s, &it, cy);
		if (i != wd->editing)   /* (being renamed: the box over it has the name) */
			draw_big_label(wd, s, &it, cy + box + 4);
	} else if (wd->view == UI_VIEW_PLAIN)
		draw_plain_item(wd, s, L, &it);
	else
		draw_row(wd, s, L, &it, wd->items[i] + len);
}

/* the content's coordinates (scrolling left out) to the window's, and back */
static void content_origin(const Widget *wd, const Lay *L, int *ox, int *oy)
{
	*ox = L->ix - (wd->view == UI_VIEW_LIST || wd->view == UI_VIEW_DETAILS ? wd->hscroll : 0);
	*oy = L->iy - (wd->view == UI_VIEW_LIST ? 0 : wd->scroll);
}

/* the selection rectangle: dotted, inside the list */
static void draw_band(const Widget *wd, Surface *s, const Lay *L)
{
	int ox, oy;
	content_origin(wd, L, &ox, &oy);
	int x0 = ox + (wd->band_x0 < wd->band_x1 ? wd->band_x0 : wd->band_x1);
	int y0 = oy + (wd->band_y0 < wd->band_y1 ? wd->band_y0 : wd->band_y1);
	int x1 = ox + (wd->band_x0 < wd->band_x1 ? wd->band_x1 : wd->band_x0);
	int y1 = oy + (wd->band_y0 < wd->band_y1 ? wd->band_y1 : wd->band_y0);
	if (x0 < L->ix) x0 = L->ix;
	if (y0 < L->iy) y0 = L->iy;
	if (x1 > L->ix + L->iw - 1) x1 = L->ix + L->iw - 1;
	if (y1 > L->iy + L->ih - 1) y1 = L->iy + L->ih - 1;
	if (x1 <= x0 || y1 <= y0)
		return;
	GC gc = draw_gc();
	XSetForeground(ui_dpy, gc, pixel(C_TEXT));
	XSetLineAttributes(ui_dpy, gc, 1, LineOnOffDash, CapButt, JoinMiter);
	XSetDashes(ui_dpy, gc, 0, "\1\1", 2);
	drect(s->pm, gc, x0, y0, (x1 - x0), (y1 - y0));
	XSetLineAttributes(ui_dpy, gc, 0, LineSolid, CapButt, JoinMiter);
}

void ui_draw_list(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	Lay L;
	ui_list_layout(wd, &L);
	ui_clamp_scroll(wd, &L);
	if (wd->view == UI_VIEW_DETAILS && wd->ncols) {   /* the headings: raised buttons, the sort column's arrow */
		int hx = wd->x + 2 - wd->hscroll, hy = wd->y + 2, HH = LIST_HEAD_H(wd);   /* (scrolled sideways with the
		                                                                            columns) */
		draw_clip(s, wd->x + 2, hy, wd->w - 4, HH);
		for (int c = 0; c < wd->ncols && hx < wd->x + wd->w - 2; c++) {
			int cw = wd->col_w[c];
			if (hx + cw <= wd->x + 2) {
				hx += cw;
				continue;
			}
			fill(pm, hx, hy, cw, HH, C_FACE);
			bevel(pm, hx, hy, cw, HH, BEVEL_RAISED);
			if (wd->draw_head && wd->draw_head(wd, s, c, hx, hy, cw, HH)) {
				hx += cw;
				continue;
			}
			font_draw_fit(ui_plain, s, hx + 6, hy + (HH - font_height(ui_plain)) / 2 + font_ascent(ui_plain), cw - 22,
			              C_TEXT, wd->cols[c] ? wd->cols[c] : "");
			if (c == wd->sort_col && cw > 24) {
				int ax = hx + cw - 12, ay = hy + HH / 2;
				for (int k = 0; k < 4; k++) {
					int yy = wd->sort_desc ? ay - 2 + k : ay + 1 - k;
					line(pm, ax - 3 + k, yy, ax + 3 - k, yy, C_SHADOW);
				}
			}
			hx += wd->col_w[c];
		}
		if (hx < wd->x + wd->w - 2) {   /* (the rest of the heading row) */
			fill(pm, hx, hy, wd->x + wd->w - 2 - hx, HH, C_FACE);
			bevel(pm, hx, hy, wd->x + wd->w - 2 - hx, HH, BEVEL_RAISED);
		}
		draw_unclip(s);
	}
	/* the items in view (and the ones cut by the edges), clipped to the inside */
	int first = wd->view == UI_VIEW_LIST ? wd->hscroll / L.cell_w * L.rows_vis : wd->scroll / L.cell_h * L.per_row;
	int last = wd->view == UI_VIEW_LIST ? first + (L.cols_vis + 2) * L.rows_vis : first + (L.rows_vis + 2) * L.per_row;
	draw_clip(s, L.ix, L.iy, L.iw, L.ih);
	for (int i = first; i < last && i < wd->nitems; i++)
		draw_item(uw, wd, s, &L, i);
	if (wd->band)
		draw_band(wd, s, &L);
	draw_unclip(s);
	if (L.vbar)
		ui_draw_scrollbar(pm, wd->x + wd->w - 2 - SCROLL_W, L.iy, L.ih, wd->scroll, L.ih, L.total * L.cell_h);
	if (L.hbar)   /* (with a scroll bar beside it too: up to its corner, the corner itself plain) */
		ui_draw_hscrollbar(pm, wd->x + 2, wd->y + wd->h - 2 - SCROLL_W, wd->w - 4 - (L.vbar ? SCROLL_W : 0), wd->hscroll,
		                   L.iw, ui_h_total(wd, &L));
	if (L.hbar && L.vbar)
		fill(pm, wd->x + wd->w - 2 - SCROLL_W, wd->y + wd->h - 2 - SCROLL_W, SCROLL_W, SCROLL_W, C_FACE);
	if (!wd->flat)
		bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);   /* (on top: labels may spill) */
}

int ui_item_rect(Widget *wd, int i, XRectangle *r)   /* (on screen now; 0 when scrolled out) */
{
	Lay L;
	ui_list_layout(wd, &L);
	int x, y;
	if (!cell_rect(wd, &L, i, &x, &y))
		return 0;
	*r = (XRectangle){(short)x, (short)y, (unsigned short)L.cell_w, (unsigned short)L.cell_h};
	return 1;
}

void ui_list_show(Widget *wd, int i)   /* scrolls so that item i is in view */
{
	if (i < 0 || i >= wd->nitems)
		return;
	Lay L;
	ui_list_layout(wd, &L);
	if (wd->view == UI_VIEW_LIST) {
		int x = i / L.rows_vis * L.cell_w;
		if (x < wd->hscroll)
			wd->hscroll = x;
		else if (x + L.cell_w > wd->hscroll + L.iw)
			wd->hscroll = x + L.cell_w - L.iw;
		return;
	}
	int y = i / L.per_row * L.cell_h;
	if (y < wd->scroll)
		wd->scroll = y;
	else if (y + L.cell_h > wd->scroll + L.ih)
		wd->scroll = y + L.cell_h - L.ih;
}

int ui_list_selected(Widget *wd, int *out, int max)
{
	int n = 0;
	for (int i = 0; i < wd->nitems && n < max; i++)
		if (is_sel(wd, i))
			out[n++] = i;
	return n;
}

void ui_list_select(Widget *wd, int i, int on)
{
	if (i < 0 || i >= wd->nitems)
		return;
	if (wd->multi && wd->sel)
		wd->sel[i] = (char)on;
	else if (on)
		wd->value = i;
}

void ui_list_select_all(Widget *wd, int on)
{
	if (wd->multi && wd->sel)
		memset(wd->sel, on, (size_t)wd->nitems);
}

void ui_list_columns(Widget *wd, const char *const *names, const int *widths, const int *right, int n)
{
	if (n > 8)
		n = 8;
	for (int c = 0; c < wd->ncols; c++)
		free(wd->cols[c]);
	for (int c = 0; c < n; c++) {
		wd->cols[c] = strdup(names[c]);
		wd->col_w[c] = widths[c];
		wd->col_right[c] = right ? right[c] : 0;
	}
	wd->ncols = n;
}

int ui_list_item_rect(Widget *wd, int i, int *x, int *y, int *w, int *h)
{
	Lay L;
	ui_list_layout(wd, &L);
	int cx, cy;
	if (!cell_rect(wd, &L, i, &cx, &cy))
		return 0;
	if (ui_big_view(wd)) {   /* (the label under the icon) */
		*x = cx + 2, *y = cy + 4 + big_icon(wd) + 4, *w = big_cell_w(wd) - 4, *h = font_height(ui_icon_plain) + 6;
	} else {
		int off = 18 + lead_w(wd, i);
		*x = cx + off, *y = cy, *w = (wd->view == UI_VIEW_DETAILS && wd->ncols ? wd->col_w[0] : L.cell_w) - off, *h = L.cell_h;
	}
	return 1;
}

int ui_list_index_at(Widget *wd, int x, int y)
{
	Lay L;
	ui_list_layout(wd, &L);
	if (x < L.ix || y < L.iy || x >= L.ix + L.iw || y >= L.iy + L.ih)
		return -1;
	int i;
	if (wd->view == UI_VIEW_LIST) {
		int col = (x - L.ix + wd->hscroll) / L.cell_w, row = (y - L.iy) / L.cell_h;
		if (row >= L.rows_vis)
			return -1;
		i = col * L.rows_vis + row;
	} else {
		int col = (x - L.ix) / L.cell_w, row = (y - L.iy + wd->scroll) / L.cell_h;
		if (col >= L.per_row)
			return -1;
		i = row * L.per_row + col;
	}
	if (i >= wd->nitems)
		return -1;
	/* (in the small views, only on the icon and name: the rest of the row is empty space; full_row: all of it) */
	if (!ui_big_view(wd) && !(wd->full_row && wd->view == UI_VIEW_DETAILS) && wd->view != UI_VIEW_PLAIN) {
		int len;
		const char *t = item_name(wd, i, &len);
		int cx, cy;
		if (!cell_rect(wd, &L, i, &cx, &cy) || x > cx + 26 + lead_w(wd, i) + font_width(ui_plain, t, len))
			return -1;
	}
	return i;
}

/* a click in a list: its scroll bars, its headings (sort, or drag an edge to resize), or its items
 * (Ctrl: one more or one less, Shift: a range, double-click: open) */
/* the selection rectangle's far corner to (x, y) in the window: what it touches is selected (scrolling
 * when it's dragged past the edge) */
void ui_band_to(Widget *wd, int x, int y)
{
	Lay L;
	ui_list_layout(wd, &L);
	if (wd->view == UI_VIEW_LIST) {   /* (past the edge: the further, the faster) */
		if (x < L.ix)
			wd->hscroll -= (L.ix - x) / 2 + 4;
		else if (x >= L.ix + L.iw)
			wd->hscroll += (x - L.ix - L.iw) / 2 + 4;
	} else {
		if (y < L.iy)
			wd->scroll -= (L.iy - y) / 2 + 4;
		else if (y >= L.iy + L.ih)
			wd->scroll += (y - L.iy - L.ih) / 2 + 4;
	}
	ui_clamp_scroll(wd, &L);
	int ox, oy;
	content_origin(wd, &L, &ox, &oy);
	int px1 = wd->band_x1, py1 = wd->band_y1;   /* (where the corner was) */
	wd->band_x1 = x - ox;
	wd->band_y1 = y - oy;
	int bx0 = wd->band_x0 < wd->band_x1 ? wd->band_x0 : wd->band_x1, bx1 = wd->band_x0 ^ wd->band_x1 ^ bx0;
	int by0 = wd->band_y0 < wd->band_y1 ? wd->band_y0 : wd->band_y1, by1 = wd->band_y0 ^ wd->band_y1 ^ by0;
	/* only the items the rectangle covers now or covered before can change: the rows (List view: the
	 * columns) between the lowest and highest edge of the two */
	int lo, hi, first, end;
	if (wd->view == UI_VIEW_LIST) {
		lo = bx0 < px1 ? bx0 : px1, hi = bx1 > px1 ? bx1 : px1;
		first = (lo < 0 ? 0 : lo / L.cell_w) * L.rows_vis;
		end = (hi / L.cell_w + 1) * L.rows_vis;
	} else {
		lo = by0 < py1 ? by0 : py1, hi = by1 > py1 ? by1 : py1;
		first = (lo < 0 ? 0 : lo / L.cell_h) * L.per_row;
		end = (hi / L.cell_h + 1) * L.per_row;
	}
	if (end > wd->nitems)
		end = wd->nitems;
	int changed = 0, last = -1;
	for (int i = first; i < end; i++) {
		int cx, cy, cw, chh;   /* (the item's area in content coordinates: its icon and label) */
		if (wd->view == UI_VIEW_LIST) {
			cx = i / L.rows_vis * L.cell_w, cy = i % L.rows_vis * L.cell_h;
		} else {
			cx = i % L.per_row * L.cell_w, cy = i / L.per_row * L.cell_h;
		}
		cw = L.cell_w, chh = L.cell_h;
		if (ui_big_view(wd))
			cx += 8, cw -= 16;
		else {
			int len;
			const char *t = item_name(wd, i, &len);
			int nw = 26 + font_width(ui_plain, t, len);
			cw = nw < cw ? nw : cw;
		}
		int hit = cx < bx1 && bx0 < cx + cw && cy < by1 && by0 < cy + chh;
		char want = (char)(wd->band_base ? wd->band_base[i] ^ hit : hit);
		if (wd->sel[i] != want) {
			wd->sel[i] = want;
			changed = 1;
		}
		if (hit)
			last = i;
	}
	if (last >= 0)
		wd->value = last;
	if (changed && wd->on_change)
		wd->on_change(wd);
}

void ui_list_dim(Widget *wd, int i, int on)
{
	if (i < 0 || i >= wd->nitems)
		return;
	if (!wd->dim && !(wd->dim = calloc((size_t)wd->nitems, 1)))
		return;
	if (wd->dim[i] != (char)on) {
		wd->dim[i] = (char)on;
		wd->dim_gen++;
	}
}

int ui_list_item_at(Widget *wd, int x, int y)
{
	return ui_list_index_at(wd, x, y);
}

void ui_list_press(UiWindow *uw, Widget *wd, XButtonEvent *e)
{
	Lay L;
	ui_list_layout(wd, &L);
	if (L.vbar && e->x >= wd->x + wd->w - 2 - SCROLL_W && e->y >= L.iy && e->y < L.iy + L.ih) {
		if (e->button == Button1)
			ui_list_bar_press(uw, wd, &L, 0, e->y - L.iy);
		return;
	}
	if (L.hbar && e->y >= wd->y + wd->h - 2 - SCROLL_W && e->x >= L.ix && e->x < L.ix + L.iw) {
		if (e->button == Button1)
			ui_list_bar_press(uw, wd, &L, 1, e->x - wd->x - 2);
		return;
	}
	if (wd->view == UI_VIEW_DETAILS && wd->ncols && e->y < wd->y + 2 + LIST_HEAD_H(wd)) {
		if (e->button != Button1)
			return;
		int hx = wd->x + 2 - wd->hscroll;
		for (int c = 0; c < wd->ncols; c++) {
			hx += wd->col_w[c];
			if (e->x >= hx - 4 && e->x <= hx + 3) {   /* an edge: drag it */
				uw->pressed = wd;
				wd->resizing = c + 1;
				wd->resize_x = e->x - wd->col_w[c];
				return;
			}
			if (e->x < hx) {
				if (wd->on_header)
					wd->on_header(wd, c);
				return;
			}
		}
		return;
	}
	int i = ui_list_index_at(wd, e->x, e->y);
	int cx, cy, at = i >= 0 && cell_rect(wd, &L, i, &cx, &cy) && !ui_big_view(wd) ? e->x - cx : -1;
	int box = at >= 0 && wd->levels ? at - wd->levels[i] * INDENT : at;
	if (e->button == Button1 && box >= 0 && box < EXPANDER && wd->expand && wd->expand[i] && wd->on_expand) {
		wd->on_expand(wd, i);   /* (a tree's box: opened or closed) */
		return;
	}
	if (wd->expand)
		box -= EXPANDER;
	if (e->button == Button1 && wd->checks && wd->on_check && box >= 0 && box < CHECK + 4) {   /* (its check box: ticked
	                                                                                           or not, and chosen) */
		if (wd->value != i) {
			if (wd->multi && wd->sel)
				memset(wd->sel, 0, (size_t)wd->nitems);
			ui_list_select(wd, i, 1);
			wd->value = wd->anchor = i;
			if (wd->on_change)
				wd->on_change(wd);
		}
		wd->on_check(wd, i);
		ui_damage(wd);
		return;
	}
	if (e->button == Button3) {   /* right-click: on an unselected item, that one alone first */
		if (i >= 0 && !is_sel(wd, i)) {
			if (wd->multi && wd->sel)
				memset(wd->sel, 0, (size_t)wd->nitems);
			ui_list_select(wd, i, 1);
			wd->value = wd->anchor = i;
		} else if (i < 0 && wd->multi && wd->sel)
			memset(wd->sel, 0, (size_t)wd->nitems);
		if (wd->on_change)
			wd->on_change(wd);
		if (wd->on_context) {
			ui_last_context_mods = e->state;
			wd->on_context(wd, i, e->x_root, e->y_root);
		}
		return;
	}
	static Widget *last_wd;   /* (a window may have two lists: a click in each is no double-click) */
	if (i >= 0 && i == uw->last_item && wd == last_wd && e->time - uw->last_click < (Time)input_double_click() && !(e->state & (ShiftMask | ControlMask))) {
		uw->last_item = -1;
		if (wd->on_activate)
			wd->on_activate(wd);
		return;   /* (it may have opened a window, or closed this one) */
	}
	last_wd = wd;
	uw->last_item = i;
	uw->last_click = e->time;
	if (e->button == Button1 && (i >= 0 ? wd->on_drag != NULL : wd->multi && wd->sel != NULL)) {
		uw->pressed = wd;   /* (it hears the motion and the release: a drag, or a selection rectangle) */
		uw->pressed_inside = 1;
		wd->drag_x = e->x, wd->drag_y = e->y;
		if (i >= 0)
			wd->drag_armed = 1;
		else {   /* empty space: a rectangle starts here (Ctrl: added to what's selected) */
			int ox, oy;
			content_origin(wd, &L, &ox, &oy);
			wd->band = 1;
			wd->band_x0 = wd->band_x1 = e->x - ox;
			wd->band_y0 = wd->band_y1 = e->y - oy;
			free(wd->band_base);
			wd->band_base = (e->state & ControlMask) ? malloc((size_t)wd->nitems + 1) : NULL;
			if (wd->band_base)
				memcpy(wd->band_base, wd->sel, (size_t)wd->nitems);
		}
	}
	/* a plain press on an item already selected among others: it may be the start of dragging them all,
	 * so the others are let go only on the release */
	if (i >= 0 && wd->multi && wd->sel && wd->sel[i] && wd->on_drag && !(e->state & (ShiftMask | ControlMask))) {
		wd->pending_single = i + 1;
		wd->value = wd->anchor = i;
		if (wd->on_change)
			wd->on_change(wd);
		return;
	}
	if (wd->multi && wd->sel) {
		if (e->state & ControlMask) {
			if (i >= 0) {
				wd->sel[i] = !wd->sel[i];
				wd->value = wd->anchor = i;
			}
		} else if ((e->state & ShiftMask) && i >= 0 && wd->anchor >= 0) {
			memset(wd->sel, 0, (size_t)wd->nitems);
			int a = wd->anchor < i ? wd->anchor : i, b = wd->anchor < i ? i : wd->anchor;
			for (int k = a; k <= b; k++)
				wd->sel[k] = 1;
			wd->value = i;
		} else {   /* (a plain click: that one; in empty space: none) */
			memset(wd->sel, 0, (size_t)wd->nitems);
			if (i >= 0) {
				wd->sel[i] = 1;
				wd->value = wd->anchor = i;
			}
		}
	} else if (i >= 0)
		wd->value = i;
	if (wd->on_change)
		wd->on_change(wd);
}
