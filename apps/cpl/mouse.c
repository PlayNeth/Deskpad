/* Mouse Properties, as Windows 2000 laid them out (ported from XControl's Mice and touchpads):
 *   Buttons:   right- or left-handed, middle-click by pressing both buttons, and the double-click speed
 *   Pointers:  the pointer theme and size, with a look at its pointers
 *   Motion:    the pointer's speed and acceleration, and natural scrolling
 *   Touchpad:  (when there's one) its own speed, tapping, scrolling and right click
 *   Hardware:  the mice and touchpads, and their driver; and a mouse's own settings (mousedev.c)
 * libinput's settings (the X libinput driver) through XInput 2. Saved in deskpad.conf ([mouse], [touchpad]:
 * only what's changed here), and put on the devices by Deskpad: at once, at login, and when one is plugged
 * in (see common/input.c). The pointers: [appearance] cursor_theme and cursor_size. */
#define _GNU_SOURCE
#include "cpl.h"
#include "icons.h"
#include "input.h"
#include "ratbag.h"

#include <X11/Xcursor/Xcursor.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { P_BUTTONS, P_POINTERS, P_MOTION, P_TOUCHPAD, P_HARDWARE };

static UiSheet *sheet;
static InputDev devs[INPUT_MAX];
static int ndevs, mouse_dev = -1, pad_dev = -1, page_hw;

/* every setting: its control, where it's saved, and whether it was changed here (only those are saved) */
typedef struct {
	const char *sec, *key;
	Widget *w;
	int kind;      /* 0 check, 1 speed slider (-1..1 as 0..20), 2 one-hot combo (names below), 3 double-click */
	const char *const *names;
	int nnames;
	int dirty;
} Setting;
enum { S_LEFT, S_MIDDLE, S_PASTE, S_DCLICK, S_SPEED, S_ACCEL, S_NATURAL, S_PSPEED, S_PACCEL, S_PNATURAL, S_TAP, S_TAPDRAG,
       S_DRAGLOCK, S_DWT, S_SCROLL, S_CLICK, NSET };
static Setting set[NSET];
static const char *const where[NSET][2] = {   /* (each setting's section and key) */
    [S_LEFT] = {"mouse", "left_handed"}, [S_MIDDLE] = {"mouse", "middle_emulation"}, [S_PASTE] = {"mouse", "middle_paste"},
    [S_DCLICK] = {"mouse", "double_click"},
    [S_SPEED] = {"mouse", "speed"}, [S_ACCEL] = {"mouse", "acceleration"}, [S_NATURAL] = {"mouse", "natural_scroll"},
    [S_PSPEED] = {"touchpad", "speed"}, [S_PACCEL] = {"touchpad", "acceleration"},
    [S_PNATURAL] = {"touchpad", "natural_scroll"}, [S_TAP] = {"touchpad", "tapping"}, [S_TAPDRAG] = {"touchpad", "tap_drag"},
    [S_DRAGLOCK] = {"touchpad", "tap_drag_lock"}, [S_DWT] = {"touchpad", "disable_while_typing"},
    [S_SCROLL] = {"touchpad", "scroll_method"}, [S_CLICK] = {"touchpad", "click_method"}};
static Widget *right_radio, *left_radio, *buttons_text, *test_area, *theme_combo, *size_combo, *pointers_view;
static Widget *speed_label;

/* the choices a combo offers: names saved, labels shown */
static const char *const accel_names[] = {"adaptive", "flat"};
static const char *const accel_labels[] = {N_("On: faster movement goes further"), N_("Off: the same speed always")};
static const char *scroll_names[4], *click_names[3];
static const char *scroll_labels[4], *click_labels[3];
static int nscroll, nclick;

/* ---------- what's there now ---------- */

static const char *saved(const Config *c, int s)
{
	return config_get(c, where[s][0], where[s][1], NULL);
}

/* a check's state: saved, else the device's own now */
static int bool_now(const Config *c, int s, int dev, const char *prop, int fallback)
{
	const char *v = saved(c, s);
	double d;
	if (v)
		return config_bool(c, where[s][0], where[s][1], fallback);
	return dev >= 0 && input_prop_get(ui_display(), dev, prop, &d, 1) == 1 ? d != 0 : fallback;
}

static double speed_now(const Config *c, int s, int dev)
{
	const char *v = saved(c, s);
	double d = 0;
	if (v)
		return atof(v);
	if (dev >= 0)
		input_prop_get(ui_display(), dev, "libinput Accel Speed", &d, 1);
	return d;
}

/* which of a one-hot list is on: its name ("none" when none is) */
static const char *choice_now(const Config *c, int s, int dev, const char *prop, const char *const *names, int nn)
{
	const char *v = saved(c, s);
	if (v)
		return v;
	double vals[8];
	int n = dev >= 0 ? input_prop_get(ui_display(), dev, prop, vals, 8) : -1;
	for (int i = 0; i < n && i < nn; i++)
		if (vals[i])
			return names[i];
	return "none";
}

/* the choices a device offers, from libinput's "...Available" list ("none" added: off) */
static int offered(int dev, const char *avail_prop, const char *const *all, const char *const *labels, int nall,
                   const char **names_out, const char **labels_out)
{
	double v[8];
	int na = dev >= 0 ? input_prop_get(ui_display(), dev, avail_prop, v, 8) : -1, n = 0;
	for (int i = 0; i < nall && i < na; i++)
		if (v[i]) {
			names_out[n] = all[i];
			labels_out[n++] = _(labels[i]);
		}
	names_out[n] = "none";
	labels_out[n++] = _("Off");
	return n;
}

/* ---------- the controls ---------- */

static void changed(Widget *wd)
{
	for (int i = 0; i < NSET; i++)
		if (set[i].w == wd)
			set[i].dirty = 1;
	ui_sheet_changed(sheet);
}

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

static void bind(int s, Widget *w, int kind, const char *const *names, int n)
{
	set[s] = (Setting){where[s][0], where[s][1], w, kind, names, n, 0};
}

static Widget *check(int s, int page, int x, int y, int w, const char *label, int value)
{
	Widget *c = on(ui_add(sheet->win, UI_CHECK, x, y, w, 18, label), page);
	c->value = value;
	c->on_change = changed;
	bind(s, c, 0, NULL, 0);
	return c;
}

static int check_wrapped(int s, int page, int x, int y, int w, const char *label, int value)   /* (its height) */
{
	int h = ui_check_h(label, w);
	Widget *c = on(ui_add(sheet->win, UI_CHECK, x, y, w, h, label), page);
	c->value = value;
	c->on_change = changed;
	bind(s, c, 0, NULL, 0);
	return h;
}

static int slow_w(void)   /* (the slider between its words, however long they are in the user's language) */
{
	int w = ui_text_w(_("Slow"), 0) + 2;
	return w < 40 ? 40 : w;
}

static int fast_w(void)
{
	int w = ui_text_w(_("Fast"), 0) + 2;
	return w < 38 ? 38 : w;
}

static Widget *speed(int s, int page, int x, int y, int w, double value)
{
	int lw = slow_w(), rw = fast_w();
	on(ui_add(sheet->win, UI_LABEL, x, y + 6, lw, 16, _("Slow")), page);
	Widget *t = on(ui_add(sheet->win, UI_TRACKBAR, x + lw, y, w - lw - rw - 2, 28, ""), page);
	t->min = 0;
	t->max = 20;
	t->step = 2;
	int v = (int)((value + 1) * 10 + 0.5);
	t->value = v < 0 ? 0 : v > 20 ? 20 : v;
	t->on_change = changed;
	on(ui_add(sheet->win, UI_LABEL, x + w - rw, y + 6, rw, 16, _("Fast")), page);
	bind(s, t, 1, NULL, 0);
	return t;
}

static Widget *choice(int s, int page, int x, int y, int w, const char *const *names,
                      const char **labels, int n, const char *value)
{
	Widget *c = on(ui_add(sheet->win, UI_COMBO, x, y, w, 21, ""), page);
	ui_set_items(c, labels, n);
	c->value = 0;
	for (int i = 0; i < n; i++)
		if (!strcmp(names[i], value))
			c->value = i;
	c->on_change = changed;
	bind(s, c, 2, names, n);
	return c;
}

/* ---------- Buttons ---------- */

static void buttons_explained(void)
{
	ui_set_text(buttons_text, left_radio->value ?
	            _("Left button: context menu, special drag\nRight button: normal select, normal drag") :
	            _("Left button: normal select, normal drag\nRight button: context menu, special drag"));
	ui_damage(buttons_text);
}

static void hand_chosen(Widget *wd)
{
	(void)wd;
	set[S_LEFT].dirty = 1;
	buttons_explained();
	ui_sheet_changed(sheet);
}

static void draw_mouse(Widget *wd, Surface *s)
{
	icons_show(s, "preferences-desktop-peripherals", wd->x, wd->y, 32);
}

/* the double-click test: a folder that opens and closes on a double-click as fast as the slider says */
static int dclick_ms(int v)   /* (slider 0..10: 900 ms slow .. 200 ms fast, as Windows) */
{
	return 900 - v * 70;
}

static int folder_open;
static Time test_last;

static void draw_test(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	icons_show(s, folder_open ? "folder-open" : "folder", wd->x + (wd->w - 32) / 2, wd->y + (wd->h - 32) / 2, 32);
}

static int test_event(Widget *wd, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 0;
	if (test_last && e->xbutton.time - test_last < (Time)dclick_ms(set[S_DCLICK].w->value)) {
		folder_open = !folder_open;
		test_last = 0;
		ui_damage(wd);
	} else
		test_last = e->xbutton.time;
	return 1;
}

static void buttons_page(const Config *c, int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	int left = bool_now(c, S_LEFT, mouse_dev, "libinput Left Handed Enabled", 0);
	Widget *g = on(ui_add(uw, UI_GROUP, px, py, pw, 150, _("Button configuration")), P_BUTTONS);
	right_radio = on(ui_add(uw, UI_RADIO, px + 12, py + 24, 140, 18, _("Right-handed")), P_BUTTONS);
	left_radio = on(ui_add(uw, UI_RADIO, px + 12, py + 46, 140, 18, _("Left-handed")), P_BUTTONS);
	right_radio->group = left_radio->group = 1;
	right_radio->value = !left;
	left_radio->value = left;
	right_radio->on_change = left_radio->on_change = hand_chosen;
	bind(S_LEFT, left_radio, 0, NULL, 0);
	Widget *pic = on(ui_add(uw, UI_CUSTOM, px + pw - 56, py + 26, 32, 32, ""), P_BUTTONS);
	pic->draw = draw_mouse;
	buttons_text = on(ui_add(uw, UI_LABEL, px + 12, py + 74, pw - 24, 30, ""), P_BUTTONS);
	buttons_explained();
	g->h += check_wrapped(S_MIDDLE, P_BUTTONS, px + 12, py + 118, pw - 24,
	                      _("Middle-click by pressing left and right together"),
	                      bool_now(c, S_MIDDLE, mouse_dev, "libinput Middle Emulation Enabled", 0)) - 18;
	int more = check_wrapped(S_PASTE, P_BUTTONS, px + 12, py + g->h - 12, pw - 24, _("Middle-click pastes the selected text"),
	                         config_bool(c, "mouse", "middle_paste", 0));
	g->h += more + 4;
	py += g->h - 150;   /* (the rest below it, as much lower as it grew) */
	on(ui_add(uw, UI_GROUP, px, py + 162, pw, 104, _("Double-click speed")), P_BUTTONS);
	on(ui_add(uw, UI_LABEL, px + 12, py + 182, pw - 110, 30, _("Double-click the folder to test the setting.")), P_BUTTONS);
	int lw = slow_w(), rw = fast_w() + 2;
	on(ui_add(uw, UI_LABEL, px + 12, py + 222, lw, 16, _("Slow")), P_BUTTONS);
	Widget *t = on(ui_add(uw, UI_TRACKBAR, px + 12 + lw, py + 216, pw - 110 - lw - rw, 28, ""), P_BUTTONS);
	on(ui_add(uw, UI_LABEL, px + pw - 94 - rw, py + 222, rw, 16, _("Fast")), P_BUTTONS);
	t->min = 0;
	t->max = 10;
	t->step = 1;
	int ms = config_int(c, "mouse", "double_click", 500), v = (900 - ms + 35) / 70;
	t->value = v < 0 ? 0 : v > 10 ? 10 : v;
	t->on_change = changed;
	bind(S_DCLICK, t, 3, NULL, 0);
	test_area = on(ui_add(uw, UI_CUSTOM, px + pw - 84, py + 182, 64, 64, ""), P_BUTTONS);
	test_area->draw = draw_test;
	test_area->event = test_event;
	folder_open = 0;
	test_last = 0;
}

/* ---------- Pointers ---------- */

static Theme cursor_themes[MAX_THEMES];
static int ncursors, pointers_dirty;
static const int cursor_sizes[] = {24, 32, 48, 64};
static const struct { const char *label, *names[4]; } roles[] = {
    {N_("Normal Select"), {"left_ptr", "default", "arrow"}},
    {N_("Help Select"), {"help", "question_arrow", "whats_this"}},
    {N_("Working in Background"), {"progress", "left_ptr_watch", "half-busy"}},
    {N_("Busy"), {"wait", "watch"}},
    {N_("Precision Select"), {"crosshair", "cross"}},
    {N_("Text Select"), {"text", "xterm", "ibeam"}},
    {N_("Unavailable"), {"not-allowed", "crossed_circle", "forbidden"}},
    {N_("Vertical Resize"), {"ns-resize", "sb_v_double_arrow", "size_ver"}},
    {N_("Horizontal Resize"), {"ew-resize", "sb_h_double_arrow", "size_hor"}},
    {N_("Move"), {"move", "fleur", "all-scroll"}},
    {N_("Link Select"), {"pointer", "hand2", "hand1"}},
};
#define NROLES ((int)(sizeof roles / sizeof *roles))

/* a pointer's picture from the theme (libXcursor), as an icon of our own ("#cur/theme/name"): what's drawn of it, without
 * the empty room round it, in the middle of a square of 32; one that's taller than `tall` made smaller */
static Picture pointer_picture(const char *theme, int role, int tall)
{
	enum { SZ = 32 };
	char key[200];
	snprintf(key, sizeof key, "#cur/%s/%s", theme, roles[role].names[0]);
	Picture p = icons_lookup(key, SZ);
	XcursorImage *im = NULL;
	for (int k = 0; !p && !im && k < 4 && roles[role].names[k]; k++)
		im = XcursorLibraryLoadImage(roles[role].names[k], theme, dpx(24));
	if (!im)
		return p;
	int w = (int)im->width, h = (int)im->height, x0 = w, y0 = h, x1 = -1, y1 = -1;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (im->pixels[y * w + x] >> 24 > 8) {   /* (a shadow's last traces aside) */
				x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1;
				y0 = y < y0 ? y : y0, y1 = y;
			}
	int dw = x1 - x0 + 1, dh = y1 - y0 + 1, side = dh > dpx(tall) ? dh * SZ / tall : dpx(SZ);
	side = side < dw ? dw : side;
	uint32_t *sq = x1 < 0 ? NULL : calloc((size_t)side * side, 4);
	for (int y = 0; sq && y < dh; y++)
		for (int x = 0; x < dw; x++) {   /* (premultiplied: back to straight) */
			uint32_t px = im->pixels[(y + y0) * w + x + x0], a = px >> 24;
			if (a && a < 255) {
				uint32_t r = ((px >> 16) & 255) * 255 / a, g = ((px >> 8) & 255) * 255 / a, b = (px & 255) * 255 / a;
				px = a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
			}
			sq[(size_t)(y + (side - dh) / 2) * side + x + (side - dw) / 2] = px;
		}
	if (sq)
		icons_register(key, SZ, sq, side, side);
	free(sq);
	XcursorImageDestroy(im);
	return icons_lookup(key, SZ);
}

static void draw_pointers(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);   /* (a list's frame) */
	const char *theme = theme_combo->value > 0 ? cursor_themes[theme_combo->value - 1].name : "default";
	BFont *f = ui_font(0);
	int row = (wd->h - 4) / NROLES;
	draw_clip(s, wd->x + 2, wd->y + 2, wd->w - 4, wd->h - 4);
	for (int i = 0; i < NROLES; i++) {
		int y = wd->y + 2 + i * row;
		font_draw(f, s, wd->x + 8, y + (row - font_height(f)) / 2 + font_ascent(f), C_TEXT, _(roles[i].label), -1);
		Picture p = row > 2 ? pointer_picture(theme, i, row + 1) : 0;
		if (p)
			icons_draw(s, p, wd->x + wd->w - 8 - 32, y + (row - 32) / 2, 32);
	}
	draw_unclip(s);
}

static void pointers_chosen(Widget *wd)
{
	pointers_dirty = 1;
	ui_damage(pointers_view);
	ui_sheet_changed(sheet);
	(void)wd;
}

static void pointers_page(const Config *c, int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	ncursors = themes_scan(THEME_CURSORS, cursor_themes, MAX_THEMES);
	int scw = ui_text_w(_("Scheme:"), 0) + 4, zw = 66;   /* (the size's box as wide as its choices) */
	scw = scw < 60 ? 60 : scw;
	const char *const sizes[] = {_("Normal"), _("Large"), _("Extra large"), _("Huge")};
	for (int i = 0; i < 4; i++)
		zw = ui_text_w(sizes[i], 0) + 24 > zw ? ui_text_w(sizes[i], 0) + 24 : zw;
	on(ui_add(uw, UI_LABEL, px, py + 4, scw, 16, _("Scheme:")), P_POINTERS);
	theme_combo = on(ui_add(uw, UI_COMBO, px + scw + 4, py, pw - scw - 4 - zw - 2 - (ui_text_w(_("Size:"), 0) + 4) - 8, 21, ""),
	                 P_POINTERS);
	themes_fill(theme_combo, cursor_themes, &ncursors, config_get(c, "appearance", "cursor_theme", "deskpad"));
	int szw = ui_text_w(_("Size:"), 0) + 4;
	on(ui_add(uw, UI_LABEL, px + pw - zw - 2 - szw, py + 4, szw, 16, _("Size:")), P_POINTERS);
	size_combo = on(ui_add(uw, UI_COMBO, px + pw - zw, py, zw, 21, ""), P_POINTERS);
	ui_set_items(size_combo, sizes, 4);
	int cs = config_int(c, "appearance", "cursor_size", 24);
	size_combo->value = cs >= 64 ? 3 : cs >= 48 ? 2 : cs >= 32 ? 1 : 0;
	theme_combo->on_change = size_combo->on_change = pointers_chosen;
	pointers_view = on(ui_add(uw, UI_CUSTOM, px, py + 32, pw, ph - 32 - 36, ""), P_POINTERS);
	pointers_view->draw = draw_pointers;
	on(ui_add(uw, UI_LABEL, px, py + ph - 30, pw, 30,
	          _("Programs already open take the new pointers when they're started again (GTK programs: at once).")),
	   P_POINTERS);
	pointers_dirty = 0;
}

/* ---------- Motion and Touchpad ---------- */

static void motion_page(const Config *c, int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	on(ui_add(uw, UI_GROUP, px, py, pw, 70, _("Speed")), P_MOTION);
	on(ui_add(uw, UI_LABEL, px + 12, py + 20, pw - 24, 16, _("Adjust how fast your pointer moves:")), P_MOTION);
	speed(S_SPEED, P_MOTION, px + 12, py + 38, pw - 24, speed_now(c, S_SPEED, mouse_dev));
	on(ui_add(uw, UI_GROUP, px, py + 82, pw, 62, _("Acceleration")), P_MOTION);
	const char *labels[2] = {_(accel_labels[0]), _(accel_labels[1])};
	choice(S_ACCEL, P_MOTION, px + 12, py + 106, pw - 24, accel_names, labels, 2,
	       choice_now(c, S_ACCEL, mouse_dev, "libinput Accel Profile Enabled", input_profiles, 3));
	Widget *g = on(ui_add(uw, UI_GROUP, px, py + 156, pw, 54, _("Wheel")), P_MOTION);
	int more = check_wrapped(S_NATURAL, P_MOTION, px + 12, py + 180, pw - 24,
	                         _("Natural scrolling (the page moves the way the wheel turns)"),
	                         bool_now(c, S_NATURAL, mouse_dev, "libinput Natural Scrolling Enabled", 0)) - 18;
	g->h += more;
	py += more;
	speed_label = on(ui_add(uw, UI_LABEL, px, py + 222, pw, 46, ""), P_MOTION);
	if (mouse_dev < 0)
		ui_set_text(speed_label, _("No mouse using the libinput driver is connected: these are saved, and used when "
		                           "one is."));
}

static void touchpad_page(const Config *c, int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	const int p = P_TOUCHPAD;
	on(ui_add(uw, UI_GROUP, px, py, pw, 62, _("Speed")), p);
	speed(S_PSPEED, p, px + 12, py + 22, pw - 24, speed_now(c, S_PSPEED, pad_dev));
	on(ui_add(uw, UI_LABEL, px, py + 76, 96, 16, _("Acceleration:")), p);
	const char *labels[2] = {_(accel_labels[0]), _(accel_labels[1])};
	choice(S_PACCEL, p, px + 100, py + 72, pw - 100, accel_names, labels, 2,
	       choice_now(c, S_PACCEL, pad_dev, "libinput Accel Profile Enabled", input_profiles, 3));
	on(ui_add(uw, UI_GROUP, px, py + 104, pw, 124, _("Tapping and typing")), p);
	check(S_TAP, p, px + 12, py + 124, pw - 24, _("Tap to click"),
	      bool_now(c, S_TAP, pad_dev, "libinput Tapping Enabled", 0));
	check(S_TAPDRAG, p, px + 12, py + 146, pw - 24, _("Tap and drag"),
	      bool_now(c, S_TAPDRAG, pad_dev, "libinput Tapping Drag Enabled", 1));
	check(S_DRAGLOCK, p, px + 12, py + 168, pw - 24,
	      _("Drag lock (lifting the finger doesn't end the drag)"),
	      bool_now(c, S_DRAGLOCK, pad_dev, "libinput Tapping Drag Lock Enabled", 0));
	check(S_DWT, p, px + 12, py + 190, pw - 24, _("Turn off while typing"),
	      bool_now(c, S_DWT, pad_dev, "libinput Disable While Typing Enabled", 1));
	static const char *const scroll_lab[] = {N_("Two fingers"), N_("Right edge"), N_("Hold a button and move")};
	static const char *const click_lab[] = {N_("Press the bottom right corner"), N_("Press with two fingers")};
	nscroll = offered(pad_dev, "libinput Scroll Methods Available", input_scrolls, scroll_lab, 3, scroll_names, scroll_labels);
	nclick = offered(pad_dev, "libinput Click Methods Available", input_clicks, click_lab, 2, click_names, click_labels);
	on(ui_add(uw, UI_LABEL, px, py + 244, 96, 16, _("Scrolling:")), p);
	choice(S_SCROLL, p, px + 100, py + 240, pw - 100, scroll_names, scroll_labels, nscroll,
	       choice_now(c, S_SCROLL, pad_dev, "libinput Scroll Method Enabled", input_scrolls, 3));
	on(ui_add(uw, UI_LABEL, px, py + 272, 96, 16, _("Right click:")), p);
	choice(S_CLICK, p, px + 100, py + 268, pw - 100, click_names, click_labels, nclick,
	       choice_now(c, S_CLICK, pad_dev, "libinput Click Method Enabled", input_clicks, 2));
	check(S_PNATURAL, p, px, py + 300, pw,
	      _("Natural scrolling (the page follows your fingers)"),
	      bool_now(c, S_PNATURAL, pad_dev, "libinput Natural Scrolling Enabled", 0));
}

/* ---------- Hardware ---------- */

/* the mice with settings of their own: looked for each time the page is made, and again for the window */
static RbMice *own;
static Widget *own_text, *own_button;
static unsigned own_ask;   /* (which search is the page's: another's, late, is left) */

static void own_found(RbMice *m, const char *error, void *arg)
{
	if (!sheet || (unsigned)(uintptr_t)arg != own_ask) {
		ratbag_free(m);
		return;
	}
	ratbag_free(own);
	own = m;
	char t[512];
	if (m && m->n)
		snprintf(t, sizeof t, _("%s keeps settings of its own: its DPI, polling rate, buttons and lights, as far as it has them."),
		         m->dev[0].name);
	else if (m)
		snprintf(t, sizeof t, "%s", _("No mouse with settings of its own (DPI, buttons, lights) that libratbag knows is connected."));
	else if (!*error)
		snprintf(t, sizeof t, "%s", _("Install libratbag to change the DPI, polling rate, buttons and lights of the mice that have "
		                              "them."));
	else
		snprintf(t, sizeof t, _("The mouse's own settings can't be read: %s"), error);
	ui_set_text(own_text, t);
	own_button->disabled = !m || !m->n;
	ui_redraw(sheet->win);
}

static void own_look(void)
{
	ratbag_find(own_found, (void *)(uintptr_t)++own_ask);
}

static void own_open(Widget *w)
{
	(void)w;
	if (!own || !own->n)
		return;
	RbMice *m = own;   /* (the window's now; the page gets them read again for the next time) */
	own = NULL;
	own_button->disabled = 1;
	ui_damage(own_button);
	mousedev_open(m);
	own_look();
}

static void hardware_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	on(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Devices:")), page_hw);
	Widget *l = on(ui_add(uw, UI_LIST, px, py + 20, pw, 130, ""), page_hw);
	l->view = UI_VIEW_DETAILS;
	l->full_row = 1;
	l->sort_col = -1;
	const char *const cols[] = {_("Name"), _("Type"), _("Driver")};
	const int widths[] = {200, 80, 90}, right[] = {0, 0, 0};
	ui_list_columns(l, cols, widths, right, 3);
	char rows[INPUT_MAX][256];
	const char *items[INPUT_MAX] = {0}, *icons[INPUT_MAX] = {0};
	int n = 0, other = 0;
	for (int i = 0; i < ndevs; i++) {
		if (devs[i].keyboard)
			continue;
		snprintf(rows[n], sizeof rows[n], "%.150s\t%s\t%s", devs[i].name, devs[i].touchpad ? _("Touchpad") : _("Mouse"),
		         devs[i].libinput ? "libinput" : _("other"));
		other |= !devs[i].libinput;
		items[n] = rows[n];
		icons[n++] = devs[i].touchpad ? "input-touchpad" : "input-mouse";
	}
	ui_set_items(l, items, n);
	ui_set_item_icons(l, icons, n);
	const char *note = ndevs < 0 ? _("This X server has no XInput 2: the settings can't be read or changed.") :
	                   other ? _("Devices with another driver (evdev, synaptics) keep their own settings: these need "
	                             "xf86-input-libinput.") :
	                   _("Settings are kept, and put back whenever a mouse or touchpad is plugged in.");
	on(ui_add(uw, UI_LABEL, px, py + 160, pw, 46, note), page_hw);
	on(ui_add(uw, UI_GROUP, px, py + 214, pw, 118, _("The mouse's own settings")), page_hw);
	own_text = on(ui_add(uw, UI_LABEL, px + 12, py + 234, pw - 24, 58, _("Looking for them...")), page_hw);
	int bw = ui_text_w(_("Settings..."), 0) + 24;
	bw = bw < 90 ? 90 : bw;
	own_button = on(ui_add(uw, UI_BUTTON, px + pw - 12 - bw, py + 298, bw, 23, _("Settings...")), page_hw);
	own_button->disabled = 1;
	own_button->on_change = own_open;
	(void)ph;
	own_look();
}

/* ---------- the sheet ---------- */

static void apply(UiWindow *uw)
{
	(void)uw;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	for (int i = 0; i < NSET; i++) {
		Setting *s = &set[i];
		if (!s->dirty || !s->w)
			continue;
		char num[32];
		switch (s->kind) {
		case 0:
			config_set_bool(c, s->sec, s->key, s->w->value);
			break;
		case 1:
			snprintf(num, sizeof num, "%.2f", s->w->value / 10.0 - 1);
			config_set(c, s->sec, s->key, num);
			break;
		case 2:
			if (s->w->value >= 0 && s->w->value < s->nnames)
				config_set(c, s->sec, s->key, s->names[s->w->value]);
			break;
		case 3:
			config_set_int(c, s->sec, s->key, dclick_ms(s->w->value));
			break;
		}
		s->dirty = 0;
	}
	if (pointers_dirty) {
		config_set(c, "appearance", "cursor_theme", theme_combo->value > 0 ? cursor_themes[theme_combo->value - 1].name : "");
		config_set_int(c, "appearance", "cursor_size", cursor_sizes[size_combo->value >= 0 ? size_combo->value : 0]);
		pointers_dirty = 0;
	}
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok) {
		ui_message(_("Mouse Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	if (deskpad_running())
		ui_deskpad_command("reload");   /* (Deskpad puts them on the devices, as it does at login) */
	else
		input_apply(ui_display(), 0);
	input_reload();   /* (this program's own double-click too) */
}

static void forget(UiWindow *uw)
{
	(void)uw;
	sheet = NULL;
	ratbag_free(own);
	own = NULL;
}

void mouse_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	ndevs = input_devices(ui_display(), devs, INPUT_MAX);
	mouse_dev = pad_dev = -1;
	for (int i = 0; i < ndevs; i++) {
		if (devs[i].keyboard || !devs[i].libinput)
			continue;
		if (devs[i].touchpad && pad_dev < 0)
			pad_dev = devs[i].id;
		else if (!devs[i].touchpad && mouse_dev < 0)
			mouse_dev = devs[i].id;
	}
	const char *tabs[5] = {_("Buttons"), _("Pointers"), _("Motion")};
	int ntabs = 3;
	if (pad_dev >= 0)
		tabs[ntabs++] = _("Touchpad");
	page_hw = ntabs;
	tabs[ntabs++] = _("Hardware");
	sheet = ui_sheet(_("Mouse Properties"), tabs, ntabs, 400, 440, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-desktop-peripherals");
	uw->on_destroy = forget;
	memset(set, 0, sizeof set);
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	buttons_page(c, px, py, pw);
	pointers_page(c, px, py, pw, ph);
	motion_page(c, px, py, pw);
	if (pad_dev >= 0)
		touchpad_page(c, px, py, pw);
	hardware_page(px, py, pw, ph);
	config_free(c);
	uw->focus = sheet->tabs;
	ui_show(uw);
}
