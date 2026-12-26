/* Charts and pictures on the sheet: chosen, moved and sized with the mouse; and the box charts are made and changed in. */
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int chart_on = -1;
static struct { int what, x, y, x0, y0, w0, h0, nx, ny, nw, nh; } held;   /* (what: 1 moved; else 2 + which handle) */
static int least(const Chart *c) { return c->pic ? 8 : 80; }

static int px(int v) { return v * zoom / 100; }

/* where one is in the window; 0: none of it's in sight */
static int where(const Chart *c, int *x, int *y, int *w, int *h)
{
	*w = px(c->w), *h = px(c->h);
	if (!cell_corner(c->r, c->c, *w > *h ? *w : *h, x, y))
		return 0;
	*x += px(c->x), *y += px(c->y);
	return 1;
}

static void handle_at(int i, int x, int y, int w, int h, int *hx, int *hy)   /* (0 to 7, round it from the top left) */
{
	static const int at[8][2] = {{0, 0}, {1, 0}, {2, 0}, {2, 1}, {2, 2}, {1, 2}, {0, 2}, {0, 1}};
	*hx = x + at[i][0] * (w - 1) / 2, *hy = y + at[i][1] * (h - 1) / 2;
}

void charts_draw(Surface *s)
{
	const Tab *t = cur();
	int x, y, w, h, ax, ay, aw, ah;
	if (chart_on >= t->nchart)
		chart_on = -1;
	for (int i = 0; i < t->nchart; i++) {
		const Chart *c = &t->chart[i];
		if (!where(c, &x, &y, &w, &h))
			continue;
		cells_area(c->r, c->c, &ax, &ay, &aw, &ah);
		if (x >= ax + aw || y >= ay + ah || x + w <= ax || y + h <= ay || aw < 1 || ah < 1)
			continue;
		draw_clip(s, ax, ay, aw, ah);
		Paper *p = paper_screen(s, 0, 0, 1);
		chart_draw(p, c, x, y, w, h, zoom / 75.0);   /* (its letters are points: 4/3 of a pixel) */
		paper_free(p);
		if (i == chart_on) {
			for (int k = 0; k < 8; k++) {
				int hx, hy;
				handle_at(k, x, y, w, h, &hx, &hy);
				fill(s->pm, hx - 3, hy - 3, 7, 7, C_TEXT), fill(s->pm, hx - 2, hy - 2, 5, 5, C_WINDOW);
			}
			if (held.what) {   /* (where it'd go) */
				const int r[4][4] = {{held.nx, held.ny, held.nw, 1}, {held.nx, held.ny + held.nh - 1, held.nw, 1}, {held.nx, held.ny, 1, held.nh}, {held.nx + held.nw - 1, held.ny, 1, held.nh}};
				for (int k = 0; k < 4; k++)
					fill(s->pm, r[k][0], r[k][1], r[k][2], r[k][3], C_SELECT);
			}
		}
		draw_unclip(s);
	}
}

static int over(int px_, int py)   /* (the one on top there) */
{
	const Tab *t = cur();
	int x, y, w, h, ax, ay, aw, ah;
	for (int i = t->nchart - 1; i >= 0; i--) {
		if (!where(&t->chart[i], &x, &y, &w, &h))
			continue;
		cells_area(t->chart[i].r, t->chart[i].c, &ax, &ay, &aw, &ah);
		int m = i == chart_on ? 4 : 0;
		if (px_ >= x - m && px_ < x + w + m && py >= y - m && py < y + h + m && px_ >= ax && py >= ay && px_ < ax + aw && py < ay + ah)
			return i;
	}
	return -1;
}

static void put(void)   /* (let go: there) */
{
	Tab *t = cur();
	int r, c, dx, dy;
	if (held.nx == held.x0 && held.ny == held.y0 && held.nw == held.w0 && held.nh == held.h0)
		return;
	cell_under(held.nx, held.ny, &r, &c, &dx, &dy);
	int pic = t->chart[chart_on].pic != NULL;
	edit_begin(book, held.what == 1 ? pic ? _("Move Picture") : _("Move Chart") : pic ? _("Size Picture") : _("Size Chart"));
	edit_charts(book, book->active);
	Chart *q = &t->chart[chart_on];
	q->r = r, q->c = c, q->x = dx, q->y = dy;
	if (held.nw != held.w0) q->w = held.nw * 100 / zoom;
	if (held.nh != held.h0) q->h = held.nh * 100 / zoom;
	edit_end(book);
	refresh();
}

int charts_event(XEvent *e)
{
	const Tab *t = cur();
	if (e->type == ButtonPress) {
		static Time last;
		const XButtonEvent *b = &e->xbutton;
		int i = ed.mode ? -1 : over(b->x, b->y), x, y, w, h;
		if (i < 0) {
			if (chart_on >= 0)
				chart_on = -1, ui_damage(grid);
			return 0;
		}
		int twice = b->button == Button1 && b->time - last < 400 && i == chart_on;
		last = twice ? 0 : b->time;
		chart_on = i;
		ui_damage(grid);
		if (b->button == Button3) {
			context_menu(3, b->x_root, b->y_root);
			return 1;
		}
		if (b->button != Button1)
			return 1;
		if (twice) {
			chart_edit();
			return 1;
		}
		where(&t->chart[i], &x, &y, &w, &h);
		held.what = 1, held.x = b->x, held.y = b->y, held.x0 = held.nx = x, held.y0 = held.ny = y, held.w0 = held.nw = w, held.h0 = held.nh = h;
		for (int k = 0; k < 8; k++) {
			int hx, hy;
			handle_at(k, x, y, w, h, &hx, &hy);
			if (abs(b->x - hx) <= 5 && abs(b->y - hy) <= 5)
				held.what = 2 + k;
		}
		return 1;
	}
	if (chart_on < 0 || chart_on >= t->nchart)   /* (it went while it was held) */
		held.what = 0;
	if (!held.what)
		return 0;
	if (e->type == MotionNotify) {
		int dx = e->xmotion.x - held.x, dy = e->xmotion.y - held.y, k = held.what - 2;
		if (held.what == 1)
			held.nx = held.x0 + dx, held.ny = held.y0 + dy;
		else {
			int left = k == 0 || k == 6 || k == 7, right = k >= 2 && k <= 4, top = k <= 2, foot = k >= 4 && k <= 6;
			held.nw = held.w0 + (right ? dx : left ? -dx : 0), held.nh = held.h0 + (foot ? dy : top ? -dy : 0);
			const Chart *q = &t->chart[chart_on];
			int l = least(q);
			held.nw = held.nw < l ? l : held.nw, held.nh = held.nh < l ? l : held.nh;
			if (q->pic && !(k & 1)) {   /* (by a corner, a picture keeps its shape: as large as the farther of the two ways makes it) */
				if ((double)held.nw * held.h0 > (double)held.nh * held.w0)
					held.nh = (int)((double)held.nw * held.h0 / held.w0 + 0.5);
				else
					held.nw = (int)((double)held.nh * held.w0 / held.h0 + 0.5);
			}
			held.nx = left ? held.x0 + held.w0 - held.nw : held.x0, held.ny = top ? held.y0 + held.h0 - held.nh : held.y0;
		}
		int ax, ay, aw, ah;
		cells_area(t->chart[chart_on].r, t->chart[chart_on].c, &ax, &ay, &aw, &ah);
		if (held.what == 1)   /* (some of it stays where it can be taken hold of) */
			held.nx = held.nx < ax && !cur()->left ? ax : held.nx > ax + aw - 20 ? ax + aw - 20 : held.nx, held.ny = held.ny < ay ? ay : held.ny > ay + ah - 20 ? ay + ah - 20 : held.ny;
		ui_damage(grid);
	} else if (e->type == ButtonRelease) {
		put();
		held.what = 0;
		ui_damage(grid);
	}
	return 1;
}

void over_drop(const char *what)
{
	edit_begin(book, what);
	edit_charts(book, book->active);
	chart_drop(cur(), chart_on);
	edit_end(book);
	chart_on = -1;
	refresh();
}

int charts_key(KeySym k)
{
	Tab *t = cur();
	if (chart_on < 0 || chart_on >= t->nchart)
		return 0;
	int dx = k == XK_Left || k == XK_KP_Left ? -5 : k == XK_Right || k == XK_KP_Right ? 5 : 0, dy = k == XK_Up || k == XK_KP_Up ? -5 : k == XK_Down || k == XK_KP_Down ? 5 : 0;
	if (k == XK_Escape)
		chart_on = -1, ui_damage(grid);
	else if (k == XK_Return || k == XK_KP_Enter)
		chart_edit();
	else if (k == XK_Delete || k == XK_KP_Delete || k == XK_BackSpace) {
		over_drop(t->chart[chart_on].pic ? _("Delete Picture") : _("Delete Chart"));
	} else if (dx || dy) {
		int x, y, w, h;
		if (where(&t->chart[chart_on], &x, &y, &w, &h)) {
			held.what = 1, held.x0 = x, held.y0 = y, held.w0 = held.nw = w, held.h0 = held.nh = h, held.nx = x + dx, held.ny = y + dy;
			put();
			held.what = 0;
		}
	} else
		return 0;
	return 1;
}

/* ---------- the box ---------- */

static UiWindow *box;
static Chart now;
static int editing, on_slot;            /* (which of the sheet's; -1: a new one. The sheet) */
static int slot, by_rows, heads, labels;
static Rect from;
static Widget *view, *kind_c, *stack_c, *title_e, *xname_e, *yname_e, *legend_c, *points_c, *values_c, *grid_c, *range_e, *heads_c, *labels_c, *rows_c, *ser_c, *ser_b;
enum { W = 660, H = 420, VW = 340 };

/* the series of a range: columns of numbers (or rows), their names on top and what they're of at the left */
static void series_of(Chart *c, int sl, Rect q, int rows, int hd, int lb)
{
	Series was[64];
	int had = c->n > 64 ? 64 : c->n;
	for (int i = 0; i < had; i++)
		was[i] = c->s[i];
	for (int i = 0; i < c->n; i++)
		free(c->s[i].text);
	free(c->s), c->s = NULL, c->n = 0;
	int a = rows ? q.r0 + hd : q.c0 + lb, z = rows ? q.r1 : q.c1, v0 = rows ? q.c0 + lb : q.r0 + hd, v1 = rows ? q.c1 : q.r1;
	for (int i = a; i <= z && c->n < 64; i++) {
		Series *s = series_add(c);
		s->vals = (Place){sl, rows ? (Rect){i, v0, i, v1} : (Rect){v0, i, v1, i}};
		if (rows ? lb : hd)
			s->name = (Place){sl, rows ? (Rect){i, q.c0, i, q.c0} : (Rect){q.r0, i, q.r0, i}};
		if (rows ? hd : lb)
			s->cats = (Place){sl, rows ? (Rect){q.r0, v0, q.r0, v1} : (Rect){v0, q.c0, v1, q.c0}};
		if (c->n <= had)   /* (looking as the one that was there) */
			s->color = was[c->n - 1].color, s->as = was[c->n - 1].as, s->pile = was[c->n - 1].pile, s->second = was[c->n - 1].second;
	}
}

static int same_place(const Place *a, const Place *b) { return a->slot == b->slot && (a->slot < 0 || !memcmp(&a->q, &b->q, sizeof a->q)); }

/* the range its series came from, if one does it */
static int range_of(const Chart *c)
{
	Rect u = {ROWS, COLS, -1, -1};
	int sl = -1;
	for (int i = 0; i < c->n; i++)
		for (int k = 0; k < 3; k++) {
			const Place *p = k == 0 ? &c->s[i].name : k == 1 ? &c->s[i].cats : &c->s[i].vals;
			if (p->slot < 0)
				continue;
			if (sl >= 0 && sl != p->slot)
				return 0;
			sl = p->slot;
			u.r0 = p->q.r0 < u.r0 ? p->q.r0 : u.r0, u.c0 = p->q.c0 < u.c0 ? p->q.c0 : u.c0, u.r1 = p->q.r1 > u.r1 ? p->q.r1 : u.r1, u.c1 = p->q.c1 > u.c1 ? p->q.c1 : u.c1;
		}
	for (int k = 0; k < 8 && sl >= 0; k++) {
		Chart t = {0};
		int same = 1;
		series_of(&t, sl, u, k & 1, k >> 1 & 1, k >> 2 & 1);
		same = t.n == c->n;
		for (int i = 0; i < t.n && same; i++)
			same = same_place(&t.s[i].name, &c->s[i].name) && same_place(&t.s[i].cats, &c->s[i].cats) && same_place(&t.s[i].vals, &c->s[i].vals);
		chart_free(&t);
		if (same) {
			slot = sl, from = u, by_rows = k & 1, heads = k >> 1 & 1, labels = k >> 2 & 1;
			return 1;
		}
	}
	return 0;
}

static void view_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	double k = (double)w->w / now.w, kk = (double)w->h / now.h;
	k = k < kk ? k : kk;
	int cw = (int)(now.w * k), ch = (int)(now.h * k);
	Paper *p = paper_screen(s, 0, 0, 1);
	chart_draw(p, &now, w->x + (w->w - cw) / 2, w->y + (w->h - ch) / 2, cw, ch, k * 4 / 3);
	paper_free(p);
}

static void series_shows(void)
{
	char t[64][100];
	const char *items[64];
	int n = now.n > 64 ? 64 : now.n, was = ser_c->value;
	for (int i = 0; i < n; i++)
		series_name(&now.s[i], i, t[i], sizeof t[i]), items[i] = t[i];
	ui_set_items(ser_c, items, n);
	ser_c->value = was >= 0 && was < n ? was : n ? 0 : -1;
}

static void shows(void)   /* (what goes with this kind) */
{
	int k = now.kind, round = k == CH_PIE || k == CH_RING;
	stack_c->disabled = k > CH_AREA;
	xname_e->disabled = yname_e->disabled = round || k == CH_RADAR, grid_c->disabled = round;
	points_c->disabled = k != CH_LINE && k != CH_RADAR;
	ser_c->disabled = ser_b->disabled = round;
	ui_redraw(box);
}

static void changed(Widget *w)
{
	char **to = w == title_e ? &now.title : w == xname_e ? &now.xname : w == yname_e ? &now.yname : NULL;
	if (to)
		free(*to), *to = *w->text ? strdup(w->text) : NULL;
	now.kind = kind_c->value, now.stack = stack_c->value < 0 ? 0 : stack_c->value;
	static const int leg[] = {CH_NO_LEGEND, CH_RIGHT, CH_BELOW, CH_ABOVE};
	now.legend = leg[legend_c->value < 0 ? 0 : legend_c->value];
	now.points = points_c->value, now.labels = values_c->value, now.grid = grid_c->value;
	shows();
}

static void range_shows(void)
{
	char t[200] = "", a[16], z[16];
	cell_name(a, sizeof a, from.r0, from.c0), cell_name(z, sizeof z, from.r1, from.c1);
	if (slot >= 0 && book->tab[slot]) {
		const char *n = book->tab[slot]->name;
		int plain = slot == on_slot;
		snprintf(t, sizeof t, plain ? "%s%s:%s" : "'%.100s'!%s:%s", plain ? "" : n, a, z);
	}
	ui_set_text(range_e, t);
}

static void range_changed(Widget *w)
{
	(void)w;
	if (!place_parse(book, range_e->text, GC(on_slot, 0), D_LOCAL, &slot, &from) || !book->tab[slot])
		return;   /* (not all typed yet) */
	from.r1 = from.r1 == ROWS - 1 ? book->tab[slot]->maxrow : from.r1, from.c1 = from.c1 == COLS - 1 ? book->tab[slot]->maxcol : from.c1;
	by_rows = rows_c->value == 1, heads = heads_c->value, labels = labels_c->value;
	if (from.r1 >= from.r0 && from.c1 >= from.c0)
		series_of(&now, slot, from, by_rows, heads, labels);
	series_shows();
	ui_redraw(box);
}

static void swatch_draw(Widget *w, Surface *s)
{
	int i = ser_c->value;
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	if (i >= 0 && i < now.n && !w->disabled) {
		uint32_t c = now.s[i].color ? now.s[i].color & 0xffffff : plot_color(NULL, i);
		fill(s->pm, w->x + 5, w->y + 5, w->w - 10, w->h - 10, C_DKSHADOW);
		fill(s->pm, w->x + 6, w->y + 6, w->w - 12, w->h - 12, (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c});
	}
}
static void colored(int c)
{
	int i = ser_c->value;
	if (i >= 0 && i < now.n)
		now.s[i].color = c < 0 ? 0 : 0xff000000u | (uint32_t)c;
	ui_redraw(box);
}
static int swatch_event(Widget *w, XEvent *e)
{
	int i = ser_c->value;
	if (e->type == ButtonPress && e->xbutton.button == Button1 && i >= 0 && i < now.n && !w->disabled)
		palette_open(box, w->x, w->y - 160, _("Automatic"), now.s[i].color ? (int)(now.s[i].color & 0xffffff) : -1, colored);
	return 1;
}
static void series_chosen(Widget *w) { (void)w, ui_damage(ser_b); }
static void overlay(UiWindow *w, Surface *s) { palette_draw(w, s); }

static void gone(UiWindow *w) { (void)w, box = NULL, chart_free(&now); }
static void no(Widget *w) { ui_close(w->win); }

static void done(Widget *w)
{
	(void)w;
	Tab *t = book->tab[on_slot];
	if (!t || editing >= t->nchart) {
		ui_close(box);
		return;
	}
	edit_begin(book, editing < 0 ? _("Insert Chart") : _("Edit Chart"));
	edit_charts(book, on_slot);
	Chart *c = editing < 0 ? chart_add(t) : &t->chart[editing];
	chart_free(c);
	*c = chart_copy(&now);
	if (on_slot == book->active)
		chart_on = editing < 0 ? t->nchart - 1 : editing;
	edit_end(book);
	ui_close(box);
	win->focus = grid;
	refresh();
}

static void open_box(void)
{
	const char *const kinds[CH_KINDS] = {_("Column Chart"), _("Bar Chart"), _("Line Chart"), _("Areas"), _("Pie"), _("Ring"), _("Points (X and Y)"), _("Radar")}, *const stacks[] = {_("Side by side"), _("Stacked"), _("Stacked, as parts of 100%")},
		*const legs[] = {_("None"), _("On the right"), _("Below"), _("Above")}, *const ways[] = {_("Each column"), _("Each row")};
	if (box)
		ui_close(box);
	if (!(box = ui_window(editing < 0 ? _("Insert Chart") : _("Edit Chart"), W, H, 1)))
		return;
	box->on_destroy = gone, box->on_overlay = overlay;
	ui_window_icon_named(box, "deskpad-sheet");
	view = ui_add(box, UI_CUSTOM, 12, 12, VW, 210, "");
	view->draw = view_draw;
	/* what it's of */
	int y = 230, x = 12, lw;
	ui_add(box, UI_GROUP, x, y, VW, 146, _("Data"));
	lw = ui_text_w(_("Cells:"), 0) + 8;
	ui_add(box, UI_LABEL, x + 12, y + 23, lw, 16, _("Cells:"));
	range_e = ui_add(box, UI_EDIT, x + 12 + lw, y + 20, VW - 24 - lw, 21, "");
	lw = ui_text_w(_("A series is:"), 0) + 8;
	ui_add(box, UI_LABEL, x + 12, y + 50, lw, 16, _("A series is:"));
	rows_c = ui_add(box, UI_COMBO, x + 12 + lw, y + 47, 130, 21, "");
	ui_set_items(rows_c, ways, 2), rows_c->value = by_rows;
	heads_c = ui_add(box, UI_CHECK, x + 12, y + 74, VW - 24, 18, _("The first row has names"));
	labels_c = ui_add(box, UI_CHECK, x + 12, y + 95, VW - 24, 18, _("The first column has names"));
	heads_c->value = heads, labels_c->value = labels;
	range_shows();
	range_e->on_change = rows_c->on_change = heads_c->on_change = labels_c->on_change = range_changed;
	lw = ui_text_w(_("Color of:"), 0) + 8;
	ui_add(box, UI_LABEL, x + 12, y + 121, lw, 16, _("Color of:"));
	ser_c = ui_add(box, UI_COMBO, x + 12 + lw, y + 118, VW - 24 - lw - 46, 21, "");
	ser_b = ui_add(box, UI_CUSTOM, x + VW - 12 - 40, y + 117, 40, 23, "");
	ser_b->draw = swatch_draw, ser_b->event = swatch_event, ser_c->on_change = series_chosen;
	/* how it looks */
	x = 12 + VW + 16;
	int w = W - x - 12;
	const char *const l[] = {_("Kind:"), _("Series:"), _("Title:"), _("Below the axis:"), _("Beside the axis:"), _("Legend:")};
	lw = 0;
	for (int i = 0; i < 6; i++)
		lw = ui_text_w(l[i], 0) > lw ? ui_text_w(l[i], 0) : lw;
	lw += 10;
	Widget **const f[] = {&kind_c, &stack_c, &title_e, &xname_e, &yname_e, &legend_c};
	const char *const txt[] = {"", "", now.title, now.xname, now.yname, ""};
	for (int i = 0; i < 6; i++) {
		int combo = i < 2 || i == 5, fy = 12 + i * 29;
		ui_add(box, UI_LABEL, x, fy + 3, lw, 16, l[i]);
		*f[i] = ui_add(box, combo ? UI_COMBO : UI_EDIT, x + lw, fy, w - lw, 21, txt[i] ? txt[i] : "");
		(*f[i])->on_change = changed;
	}
	ui_set_items(kind_c, kinds, CH_KINDS), kind_c->value = now.kind;
	ui_set_items(stack_c, stacks, 3), stack_c->value = now.stack;
	ui_set_items(legend_c, legs, 4), legend_c->value = now.legend;
	const struct { Widget **w; const char *t; int v; } c[] = {{&values_c, _("Write the values on it"), now.labels}, {&points_c, _("Mark each point of a line"), now.points}, {&grid_c, _("Lines across, to read it by"), now.grid}};
	for (int i = 0; i < 3; i++) {
		*c[i].w = ui_add(box, UI_CHECK, x, 192 + i * 22, w, 18, c[i].t);
		(*c[i].w)->value = c[i].v, (*c[i].w)->on_change = changed;
	}
	Widget *b = ui_add(box, UI_BUTTON, W - 12 - 75 * 2 - 6, H - 35, 75, 23, _("OK"));
	b->on_change = done, b->is_default = 1;
	b = ui_add(box, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	b->on_change = no, b->is_cancel = 1;
	series_shows(), shows();
	XSetTransientForHint(ui_display(), box->xwin, win->xwin);
	ui_show(box);
}

void chart_edit(void)
{
	const Tab *t = cur();
	if (chart_on < 0 || chart_on >= t->nchart || t->chart[chart_on].pic || !edit_commit())
		return;
	if (box)
		ui_close(box);
	now = chart_copy(&t->chart[chart_on]), editing = chart_on, on_slot = book->active;
	if (!range_of(&now))
		slot = -1, from = (Rect){0}, by_rows = 0, heads = labels = 1;
	open_box();
}

void chart_insert(void)
{
	if (!edit_commit())
		return;
	if (box)
		ui_close(box);
	Tab *t = cur();
	Rect q = chosen();
	q = q.r0 == q.r1 && q.c0 == q.c1 ? table_at(q.r0, q.c0) : q;
	q.r1 = q.r1 > t->maxrow ? t->maxrow : q.r1, q.c1 = q.c1 > t->maxcol ? t->maxcol : q.c1;
	if (q.r1 < q.r0 || q.c1 < q.c0) {
		ui_message(_("Insert Chart"), _("Choose the cells it's to show first, or one of the table they're in."));
		return;
	}
	slot = book->active, from = q, heads = labels = 0;
	/* (a first row of words over numbers is their names; a first column of words, or dates, what they're of) */
	int words = 0, nums = 0;
	for (int c = q.c0 + (q.c1 > q.c0); c <= q.c1; c++)
		words += book_val(book, gcol(c), q.r0).t == T_STR, nums += book_val(book, gcol(c), q.r0).t == T_NUM;
	heads = q.r1 > q.r0 && words && !nums;
	words = nums = 0;
	for (int r = q.r0 + heads; r <= q.r1 && r < q.r0 + 200; r++) {
		Cell k = book_get(book, gcol(q.c0), r);
		int date = k.v.t == T_NUM && fmt_is_date(book->fmt[book->style[k.st].fmt]);
		words += k.v.t == T_STR || date, nums += k.v.t == T_NUM && !date;
	}
	labels = q.c1 > q.c0 && words > nums;
	if (heads && q.c1 > q.c0 && !book_val(book, gcol(q.c0), q.r0).t)   /* (nothing in the corner: names both ways) */
		labels = 1;
	by_rows = q.c1 - q.c0 > q.r1 - q.r0;
	now = (Chart){.kind = CH_COLUMN, .legend = CH_RIGHT, .grid = 1, .w = 480, .h = 288};
	series_of(&now, slot, from, by_rows, heads, labels);
	if (now.n == 1)
		now.legend = CH_NO_LEGEND;
	/* beside them, when that's in sight; else over the middle of what is */
	int x, y, w, h, ax, ay, aw, ah;
	cells_area(ROWS - 1, COLS - 1, &ax, &ay, &aw, &ah);
	cell_rect((Rect){q.r0, q.c0, q.r1, q.c1}, &x, &y, &w, &h);
	x += w + 12, y = y < ay + 8 ? ay + 8 : y;
	if (x < ax || x + px(now.w) > ax + aw) {   /* (beneath them, then) */
		int foot = y + h + 12;
		x = ax + (aw - px(now.w)) / 2;
		y = foot + px(now.h) <= ay + ah ? foot : y;
	}
	if (y + px(now.h) > ay + ah)
		y = ay + (ah - px(now.h)) / 2;
	cell_under(x < ax ? ax : x, y < ay ? ay : y, &now.r, &now.c, &now.x, &now.y);
	editing = -1, on_slot = book->active;
	open_box();
}

void charts_closed(void)
{
	chart_on = -1, held.what = 0;
	if (box)
		ui_close(box);
}
