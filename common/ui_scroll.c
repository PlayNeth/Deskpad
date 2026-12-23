/* The toolkit's scroll bars: drawn, and held (the thumb dragged, the arrows and the track repeating), for lists
 * and for custom widgets (UiBar). */
#include "ui_internal.h"

/* a vertical scroll bar: arrows, a dithered track, a raised thumb */
void ui_draw_scrollbar(Drawable d, int x, int y, int h, int first, int visible_n, int total)
{
	fill(d, x, y, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x, y, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	ui_arrow_up(d, x + 7, y + 7, first > 0 ? C_TEXT : C_SHADOW);
	fill(d, x, y + h - SCROLL_W, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x, y + h - SCROLL_W, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	ui_arrow_down(d, x + 7, y + h - SCROLL_W + 7, first + visible_n < total ? C_TEXT : C_SHADOW);
	int track = h - 2 * SCROLL_W;
	dither(d, x, y + SCROLL_W, SCROLL_W, track);
	if (total > visible_n && track > 8) {
		int th = track * visible_n / total;
		if (th < 8)
			th = 8;
		int ty = y + SCROLL_W + (int)((long long)(track - th) * first / (total - visible_n));   /* (pixels: big products) */
		fill(d, x, ty, SCROLL_W, th, C_FACE);
		bevel(d, x, ty, SCROLL_W, th, BEVEL_RAISED);
	}
}

void ui_scrollbar(Drawable d, int x, int y, int h, int first, int visible_n, int total)
{
	ui_draw_scrollbar(d, x, y, h, first, visible_n, total);
}

void ui_hscrollbar(Drawable d, int x, int y, int w, int first, int visible_n, int total)
{
	ui_draw_hscrollbar(d, x, y, w, first, visible_n, total);
}

/* a horizontal scroll bar */
void ui_draw_hscrollbar(Drawable d, int x, int y, int w, int first, int visible_n, int total)
{
	fill(d, x, y, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x, y, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	RGB a = first > 0 ? C_TEXT : C_SHADOW, b = first + visible_n < total ? C_TEXT : C_SHADOW;
	for (int k = 0; k < 4; k++)
		line(d, x + 6 + k, y + 7 - k, x + 6 + k, y + 7 + k, a);
	fill(d, x + w - SCROLL_W, y, SCROLL_W, SCROLL_W, C_FACE);
	bevel(d, x + w - SCROLL_W, y, SCROLL_W, SCROLL_W, BEVEL_RAISED);
	for (int k = 0; k < 4; k++)
		line(d, x + w - 7 - k, y + 7 - k, x + w - 7 - k, y + 7 + k, b);
	int track = w - 2 * SCROLL_W;
	dither(d, x + SCROLL_W, y, track, SCROLL_W);
	if (total > visible_n && track > 8) {
		int tw = track * visible_n / total;
		if (tw < 8)
			tw = 8;
		int tx = x + SCROLL_W + (int)((long long)(track - tw) * first / (total - visible_n));
		fill(d, tx, y, tw, SCROLL_W, C_FACE);
		bevel(d, tx, y, tw, SCROLL_W, BEVEL_RAISED);
	}
}

/* ---- a list's scroll bars: the thumb dragged (pixel by pixel), the arrows and the track held down ---- */

/* the thumb's place and length on a track of `track` pixels */
void ui_thumb(int track, int first, int vis, int total, int *pos, int *len)
{
	*len = total > vis ? track * vis / total : track;
	if (*len < 8)
		*len = 8;
	*pos = total > vis ? (int)((long long)(track - *len) * first / (total - vis)) : 0;
}

static int bar_where(const Widget *wd, const Lay *L, int axis, int *track, int *vis, int *total)
{
	*track = (axis ? wd->w - 4 - (L->vbar ? SCROLL_W : 0) : L->ih) - 2 * SCROLL_W;
	*vis = axis ? L->iw : L->ih;
	*total = axis ? ui_h_total(wd, L) : L->total * L->cell_h;
	return axis ? wd->hscroll : wd->scroll;
}

static void set_scroll(Widget *wd, int axis, int v)
{
	Lay L;
	ui_list_layout(wd, &L);
	if (axis)
		wd->hscroll = v;
	else
		wd->scroll = v;
	ui_clamp_scroll(wd, &L);
}

/* one step of an arrow or the track held down; the track's paging stops when the thumb reaches the pointer */
static int bar_step(Widget *wd)
{
	Lay L;
	ui_list_layout(wd, &L);
	int track, vis, total, first = bar_where(wd, &L, wd->sb_axis, &track, &vis, &total);
	if (wd->sb_page) {
		int pos, len;
		ui_thumb(track, first, vis, total, &pos, &len);
		int at = wd->sb_ptr - SCROLL_W;
		if ((wd->sb_step < 0 && at >= pos) || (wd->sb_step > 0 && at < pos + len))
			return 0;
	}
	int before = first;
	set_scroll(wd, wd->sb_axis, first + wd->sb_step);
	return (wd->sb_axis ? wd->hscroll : wd->scroll) != before;
}

void ui_list_bar_repeat(void *arg)
{
	Widget *wd = arg;
	if (wd->sb_drag != 3)
		return;
	if (bar_step(wd))
		ui_damage(wd);
	ui_timer(wd->sb_page ? 80 : 50, ui_list_bar_repeat, wd);   /* (and on, while it's held) */
}

void ui_list_bar_press(UiWindow *uw, Widget *wd, const Lay *L, int axis, int rel)
{
	int track, vis, total, first = bar_where(wd, L, axis, &track, &vis, &total), len = track + 2 * SCROLL_W;
	int line_px = axis ? L->cell_w : L->cell_h;
	wd->sb_axis = axis;
	wd->sb_ptr = rel;
	wd->sb_page = 0;
	uw->pressed = wd;
	uw->pressed_inside = 1;
	if (rel < SCROLL_W || rel >= len - SCROLL_W) {   /* an arrow: a line (an item's row) at a time */
		wd->sb_step = rel < SCROLL_W ? -line_px : line_px;
	} else {
		int pos, tl;
		ui_thumb(track, first, vis, total, &pos, &tl);
		if (rel - SCROLL_W >= pos && rel - SCROLL_W < pos + tl) {   /* the thumb: dragged */
			wd->sb_drag = axis ? 2 : 1;
			wd->sb_grab = rel - SCROLL_W - pos;
			return;
		}
		wd->sb_page = 1;   /* the track: a page at a time, toward the pointer */
		int page = vis - line_px > line_px ? vis - line_px : line_px;
		wd->sb_step = rel - SCROLL_W < pos ? -page : page;
	}
	wd->sb_drag = 3;
	bar_step(wd);
	ui_timer_cancel(ui_list_bar_repeat, wd);
	ui_timer(350, ui_list_bar_repeat, wd);   /* (held: repeats after a moment, as Windows' did) */
}

/* the pointer moved with the button held on a scroll bar */
void ui_list_bar_motion(Widget *wd, int x, int y)
{
	Lay L;
	ui_list_layout(wd, &L);
	int rel = wd->sb_axis ? x - wd->x - 2 : y - L.iy;
	wd->sb_ptr = rel;
	if (wd->sb_drag == 1 || wd->sb_drag == 2) {
		int track, vis, total, pos, len;
		int first = bar_where(wd, &L, wd->sb_axis, &track, &vis, &total);
		ui_thumb(track, first, vis, total, &pos, &len);
		int room = track - len, want = rel - SCROLL_W - wd->sb_grab;
		if (room > 0)
			set_scroll(wd, wd->sb_axis, (int)((long long)want * (total - vis) / room));
	}
}

void ui_list_bar_release(Widget *wd)
{
	wd->sb_drag = 0;
	ui_timer_cancel(ui_list_bar_repeat, wd);
}

/* ---- the same for custom widgets (UiBar) ---- */

void ui_bar_clamp(UiBar *b)
{
	if (b->first > b->total - b->vis)
		b->first = b->total - b->vis;
	if (b->first < 0)
		b->first = 0;
}

static void ubar_moved(UiBar *b)
{
	if (b->moved)
		b->moved();
	ui_damage(b->owner);
}

static int ubar_step(UiBar *b)
{
	if (b->page) {
		int pos, len;
		ui_thumb(b->h - 2 * SCROLL_W, b->first, b->vis, b->total, &pos, &len);
		int at = b->ptr - SCROLL_W;
		if ((b->step < 0 && at >= pos) || (b->step > 0 && at < pos + len))
			return 0;
	}
	int before = b->first;
	b->first += b->step;
	ui_bar_clamp(b);
	return b->first != before;
}

static void ubar_repeat(void *arg)
{
	UiBar *b = arg;
	if (b->held != 3 || !ui_window_alive(b->win))   /* (let go, or its window closed while it was held) */
		return;
	if (ubar_step(b))
		ubar_moved(b);
	ui_timer(b->page ? 80 : 50, ubar_repeat, b);
}

void ui_bar_press(UiBar *b, int rel, int h)
{
	b->win = b->owner->win;
	b->h = h;
	b->ptr = rel;
	b->page = 0;
	ui_bar_clamp(b);
	if (rel < SCROLL_W || rel >= h - SCROLL_W)
		b->step = rel < SCROLL_W ? -b->line : b->line;
	else {
		int pos, len;
		ui_thumb(h - 2 * SCROLL_W, b->first, b->vis, b->total, &pos, &len);
		if (rel - SCROLL_W >= pos && rel - SCROLL_W < pos + len) {
			b->held = 1;
			b->grab = rel - SCROLL_W - pos;
			return;
		}
		b->page = 1;
		int page = b->vis - b->line > b->line ? b->vis - b->line : b->line;
		b->step = rel - SCROLL_W < pos ? -page : page;
	}
	b->held = 3;
	if (ubar_step(b))
		ubar_moved(b);
	ui_timer_cancel(ubar_repeat, b);
	ui_timer(350, ubar_repeat, b);
}

void ui_bar_motion(UiBar *b, int rel)
{
	b->ptr = rel;
	if (b->held != 1)
		return;
	int track = b->h - 2 * SCROLL_W, pos, len, before = b->first;
	ui_thumb(track, b->first, b->vis, b->total, &pos, &len);
	int room = track - len;
	if (room > 0) {
		b->first = (int)((long long)(rel - SCROLL_W - b->grab) * (b->total - b->vis) / room);
		ui_bar_clamp(b);
	}
	if (b->first != before)
		ubar_moved(b);
}

void ui_bar_release(UiBar *b)
{
	b->held = 0;
	ui_timer_cancel(ubar_repeat, b);
}
