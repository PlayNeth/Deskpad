/* Accessibility Options, as Windows 2000 laid them out:
 *   Keyboard:  StickyKeys, FilterKeys (BounceKeys or SlowKeys, and how long), ToggleKeys, and Shift as their shortcut
 *   Display:   the text size (100% to 200%: Deskpad's own programs drawn bigger, and the DPI handed to the others,
 *              GTK's, Qt's, Firefox...) and
 *              High Contrast (Windows' High Contrast Black, for Deskpad's own windows)
 *   Mouse:     MouseKeys, the numeric keypad moving the pointer, and how fast
 * Saved in deskpad.conf [accessibility]; Deskpad puts the keyboard and mouse aids in place through AccessX (src/
 * access.c) at once and at every login, and hands the text size on as the DPI (src/dpi.c). */
#include "cpl.h"

#include <X11/XKBlib.h>
#include <stdio.h>
#include <string.h>

enum { P_KEYBOARD, P_DISPLAY, P_MOUSE };

static UiSheet *sheet;
static Widget *sticky, *sticky_lock, *filter, *filter_mode, *filter_delay, *toggle, *shortcuts;
static Widget *size_t_, *size_l, *contrast, *mouse, *mouse_speed;
static char size_text[32];
static const int delays[] = {300, 500, 1000};

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

static void follow(void)   /* (what depends on a box: greyed while it's off) */
{
	sticky_lock->disabled = !sticky->value;
	filter_mode->disabled = filter_delay->disabled = !filter->value;
	mouse_speed->disabled = !mouse->value;
	snprintf(size_text, sizeof size_text, "%d%%", size_t_->value);
	ui_set_text(size_l, size_text);
}

static void changed(Widget *w)
{
	(void)w;
	follow();
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static void apply(UiWindow *uw)
{
	(void)uw;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set_bool(c, "accessibility", "sticky_keys", sticky->value);
	config_set_bool(c, "accessibility", "sticky_lock", sticky_lock->value);
	config_set_bool(c, "accessibility", "filter_keys", filter->value);
	config_set(c, "accessibility", "filter_mode", filter_mode->value ? "slow" : "bounce");
	config_set_int(c, "accessibility", "filter_delay", delays[filter_delay->value]);
	config_set_bool(c, "accessibility", "toggle_keys", toggle->value);
	config_set_bool(c, "accessibility", "shortcuts", shortcuts->value);
	config_set_int(c, "accessibility", "text_size", size_t_->value);
	config_set_bool(c, "accessibility", "high_contrast", contrast->value);
	config_set_bool(c, "accessibility", "mouse_keys", mouse->value);
	config_set_int(c, "accessibility", "mouse_speed", mouse_speed->value);
	config_save(c, path);
	config_free(c);
	ui_deskpad_command("reload");
}

static void forget(UiWindow *uw)
{
	(void)uw;
	sheet = NULL;
}

static Widget *note(int page, int x, int y, int w, int h, const char *text)
{
	return on(ui_add(sheet->win, UI_LABEL, x, y, w, h, text), page);
}

static int lines_h(const char *text, int w, int h)   /* (h, or more where its words take more lines) */
{
	int need = ui_label_h(text, w);
	return need > h ? need : h;
}

static int words_w(const char *text, int w)   /* (w, or wider where its words need it) */
{
	int need = ui_text_w(text, 0) + 2;
	return need > w ? need : w;
}

static Widget *box(int page, int x, int y, int w, const char *label, int value)
{
	Widget *b = on(ui_add(sheet->win, UI_CHECK, x, y, w, 18, label), page);
	b->value = value;
	b->on_change = changed;
	return b;
}

static void answered(int yes, void *arg)
{
	unsigned aid = *(const unsigned *)arg;
	if (yes)
		XkbChangeEnabledControls(ui_display(), XkbUseCoreKbd, aid, aid);
}

/* Shift held, or pressed five times (Deskpad's src/access.c): is the aid it stands for wanted? */
void access_ask(const char *which)
{
	static unsigned aid;
	int slow = !strcmp(which, "slow");
	aid = slow ? XkbSlowKeysMask : XkbStickyKeysMask;
	ui_confirm(slow ? _("FilterKeys") : _("StickyKeys"),
	           slow ? _("Shift was held down for eight seconds. That turns on FilterKeys: a key then counts only when it's held down for a "
	                    "moment. Turn it on?\n\nThis shortcut can be turned off in Accessibility Options.")
	                : _("Shift was pressed five times. That turns on StickyKeys: Shift, Ctrl, Alt and the Windows key then stay down until "
	                    "the next key. Turn it on?\n\nThis shortcut can be turned off in Accessibility Options."),
	           "dialog-question", NULL, NULL, answered, &aid);
}

void access_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Keyboard"), _("Display"), _("Mouse")};
	sheet = ui_sheet(_("Accessibility Options"), tabs, 3, 420, 470, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-desktop-accessibility");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int ix = px + 12, iw = pw - 24;

	/* Keyboard */
	/* (each note as many lines as its words take, what's below it lower by as much) */
	const char *t = _("Press Shift, Ctrl, Alt or the Windows key one at a time, instead of holding it down while "
	                  "pressing the next key.");
	int h = lines_h(t, iw, 30), y = py + h - 30;
	on(ui_add(uw, UI_GROUP, px, py, pw, 92 + h - 30, _("StickyKeys")), P_KEYBOARD);
	note(P_KEYBOARD, ix, py + 18, iw, h, t);
	sticky = box(P_KEYBOARD, ix, y + 50, iw, _("Use StickyKeys"), config_bool(c, "accessibility", "sticky_keys", 0));
	sticky_lock = box(P_KEYBOARD, ix + 18, y + 70, iw - 18, _("Press a key twice to keep it down"),
	                  config_bool(c, "accessibility", "sticky_lock", 1));
	y += 100;
	t = _("Ignore keystrokes that bounce or are only brushed, or slow down how quickly a key counts.");
	h = lines_h(t, iw, 30);
	on(ui_add(uw, UI_GROUP, px, y, pw, 104 + h - 30, _("FilterKeys")), P_KEYBOARD);
	note(P_KEYBOARD, ix, y + 18, iw, h, t);
	y += h - 30;
	filter = box(P_KEYBOARD, ix, y + 50, iw, _("Use FilterKeys"), config_bool(c, "accessibility", "filter_keys", 0));
	const char *const dn[] = {_("0.3 seconds"), _("0.5 seconds"), _("1 second")};
	int dw = 88;   /* (as wide as its longest choice) */
	for (int i = 0; i < 3; i++)
		dw = ui_text_w(dn[i], 0) + 24 > dw ? ui_text_w(dn[i], 0) + 24 : dw;
	filter_mode = on(ui_add(uw, UI_COMBO, ix + 18, y + 72, iw - 26 - dw, 21, ""), P_KEYBOARD);
	const char *const modes[] = {_("Ignore repeated keystrokes"), _("Ignore quick keystrokes")};
	ui_set_items(filter_mode, modes, 2);
	filter_mode->value = !strcmp(config_get(c, "accessibility", "filter_mode", "bounce"), "slow");
	filter_mode->on_change = changed;
	filter_delay = on(ui_add(uw, UI_COMBO, ix + iw - dw, y + 72, dw, 21, ""), P_KEYBOARD);
	ui_set_items(filter_delay, dn, 3);
	int d = config_int(c, "accessibility", "filter_delay", 300);
	filter_delay->value = d >= 1000 ? 2 : d >= 500 ? 1 : 0;
	filter_delay->on_change = changed;
	y += 112;
	t = _("Hear a tone when Caps Lock, Num Lock or Scroll Lock is pressed.");
	h = lines_h(t, iw, 16);
	on(ui_add(uw, UI_GROUP, px, y, pw, 70 + h - 16, _("ToggleKeys")), P_KEYBOARD);
	note(P_KEYBOARD, ix, y + 18, iw, h, t);
	y += h - 16;
	toggle = box(P_KEYBOARD, ix, y + 40, iw, _("Use ToggleKeys"), config_bool(c, "accessibility", "toggle_keys", 0));
	y += 80;
	shortcuts = box(P_KEYBOARD, px, y, pw, _("Turn StickyKeys and FilterKeys on or off with Shift"),
	                config_bool(c, "accessibility", "shortcuts", 0));
	t = _("Press Shift five times for StickyKeys; hold it down for eight seconds for FilterKeys.");
	note(P_KEYBOARD, px + 18, y + 20, pw - 18, lines_h(t, pw - 18, 30), t);

	/* Display */
	t = _("Make text and everything around it bigger, in Deskpad's own programs and in the others (GTK and Qt "
	      "programs, web browsers).");
	h = lines_h(t, iw, 30);
	const char *t2 = _("Programs pick the new size up when they're started again; the taskbar and title bars when you "
	                   "next log on.");
	int h2 = lines_h(t2, iw, 30), nw = words_w(_("Normal"), 50), lw = words_w(_("Large"), 46);
	on(ui_add(uw, UI_GROUP, px, py, pw, 120 + h - 30 + h2 - 30, _("Text size")), P_DISPLAY);
	note(P_DISPLAY, ix, py + 18, iw, h, t);
	y = py + h - 30;
	note(P_DISPLAY, ix, y + 58, nw, 16, _("Normal"));
	size_t_ = on(ui_add(uw, UI_TRACKBAR, ix + nw, y + 52, iw - 54 - nw - lw, 28, ""), P_DISPLAY);
	size_t_->min = 100, size_t_->max = 200, size_t_->step = 25;
	int ts = config_int(c, "accessibility", "text_size", 100);
	ts = (ts + 12) / 25 * 25;
	size_t_->value = ts < 100 ? 100 : ts > 200 ? 200 : ts;
	size_t_->on_change = changed;
	note(P_DISPLAY, ix + iw - 50 - lw, y + 58, lw, 16, _("Large"));
	size_l = note(P_DISPLAY, ix + iw - 44, y + 58, 44, 16, "");
	note(P_DISPLAY, ix, y + 86, iw, h2, t2);
	y += 130 + h2 - 30;
	on(ui_add(uw, UI_GROUP, px, y, pw, 100, _("High Contrast")), P_DISPLAY);
	note(P_DISPLAY, ix, y + 18, iw, 30, _("Use white on black, with bright colours for what's chosen, to make "
	                                       "Deskpad's windows easier to read."));
	contrast = box(P_DISPLAY, ix, y + 52, iw, _("Use High Contrast"), config_bool(c, "accessibility", "high_contrast", 0));
	note(P_DISPLAY, ix + 18, y + 72, iw - 18, 16, _("Open windows change when they're opened again."));

	/* Mouse */
	on(ui_add(uw, UI_GROUP, px, py, pw, 150, _("MouseKeys")), P_MOUSE);
	note(P_MOUSE, ix, py + 18, iw, 44, _("Move the pointer with the numeric keypad: 5 clicks, + double-clicks, / * "
	                                      "and - choose the button, 0 holds it down and . lets it go."));
	mouse = box(P_MOUSE, ix, py + 66, iw, _("Use MouseKeys"), config_bool(c, "accessibility", "mouse_keys", 0));
	note(P_MOUSE, ix + 18, py + 96, iw - 18, 16, _("Pointer speed:"));
	int sw = words_w(_("Slow"), 34), fw = words_w(_("Fast"), 40);
	note(P_MOUSE, ix + 18, py + 120, sw, 16, _("Slow"));
	mouse_speed = on(ui_add(uw, UI_TRACKBAR, ix + 18 + sw, py + 114, iw - 22 - sw - fw, 28, ""), P_MOUSE);
	mouse_speed->min = 1, mouse_speed->max = 4, mouse_speed->step = 1;
	int ms = config_int(c, "accessibility", "mouse_speed", 2);
	mouse_speed->value = ms < 1 ? 1 : ms > 4 ? 4 : ms;
	mouse_speed->on_change = changed;
	note(P_MOUSE, ix + iw - fw, py + 120, fw, 16, _("Fast"));
	config_free(c);
	follow();
	ui_show(uw);
}
