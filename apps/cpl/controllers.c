/* Game Controllers, as Windows 2000 had it (ported from XControl's Controllers):
 *   General: the controllers connected, and each one's Properties: Test (its axes and buttons, live) and, for
 *   a DualShock 4 or DualSense, Settings (the light bar's color and brightness, the player lights, the battery).
 *   Buttons, Gyro, Triggers, Advanced: the controller service's (padservice.c).
 * The joysticks through the kernel's joystick interface (/dev/input/js*); the light bar through its LEDs
 * (common/pads.c). Saved in deskpad.conf [controllers]; Deskpad puts them on a controller when it connects. */
#define _GNU_SOURCE
#include "cpl.h"
#include "pads.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/joystick.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static UiSheet *sheet;
static Widget *list, *props_btn;
static Pad pads[PADS_MAX];
static int npads;

/* ---------- the list ---------- */

static void fill_list(void)
{
	npads = pads_find(pads, PADS_MAX);
	char rows[PADS_MAX][300];
	const char *items[PADS_MAX] = {0}, *icons[PADS_MAX] = {0};
	for (int i = 0; i < npads; i++) {
		char st[64] = "", status[160];
		int pct = pads_battery(&pads[i], st, sizeof st);
		if (pct >= 0 && !strcmp(st, "Charging"))
			snprintf(status, sizeof status, _("OK (battery %d%%, charging)"), pct);
		else if (pct >= 0)
			snprintf(status, sizeof status, _("OK (battery %d%%)"), pct);
		else
			snprintf(status, sizeof status, "%s", _("OK"));
		snprintf(rows[i], sizeof rows[i], "%.120s\t%s\t%s", pads[i].name,
		         pads[i].bluetooth ? "Bluetooth" : "USB", status);
		items[i] = rows[i];
		icons[i] = "input-gaming";
	}
	ui_set_items(list, items, npads);
	ui_set_item_icons(list, icons, npads);
	list->value = npads ? 0 : -1;
	if (npads)
		ui_list_select(list, 0, 1);
	props_btn->disabled = !npads;
	ui_redraw(sheet->win);
}

static void refresh(Widget *wd)
{
	(void)wd;
	fill_list();
}

/* ---------- Properties: Test ---------- */

static UiSheet *props;
static Pad pad;   /* (the one shown) */
static int js_fd = -1, naxes, nbuttons;
static short axes[16];
static unsigned char buttons[32];
static Widget *axes_w, *buttons_w, *color_c, *bright_t, *swatch, *player_c, *battery_l;

static void js_close(void)
{
	if (js_fd >= 0) {
		ui_unwatch(js_fd);
		close(js_fd);
		js_fd = -1;
	}
}

static void js_readable(void *arg)
{
	(void)arg;
	struct js_event e;
	int dirty = 0;
	ssize_t r;
	while ((r = read(js_fd, &e, sizeof e)) == (ssize_t)sizeof e) {
		int t = e.type & ~JS_EVENT_INIT;
		if (t == JS_EVENT_AXIS && e.number < 16)
			axes[e.number] = e.value;
		else if (t == JS_EVENT_BUTTON && e.number < 32)
			buttons[e.number] = (unsigned char)(e.value != 0);
		dirty = 1;
	}
	if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {   /* (unplugged) */
		js_close();
		dirty = 1;
	}
	if (dirty && props) {
		ui_damage(axes_w);
		ui_damage(buttons_w);
	}
}

static void crosshair(Surface *s, int x, int y, int w, int h, int ax, int ay, const char *label)
{
	fill(s->pm, x, y, w, h, C_WINDOW);
	bevel(s->pm, x, y, w, h, BEVEL_SUNKEN);
	line(s->pm, x + w / 2, y + 2, x + w / 2, y + h - 3, C_FACE);
	line(s->pm, x + 2, y + h / 2, x + w - 3, y + h / 2, C_FACE);
	int px = x + 2 + (int)((long)(ax + 32768) * (w - 5) / 65535), py = y + 2 + (int)((long)(ay + 32768) * (h - 5) / 65535);
	line(s->pm, px - 4, py, px + 4, py, C_TEXT);
	line(s->pm, px, py - 4, px, py + 4, C_TEXT);
	BFont *f = ui_font(0);
	font_draw(f, s, x + (w - font_width(f, label, -1)) / 2, y + h + 4 + font_ascent(f), C_TEXT, label, -1);
}

static void draw_axes(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	if (js_fd < 0) {
		BFont *f = ui_font(0);
		const char *t = _("The controller isn't connected.");
		int tx = wd->win->buf.mirror ? wd->x + wd->w - font_width(f, t, -1) : wd->x;   /* (where a label would be) */
		font_draw(f, s, tx, wd->y + font_ascent(f), C_TEXT, t, -1);
		return;
	}
	int side = 90;
	char lab[32];
	if (naxes >= 2) {   /* (the left stick: axes 1 and 2; the right one: usually 4 and 5 (3 and 6 its triggers)) */
		snprintf(lab, sizeof lab, _("Axes %d and %d"), 1, 2);
		crosshair(s, wd->x, wd->y, side, side, axes[0], axes[1], lab);
	}
	int rx = naxes >= 5 ? 3 : 2, ry = naxes >= 5 ? 4 : 3;
	if (naxes > ry) {
		snprintf(lab, sizeof lab, _("Axes %d and %d"), rx + 1, ry + 1);
		crosshair(s, wd->x + side + 16, wd->y, side, side, axes[rx], axes[ry], lab);
	}
	BFont *f = ui_font(0);
	int bx = wd->x + 2 * side + 36, by = wd->y, bw = wd->w - (2 * side + 36);
	for (int i = 0, row = 0; i < naxes && i < 16; i++) {   /* (the rest: a bar each) */
		if (i == 0 || i == 1 || i == rx || i == ry)
			continue;
		int y = by + row * 22;
		if (y + 16 > wd->y + wd->h)
			break;
		snprintf(lab, sizeof lab, _("Axis %d"), i + 1);
		font_draw(f, s, bx, y + 12, C_TEXT, lab, -1);
		int x0 = bx + 48, w = bw - 48;
		fill(s->pm, x0, y + 2, w, 12, C_WINDOW);
		bevel(s->pm, x0, y + 2, w, 12, BEVEL_SUNKEN);
		int fillw = (int)((long)(axes[i] + 32768) * (w - 4) / 65535);
		fill(s->pm, x0 + 2, y + 4, fillw, 8, C_SELECT);
		row++;
	}
}

static void draw_buttons(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	BFont *f = ui_font(0);
	int per = (wd->w + 6) / 30;
	for (int i = 0; i < nbuttons && i < 32; i++) {
		int x = wd->x + (i % per) * 30, y = wd->y + (i / per) * 30;
		fill(s->pm, x, y, 24, 24, buttons[i] ? C_ACTIVE1 : C_FACE);
		bevel(s->pm, x, y, 24, 24, buttons[i] ? BEVEL_PRESSED : BEVEL_RAISED);
		char n[8];
		snprintf(n, sizeof n, "%d", i + 1);
		font_draw(f, s, x + (24 - font_width(f, n, -1)) / 2, y + (24 - font_height(f)) / 2 + font_ascent(f),
		          buttons[i] ? C_CAPTEXT : C_TEXT, n, -1);
	}
}

/* ---------- Properties: Settings (PlayStation) ---------- */

static const struct { const char *label, *color; } colors[] = {
    {N_("Blue"), "#0044ff"}, {N_("Light blue"), "#00b4ff"}, {N_("Red"), "#ff0000"}, {N_("Green"), "#00ff20"},
    {N_("Pink"), "#ff1493"}, {N_("Purple"), "#8000ff"}, {N_("Orange"), "#ff6000"}, {N_("Yellow"), "#ffd000"},
    {N_("White"), "#ffffff"}, {N_("Off"), "#000000"}};
#define NCOLORS ((int)(sizeof colors / sizeof *colors))

static void draw_swatch(Widget *wd, Surface *s)
{
	unsigned r = 0, g = 0, b = 0;
	if (color_c->value >= 0 && color_c->value < NCOLORS)
		sscanf(colors[color_c->value].color, "#%2x%2x%2x", &r, &g, &b);
	int k = bright_t->value;   /* (0..10) */
	RGB c = {(unsigned char)(r * (unsigned)k / 10), (unsigned char)(g * (unsigned)k / 10), (unsigned char)(b * (unsigned)k / 10)};
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, c);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
}

static void settings_changed(Widget *wd)
{
	(void)wd;
	ui_damage(swatch);
	if (props)
		ui_sheet_changed(props);
	/* (tried at once on this controller, as the light bar is easier judged lit) */
	if (color_c->value >= 0)
		pads_set_lightbar(&pad, colors[color_c->value].color, bright_t->value * 10);
}

static void props_apply(UiWindow *uw)
{
	(void)uw;
	if (!pad.playstation)
		return;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "controllers", "lightbar", colors[color_c->value >= 0 ? color_c->value : 0].color);
	config_set_int(c, "controllers", "brightness", bright_t->value * 10);
	if (pad.dualsense) {
		static const char *const pl[] = {"auto", "off", "1", "2", "3", "4"};
		config_set(c, "controllers", "player_lights", pl[player_c->value >= 0 ? player_c->value : 0]);
	}
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Game Controllers"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	pads_apply_saved();
}

static void props_gone(UiWindow *uw)
{
	(void)uw;
	js_close();
	props = NULL;
	pads_apply_saved();   /* (what was tried and not applied: back to what's saved) */
}

static void open_props(Widget *wd)
{
	(void)wd;
	int i = list->value;
	if (i < 0 || i >= npads)
		return;
	if (props)
		ui_close(props->win);
	pad = pads[i];
	char title[200];
	snprintf(title, sizeof title, _("%s Properties"), pad.name);
	const char *const tabs[] = {_("Test"), _("Settings")};
	props = ui_sheet(title, tabs, pad.playstation ? 2 : 1, 400, 380, props_apply);
	if (!props)
		return;
	UiWindow *w = props->win;
	w->on_destroy = props_gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(props, &px, &py, &pw, &ph);
	memset(axes, 0, sizeof axes);
	memset(buttons, 0, sizeof buttons);
	naxes = nbuttons = 0;
	js_fd = open(pad.js, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	int denied = js_fd < 0 && errno == EACCES;
	if (js_fd >= 0) {
		unsigned char a = 0, b = 0;
		ioctl(js_fd, JSIOCGAXES, &a);
		ioctl(js_fd, JSIOCGBUTTONS, &b);
		naxes = a > 16 ? 16 : a;
		nbuttons = b > 32 ? 32 : b;
		ui_watch(js_fd, js_readable, NULL);
	}
	ui_on_page(ui_add(w, UI_LABEL, px, py, pw, 30, _("Move the sticks and press the buttons to test the controller.")),
	           props->tabs, 0);
	ui_on_page(ui_add(w, UI_GROUP, px, py + 30, pw, 140, _("Axes")), props->tabs, 0);
	axes_w = ui_add(w, UI_CUSTOM, px + 12, py + 50, pw - 24, 112, "");
	axes_w->draw = draw_axes;
	axes_w->keep_ltr = 1;   /* (the sticks where they are on the controller, moving the way they're pushed, in a window
	                           laid out right to left too) */
	ui_on_page(axes_w, props->tabs, 0);
	ui_on_page(ui_add(w, UI_GROUP, px, py + 178, pw, ph - 178, _("Buttons")), props->tabs, 0);
	buttons_w = ui_add(w, UI_CUSTOM, px + 12, py + 198, pw - 24, ph - 206, "");
	buttons_w->draw = draw_buttons;
	ui_on_page(buttons_w, props->tabs, 0);
	axes_w->hidden = denied;   /* (it would say it isn't connected, in the same place) */
	if (denied)
		ui_on_page(ui_add(w, UI_LABEL, px + 12, py + 50, pw - 24, 30, _("This controller can't be read: no permission "
		                                                              "for its joystick device.")), props->tabs, 0);

	if (pad.playstation) {
		ui_on_page(ui_add(w, UI_GROUP, px, py, pw, 120, _("Light bar")), props->tabs, 1);
		ui_on_page(ui_add(w, UI_LABEL, px + 12, py + 26, 80, 16, _("Color:")), props->tabs, 1);
		color_c = ui_add(w, UI_COMBO, px + 96, py + 22, pw - 170, 21, "");
		const char *names[NCOLORS];
		for (int k = 0; k < NCOLORS; k++)
			names[k] = _(colors[k].label);
		ui_set_items(color_c, names, NCOLORS);
		char path[1024];
		Config *c = cpl_deskpad_config(path, sizeof path);
		const char *cur = config_get(c, "controllers", "lightbar", "#0044ff");
		color_c->value = 0;
		for (int k = 0; k < NCOLORS; k++)
			if (!strcasecmp(colors[k].color, cur))
				color_c->value = k;
		ui_on_page(color_c, props->tabs, 1);
		swatch = ui_add(w, UI_CUSTOM, px + pw - 64, py + 20, 52, 52, "");
		swatch->draw = draw_swatch;
		ui_on_page(swatch, props->tabs, 1);
		ui_on_page(ui_add(w, UI_LABEL, px + 12, py + 62, 80, 16, _("Brightness:")), props->tabs, 1);
		bright_t = ui_add(w, UI_TRACKBAR, px + 92, py + 56, pw - 170, 28, "");
		bright_t->min = 0;
		bright_t->max = 10;
		bright_t->step = 1;
		bright_t->value = (config_int(c, "controllers", "brightness", 60) + 5) / 10;
		ui_on_page(bright_t, props->tabs, 1);
		color_c->on_change = bright_t->on_change = settings_changed;
		if (!pads_lightbar_writable(&pad))
			ui_on_page(ui_add(w, UI_LABEL, px + 12, py + 90, pw - 24, 26, _("The light bar can't be changed: reconnect "
			                                                              "the controller after installing Deskpad.")),
			           props->tabs, 1);
		player_c = ui_add(w, UI_COMBO, px + 110, py + 134, pw - 110, 21, "");
		const char *const pl[] = {_("Automatic (in the order they connect)"), _("Off"), _("Player 1"), _("Player 2"),
		                          _("Player 3"), _("Player 4")};
		ui_set_items(player_c, pl, 6);
		const char *pv = config_get(c, "controllers", "player_lights", "auto");
		player_c->value = !strcmp(pv, "off") ? 1 : atoi(pv) >= 1 && atoi(pv) <= 4 ? atoi(pv) + 1 : 0;
		player_c->on_change = settings_changed;
		player_c->disabled = !pad.dualsense || pad.nplayers != 5;
		ui_on_page(ui_add(w, UI_LABEL, px, py + 138, 106, 16, _("Player lights:")), props->tabs, 1);
		ui_on_page(player_c, props->tabs, 1);
		char st[64], t[200];
		int pct = pads_battery(&pad, st, sizeof st);
		if (pct >= 0)
			snprintf(t, sizeof t, _("Battery: %d%% (%s)"), pct, !strcmp(st, "Charging") ? _("charging") :
			         !strcmp(st, "Full") ? _("full") : !strcmp(st, "Discharging") ? _("discharging") : st);
		else
			snprintf(t, sizeof t, "%s", _("Battery: (not reported)"));
		battery_l = ui_add(w, UI_LABEL, px, py + 172, pw, 16, t);
		ui_on_page(battery_l, props->tabs, 1);
		ui_on_page(ui_add(w, UI_LABEL, px, py + 200, pw, 60,
		                  _("These are used for every DualShock 4 and DualSense, and put back whenever one connects.")),
		           props->tabs, 1);
		config_free(c);
	}
	w->focus = props->tabs;
	ui_show(w);
}

/* ---------- the window ---------- */

static void forget(UiWindow *uw)
{
	(void)uw;
	if (props)
		ui_close(props->win);
	padservice_forget();
	sheet = NULL;
}

static Widget *general(Widget *w)
{
	ui_on_page(w, sheet->tabs, 0);
	return w;
}

static void apply(UiWindow *uw)
{
	(void)uw;
	padservice_apply();
}

void controllers_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("General"), _("Buttons"), _("Gyro"), _("Triggers"), _("Advanced")};
	sheet = ui_sheet(_("Game Controllers"), tabs, 5, 440, 470, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "input-gaming");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	general(ui_add(uw, UI_LABEL, px, py, pw, 30, _("These settings help you configure the game controllers installed on your "
	                                     "computer.")));
	general(ui_add(uw, UI_LABEL, px, py + 36, pw, 16, _("Game Controllers:")));
	list = general(ui_add(uw, UI_LIST, px, py + 54, pw, 200, ""));
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("Controller"), _("Connection"), _("Status")};
	const int widths[] = {170, 80, 120}, right[] = {0, 0, 0};
	ui_list_columns(list, cols, widths, right, 3);
	list->on_activate = open_props;
	int rw = ui_text_w(_("Refresh"), 0) + 16, pbw = ui_text_w(_("Properties"), 0) + 16;   /* (no narrower than 86) */
	rw = rw < 86 ? 86 : rw, pbw = pbw < 86 ? 86 : pbw;
	Widget *b = general(ui_add(uw, UI_BUTTON, px + pw - pbw - 6 - rw, py + 262, rw, 23, _("Refresh")));
	b->on_change = refresh;
	props_btn = general(ui_add(uw, UI_BUTTON, px + pw - pbw, py + 262, pbw, 23, _("Properties")));
	props_btn->on_change = open_props;
	general(ui_add(uw, UI_LABEL, px, py + 296, pw, 30, _("Connect a controller by USB, or pair it in your Bluetooth settings.")));
	padservice_pages(sheet, 1);
	fill_list();
	uw->focus = list;
	ui_show(uw);
}
