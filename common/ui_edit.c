/* The toolkit's text boxes: the caret, the selection, lines that wrap, typing and the clipboard. */
#include "ui_internal.h"
#include "clip.h"
#include "icons.h"
#include "input.h"

#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>

void ui_edit_select(Widget *wd, int from, int to)
{
	int len = (int)strlen(wd->text);
	from = from < 0 ? 0 : from > len ? len : from;
	to = to < 0 ? 0 : to > len ? len : to;
	wd->all_selected = 0;
	wd->sel_on = 1, wd->sel_at = from;
	wd->caret = to;
}

/* the caret blinks (Control Panel > Keyboard: [keyboard] cursor_blink, a whole blink in ms; 0: steady) in the text
 * box, or the widget with a caret of its own, that has the focus in the window with the keyboard: none in the others,
 * and nothing wakes for them. It shows at once after each key */
static int caret_on = 1, blink_ms, blinking;

static int takes_caret(const UiWindow *w)
{
	const Widget *f = w->focus;
	return f && (f->type == UI_EDIT || f->has_caret) && !f->disabled && ui_visible(f);
}

int ui_caret_shown(const Widget *wd) { return caret_on && wd->win->focused && wd->win->focus == wd; }

/* where it is across its window, before that's mirrored (a keep_ltr widget has drawn it the other way round) */
static int caret_across(const Widget *f)
{
	return f->type == UI_CUSTOM && f->keep_ltr && f->win->buf.mirror ? 2 * f->x + f->w - f->caret_box[0] - f->caret_box[2]
	                                                                 : f->caret_box[0];
}

/* drawn again where its caret is, and no more: a page, or a sheet, needn't be */
static void blink(Widget *f)
{
	if (f->type != UI_CUSTOM)
		ui_damage(f);
	else if (f->caret_box[2] > 0)
		ui_damage_rect(f->win, caret_across(f), f->caret_box[1], f->caret_box[2], f->caret_box[3]);
}

int ui_caret_foot(const UiWindow *uw, int *x, int *y)
{
	const Widget *f = uw->focus;
	if (!takes_caret(uw) || f->caret_box[2] <= 0)
		return 0;
	int at = caret_across(f), foot = f->caret_box[1] + f->caret_box[3];
	int right = f->x + f->w - 1, bottom = f->y + f->h;   /* (scrolled out of view: the widget's nearest edge) */
	at = at > right ? right : at < f->x ? f->x : at;
	foot = foot > bottom ? bottom : foot < f->y ? f->y : foot;
	*x = dpx(uw->buf.mirror ? uw->w - at - f->caret_box[2] : at), *y = dpx(foot);
	return 1;
}

void ui_caret_is(Widget *wd, int x, int y, int w, int h)
{
	wd->caret_box[0] = x, wd->caret_box[1] = y, wd->caret_box[2] = w, wd->caret_box[3] = h;
}

static void caret_tick(void *arg)
{
	(void)arg;
	blinking = 0;
	int menu = ui_pmenu.m[0].win != None;   /* (one's open, and has the keyboard: it waits, as it is) */
	caret_on = menu ? caret_on : !caret_on;
	for (UiWindow *w = ui_windows; w; w = w->next)
		if (w->focused && takes_caret(w)) {
			if (!menu)
				blink(w->focus);
			blinking = 1;
		}
	if (blinking)
		ui_timer(blink_ms / 2, caret_tick, NULL);
	else
		caret_on = 1;
}

void ui_caret_focus(UiWindow *uw, int in)
{
	if (uw->focused == in)
		return;
	uw->focused = in;
	if (!takes_caret(uw))
		return;
	if (in)
		ui_caret_restart();
	ui_damage(uw->focus);
}

void ui_caret_restart(void)   /* (a key, or the focus moved: shown, and blinking from now) */
{
	blink_ms = input_cursor_blink();
	caret_on = 1;
	if (blinking)
		ui_timer_cancel(caret_tick, NULL);
	blinking = 0;
	if (blink_ms > 0) {
		blinking = 1;
		ui_timer(blink_ms / 2, caret_tick, NULL);
	}
}

/* a password box shows a star for each character: the text drawn, and where a byte offset falls */
static const char *edit_shown(const Widget *wd, int *len)
{
	static char stars[sizeof wd->text];
	if (!wd->password) {
		*len = (int)strlen(wd->text);
		return wd->text;
	}
	int n = 0;
	for (const unsigned char *p = (const unsigned char *)wd->text; *p; p++)
		if ((*p & 0xc0) != 0x80)
			stars[n++] = '*';
	stars[n] = 0;
	*len = n;
	return stars;
}

static int edit_x(const Widget *wd, int byte)
{
	if (!wd->password)
		return font_width(ui_plain, wd->text, byte);
	int chars = 0, len;
	for (int i = 0; i < byte && wd->text[i]; i++)
		chars += ((unsigned char)wd->text[i] & 0xc0) != 0x80;
	return font_width(ui_plain, edit_shown(wd, &len), chars);
}

/* what's selected (bytes a to b): the whole when all_selected, else from sel_at to the caret; 0 when nothing is */
static int edit_sel(const Widget *wd, int *a, int *b)
{
	int len = (int)strlen(wd->text);
	if (wd->all_selected && len) {
		*a = 0, *b = len;
		return 1;
	}
	if (!wd->sel_on)
		return 0;
	int s = wd->sel_at > len ? len : wd->sel_at, c = wd->caret > len ? len : wd->caret;
	if (s == c)
		return 0;
	*a = s < c ? s : c, *b = s < c ? c : s;
	return 1;
}

/* ----- edits that wrap ----- */

static int next_char(const char *t, int i);

#define WRAP_PAD 3     /* (inside the bevel, each side) */
#define WRAP_MAX 64

static int line_width(const char *t, int a, int b)   /* (without the spaces hanging at its end) */
{
	while (b > a && t[b - 1] == ' ')
		b--;
	return font_width(ui_plain, t + a, b - a);
}


/* where each line starts, wrapping at width w: at the last space that fits (spaces hang past the edge, as in a
   word processor), else at the last character that fits. Returns how many lines (at least 1); start[n] = the end */
static int wrap_lines(const char *t, int w, int *start)
{
	int len = (int)strlen(t), n = 0, p = 0;
	start[n++] = 0;
	while (p < len && n < WRAP_MAX) {
		/* the most that fits, found by halves (a longer piece is never narrower: trailing spaces aside, which
		   line_width leaves out), then the spaces after it, which hang */
		int lo = p, hi = len;
		while (lo < hi) {
			int mid = lo + (hi - lo + 1) / 2;
			while (mid < len && ((unsigned char)t[mid] & 0xc0) == 0x80)   /* (not inside a character) */
				mid++;
			if (mid > hi || line_width(t, p, mid) > w)
				hi = mid - 1;
			else
				lo = mid;
			while (hi > lo && hi < len && ((unsigned char)t[hi] & 0xc0) == 0x80)
				hi--;
		}
		int fit = lo;
		while (fit < len && t[fit] == ' ')
			fit++;
		if (fit >= len)
			break;
		int last_space = -1;   /* (a word that doesn't fit goes to the next line whole, if a space came before it) */
		for (int k = fit; k > p && last_space < 0; k--)
			if (t[k - 1] == ' ' || font_break_before(t, k))   /* (or between Chinese/Japanese characters) */
				last_space = k;
		int end = last_space > p ? last_space : fit > p ? fit : next_char(t, p);
		start[n++] = p = end;
	}
	start[n] = len;
	return n;
}

static int wrap_line_of(const int *start, int n, int byte)
{
	int l = 0;
	while (l + 1 < n && byte >= start[l + 1])
		l++;
	return l;
}

void ui_edit_fit(const Widget *wd, int min_w, int max_w, int *w, int *h)
{
	int start[WRAP_MAX + 1], n = wrap_lines(wd->text, max_w - 2 * WRAP_PAD - 2, start), widest = 0;
	for (int l = 0; l < n; l++) {
		int lw = line_width(wd->text, start[l], start[l + 1]);
		widest = lw > widest ? lw : widest;
	}
	*w = widest + 2 * WRAP_PAD + 2 + 2;   /* (and room for the caret) */
	*w = *w > max_w ? max_w : *w < min_w ? min_w : *w;
	*h = n * font_height(ui_plain) + 6;
}

/* an edit's text running right to left (Arabic, Hebrew): laid out from the right, its places counted from there */
static int edit_rtl(const Widget *wd)
{
	return !wd->password && font_text_rtl(wd->text, -1);
}

/* where byte i falls across the field (fw wide), from the text's start at *tx (the field's coordinates, which it
   also scrolls so the caret stays in sight): left to right, as far as the text before it is wide; right to left,
   from the text's right end, which sits at the field's right while it fits */
static int edit_vis(Widget *wd, int i, int fw, int *tx)
{
	int w = edit_x(wd, (int)strlen(wd->text)), x = edit_x(wd, i);
	int rtl = edit_rtl(wd), v = rtl ? w - x : x, vc = rtl ? w - edit_x(wd, wd->caret) : edit_x(wd, wd->caret);
	if (rtl && w <= fw - 4) {
		wd->scroll = 0;
		*tx = fw - 2 - w;
		return v;
	}
	if (vc - wd->scroll > fw - 4)
		wd->scroll = vc - (fw - 4);
	if (vc < wd->scroll)
		wd->scroll = vc;
	if (wd->scroll > 0 && w - wd->scroll < fw - 4)   /* (shorter than it was: no empty field after its end) */
		wd->scroll = w > fw - 4 ? w - (fw - 4) : 0;
	*tx = 2 - wd->scroll;
	return v;
}

/* where line l starts, lw wide: centred; in a box that's only read, at the left, whichever way the window's laid out */
static int wrap_x(const Widget *wd, int lw)
{
	if (!wd->read_only)
		return wd->x + (wd->w - lw) / 2;
	return wd->win && wd->win->buf.mirror ? wd->x + wd->w - WRAP_PAD - 1 - lw : wd->x + WRAP_PAD + 1;
}

static void draw_edit_wrapped(UiWindow *uw, Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, wd->disabled || wd->read_only ? C_FACE : C_WINDOW);
	if (wd->read_only)
		bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	else {
		XSetForeground(ui_dpy, draw_gc(), pixel(C_TEXT));   /* (a thin black frame, as Windows' rename box) */
		drect(pm, draw_gc(), wd->x, wd->y, wd->w - 1, wd->h - 1);
	}
	int start[WRAP_MAX + 1], n = wrap_lines(wd->text, wd->w - 2 * WRAP_PAD - 2, start), lh = font_height(ui_plain);
	int focused = uw->focus == wd && !wd->disabled, sa = 0, sb = 0, sel = focused && edit_sel(wd, &sa, &sb);
	int cl = wrap_line_of(start, n, wd->caret);
	/* (a place in a line, from its left: as wide as the text before it, or from its right when the line comes out
	   the other way: right-to-left text, or left-to-right text in a mirrored window) */
	int flip = s->mirror != edit_rtl(wd);
	draw_clip(s, wd->x + 1, wd->y + 1, wd->w - 2, wd->h - 2);
	for (int l = 0; l < n; l++) {
		int a = start[l], b = start[l + 1], lw = line_width(wd->text, a, b);
		int x = wrap_x(wd, lw), y = wd->y + 3 + l * lh;
		int bt = b;   /* (as wide as lw: without the spaces hanging at its end, which a flip would put first) */
		while (bt > a && wd->text[bt - 1] == ' ')
			bt--;
		font_draw(ui_plain, s, x, y + font_ascent(ui_plain), wd->disabled ? C_GRAYTEXT : C_TEXT, wd->text + a, bt - a);
		int ra = sa > a ? sa : a, rb = sb < b ? sb : b;
		if (sel && rb > ra) {   /* (this line's part of the selection, over it) */
			int rx = x + font_width(ui_plain, wd->text + a, ra - a), rw = font_width(ui_plain, wd->text + ra, rb - ra);
			if (flip)
				rx = x + lw - (rx - x) - rw;
			fill(pm, rx, y, rw, lh, C_SELECT);
			font_draw(ui_plain, s, rx, y + font_ascent(ui_plain), C_SELTEXT, wd->text + ra, rb - ra);
		}
		if (l == cl) {
			int cx = x + font_width(ui_plain, wd->text + a, wd->caret - a);
			if (flip)
				cx = x + lw - (cx - x);
			cx = cx > wd->x + wd->w - 3 ? wd->x + wd->w - 3 : cx;
			ui_caret_is(wd, cx, y, 1, lh);
			if (!sel && ui_caret_shown(wd))
				fill(pm, cx, y, 1, lh, C_TEXT);
		}
	}
	draw_unclip(s);
}

/* the byte nearest to x on line l */
static int wrap_byte_at(const Widget *wd, const int *start, int l, int x)
{
	int a = start[l], b = start[l + 1], lw = line_width(wd->text, a, b);
	if (b > a && wd->text[b - 1] == ' ' && b < (int)strlen(wd->text))   /* (a wrapped line's hanging space: not a place) */
		b--;
	int target = x - wrap_x(wd, lw), best = a;
	if ((wd->win && wd->win->buf.mirror) != edit_rtl(wd))   /* (the line runs the other way: from its right) */
		target = lw - target;
	for (int i = a; i < b;) {
		int nx = next_char(wd->text, i);
		if (target < (font_width(ui_plain, wd->text + a, i - a) + font_width(ui_plain, wd->text + a, nx - a)) / 2)
			break;
		best = i = nx;
	}
	return best;
}

void ui_draw_edit(UiWindow *uw, Widget *wd, Surface *s)
{
	if (wd->wrap) {
		draw_edit_wrapped(uw, wd, s);
		return;
	}
	Pixmap pm = s->pm;
	fill(pm, wd->x, wd->y, wd->w, wd->h, wd->disabled || wd->read_only ? C_FACE : C_WINDOW);
	bevel(pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	/* the text scrolls with the caret; drawn in a buffer of its own, so it stays inside the box */
	static Surface field;
	int lead = wd->lead > 0 && wd->lead < wd->w - 12 ? wd->lead : 0, fw = wd->w - 4 - lead, fh = wd->h - 4;
	if (lead && wd->icon_name[0]) {
		Picture ip = icons_lookup(wd->icon_name, 16);
		if (ip)
			icons_draw(s, ip, wd->x + 2 + (lead - 16) / 2, wd->y + (wd->h - 16) / 2, 16);
	}
	surface_ensure(&field, fw, fh);
	field.mirror = 0;   /* (drawn the right way round; flipped into a mirrored window below, so it comes out so) */
	draw_scratch_begin();
	fill(field.pm, 0, 0, fw, fh, wd->disabled || wd->read_only ? C_FACE : C_WINDOW);
	int len, tx;
	const char *shown = edit_shown(wd, &len);
	int vc = edit_vis(wd, wd->caret, fw, &tx), cx = tx + vc;
	ui_caret_is(wd, wd->x + 2 + lead + (s->mirror ? fw - 1 - cx : cx), wd->y + 2, 1, fh);
	int base = (fh - font_height(ui_plain)) / 2 + font_ascent(ui_plain);
	int focused = uw->focus == wd && !wd->disabled;
	if (!len && !focused && wd->hint)
		font_draw(ui_plain, &field, font_text_rtl(wd->hint, -1) ? fw - 2 - font_width(ui_plain, wd->hint, -1) : 2, base,
		          C_GRAYTEXT, wd->hint, -1);
	int sa, sb;
	font_draw(ui_plain, &field, tx, base, wd->disabled ? C_GRAYTEXT : C_TEXT, shown, len);
	if (focused && edit_sel(wd, &sa, &sb)) {   /* (the selected part over it; for a password, its stars) */
		int va = edit_vis(wd, sa, fw, &tx), vb = edit_vis(wd, sb, fw, &tx), ca = sa, cb = sb;
		if (va > vb) {   /* (right to left: the part's left edge is its end) */
			int t = va;
			va = vb, vb = t;
		}
		if (wd->password) {
			ca = cb = 0;
			for (int i = 0; i < sb; i++)
				if (((unsigned char)wd->text[i] & 0xc0) != 0x80)
					cb++, ca += i < sa;
		}
		fill(field.pm, tx + va, 1, vb - va, fh - 2, C_SELECT);
		font_draw(ui_plain, &field, tx + va, base, C_SELTEXT, shown + ca, cb - ca);
	} else if (ui_caret_shown(wd))
		fill(field.pm, tx + vc, 1, 1, fh - 2, C_TEXT);
	draw_scratch_end();   /* (the copy into the window's buffer is clipped again) */
	if (s->mirror)
		draw_flipped(s, field.pic, dpX(wd->x + 2 + lead), dpY(wd->y + 2), dpx(fw), dpx(fh));
	else
		dcopy(field.pm, pm, draw_gc(), 0, 0, fw, fh, wd->x + 2 + lead, wd->y + 2);
}

static int prev_char(const char *t, int i)
{
	while (i > 0 && ((unsigned char)t[--i] & 0xc0) == 0x80)
		;
	return i;
}

static int next_char(const char *t, int i)
{
	int len = (int)strlen(t);
	if (i < len)
		i++;
	while (i < len && ((unsigned char)t[i] & 0xc0) == 0x80)
		i++;
	return i;
}

/* ----- an edit's keys: typing, moving, selecting, the clipboard ----- */

void ui_edit_unselect(Widget *wd)
{
	wd->all_selected = wd->sel_on = 0;
}

/* Shift held: the selection from where the caret is (all of it: from the start, the caret at the end) */
static void edit_extend(Widget *wd)
{
	if (wd->all_selected) {
		wd->all_selected = 0;
		wd->sel_on = 1, wd->sel_at = 0;
		wd->caret = (int)strlen(wd->text);
	} else if (!wd->sel_on)
		wd->sel_on = 1, wd->sel_at = wd->caret;
}

/* the selection gone from the text (the caret where it was); 0 when there was none */
static int edit_delete_sel(Widget *wd)
{
	int a, b;
	if (!edit_sel(wd, &a, &b))
		return 0;
	memmove(wd->text + a, wd->text + b, strlen(wd->text + b) + 1);
	wd->caret = a;
	ui_edit_unselect(wd);
	return 1;
}

/* text typed or pasted at the caret, over the selection; as much of it as fits (whole characters) */
static void edit_insert(Widget *wd, const char *t, int k)
{
	edit_delete_sel(wd);
	ui_edit_unselect(wd);
	int len = (int)strlen(wd->text), room = (int)sizeof wd->text - 1 - len;
	if (k > room) {
		k = room;
		while (k > 0 && ((unsigned char)t[k] & 0xc0) == 0x80)
			k--;
	}
	if (k <= 0)
		return;
	if (wd->caret > len)
		wd->caret = len;
	memmove(wd->text + wd->caret + k, wd->text + wd->caret, (size_t)(len - wd->caret + 1));
	memcpy(wd->text + wd->caret, t, (size_t)k);
	wd->caret += k;
}

/* words, for Ctrl with the arrows and the erasing keys: letters and digits (and anything beyond ASCII) */
int ui_word_char(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80;
}

static int word_left(const char *t, int i)    /* (the start of this word, or of the one before) */
{
	while (i > 0 && !ui_word_char((unsigned char)t[i - 1]))
		i--;
	while (i > 0 && ui_word_char((unsigned char)t[i - 1]))
		i--;
	return i;
}

static int word_right(const char *t, int i)   /* (the start of the next word, as Windows' Ctrl+Right) */
{
	int len = (int)strlen(t);
	while (i < len && ui_word_char((unsigned char)t[i]))
		i++;
	while (i < len && !ui_word_char((unsigned char)t[i]))
		i++;
	return i;
}

void ui_clip_copy_text(const char *s)
{
	if (!s || !ui_dpy)
		return;
	static int at_exit;
	if (!at_exit && atexit(clip_keep) == 0)   /* (what's copied stays when the program closes) */
		at_exit = 1;
	clip_init(ui_dpy);
	clip_set_text(s);
}

static void edit_copy(Widget *wd, int cut)
{
	int a, b;
	if (wd->password || !edit_sel(wd, &a, &b))   /* (a password's never copied) */
		return;
	char t[sizeof wd->text];
	memcpy(t, wd->text + a, (size_t)(b - a));
	t[b - a] = 0;
	ui_clip_copy_text(t);
	if (cut && edit_delete_sel(wd) && wd->on_change)
		wd->on_change(wd);
}

static Widget *paste_into;   /* (the clipboard's text may come later: where it goes) */

static int widget_alive(const Widget *wd)
{
	for (UiWindow *uw = ui_windows; uw; uw = uw->next)
		for (Widget *w = uw->first; w; w = w->next)
			if (w == wd)
				return 1;
	return 0;
}

static void pasted(const char *s, size_t len)
{
	Widget *wd = paste_into;
	paste_into = NULL;
	if (!s || !wd || !widget_alive(wd) || wd->disabled)
		return;
	char t[sizeof wd->text + 4];   /* (a character more than there's ever room for: edit_insert cuts between two) */
	int k = 0;
	for (size_t i = 0; i < len && k < (int)sizeof t - 1; i++) {   /* (one line: line ends and tabs as spaces) */
		unsigned char c = (unsigned char)s[i];
		if (c == '\r' && i + 1 < len && s[i + 1] == '\n')
			continue;
		if (c == '\n' || c == '\r' || c == '\t')
			t[k++] = ' ';
		else if (c >= 0x20 && c != 0x7f)
			t[k++] = (char)c;
	}
	edit_insert(wd, t, k);
	ui_caret_restart();
	if (wd->on_change)
		wd->on_change(wd);
	ui_redraw(wd->win);
}

static void edit_paste(Widget *wd)
{
	clip_init(ui_dpy);
	paste_into = wd;
	if (clip_paste_text(pasted) < 0)
		paste_into = NULL;
}

/* a move of the caret: with Shift, the selection grows or shrinks; without, it goes (to its edge, for the arrows) */
void ui_edit_move(Widget *wd, int to, int shift)
{
	if (shift)
		edit_extend(wd);
	else
		ui_edit_unselect(wd);
	wd->caret = to;
}

void ui_edit_key(Widget *wd, KeySym sym, const char *chars, int n, int ctrl, int shift)
{
	int len = (int)strlen(wd->text), a = 0, b = 0, sel = edit_sel(wd, &a, &b);
	if (ctrl && (sym == XK_a || sym == XK_A)) {
		wd->all_selected = 1;
		wd->sel_on = 0;
		return;
	}
	if ((ctrl && (sym == XK_c || sym == XK_C || sym == XK_Insert)) || (ctrl && (sym == XK_x || sym == XK_X)) ||
	    (shift && (sym == XK_Delete || sym == XK_KP_Delete) && sel)) {
		edit_copy(wd, sym != XK_c && sym != XK_C && sym != XK_Insert && !wd->read_only);
		return;
	}
	if (wd->read_only && ((ctrl && (sym == XK_v || sym == XK_V)) || sym == XK_Insert || sym == XK_BackSpace || sym == XK_Delete || sym == XK_KP_Delete ||
	                      (n > 0 && (unsigned char)*chars >= 0x20)))
		return;   /* (what would change it: the rest moves and selects) */
	if ((ctrl && (sym == XK_v || sym == XK_V)) || (shift && sym == XK_Insert)) {
		edit_paste(wd);
		return;
	}
	if (sym == XK_BackSpace || sym == XK_Delete || sym == XK_KP_Delete) {
		if (sel)
			edit_delete_sel(wd);
		else {
			int c = wd->caret > len ? len : wd->caret, from, to;
			if (sym == XK_BackSpace)
				from = ctrl ? word_left(wd->text, c) : c > 0 ? prev_char(wd->text, c) : 0, to = c;
			else
				from = c, to = ctrl ? word_right(wd->text, c) : next_char(wd->text, c);
			if (from == to)
				return;
			memmove(wd->text + from, wd->text + to, (size_t)(len - to + 1));
			wd->caret = from;
			ui_edit_unselect(wd);
		}
	} else if (sym == XK_Left || sym == XK_KP_Left || sym == XK_Right || sym == XK_KP_Right) {
		int left = sym == XK_Left || sym == XK_KP_Left, c = wd->caret > len ? len : wd->caret;
		if (edit_rtl(wd))   /* (text right to left: Left goes the way it points, toward its end) */
			left = !left;
		if (sel && !shift)   /* (the selection goes; the caret to the side it was moved toward) */
			ui_edit_move(wd, ctrl ? (left ? word_left(wd->text, a) : word_right(wd->text, b)) : left ? a : b, 0);
		else if (wd->all_selected)
			ui_edit_move(wd, left ? prev_char(wd->text, len) : len, 1);
		else
			ui_edit_move(wd, ctrl ? (left ? word_left(wd->text, c) : word_right(wd->text, c))
			                   : left ? prev_char(wd->text, c) : next_char(wd->text, c), shift);
		return;
	} else if (wd->wrap && (sym == XK_Up || sym == XK_KP_Up || sym == XK_Down || sym == XK_KP_Down)) {
		int start[WRAP_MAX + 1], nl = wrap_lines(wd->text, wd->w - 2 * WRAP_PAD - 2, start);
		int up = sym == XK_Up || sym == XK_KP_Up, c = wd->caret > len ? len : wd->caret;
		int l = wrap_line_of(start, nl, c), to = l + (up ? -1 : 1), at = c;
		if (to >= 0 && to < nl) {   /* (the same place across, on the line above or below) */
			int lw = line_width(wd->text, start[l], start[l + 1]);
			int across = font_width(ui_plain, wd->text + start[l], c - start[l]);
			int x = wrap_x(wd, lw) + ((wd->win && wd->win->buf.mirror) != edit_rtl(wd) ? lw - across : across);
			at = wrap_byte_at(wd, start, to, x);
		} else
			at = up ? 0 : len;
		if (wd->all_selected && !shift)
			at = up ? 0 : len;
		ui_edit_move(wd, at, shift);
		return;
	} else if (sym == XK_Home || sym == XK_KP_Home || sym == XK_End || sym == XK_KP_End) {
		ui_edit_move(wd, sym == XK_Home || sym == XK_KP_Home ? 0 : len, shift);
		return;
	} else if (n > 0 && !ctrl) {
		char clean[sizeof wd->text];
		int k = 0;
		for (int i = 0; i < n && k < (int)sizeof clean; i++)
			if ((unsigned char)chars[i] >= 0x20 && chars[i] != 0x7f)
				clean[k++] = chars[i];
		if (!k)
			return;
		edit_insert(wd, clean, k);
	} else
		return;
	if (wd->on_change)
		wd->on_change(wd);
}

/* the byte of an edit's text nearest to (x, y) */
int ui_edit_byte_at(const Widget *wd, int x, int y)
{
	if (wd->wrap) {   /* (the line, then the place on it) */
		int start[WRAP_MAX + 1], n = wrap_lines(wd->text, wd->w - 2 * WRAP_PAD - 2, start);
		int l = (y - wd->y - 3) / font_height(ui_plain);
		return wrap_byte_at(wd, start, l < 0 ? 0 : l >= n ? n - 1 : l, x);
	}
	int lead = wd->lead > 0 && wd->lead < wd->w - 12 ? wd->lead : 0, fw = wd->w - 4 - lead;
	int fx = x - (wd->x + 2 + lead);   /* (across the field; in a mirrored window it's drawn the right way round) */
	if (wd->win && wd->win->buf.mirror)
		fx = fw - 1 - fx;
	/* (where the text starts, as edit_vis puts it (without scrolling it), then the place nearest: the middle
	   between two characters the line between them; right to left, counted from the text's right end) */
	int len = (int)strlen(wd->text), w = edit_x(wd, len), rtl = edit_rtl(wd);
	int tx = rtl && w <= fw - 4 ? fw - 2 - w : 2 - wd->scroll, target = fx - tx, best = 0;
	if (rtl)
		target = w - target;
	for (int i = 0; i < len;) {
		int nx = next_char(wd->text, i);
		if (target < (edit_x(wd, i) + edit_x(wd, nx)) / 2)
			break;
		best = i = nx;
	}
	return best;
}
