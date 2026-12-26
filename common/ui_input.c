/* The toolkit's input: where the focus is and goes, the keys, the pointer's buttons and its moves. */
#include "ui_internal.h"
#include "input.h"
#include "util.h"

#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>

/* a custom widget's event: one keeping its content left to right in a mirrored window (keep_ltr) has the pointer's
   x flipped back across itself, to match what it drew */
static int custom_event(Widget *wd, XEvent *e)
{
	if (!wd->keep_ltr || !wd->win || !wd->win->buf.mirror)
		return wd->event(wd, e);
	XEvent c = *e;
	int *x = ui_event_x(&c);
	if (x)
		*x = 2 * wd->x + wd->w - 1 - *x;
	return wd->event(wd, &c);
}

static Widget *widget_at(UiWindow *uw, int x, int y)
{
	Widget *hit = NULL;
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (ui_visible(wd) && !(wd->type == UI_TABS && wd->hide_tabs) && x >= wd->x && y >= wd->y && x < wd->x + wd->w &&
		    y < wd->y + wd->h && wd->type != UI_LABEL && wd->type != UI_GROUP && wd->type != UI_ICON)
			hit = wd;   /* (the last added is on top) */
	return hit;
}

static void focus_to(UiWindow *uw, Widget *wd)
{
	Widget *old = uw->focus;
	uw->focus = wd;
	if (wd && (wd->type == UI_EDIT || wd->has_caret))
		ui_caret_restart();
	if (old && old != wd && old->type == UI_EDIT)
		old->sel_on = 0;   /* (a part selected goes with the focus: the text may be changed meanwhile) */
	if (old && old != wd && old->on_blur)
		old->on_blur(old);
}

static void set_focus(UiWindow *uw, Widget *wd)
{
	if (wd && !ui_focusable(wd) && !(wd->type == UI_RADIO && ui_visible(wd) && !wd->disabled))
		return;
	focus_to(uw, wd);
}

static void radio_set(Widget *wd)
{
	for (Widget *o = wd->win->first; o; o = o->next)
		if (o->type == UI_RADIO && o->group == wd->group && o != wd)
			o->value = 0;
	if (!wd->value) {
		wd->value = 1;
		if (wd->on_change)
			wd->on_change(wd);
	}
}

static void click(Widget *wd)   /* a button, check box or radio button let go of over itself */
{
	if (wd->type == UI_CHECK) {
		wd->value = !wd->value;
		if (wd->on_change)
			wd->on_change(wd);
	} else if (wd->type == UI_RADIO)
		radio_set(wd);
	else if (wd->on_change)
		wd->on_change(wd);
}

static void track_to(Widget *wd, int x, int y)
{
	int span = (wd->view ? wd->h : wd->w) - THUMB_W, step = wd->step > 0 ? wd->step : 1;
	if (span < 1)
		span = 1;
	/* nearest value, then the nearest tick: it never rests between two (upright: the top is max) */
	int at = wd->view ? wd->y + wd->h - THUMB_W / 2 - y : x - wd->x - THUMB_W / 2;
	if (at < 0)
		at = 0;
	int v = wd->min + (at * (wd->max - wd->min) + span / 2) / span;
	v = wd->min + ((v - wd->min + step / 2) / step) * step;
	if (v < wd->min)
		v = wd->min;
	if (v > wd->max)
		v = wd->max;
	if (v != wd->value) {
		wd->value = v;
		if (wd->on_change)
			wd->on_change(wd);
	}
}

static Widget *find_button(UiWindow *uw, int cancel)
{
	for (Widget *wd = uw->first; wd; wd = wd->next)
		if (wd->type == UI_BUTTON && ui_visible(wd) && !wd->disabled && (cancel ? wd->is_cancel : wd->is_default))
			return wd;
	return NULL;
}

static void focus_move(UiWindow *uw, int dir)   /* Tab / Shift+Tab */
{
	Widget *list[512];
	int n = 0, at = -1;
	for (Widget *wd = uw->first; wd && n < 512; wd = wd->next)
		if (ui_focusable(wd)) {
			if (wd == uw->focus)
				at = n;
			list[n++] = wd;
		}
	if (!n)
		return;
	at = at < 0 ? 0 : (at + dir + n) % n;
	focus_to(uw, list[at]);
}

/* Alt and a widget's access key: what a click on it would do (a label's: the focus to the control it names) */
static int access_key(UiWindow *uw, XKeyEvent *e, const char *chars, int n)
{
	unsigned want[UI_KEYS_CHARS];
	int nw = ui_keys_event_chars(e, chars, n, want), item = -1;
	Widget *wd = nw ? ui_keys_find(uw, want, nw, &item) : NULL;
	if (!wd)
		return 0;
	uw->cues = 1;
	switch (wd->type) {
	case UI_MENUBAR:   /* (as a click on it: its menu opens, its first item lit, as it's opened by a key) */
		wd->value = item;
		if (wd->on_change)
			wd->on_change(wd);
		break;
	case UI_TABS:
		if (ui_focusable(wd))
			focus_to(uw, wd);
		if (wd->value != item) {
			wd->value = item;
			if (wd->on_change)
				wd->on_change(wd);
		}
		break;
	case UI_CHECK:
	case UI_RADIO:
		focus_to(uw, wd);
		click(wd);
		break;
	case UI_LABEL: {
		Widget *to = ui_keys_label_control(uw, wd);
		if (to)
			focus_to(uw, to);
		if (to && to->type == UI_EDIT && !to->password)   /* (its text selected, to type over, as Windows has it) */
			to->all_selected = 1, to->sel_on = 0;
		break;
	}
	default:   /* (a push button: pressed, the focus left where it was; it may close the window) */
		click(wd);
		break;
	}
	return 1;
}

unsigned ui_last_context_mods;

unsigned ui_context_mods(void)
{
	return ui_last_context_mods;
}

/* a key's characters (UTF-8, at most 16 bytes), and its keysym (NULL: not wanted), without the input method */
int ui_key_chars(XKeyEvent *e, char *out, KeySym *sym)
{
	char latin[8];
	int ln = XLookupString(e, latin, sizeof latin, sym, NULL), n = 0;
	for (int i = 0; i < ln; i++)
		n += utf8_put((unsigned char)latin[i], out + n);
	return n;
}

/* what a key press means: its keysym, and the characters it types (in UTF-8, not ended by a 0); how many bytes */
static int key_lookup(UiWindow *uw, XKeyEvent *e, char *chars, int size, KeySym *sym)
{
	int n;
	if (uw->key_ic) {   /* through the input method: dead keys and compose give finished characters, in UTF-8 */
		Status st;
		n = Xutf8LookupString(uw->key_ic, e, chars, size - 1, sym, &st);
		if (st == XLookupNone || st == XBufferOverflow) {   /* (a dead key on its own: nothing yet) */
			n = 0;
			*sym = NoSymbol;
		} else if (st == XLookupKeySym)
			n = 0;
		else if (st == XLookupChars)
			*sym = NoSymbol;
	} else
		n = ui_key_chars(e, chars, sym);
	return n;
}

/* the keypad's arrows, Home, Page Up and the like (Num Lock off) as the keys of their own they stand for */
static KeySym plain_key(KeySym s)
{
	return s >= XK_KP_Home && s <= XK_KP_End ? s - XK_KP_Home + XK_Home : s;   /* (in the same order) */
}

KeySym ui_key_sym(XKeyEvent *e)   /* (a menu's or a drop-down's key, whatever Shift is; the keypad's: as Num Lock has it) */
{
	KeySym s = XLookupKeysym(e, 0), typed = NoSymbol;
	char c[8];
	if (plain_key(s) == s)
		return s;
	XLookupString(e, c, sizeof c, &typed, NULL);
	return plain_key(typed);
}

static void tab_key(UiWindow *uw, KeySym sym, int ctrl, int shift)
{
	if (ctrl && uw->sheet) {   /* Ctrl+Tab: the next tab page */
		Widget *t = uw->sheet->tabs;
		if (t->nitems > 0) {
			t->value = (t->value + (shift ? t->nitems - 1 : 1)) % t->nitems;
			if (uw->focus && !ui_visible(uw->focus))   /* (it was on the page that's gone) */
				focus_to(uw, ui_focusable(t) ? t : NULL);
			if (t->on_change)
				t->on_change(t);
		}
	} else
		focus_move(uw, shift || sym == XK_ISO_Left_Tab ? -1 : 1);
}

/* Escape: the Cancel button, or a dialog closed */
static void escape_key(UiWindow *uw)
{
	Widget *b = find_button(uw, 1);
	if (b)
		click(b);
	else if (!uw->dialog)   /* (a program's main window: Escape isn't a way to close it) */
		;
	else if (uw->on_close)
		uw->on_close(uw);
	else
		ui_close(uw);
}

/* Enter: a list's chosen item, the button with the focus, or the default one */
static void enter_key(UiWindow *uw, Widget *wd)
{
	if (wd && wd->type == UI_LIST && wd->value >= 0 && wd->on_activate) {
		wd->on_activate(wd);
		return;
	}
	Widget *b = wd && wd->type == UI_BUTTON ? wd : find_button(uw, 0);
	if (b && !b->disabled)
		click(b);
}

/* the arrows, within its group */
static void radio_key(UiWindow *uw, Widget *wd, KeySym sym)
{
	if (sym != XK_Up && sym != XK_Down && sym != XK_Left && sym != XK_Right)
		return;
	Widget *grp[64];
	int gn = 0, at = 0;
	for (Widget *o = uw->first; o && gn < 64; o = o->next)
		if (o->type == UI_RADIO && o->group == wd->group && ui_visible(o) && !o->disabled) {
			if (o == wd)
				at = gn;
			grp[gn++] = o;
		}
	if (!gn)
		return;
	int d = sym == XK_Up || sym == XK_Left ? -1 : 1;
	Widget *to = grp[(at + d + gn) % gn];
	uw->focus = to;
	radio_set(to);   /* (last: its on_change may close the window) */
}

static void tabs_key(Widget *wd, KeySym sym)
{
	if ((sym == XK_Left || sym == XK_Right) && wd->nitems > 0) {
		wd->value = (wd->value + (sym == XK_Left ? wd->nitems - 1 : 1)) % wd->nitems;
		if (wd->on_change)
			wd->on_change(wd);
	}
}

static void trackbar_key(Widget *wd, KeySym sym)
{
	int v = wd->value, step = wd->step > 0 ? wd->step : 1;
	if (sym == XK_Left || sym == XK_Down)
		v -= step;
	else if (sym == XK_Right || sym == XK_Up)
		v += step;
	else if (sym == XK_Home)
		v = wd->min;
	else if (sym == XK_End)
		v = wd->max;
	else
		return;
	if (v < wd->min)
		v = wd->min;
	if (v > wd->max)
		v = wd->max;
	if (v != wd->value) {
		wd->value = v;
		if (wd->on_change)
			wd->on_change(wd);
	}
}

static void combo_key(Widget *wd, XKeyEvent *e, KeySym sym, const char *chars, int n, int ctrl)
{
	int found;
	if ((sym == XK_Down && (e->state & Mod1Mask)) || sym == XK_F4)
		ui_drop_open(wd);
	else if (sym == XK_Up || sym == XK_Down)
		ui_choose_item(wd, wd->value + (sym == XK_Up ? -1 : 1));
	else if (sym == XK_Home || sym == XK_End)
		ui_choose_item(wd, sym == XK_Home ? 0 : wd->nitems - 1);
	else if (!ctrl && (found = ui_type_ahead(wd, chars, n, e->time, wd->value)) >= 0)
		ui_choose_item(wd, found);
}

/* the menu key, or Shift+F10: the chosen item's menu, at its middle (or the list's, none being chosen) */
static void list_menu_key(Widget *wd)
{
	int item = wd->value >= 0 && wd->value < wd->nitems ? wd->value : -1;
	int cx = wd->x + wd->w / 2, cy = wd->y + wd->h / 2, rx, ry;
	XRectangle r;
	if (item >= 0 && ui_item_rect(wd, item, &r))
		cx = r.x + r.width / 2, cy = r.y + r.height / 2;
	ui_root_off(wd, cx - wd->x, cy - wd->y, &rx, &ry);   /* (mirrored windows: the point mirrored too) */
	ui_last_context_mods = 0;
	wd->on_context(wd, item, rx, ry);
}

/* a tree's Left and Right: open, close, up to the parent */
static void list_tree_key(Widget *wd, KeySym sym)
{
	int i = wd->value, st = wd->expand[i];
	if ((sym == XK_Right && st == 1) || (sym == XK_Left && st == 2))
		wd->on_expand(wd, i);
	else if (sym == XK_Left && wd->levels && wd->levels[i] > 0) {
		int p = i;
		while (p > 0 && wd->levels[p] >= wd->levels[i])
			p--;
		wd->value = wd->anchor = p;
		if (wd->multi && wd->sel) {
			memset(wd->sel, 0, (size_t)wd->nitems);
			wd->sel[p] = 1;
		}
		ui_list_show(wd, p);
		if (wd->on_change)
			wd->on_change(wd);
	}
}

/* the arrows, Page Up and the like, or an item's first letters typed: another item chosen */
static void list_move_key(Widget *wd, XKeyEvent *e, KeySym sym, const char *chars, int n, int ctrl)
{
	Lay L;
	ui_list_layout(wd, &L);
	/* the step for each arrow in this view (grids: rows; List view: columns sideways) */
	int across = wd->view == UI_VIEW_LIST ? L.rows_vis : 1, down = wd->view == UI_VIEW_LIST ? 1 : L.per_row;
	int page = wd->view == UI_VIEW_LIST ? L.rows_vis * L.cols_vis : L.per_row * L.rows_vis;
	int v = wd->value < 0 ? 0 : wd->value;
	if (sym == XK_Left && wd->view != UI_VIEW_DETAILS)
		v -= across;
	else if (sym == XK_Right && wd->view != UI_VIEW_DETAILS)
		v += across;
	else if (sym == XK_Up)
		v -= down;
	else if (sym == XK_Down)
		v += down;
	else if (sym == XK_Page_Up)
		v -= page;
	else if (sym == XK_Page_Down)
		v += page;
	else if (sym == XK_Home)
		v = 0;
	else if (sym == XK_End)
		v = wd->nitems - 1;
	else if (!ctrl && (v = ui_type_ahead(wd, chars, n, e->time, wd->value)) >= 0)
		e->state &= ~ShiftMask;   /* (found by typing: that one alone) */
	else
		return;
	if (v < 0)
		v = sym == XK_Page_Up ? 0 : wd->value < 0 ? 0 : wd->value;
	if (v >= wd->nitems)   /* (past the end: Page Down to the last; else it stays, or the first when none was) */
		v = sym == XK_Page_Down ? wd->nitems - 1 : wd->value < 0 ? 0 : wd->value;
	if (v >= wd->nitems)
		v = wd->nitems - 1;
	if (wd->anchor >= wd->nitems)
		wd->anchor = -1;
	if (wd->multi && wd->sel) {   /* Shift: from the anchor to here; else just this one */
		if (!(e->state & ShiftMask) || wd->anchor < 0)
			wd->anchor = v;
		memset(wd->sel, 0, (size_t)wd->nitems);
		int a = wd->anchor < v ? wd->anchor : v, b = wd->anchor < v ? v : wd->anchor;
		for (int k = a; k <= b; k++)
			wd->sel[k] = 1;
	}
	wd->value = v;
	ui_list_show(wd, v);
	if (wd->on_change)
		wd->on_change(wd);
}

static void list_key(Widget *wd, XKeyEvent *e, KeySym sym, const char *chars, int n, int ctrl, int shift)
{
	if ((sym == XK_Menu || (sym == XK_F10 && shift)) && wd->on_context) {
		list_menu_key(wd);
		return;
	}
	if (!wd->nitems)
		return;
	if (ctrl && (sym == XK_a || sym == XK_A) && wd->multi) {
		ui_list_select_all(wd, 1);
		if (wd->on_change)
			wd->on_change(wd);
		return;
	}
	if (sym == XK_space && wd->checks && wd->on_check && wd->value >= 0 && wd->value < wd->nitems) {
		wd->on_check(wd, wd->value);
		return;
	}
	if ((sym == XK_Left || sym == XK_Right) && wd->expand && wd->on_expand && wd->value >= 0 &&
	    wd->value < wd->nitems && wd->view == UI_VIEW_DETAILS) {
		list_tree_key(wd, sym);
		return;
	}
	list_move_key(wd, e, sym, chars, n, ctrl);
}

void ui_key_event(UiWindow *uw, XKeyEvent *e)
{
	char chars[2048];   /* (an input method gives a whole sentence at once) */
	KeySym sym = NoSymbol;
	int n = key_lookup(uw, e, chars, sizeof chars, &sym);
	int ctrl = e->state & ControlMask, shift = e->state & ShiftMask;
	if (uw->on_key && sym != NoSymbol && uw->on_key(uw, sym, e->state))
		return;   /* (the window's own shortcuts: one that takes Alt itself (a hotkey being set) shows no access keys) */
	if (!ui_window_alive(uw))
		return;
	Widget *wd = uw->focus;   /* (asked for only now: the shortcut may have moved it) */
	if (sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L || sym == XK_Meta_R)
		uw->cues = 1;   /* (the access keys' lines shown until it's let go, or a click) */
	if (uw->buf.mirror && wd && !wd->keep_ltr && wd->type != UI_EDIT)   /* (mirrored: Left goes the way it points, toward the start) */
		sym = sym == XK_Left ? XK_Right : sym == XK_Right ? XK_Left : sym == XK_KP_Left ? XK_KP_Right : sym == XK_KP_Right ? XK_KP_Left : sym;
	if (wd && wd->type == UI_CUSTOM && wd->on_text && ui_visible(wd) && wd->on_text(wd, sym, chars, n, e->state))
		return;   /* (a custom widget typed in: every key it wants, Tab and Enter too) */
	if ((e->state & (ControlMask | Mod1Mask | Mod4Mask)) == Mod1Mask) {
		if (access_key(uw, e, chars, n))
			return;
		if (n > 0 && (unsigned char)chars[0] > 0x20)
			return;   /* (Alt and a letter that's nobody's: typed nowhere, found in no list, as in Windows) */
	}
	if (sym == XK_Tab || sym == XK_ISO_Left_Tab) {
		tab_key(uw, sym, ctrl, shift);
		return;   /* (redrawn after the event: what changed) */
	}
	if (wd && wd->type == UI_EDIT && (sym == XK_Return || sym == XK_KP_Enter) && wd->on_activate) {
		wd->on_activate(wd);
		return;
	}
	if (sym == XK_Escape && wd && wd->on_escape) {
		wd->on_escape(wd);
		return;
	}
	if (sym == XK_Escape) {
		escape_key(uw);
		return;
	}
	if (wd && wd->type == UI_EDIT && !wd->disabled && ui_visible(wd) && sym != XK_Return && sym != XK_KP_Enter) {
		ui_caret_restart();
		ui_edit_key(wd, sym, chars, n, ctrl, shift);
		return;
	}
	if (sym == XK_Return || sym == XK_KP_Enter) {
		enter_key(uw, wd);
		return;
	}
	if (!wd || wd->disabled || !ui_visible(wd))
		return;
	sym = plain_key(sym);
	switch (wd->type) {
	case UI_BUTTON:
	case UI_CHECK:
		if (sym == XK_space)
			click(wd);
		break;
	case UI_RADIO:
		radio_key(uw, wd, sym);
		break;
	case UI_TABS:
		tabs_key(wd, sym);
		break;
	case UI_TRACKBAR:
		trackbar_key(wd, sym);
		break;
	case UI_COMBO:
		combo_key(wd, e, sym, chars, n, ctrl);
		break;
	case UI_LIST:
		list_key(wd, e, sym, chars, n, ctrl, shift);
		break;
	default:
		break;
	}
}

/* the wheel: lists scroll, sliders and combos step */
static void wheel(Widget *wd, XButtonEvent *e)
{
	int d = e->button == Button4 ? -1 : 1;
	if (wd->type == UI_LIST) {
		Lay L;
		ui_list_layout(wd, &L);
		if (wd->view == UI_VIEW_LIST)
			wd->hscroll += d * L.cell_w;
		else
			wd->scroll += d * (ui_big_view(wd) ? L.cell_h : 3 * L.cell_h);
		ui_clamp_scroll(wd, &L);
	}
	else if (wd->type == UI_COMBO)
		ui_choose_item(wd, wd->value + d);
	else if (wd->type == UI_CUSTOM && wd->event)
		custom_event(wd, (XEvent *)e);
	else if (wd->type == UI_TRACKBAR) {
		int v = wd->value - d * (wd->step > 0 ? wd->step : 1);
		if (v >= wd->min && v <= wd->max && v != wd->value) {
			wd->value = v;
			if (wd->on_change)
				wd->on_change(wd);
		}
	}
}

/* a text box: the caret to the click (with Shift: the selection to it); held and moved: selecting */
static void edit_press(UiWindow *uw, Widget *wd, XButtonEvent *e)
{
	static Time last;
	static Widget *last_wd;
	int at = ui_edit_byte_at(wd, e->x, e->y);
	if (last_wd == wd && e->time - last < (Time)input_double_click() && !(e->state & ShiftMask) && !wd->password) {
		ui_edit_unselect(wd);   /* (a double click: the word) */
		wd->sel_on = 1;
		wd->sel_at = at;
		while (wd->sel_at > 0 && ui_word_char((unsigned char)wd->text[wd->sel_at - 1]))
			wd->sel_at--;
		wd->caret = at;
		while (wd->text[wd->caret] && ui_word_char((unsigned char)wd->text[wd->caret]))
			wd->caret++;
		last_wd = NULL;
		return;
	}
	last = e->time, last_wd = wd;
	ui_edit_move(wd, at, (e->state & ShiftMask) != 0);
	if (!wd->sel_on)
		wd->sel_on = 1, wd->sel_at = at;   /* (where a drag starts from) */
	uw->pressed = wd;
	uw->pressed_inside = 1;
}

void ui_button_press(UiWindow *uw, XButtonEvent *e)
{
	if (ui_keys_hide)
		uw->cues = 0;   /* (the mouse used: the access keys' lines hidden again, until Alt) */
	Widget *wd = widget_at(uw, e->x, e->y);
	if (!wd || wd->disabled)
		return;
	/* the wheel tilted, a touchpad's sideways swipe (buttons 6, 7), or Shift and the wheel: lists that scroll
	   sideways do */
	int sideways = e->button == 6 || e->button == 7 ||
	               ((e->button == Button4 || e->button == Button5) && (e->state & ShiftMask));
	if (sideways && wd->type == UI_LIST) {
		int d = e->button == 6 || e->button == Button4 ? -1 : 1;
		Lay L;
		ui_list_layout(wd, &L);
		if (ui_h_total(wd, &L) > L.iw) {
			wd->hscroll += d * (wd->view == UI_VIEW_LIST ? L.cell_w : 48);
			ui_clamp_scroll(wd, &L);
		}
		return;
	}
	if (sideways && wd->type == UI_CUSTOM && wd->event) {
		custom_event(wd, (XEvent *)e);
		return;
	}
	if (e->button == 6 || e->button == 7)
		return;
	if (e->button == Button4 || e->button == Button5) {
		wheel(wd, e);
		return;
	}
	if (e->button == Button3 && wd->type == UI_LIST) {
		set_focus(uw, wd);
		ui_list_press(uw, wd, e);
		return;
	}
	if (e->button == Button2 && wd->type == UI_LIST && wd->on_middle) {
		Lay L;
		ui_list_layout(wd, &L);
		int in_bars = (L.vbar && e->x >= wd->x + wd->w - 2 - SCROLL_W) || (L.hbar && e->y >= wd->y + wd->h - 2 - SCROLL_W) ||
		              (wd->view == UI_VIEW_DETAILS && wd->ncols && e->y < wd->y + 2 + LIST_HEAD_H(wd));
		if (!in_bars)
			wd->on_middle(wd, ui_list_item_at(wd, e->x, e->y));
		return;
	}
	if ((e->button == Button2 || e->button == Button3) && wd->type == UI_CUSTOM && wd->event) {
		if (e->button == Button3 ? wd->right_drag : wd->mid_drag) {   /* (it hears this button's motion and release too) */
			set_focus(uw, wd);
			uw->pressed = wd;
			uw->pressed_inside = 1;
		}
		custom_event(wd, (XEvent *)e);
		return;
	}
	if (e->button != Button1)
		return;
	set_focus(uw, wd);
	switch (wd->type) {
	case UI_BUTTON:
	case UI_CHECK:
	case UI_RADIO:
		uw->pressed = wd;
		uw->pressed_inside = 1;
		break;
	case UI_TABS:
		for (int i = 0; i < wd->nitems; i++) {
			int tw, tx = ui_tab_x(wd, i, &tw);
			if (e->x >= tx && e->x < tx + tw && e->y < wd->y + TAB_H && i != wd->value) {
				wd->value = i;
				if (wd->on_change)
					wd->on_change(wd);
			}
		}
		break;
	case UI_TRACKBAR:
		uw->pressed = wd;
		uw->dragging = 1;
		track_to(wd, e->x, e->y);
		break;
	case UI_COMBO:
		ui_drop_open(wd);
		return;
	case UI_MENUBAR: {
		int ix, iw, i = ui_menubar_at(wd, e->x, &ix, &iw);
		if (i >= 0) {
			wd->value = i;
			if (wd->on_change)
				wd->on_change(wd);
		}
		return;
	}
	case UI_EDIT:
		edit_press(uw, wd, e);
		break;
	case UI_LIST:
		ui_list_press(uw, wd, e);
		return;
	case UI_CUSTOM:
		if (wd->event) {
			uw->pressed = wd;   /* (it hears the motion and the release too) */
			uw->pressed_inside = 1;
			custom_event(wd, (XEvent *)e);
		}
		break;
	default:
		break;
	}
}

/* the custom widget under the pointer (NULL: none), the one before told it's gone */
static void hover_to(UiWindow *uw, Widget *h)
{
	if (uw->hover && uw->hover != h && uw->hover->event) {
		XEvent leave = {0};
		leave.type = LeaveNotify;
		custom_event(uw->hover, &leave);
	}
	uw->hover = h;
}

void ui_pointer_left(UiWindow *uw)   /* (the window) */
{
	if (!uw->pressed)
		hover_to(uw, NULL);
}

void ui_pointer_motion(UiWindow *uw, XMotionEvent *e)
{
	Widget *wd = uw->pressed;
	if (!wd) {   /* (nothing held: custom widgets hear where the pointer is, for their hover looks) */
		Widget *h = widget_at(uw, e->x, e->y);
		if (h && h->type != UI_CUSTOM)
			h = NULL;
		hover_to(uw, h);
		if (h && h->event)
			custom_event(h, (XEvent *)e);
		return;
	}
	if (wd->type == UI_CUSTOM && wd->event) {
		custom_event(wd, (XEvent *)e);
		return;
	}
	if (wd->type == UI_TRACKBAR && uw->dragging) {
		track_to(wd, e->x, e->y);
		return;
	}
	if (wd->type == UI_EDIT) {   /* (selecting: the caret follows the pointer, the start stays) */
		wd->caret = ui_edit_byte_at(wd, e->x, e->y);
		ui_caret_restart();
		return;
	}
	if (wd->type == UI_LIST && wd->sb_drag) {
		ui_list_bar_motion(wd, e->x, e->y);
		return;
	}
	if (wd->type == UI_LIST && wd->drag_armed) {   /* items pressed: a few pixels' move makes it a drag */
		if (abs(e->x - wd->drag_x) > 4 || abs(e->y - wd->drag_y) > 4) {
			wd->drag_armed = 0;
			wd->pending_single = 0;
			uw->pressed = NULL;   /* (the owner takes over: it grabs the pointer) */
			if (wd->on_drag)
				wd->on_drag(wd, e->x_root, e->y_root);
		}
		return;
	}
	if (wd->type == UI_LIST && wd->band) {
		ui_band_to(wd, e->x, e->y);
		return;
	}
	if (wd->type == UI_LIST && wd->resizing) {   /* a heading's edge, dragged */
		int w = e->x - wd->resize_x;
		wd->col_w[wd->resizing - 1] = w < 20 ? 20 : w;
		ui_redraw(uw);
		return;
	}
	uw->pressed_inside = e->x >= wd->x && e->y >= wd->y && e->x < wd->x + wd->w && e->y < wd->y + wd->h;
}

void ui_button_release(UiWindow *uw, XButtonEvent *e)
{
	Widget *wd = uw->pressed;
	if (wd && wd->type == UI_CUSTOM && wd->event &&
	    ((e->button == Button3 && wd->right_drag) || (e->button == Button2 && wd->mid_drag))) {
		uw->pressed = NULL;
		custom_event(wd, (XEvent *)e);
		return;
	}
	if (e->button != Button1 || !wd)
		return;
	int go = uw->pressed_inside && wd->type != UI_TRACKBAR && wd->type != UI_LIST && wd->type != UI_CUSTOM &&
	         wd->type != UI_EDIT;
	uw->pressed = NULL;
	uw->dragging = 0;
	wd->resizing = 0;
	if (wd->type == UI_LIST) {
		if (wd->sb_drag)
			ui_list_bar_release(wd);
		wd->drag_armed = 0;
		if (wd->band) {
			wd->band = 0;
			free(wd->band_base);
			wd->band_base = NULL;
		}
		if (wd->pending_single) {   /* (pressed on a selected item, and not dragged: that one alone now) */
			int i = wd->pending_single - 1;
			wd->pending_single = 0;
			if (wd->sel && i < wd->nitems) {
				memset(wd->sel, 0, (size_t)wd->nitems);
				wd->sel[i] = 1;
				if (wd->on_change)
					wd->on_change(wd);
			}
		}
	}
	if (wd->type == UI_CUSTOM && wd->event)
		custom_event(wd, (XEvent *)e);
	if (go)
		click(wd);   /* (may close the window: the caller checks) */
}
