/* The toolkit's drawing: each kind of widget, and a window redrawn only where it changed. */
#include "ui_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define RADIO 12
#define COMBO_BTN 16

static void text_at(Surface *s, BFont *f, int x, int y_center, RGB c, const char *t)
{
	font_draw(f, s, x, y_center - font_height(f) / 2 + font_ascent(f), c, t, -1);
}

/* disabled: the engraved look (white shadow below-right, gray on top) */
static void text_state(Surface *s, BFont *f, int x, int yc, int disabled, const char *t)
{
	if (disabled) {
		text_at(s, f, x + 1, yc + 1, C_HILIGHT, t);
		text_at(s, f, x, yc, C_GRAYTEXT, t);
	} else
		text_at(s, f, x, yc, C_TEXT, t);
}

/* an access key's underline, in text drawn at x with its baseline at base (at: its byte + 1; 0: none): while
   they're shown */
static void key_line(UiWindow *uw, Surface *s, BFont *f, int x, int base, const char *t, int len, int at)
{
	if (len < 0)
		len = (int)strlen(t);
	if (at > 0 && at - 1 < len && ui_keys_shown(uw))
		font_underline(f, s, x, base, C_TEXT, t, len, at - 1);
}

static int baseline(BFont *f, int y_center)   /* (as text_at puts it) */
{
	return y_center - font_height(f) / 2 + font_ascent(f);
}

/* the dotted focus rectangle */
void ui_focus_rect(Drawable d, int x, int y, int w, int h)
{
	if (w < 2 || h < 2)
		return;
	GC gc = draw_gc();
	XSetForeground(ui_dpy, gc, pixel(C_TEXT));
	XSetLineAttributes(ui_dpy, gc, 1, LineOnOffDash, CapButt, JoinMiter);
	static const char dash[2] = {1, 1};
	XSetDashes(ui_dpy, gc, 0, dash, 2);
	drect(d, gc, x, y, (w - 1), (h - 1));
	XSetLineAttributes(ui_dpy, gc, 0, LineSolid, CapButt, JoinMiter);
}

void ui_check_mark(Drawable d, int x, int y, RGB c)
{
	for (int k = 0; k < 7; k++)   /* (upright runs, three pixels tall: down to the bottom, then up; whole at any scale) */
		fill(d, x + k, y + (k < 3 ? k + 2 : 6 - k), 1, 3, c);
}

void ui_arrow_down(Drawable d, int cx, int cy, RGB c)
{
	for (int k = 0; k < 4; k++)
		line(d, cx - 3 + k, cy - 1 + k, cx + 3 - k, cy - 1 + k, c);
}

void ui_arrow_up(Drawable d, int cx, int cy, RGB c)
{
	for (int k = 0; k < 4; k++)
		line(d, cx - 3 + k, cy + 2 - k, cx + 3 - k, cy + 2 - k, c);
}

int ui_tab_x(const Widget *wd, int i, int *w)   /* a tab header's left and width */
{
	int x = wd->x + 2;
	for (int k = 0; k < i; k++)
		x += font_width(ui_plain, wd->items[k], -1) + 12;
	*w = font_width(ui_plain, wd->items[i], -1) + 12;
	return x;
}

static void draw_tabs(UiWindow *uw, Widget *wd, Surface *s)
{
	if (wd->hide_tabs)
		return;
	Pixmap pm = s->pm;
	int x = wd->x, y = wd->y + TAB_H, w = wd->w, h = wd->h - TAB_H;
	/* the page: raised, like a dialog's panel */
	line(pm, x, y, x + w - 2, y, C_HILIGHT);
	line(pm, x, y, x, y + h - 2, C_HILIGHT);
	line(pm, x + w - 1, y, x + w - 1, y + h - 1, C_DKSHADOW);
	line(pm, x, y + h - 1, x + w - 1, y + h - 1, C_DKSHADOW);
	line(pm, x + w - 2, y + 1, x + w - 2, y + h - 2, C_SHADOW);
	line(pm, x + 1, y + h - 2, x + w - 2, y + h - 2, C_SHADOW);
	for (int i = 0; i < wd->nitems; i++) {
		int tw, tx = ui_tab_x(wd, i, &tw), sel = i == wd->value;
		int ty = wd->y + (sel ? 0 : 2), th = TAB_H - (sel ? 0 : 2) + (sel ? 1 : 0);
		if (sel) {   /* the chosen tab stands out and joins its page */
			tx -= 2;
			tw += 4;
			fill(pm, tx + 1, y - 1, tw - 2, 3, C_FACE);
		}
		line(pm, tx, ty + 2, tx, ty + th - (sel ? 1 : 0), C_HILIGHT);
		line(pm, tx + 1, ty + 1, tx + 1, ty + 1, C_HILIGHT);
		line(pm, tx + 2, ty, tx + tw - 3, ty, C_HILIGHT);
		line(pm, tx + tw - 2, ty + 1, tx + tw - 2, ty + 1, C_DKSHADOW);
		line(pm, tx + tw - 1, ty + 2, tx + tw - 1, ty + th - 1, C_DKSHADOW);
		line(pm, tx + tw - 2, ty + 2, tx + tw - 2, ty + th - 1, C_SHADOW);
		int lw = font_width(ui_plain, wd->items[i], -1);
		text_at(s, ui_plain, tx + (tw - lw) / 2, ty + TAB_H / 2 - (sel ? 0 : 1), C_TEXT, wd->items[i]);
		if (i < 24)
			key_line(uw, s, ui_plain, tx + (tw - lw) / 2, baseline(ui_plain, ty + TAB_H / 2 - (sel ? 0 : 1)), wd->items[i], -1,
			         wd->item_key_at[i]);
		if (sel && uw->focus == wd)
			ui_focus_rect(pm, tx + (tw - lw) / 2 - 2, ty + 3, lw + 4, TAB_H - 5);
	}
}

static int track_px(const Widget *wd, int v)   /* a trackbar value's x */
{
	int span = wd->max > wd->min ? wd->max - wd->min : 1;
	return wd->x + THUMB_W / 2 + (v - wd->min) * (wd->w - THUMB_W) / span;
}

static int track_py(const Widget *wd, int v)   /* an upright one's: the value's y (max at the top) */
{
	int span = wd->max > wd->min ? wd->max - wd->min : 1;
	return wd->y + THUMB_W / 2 + (wd->max - v) * (wd->h - THUMB_W) / span;
}

/* upright: the channel down the middle of its left part, the ticks on the right, the thumb pointing at them */
static void draw_vtrackbar(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int cx = wd->x + 8;
	bevel(pm, cx, wd->y + THUMB_W / 2 - 2, 4, wd->h - THUMB_W + 4, BEVEL_SUNKEN);
	/* (a tick every few notches when they'd crowd: Windows' volume sliders had about ten) */
	int step = wd->step > 0 ? wd->step : 1, n = (wd->max - wd->min) / step, every = 1;
	while (n / every > 0 && (wd->h - THUMB_W) * every / n < 7)
		every++;
	for (int v = wd->min; v <= wd->max; v += step) {
		if ((v - wd->min) / step % every && v != wd->max)
			continue;
		int py = track_py(wd, v), end = v == wd->min || v == wd->max;
		line(pm, wd->x + 23, py, wd->x + 24 + end, py, C_TEXT);
	}
	int tx = wd->x, ty = track_py(wd, wd->value) - THUMB_W / 2;
	fill(pm, tx, ty, 16, THUMB_W, C_FACE);
	for (int k = 0; k < 5; k++)
		line(pm, tx + 16 + k, ty + k + 1, tx + 16 + k, ty + THUMB_W - 2 - k, C_FACE);
	line(pm, tx, ty, tx + 15, ty, C_HILIGHT);
	line(pm, tx, ty, tx, ty + THUMB_W - 2, C_HILIGHT);
	line(pm, tx + 16, ty, tx + 21, ty + 5, C_HILIGHT);
	line(pm, tx, ty + THUMB_W - 1, tx + 15, ty + THUMB_W - 1, C_DKSHADOW);
	line(pm, tx + 1, ty + THUMB_W - 2, tx + 15, ty + THUMB_W - 2, C_SHADOW);
	line(pm, tx + 16, ty + THUMB_W - 1, tx + 22, ty + 5, C_DKSHADOW);
	line(pm, tx + 16, ty + THUMB_W - 2, tx + 21, ty + 5, C_SHADOW);
	if (wd->disabled)
		dither(pm, tx + 2, ty + 2, 12, THUMB_W - 4);
	if (uw->focus == wd)
		ui_focus_rect(pm, wd->x - 2, wd->y - 2, 30, wd->h + 4);
}

static void draw_trackbar(UiWindow *uw, Widget *wd, Surface *s)
{
	if (wd->view) {
		draw_vtrackbar(uw, wd, s);
		return;
	}
	Pixmap pm = s->pm;
	int cy = wd->y + 8;
	bevel(pm, wd->x + THUMB_W / 2 - 2, cy, wd->w - THUMB_W + 4, 4, BEVEL_SUNKEN);
	/* ticks: one per step, the ends a little longer (as Windows drew them) */
	int step = wd->step > 0 ? wd->step : 1, many = (wd->max - wd->min) / step > (wd->w - THUMB_W) / 3;
	for (int v = wd->min; v <= wd->max; v += step) {
		if (many && v != wd->min && v != wd->max)
			continue;   /* (too dense to draw: only the ends) */
		int px = track_px(wd, v), end = v == wd->min || v == wd->max;
		line(pm, px, wd->y + 23, px, wd->y + 24 + end, C_TEXT);
	}
	/* the thumb: raised, pointing down at the ticks */
	int tx = track_px(wd, wd->value) - THUMB_W / 2, ty = wd->y;
	RGB face = C_FACE;
	fill(pm, tx, ty, THUMB_W, 16, face);
	for (int k = 0; k < 5; k++)
		line(pm, tx + k + 1, ty + 16 + k, tx + THUMB_W - 2 - k, ty + 16 + k, face);
	line(pm, tx, ty, tx + THUMB_W - 2, ty, C_HILIGHT);
	line(pm, tx, ty, tx, ty + 15, C_HILIGHT);
	line(pm, tx, ty + 16, tx + 5, ty + 21, C_HILIGHT);
	line(pm, tx + THUMB_W - 1, ty, tx + THUMB_W - 1, ty + 15, C_DKSHADOW);
	line(pm, tx + THUMB_W - 2, ty + 1, tx + THUMB_W - 2, ty + 15, C_SHADOW);
	line(pm, tx + THUMB_W - 1, ty + 16, tx + 5, ty + 22, C_DKSHADOW);
	line(pm, tx + THUMB_W - 2, ty + 16, tx + 5, ty + 21, C_SHADOW);
	if (wd->disabled)
		dither(pm, tx + 2, ty + 2, THUMB_W - 4, 12);
	if (uw->focus == wd)
		ui_focus_rect(pm, wd->x - 2, wd->y - 2, wd->w + 4, 30);
}

/* the message box icons when the theme has none: Windows' round white balloon with a blue letter
 * (information, question), or the red circle with a white cross (error), the yellow sign (warning) */
static void message_icon(Pixmap pm, Surface *s, int x, int y, const char *kind)
{
	GC gc = draw_gc();
	int err = !strcmp(kind, "error"), warn = !strcmp(kind, "warning");
	if (warn) {
		XPoint tri[] = {{x + 16, y + 2}, {x + 31, y + 29}, {x + 1, y + 29}};
		XSetForeground(ui_dpy, gc, pixel((RGB){255, 220, 0}));
		dpoly(pm, gc, tri, 3, 1);
		XSetForeground(ui_dpy, gc, pixel(C_TEXT));
		dpoly(pm, gc, (XPoint[]){{x + 16, y + 2}, {x + 31, y + 29}, {x + 1, y + 29}, {x + 16, y + 2}}, 4, 0);
		fill(pm, x + 15, y + 11, 3, 10, C_TEXT);
		fill(pm, x + 15, y + 23, 3, 3, C_TEXT);
		return;
	}
	XSetForeground(ui_dpy, gc, pixel(C_SHADOW));   /* (a soft shadow, then the balloon) */
	darc(pm, gc, x + 3, y + 3, 28, 28, 0, 360 * 64, 1);
	XSetForeground(ui_dpy, gc, pixel(err ? (RGB){120, 0, 0} : C_TEXT));
	darc(pm, gc, x + 1, y + 1, 28, 28, 0, 360 * 64, 1);
	XSetForeground(ui_dpy, gc, pixel(err ? (RGB){220, 30, 30} : C_WINDOW));
	darc(pm, gc, x + 2, y + 2, 26, 26, 0, 360 * 64, 1);
	if (err) {
		for (int k = 0; k < 12; k++) {
			fill(pm, x + 8 + k, y + 9 + k, 3, 1, C_WINDOW);
			fill(pm, x + 19 - k, y + 9 + k, 3, 1, C_WINDOW);
		}
		return;
	}
	const char *letter = !strcmp(kind, "question") ? "?" : "i";
	static BFont *big;
	if (!big)
		big = font_open(ui_dpy, "Times New Roman,Liberation Serif,DejaVu Serif:pixelsize=20:bold");
	BFont *f = big ? big : ui_bold;
	font_draw(f, s, x + 15 - font_width(f, letter, -1) / 2, y + 15 - font_height(f) / 2 + font_ascent(f),
	          (RGB){0, 0, 200}, letter, -1);
}

/* a text's lines in width w: each one's bytes, its skipped break counted in (take | skip << 12); how many */
static int wrap_text(BFont *f, const char *p, int w, unsigned short *lens, int max)
{
	int n = 0;
	while (*p && n < max) {
		int take = font_line(f, p, -1, w);
		if (take > 0xfff)
			take = 0xfff;
		int skip = 0;
		if (p[take] == '\n')
			skip = 1;
		else
			while (skip < 15 && p[take + skip] == ' ')
				skip++;
		lens[n++] = (unsigned short)(take | (skip << 12));
		p += take + skip;
	}
	return n;
}

/* a check box's or radio button's lines: one, unless it's given the height of two and its words want them */
int ui_check_lines(Widget *wd)
{
	int lh = font_height(ui_plain) + 1, tw = wd->w - (wd->type == UI_CHECK ? CHECK : RADIO) - 6;
	if (wd->h < 2 * lh - 1 || font_width(ui_plain, wd->text, -1) <= tw) {
		wd->wrap_ok = 0;
		return wd->wrap_n = 1;
	}
	if (!wd->wrap_ok || wd->wrap_w != wd->w) {
		wd->wrap_w = (short)wd->w;
		wd->wrap_n = wrap_text(ui_plain, wd->text, tw, wd->wrap_len, 48);
		wd->wrap_ok = 1;
	}
	return wd->wrap_n;
}

int ui_label_h(const char *text, int w)
{
	unsigned short lens[48];
	return wrap_text(ui_plain, text, w, lens, 48) * (font_height(ui_plain) + 1) + 2;
}

int ui_check_h(const char *text, int w)
{
	unsigned short lens[48];
	int n = font_width(ui_plain, text, -1) + 19 <= w ? 1 : wrap_text(ui_plain, text, w - 19, lens, 48);
	return n < 2 ? 18 : n * (font_height(ui_plain) + 1) + 2;
}

int ui_text_lines(const char *text, int w, int b)
{
	unsigned short lens[48];
	return wrap_text(b ? ui_bold : ui_plain, text, w, lens, 48);
}

static void draw_widget_as(UiWindow *uw, Widget *wd, Surface *s);

/* (a widget keeping its content left to right in a mirrored window: drawn the right way round into a surface of
   its own, then laid in flipped, which the window's flip to the screen undoes) */
static void draw_widget(UiWindow *uw, Widget *wd, Surface *s)
{
	if (!s->mirror || !wd->keep_ltr) {
		draw_widget_as(uw, wd, s);
		return;
	}
	static Surface ltr;
	surface_ensure(&ltr, uw->w, uw->h);
	ltr.mirror = 0;
	/* (its place and the few pixels round it a widget may draw on (a sunken edge): what the window has there, turned
	   back first, so what the widget leaves alone comes back as it was; the clip set aside meanwhile, the widget's
	   place in the other surface not being where the clip's is) */
	int mx = wd->x - 3, my = wd->y - 3, mw = wd->w + 6, mh = wd->h + 6;
	int px = dpX(mx), py = dpY(my), pw = dpw(mx, mw), ph = dpw(my, mh);
	draw_clip_suspend(&ltr);
	draw_flipped_part(&ltr, s->pic, px, py, px, py, pw, ph);
	draw_widget_as(uw, wd, &ltr);
	draw_clip_resume(s);
	draw_flipped_part(s, ltr.pic, px, py, px, py, pw, ph);
}

static void draw_label(UiWindow *uw, Widget *wd, Surface *s)
{
	/* word-wrapped to its width; '\n' breaks a line, "\n\n" leaves a blank one. The breaks are worked
	 * out once per text and width (wrap_len: each line's bytes, its skipped break counted in) */
	BFont *f = wd->value ? ui_bold : ui_plain;
	if (!wd->wrap_ok || wd->wrap_w != wd->w) {
		wd->wrap_w = (short)wd->w;
		wd->wrap_n = wrap_text(f, wd->text, wd->w, wd->wrap_len, 48);
		wd->wrap_ok = 1;
	}
	int y = wd->y + font_ascent(f), lh = font_height(f) + 1, n = wd->wrap_n;
	int cut = wd->clip && n > (wd->h + 1) / lh;   /* (more than fits: the last line that does ends in "...") */
	if (cut)
		n = (wd->h + 1) / lh > 0 ? (wd->h + 1) / lh : 1;
	const char *p = wd->text;
	for (int k = 0; k < n; k++) {
		int take = wd->wrap_len[k] & 0xfff, skip = wd->wrap_len[k] >> 12;
		/* (each line laid out as part of its paragraph: the text from the last line break to the next) */
		if (p == wd->text || p[-1] == '\n')
			font_paragraph(p, (int)strcspn(p, "\n"));
		char line[600];
		const char *t = p;
		int len = take;
		if (cut && k == n - 1) {   /* (as many whole characters as fit with the dots, not only its whole words) */
			int dots = font_width(f, "...", 3), all = (int)strcspn(p, "\n");
			if (len > 590)
				len = 590;
			for (int more = len; more < all && more < 590 && font_width(f, p, more) + dots <= wd->w; len = more)
				while (++more < all && ((unsigned char)p[more] & 0xc0) == 0x80)
					;
			while (len > 0 && font_width(f, p, len) + dots > wd->w)
				while (--len > 0 && ((unsigned char)p[len] & 0xc0) == 0x80)
					;
			while (len > 0 && p[len - 1] == ' ')
				len--;
			snprintf(line, sizeof line, "%.*s...", len, p);
			t = line, len += 3;
		}
		if (wd->disabled) {
			font_draw(f, s, wd->x + 1, y + 1, C_HILIGHT, t, len);
			font_draw(f, s, wd->x, y, C_GRAYTEXT, t, len);
		} else
			font_draw(f, s, wd->x, y, C_TEXT, t, len);
		int kb = wd->key_at - 1 - (int)(p - wd->text);   /* (the access key's place in this line) */
		if (wd->key_at && kb >= 0 && kb < (t == p ? take : len - 3))
			key_line(uw, s, f, wd->x, y, t, len, kb + 1);
		y += lh;
		p += take + skip;
	}
	font_paragraph(NULL, 0);
}

static void draw_button(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int focused = uw->focus == wd, yc = wd->y + wd->h / 2;
	int down = uw->pressed == wd && uw->pressed_inside;
	int x = wd->x, y = wd->y, w = wd->w, h = wd->h;
	fill(pm, x, y, w, h, C_FACE);
	int outline = (wd->is_default && !(focused == 0 && uw->focus && uw->focus->type == UI_BUTTON)) || focused;
	if (outline) {   /* the default (or focused) button: a black outline round it */
		fill(pm, x, y, w, 1, C_TEXT);
		fill(pm, x, y + h - 1, w, 1, C_TEXT);
		fill(pm, x, y, 1, h, C_TEXT);
		fill(pm, x + w - 1, y, 1, h, C_TEXT);
		x++, y++, w -= 2, h -= 2;
	}
	if (down) {   /* pressed: flat, a shadow line inside */
		fill(pm, x, y, w, 1, C_SHADOW);
		fill(pm, x, y + h - 1, w, 1, C_SHADOW);
		fill(pm, x, y, 1, h, C_SHADOW);
		fill(pm, x + w - 1, y, 1, h, C_SHADOW);
	} else
		bevel(pm, x, y, w, h, BEVEL_RAISED);
	int tw = font_width(ui_plain, wd->text, -1);
	text_state(s, ui_plain, wd->x + (wd->w - tw) / 2 + down, yc + down, wd->disabled, wd->text);
	key_line(uw, s, ui_plain, wd->x + (wd->w - tw) / 2 + down, baseline(ui_plain, yc + down), wd->text, -1, wd->key_at);
	if (focused)
		ui_focus_rect(pm, wd->x + 4, wd->y + 4, wd->w - 8, wd->h - 8);
}

/* a check box's square or a radio button's circle, with its mark */
static void draw_check_box(UiWindow *uw, Widget *wd, Pixmap pm, int bx, int by)
{
	int down = uw->pressed == wd && uw->pressed_inside;
	RGB inside = wd->disabled || down ? C_FACE : C_WINDOW, mark = wd->disabled ? C_GRAYTEXT : C_TEXT;
	if (wd->type == UI_CHECK) {
		fill(pm, bx, by, CHECK, CHECK, inside);
		bevel(pm, bx, by, CHECK, CHECK, BEVEL_SUNKEN);
		if (wd->value)
			ui_check_mark(pm, bx + 3, by + 3, mark);
	} else {
		GC gc = draw_gc();
		const RGB ring[2][2] = {{C_SHADOW, C_HILIGHT}, {C_DKSHADOW, C_LIGHT}};   /* (dark at the top left, light below) */
		for (int k = 0; k < 2; k++)
			for (int half = 0; half < 2; half++) {
				XSetForeground(ui_dpy, gc, pixel(ring[k][half]));
				darc(pm, gc, bx + k, by + k, RADIO - 2 * k, RADIO - 2 * k, (45 + 180 * half) * 64, 180 * 64, 1);
			}
		XSetForeground(ui_dpy, gc, pixel(inside));
		darc(pm, gc, bx + 2, by + 2, RADIO - 4, RADIO - 4, 0, 360 * 64, 1);
		if (wd->value) {
			XSetForeground(ui_dpy, gc, pixel(mark));
			darc(pm, gc, bx + 4, by + 4, 4, 4, 0, 360 * 64, 1);
		}
	}
}

/* (one given the height of two lines wraps, as a BS_MULTILINE one does: its lines centred on the box) */
static void draw_check_lines(UiWindow *uw, Widget *wd, Surface *s, int tx, int yc)
{
	int lh = font_height(ui_plain) + 1, top = yc - (wd->wrap_n * lh - 1) / 2, y = top + font_ascent(ui_plain), widest = 0;
	const char *p = wd->text;
	font_paragraph(p, (int)strlen(p));
	for (int k = 0; k < wd->wrap_n; k++, y += lh) {
		int take = wd->wrap_len[k] & 0xfff, skip = wd->wrap_len[k] >> 12, lw = font_width(ui_plain, p, take);
		if (wd->disabled) {
			font_draw(ui_plain, s, tx + 1, y + 1, C_HILIGHT, p, take);
			font_draw(ui_plain, s, tx, y, C_GRAYTEXT, p, take);
		} else
			font_draw(ui_plain, s, tx, y, C_TEXT, p, take);
		int kb = wd->key_at - 1 - (int)(p - wd->text);
		if (wd->key_at && kb >= 0 && kb < take)
			key_line(uw, s, ui_plain, tx, y, p, take, kb + 1);
		if (lw > widest)
			widest = lw;
		p += take + skip;
	}
	font_paragraph(NULL, 0);
	if (uw->focus == wd)
		ui_focus_rect(s->pm, tx - 2, top - 1, widest + 4, wd->wrap_n * lh + 1);
}

/* a check box or a radio button, with its words */
static void draw_check(UiWindow *uw, Widget *wd, Surface *s)
{
	int yc = wd->y + wd->h / 2;
	int bx = wd->x, by = yc - (wd->type == UI_CHECK ? CHECK : RADIO) / 2;
	draw_check_box(uw, wd, s->pm, bx, by);
	int tx = bx + (wd->type == UI_CHECK ? CHECK : RADIO) + 5;
	if (ui_check_lines(wd) == 1) {
		text_state(s, ui_plain, tx, yc, wd->disabled, wd->text);
		key_line(uw, s, ui_plain, tx, baseline(ui_plain, yc), wd->text, -1, wd->key_at);
		if (uw->focus == wd)
			ui_focus_rect(s->pm, tx - 2, yc - font_height(ui_plain) / 2 - 1, font_width(ui_plain, wd->text, -1) + 4,
			              font_height(ui_plain) + 2);
		return;
	}
	draw_check_lines(uw, wd, s, tx, yc);
}

/* (Windows 2000's: blocks; going round when how much isn't known) */
static void draw_progress(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	/* (as many blocks as begin inside it: the last one is cut where the bar ends, as Windows cuts it, so a full
	   bar is full to its edge whatever its width) */
	int step = 10, inside = wd->w - 4, n = inside > 0 ? (inside + step - 1) / step : 0;
	if (wd->max > 0) {
		int v = wd->value < 0 ? 0 : wd->value > wd->max ? wd->max : wd->value;
		for (int i = 0, lit = (int)((long long)n * v / wd->max); i < lit; i++) {
			int bw = inside - i * step < 8 ? inside - i * step : 8;
			fill(pm, wd->x + 2 + i * step, wd->y + 2, bw, wd->h - 4, C_SELECT);
		}
	} else
		for (int i = 0; i < 5 && n; i++) {
			int at = (wd->value + i) % n * step, bw = inside - at < 8 ? inside - at : 8;
			fill(pm, wd->x + 2 + at, wd->y + 2, bw, wd->h - 4, C_SELECT);
		}
}

static void draw_group(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int ty = wd->y + font_height(ui_plain) / 2;
	line(pm, wd->x, ty, wd->x + wd->w - 2, ty, C_SHADOW);
	line(pm, wd->x, ty, wd->x, wd->y + wd->h - 2, C_SHADOW);
	line(pm, wd->x, wd->y + wd->h - 2, wd->x + wd->w - 2, wd->y + wd->h - 2, C_SHADOW);
	line(pm, wd->x + wd->w - 2, ty, wd->x + wd->w - 2, wd->y + wd->h - 2, C_SHADOW);
	line(pm, wd->x + 1, ty + 1, wd->x + wd->w - 3, ty + 1, C_HILIGHT);
	line(pm, wd->x + 1, ty + 1, wd->x + 1, wd->y + wd->h - 3, C_HILIGHT);
	line(pm, wd->x, wd->y + wd->h - 1, wd->x + wd->w - 1, wd->y + wd->h - 1, C_HILIGHT);
	line(pm, wd->x + wd->w - 1, ty, wd->x + wd->w - 1, wd->y + wd->h - 1, C_HILIGHT);
	if (*wd->text) {
		int tw = font_width(ui_plain, wd->text, -1);
		fill(pm, wd->x + 6, wd->y, tw + 4, font_height(ui_plain), C_FACE);
		text_state(s, ui_plain, wd->x + 8, ty, wd->disabled, wd->text);
	}
}

static void draw_combo(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int focused = uw->focus == wd, yc = wd->y + wd->h / 2;
	fill(pm, wd->x, wd->y, wd->w, wd->h, wd->disabled ? C_FACE : C_WINDOW);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int bx = wd->x + wd->w - 2 - COMBO_BTN, by = wd->y + 2, bh = wd->h - 4;
	int open = ui_drop.owner == wd;
	fill(pm, bx, by, COMBO_BTN, bh, C_FACE);
	if (open) {
		fill(pm, bx, by, COMBO_BTN, 1, C_SHADOW);
		fill(pm, bx, by, 1, bh, C_SHADOW);
		fill(pm, bx + COMBO_BTN - 1, by, 1, bh, C_SHADOW);
		fill(pm, bx, by + bh - 1, COMBO_BTN, 1, C_SHADOW);
	} else
		bevel(pm, bx, by, COMBO_BTN, bh, BEVEL_RAISED);
	ui_arrow_down(pm, bx + COMBO_BTN / 2 - 1 + open, by + bh / 2 - 1 + open, wd->disabled ? C_GRAYTEXT : C_TEXT);
	const char *t = wd->value >= 0 && wd->value < wd->nitems ? wd->items[wd->value] : "";
	int tw = wd->w - COMBO_BTN - 8;
	if (focused && !wd->disabled) {
		fill(pm, wd->x + 3, wd->y + 3, tw + 1, wd->h - 6, C_SELECT);
		font_draw_fit(ui_plain, s, wd->x + 4, yc - font_height(ui_plain) / 2 + font_ascent(ui_plain), tw - 2, C_SELTEXT, t);
		ui_focus_rect(pm, wd->x + 3, wd->y + 3, tw + 1, wd->h - 6);
	} else
		font_draw_fit(ui_plain, s, wd->x + 4, yc - font_height(ui_plain) / 2 + font_ascent(ui_plain), tw - 2,
		              wd->disabled ? C_GRAYTEXT : C_TEXT, t);
}

static void draw_icon(Widget *wd, Surface *s)
{
	Picture p = icons_lookup(wd->icon_name, wd->icon_size);
	if (p)
		icons_draw(s, p, wd->x, wd->y, wd->icon_size);
	else if (wd->draw)
		wd->draw(wd, s);
	else if (!strncmp(wd->icon_name, "dialog-", 7))
		message_icon(s->pm, s, wd->x, wd->y, wd->icon_name + 7);
}

/* flat names; the open one sunken */
static void draw_menubar(UiWindow *uw, Widget *wd, Surface *s)
{
	int yc = wd->y + wd->h / 2;
	int x = wd->x + 2;
	BFont *bf = ui_bar_font(wd);
	for (int i = 0; i < wd->nitems; i++) {
		int tw = font_width(bf, wd->items[i], -1) + 14;
		if (i == wd->anchor)
			bevel(s->pm, x, wd->y + 1, tw, wd->h - 2, BEVEL_THIN_IN);
		text_at(s, bf, x + 7 + (i == wd->anchor), yc + (i == wd->anchor), C_TEXT, wd->items[i]);
		if (i < 24)
			key_line(uw, s, bf, x + 7 + (i == wd->anchor), baseline(bf, yc + (i == wd->anchor)), wd->items[i], -1,
			         wd->item_key_at[i]);
		x += tw;
	}
}

static void draw_widget_as(UiWindow *uw, Widget *wd, Surface *s)
{
	switch (wd->type) {
	case UI_LABEL:
		draw_label(uw, wd, s);
		break;
	case UI_BUTTON:
		draw_button(uw, wd, s);
		break;
	case UI_CHECK:
	case UI_RADIO:
		draw_check(uw, wd, s);
		break;
	case UI_PROGRESS:
		draw_progress(wd, s);
		break;
	case UI_GROUP:
		draw_group(wd, s);
		break;
	case UI_TABS:
		draw_tabs(uw, wd, s);
		break;
	case UI_TRACKBAR:
		draw_trackbar(uw, wd, s);
		break;
	case UI_COMBO:
		draw_combo(uw, wd, s);
		break;
	case UI_EDIT:
		ui_draw_edit(uw, wd, s);
		break;
	case UI_LIST:
		ui_draw_list(uw, wd, s);
		break;
	case UI_ICON:
		draw_icon(wd, s);
		break;
	case UI_CUSTOM:
		wd->caret_box[2] = 0;   /* (it says where it is, if it has one) */
		if (wd->draw)
			wd->draw(wd, s);
		break;
	case UI_MENUBAR:
		draw_menubar(uw, wd, s);
		break;
	}
}


/* a menu bar's font: the menus' own, when it fits in the bar (a bar's height is its window's: else the windows') */
BFont *ui_bar_font(const Widget *wd)
{
	return font_height(ui_menu_plain) <= wd->h - 4 ? ui_menu_plain : ui_plain;
}

int ui_menubar_at(const Widget *wd, int x, int *ix, int *iw)
{
	int bx = wd->x + 2;
	for (int i = 0; i < wd->nitems; i++) {
		int tw = font_width(ui_bar_font(wd), wd->items[i], -1) + 14;
		if (x >= bx && x < bx + tw) {
			*ix = bx, *iw = tw;
			return i;
		}
		bx += tw;
	}
	return -1;
}

/* ---------- redrawing only what changed ---------- */

/* what a widget looks like, in one number: any change in it means a redraw. Lists leave out their
 * selection and focus (they repaint just the two items those touch) */
static unsigned widget_sig(UiWindow *uw, Widget *wd, int keys_too)
{
	unsigned h = 2166136261u;
#define MIX(v) (h = (h ^ (unsigned)(v)) * 16777619u)
	MIX(ui_visible(wd));
	MIX(wd->disabled);
	MIX(wd->x), MIX(wd->y), MIX(wd->w), MIX(wd->h);
	MIX(wd->scroll), MIX(wd->nitems), MIX((uintptr_t)wd->items), MIX(wd->view);
	if (wd->type != UI_LIST) {
		MIX(wd->value);
		MIX(uw->focus == wd);
	}
	MIX(uw->pressed == wd && uw->pressed_inside);
	MIX(wd->min), MIX(wd->max), MIX(wd->caret), MIX(wd->all_selected), MIX(wd->hscroll);
	MIX(wd->sel_on), MIX(wd->sel_at);
	if (wd->type == UI_EDIT && uw->focus == wd)
		MIX(ui_caret_shown(wd));
	if (wd->type == UI_MENUBAR)
		MIX(wd->anchor);
	if (keys_too) {   /* (its access keys, and whether their lines show) */
		int keys = wd->key_at;
		if (wd->type == UI_TABS || wd->type == UI_MENUBAR)
			for (int i = 0; i < 24; i++)
				keys |= wd->item_key_at[i], MIX(wd->item_key_at[i]);
		MIX(wd->key_at);
		MIX(keys && ui_keys_shown(uw));
	}
	if (wd->type == UI_LIST) {
		MIX(wd->dim_gen), MIX(wd->highlight), MIX(wd->editing), MIX(wd->band);
		if (wd->band)
			MIX(wd->band_x0), MIX(wd->band_y0), MIX(wd->band_x1), MIX(wd->band_y1);
	}
	for (const char *t = wd->text; *t; t++)
		MIX(*t);
#undef MIX
	return h;
}

/* (lists: the item chosen and the focus; tab strips: their look but for the access keys, a change only in which
   redraws just the tabs, not their page) */
static int sig_value(UiWindow *uw, Widget *wd)
{
	return wd->type == UI_LIST ? (wd->value + 1) | ((uw->focus == wd) << 30)
	       : wd->type == UI_TABS ? (int)widget_sig(uw, wd, 0) : 0;
}

static void snapshot(UiWindow *uw)
{
	for (Widget *wd = uw->first; wd; wd = wd->next) {
		wd->sig = widget_sig(uw, wd, 1);
		wd->sig_value = sig_value(uw, wd);
		if (wd->sel && wd->sel_prev)
			memcpy(wd->sel_prev, wd->sel, (size_t)wd->nitems);
	}
}

static int sel_changed(const Widget *wd)
{
	return wd->sel && wd->sel_prev && memcmp(wd->sel, wd->sel_prev, (size_t)wd->nitems) != 0;
}

/* the window's drawing, x, y, w x h of it, onto the screen: as it is, or flipped left to right for a window laid out
   right to left (its text and pictures drawn flipped already, so they come out the right way round) */
static void present(UiWindow *uw, int x, int y, int w, int h)
{
	if (!uw->buf.mirror) {
		dcopy(uw->buf.pm, uw->xwin, draw_gc(), x, y, w, h, x, y);
		return;
	}
	if (!uw->xpic) {
		XWindowAttributes wa;
		XGetWindowAttributes(ui_dpy, uw->xwin, &wa);
		uw->xpic = XRenderCreatePicture(ui_dpy, uw->xwin, XRenderFindVisualFormat(ui_dpy, wa.visual), 0, NULL);
		if (!uw->xpic)
			return;
	}
	int W = dpx(uw->w), dx = dpx(x), dw = dpw(x, w), dy = dpx(y), dh = dpw(y, h);
	if (dw <= 0 || dh <= 0)
		return;
	int px = W - dx - dw;   /* (where it goes: the same distance from the other side) */
	XTransform t = {{{XDoubleToFixed(-1), 0, XDoubleToFixed(W)}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(ui_dpy, uw->buf.pic, &t);
	XRenderComposite(ui_dpy, PictOpSrc, uw->buf.pic, None, uw->xpic, px, dy, 0, 0, px, dy, (unsigned)dw, (unsigned)dh);
	XRenderSetPictureTransform(ui_dpy, uw->buf.pic, &id);
}

/* (into a picture of it, drawn_whole's, as well: xwin is that then, no window) */
void ui_present(UiWindow *uw, int x, int y, int w, int h)
{
	int menus = ui_menus_over(1);
	present(uw, x, y, w, h);
	if (menus)
		ui_menus_over(0);
}

int *ui_event_x(XEvent *e)
{
	return e->type == ButtonPress || e->type == ButtonRelease ? &e->xbutton.x
	       : e->type == MotionNotify ? &e->xmotion.x
	       : e->type == EnterNotify || e->type == LeaveNotify ? &e->xcrossing.x : NULL;
}

void ui_event_logical(XEvent *e)
{
	draw_event(e);
	if (!ui_rtl)
		return;
	int *x = ui_event_x(e);
	if (x)
		*x = ui_logical_x(e->xany.window, *x);
}

int ui_logical_x(Window xwin, int x)
{
	if (ui_rtl)
		for (UiWindow *uw = ui_windows; uw; uw = uw->next)
			if (uw->xwin == xwin)
				return uw->buf.mirror ? uw->w - 1 - x : x;
	return x;
}

/* redraws what's inside the rectangles (the widgets underneath, clipped) and puts them on screen */
void ui_redraw_rects(UiWindow *uw, XRectangle *r, int n)
{
	surface_ensure(&uw->buf, uw->w, uw->h);
	for (int k = 0; k < n; k++) {
		draw_clip(&uw->buf, r[k].x, r[k].y, r[k].width, r[k].height);
		fill(uw->buf.pm, r[k].x, r[k].y, r[k].width, r[k].height, C_FACE);
		for (Widget *wd = uw->first; wd; wd = wd->next)
			if (ui_visible(wd) && wd->x - 3 < r[k].x + r[k].width && r[k].x < wd->x + wd->w + 3 &&
			    wd->y - 3 < r[k].y + r[k].height && r[k].y < wd->y + wd->h + 3)
				draw_widget(uw, wd, &uw->buf);
		if (uw->on_overlay)
			uw->on_overlay(uw, &uw->buf);
		draw_unclip(&uw->buf);
		ui_present(uw, r[k].x, r[k].y, r[k].width, r[k].height);
	}
	if (ui_checking)   /* (what's come to be shown since: a progress window's file) */
		ui_check_window(uw);
}

void ui_refresh(UiWindow *uw)
{
	ui_keys_update(uw);
	XRectangle r[32];
	int n = 0, all = 0;
	for (Widget *wd = uw->first; wd && !all; wd = wd->next) {
		unsigned sig = widget_sig(uw, wd, 1);
		int lv = sig_value(uw, wd);
		if (sig == wd->sig && lv == wd->sig_value && !sel_changed(wd))
			continue;
		if (wd->type == UI_TABS && lv == wd->sig_value && !wd->hide_tabs && n <= 28) {
			r[n++] = (XRectangle){(short)wd->x, (short)wd->y, (unsigned short)wd->w, (unsigned short)(TAB_H + 1)};
			continue;
		}
		if (wd->type == UI_TABS || n > 28) {
			all = 1;
			break;
		}
		if (sig == wd->sig) {   /* a list's selection or focus moved: just the items that look different */
			XRectangle a;
			int old = (wd->sig_value & ~(1 << 30)) - 1, cnt = 0;
			for (int i = 0; i < wd->nitems && n < 30; i++) {
				int differs = i == old || i == wd->value || (wd->sel && wd->sel[i] != wd->sel_prev[i]);
				if (differs && ui_item_rect(wd, i, &a)) {
					if (++cnt > 24)
						break;
					r[n++] = a;
				}
			}
			if (cnt > 24) {   /* (many: the list as a whole) */
				n -= 24;
				r[n++] = (XRectangle){(short)wd->x, (short)wd->y, (unsigned short)wd->w, (unsigned short)wd->h};
			} else if (n >= 30) {   /* (no room left to list them: everything) */
				all = 1;
				break;
			}
			continue;
		}
		r[n++] = (XRectangle){(short)(wd->x - 3), (short)(wd->y - 3), (unsigned short)(wd->w + 6),
		                      (unsigned short)(wd->h + 6)};   /* (focus rectangles reach outside a little) */
	}
	if (all)
		ui_redraw(uw);
	else if (n) {
		ui_redraw_rects(uw, r, n);
		snapshot(uw);
	}
}

void ui_damage_rect(UiWindow *uw, int x, int y, int w, int h)
{
	if (x < 0)
		w += x, x = 0;
	if (y < 0)
		h += y, y = 0;
	if (x + w > uw->w)
		w = uw->w - x;
	if (y + h > uw->h)
		h = uw->h - y;
	if (w <= 0 || h <= 0)
		return;
	XRectangle r = {(short)x, (short)y, (unsigned short)w, (unsigned short)h};
	ui_redraw_rects(uw, &r, 1);
}

void ui_damage(Widget *wd)   /* (a custom widget whose look changed outside the toolkit's view) */
{
	if (!ui_visible(wd) || wd->w <= 0 || wd->h <= 0)   /* (not laid out yet: nothing to show) */
		return;
	XRectangle r = {(short)(wd->x - 3), (short)(wd->y - 3), (unsigned short)(wd->w + 6), (unsigned short)(wd->h + 6)};
	ui_redraw_rects(wd->win, &r, 1);
}

void ui_redraw(UiWindow *uw)
{
	ui_keys_update(uw);
	surface_ensure(&uw->buf, uw->w, uw->h);
	fill(uw->buf.pm, 0, 0, uw->w, uw->h, C_FACE);
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (ui_visible(wd))
			draw_widget(uw, wd, &uw->buf);
	if (ui_checking)
		ui_check_window(uw);
	if (uw->on_overlay)
		uw->on_overlay(uw, &uw->buf);
	ui_present(uw, 0, 0, uw->w, uw->h);
	snapshot(uw);
}

void ui_draw_etched(Widget *wd, Surface *s)
{
	line(s->pm, wd->x, wd->y, wd->x + wd->w - 1, wd->y, C_SHADOW);
	line(s->pm, wd->x, wd->y + 1, wd->x + wd->w - 1, wd->y + 1, C_HILIGHT);
}
