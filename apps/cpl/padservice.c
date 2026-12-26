/* Game Controllers: the controller service's pages (ported from XControl's Controllers page):
 *   Buttons:   where each button goes on the Xbox 360 controller games see, and the touchpad's gestures
 *   Gyro:      aiming by turning the controller, as a mouse or the right stick
 *   Triggers:  the DualSense's adaptive triggers
 *   Advanced:  the service itself (on or off, what games see, hiding the real controller) and the report rate
 * Buttons, Gyro and Triggers are each game's: every game's settings, or a game's own layout (New..., used
 * while that game is in front). Saved in controllers.conf (common/padcfg.c); deskpad-pads does them. */
#define _GNU_SOURCE
#include "cpl.h"
#include "padcfg.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DESKPAD_LIBDIR
#define DESKPAD_LIBDIR "/usr/lib/deskpad"
#endif
#define USB_HELPER DESKPAD_LIBDIR "/deskpad-controller-helper"

static UiSheet *sheet;
static PadConfig pc;
static int cur = -1;   /* the layout being changed: -1 every game's */

static const char *const source_labels[PS_NSOURCES] = {
    N_("Cross"), N_("Circle"), N_("Square"), N_("Triangle"), "L1", "R1", "L2", "R2", N_("L3 (left stick click)"),
    N_("R3 (right stick click)"), N_("Share / Create"), N_("Options"), N_("PS button"), N_("Touchpad click"),
    N_("D-pad up"), N_("D-pad down"), N_("D-pad left"), N_("D-pad right"), N_("Left back paddle (Edge)"),
    N_("Right back paddle (Edge)"), N_("Left Fn button (Edge)"), N_("Right Fn button (Edge)"),
    N_("Touchpad: left half"), N_("Touchpad: right half"), N_("Touchpad: top left"), N_("Touchpad: top right"),
    N_("Touchpad: bottom left"), N_("Touchpad: bottom right"), N_("Swipe up"), N_("Swipe down"), N_("Swipe left"),
    N_("Swipe right")};
static const char *const target_labels[XB_NTARGETS] = {
    "A", "B", "X", "Y", N_("LB (left bumper)"), N_("RB (right bumper)"), N_("LT (left trigger)"),
    N_("RT (right trigger)"), N_("Left stick click"), N_("Right stick click"), N_("Back"), N_("Start"),
    N_("Guide (Xbox)"), N_("D-pad up"), N_("D-pad down"), N_("D-pad left"), N_("D-pad right"), N_("Nothing")};

/* the Bluetooth and USB report rates offered, in ms (0: the driver's or the controller's own) */
static const int rates[] = {0, 1, 2, 4, 8};
#define NRATES 5

/* ---------- the layout chooser, on each of the three pages ---------- */

enum { P_BUTTONS, P_GYRO, P_TRIGGERS, NLP };
static int first_tab;
static Widget *chooser[NLP], *del_btn[NLP], *edit_btn[NLP];

static Widget *on(int page, Widget *w)
{
	ui_on_page(w, sheet->tabs, first_tab + page);
	return w;
}

static PadLayout *L(void)
{
	return cur >= 0 && cur < pc.nlayouts ? &pc.layouts[cur] : &pc.def;
}

static void changed(void)
{
	ui_sheet_changed(sheet);
}

static void show_values(void);

static void fill_choosers(void)
{
	const char *items[PADCFG_LAYOUTS + 1];
	char names[PADCFG_LAYOUTS][96];
	items[0] = _("Every game");
	for (int i = 0; i < pc.nlayouts; i++) {
		snprintf(names[i], sizeof names[i], "%s", pc.layouts[i].name);
		items[i + 1] = names[i];
	}
	for (int p = 0; p < NLP; p++) {
		ui_set_items(chooser[p], items, pc.nlayouts + 1);
		chooser[p]->value = cur + 1;
		edit_btn[p]->disabled = del_btn[p]->disabled = cur < 0;
	}
}

static void chosen(Widget *wd)
{
	cur = wd->value - 1;
	fill_choosers();
	show_values();
	ui_redraw(sheet->win);
}

/* ---- New / Edit: the layout's name, and the programs it's for ---- */

static UiWindow *dlg;
static Widget *name_e, *match_e, *recent_c, *dlg_ok, *hint_l;
static int editing;   /* -1: a new one */
static char recent[8][200];
static int nrecent;

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static void dlg_ok_clicked(Widget *wd)
{
	(void)wd;
	char name[64];
	snprintf(name, sizeof name, "%.63s", name_e->text);
	for (char *c = name; *c; c++)
		if (*c == '[' || *c == ']')   /* (it's a section's name in the file) */
			*c = ' ';
	char *n = name;
	while (*n == ' ')
		n++;
	size_t len = strlen(n);
	while (len && n[len - 1] == ' ')
		n[--len] = 0;
	if (!*n) {
		ui_message(_("Game Controllers"), _("Type a name for the layout."));
		return;
	}
	for (int i = 0; i < pc.nlayouts; i++)
		if (i != editing && !strcasecmp(pc.layouts[i].name, n)) {
			ui_message(_("Game Controllers"), _("There's a layout with that name already."));
			return;
		}
	if (editing < 0) {
		if (pc.nlayouts == PADCFG_LAYOUTS) {
			ui_message(_("Game Controllers"), _("No more layouts can be made. Delete one first."));
			return;
		}
		pc.layouts[pc.nlayouts] = *L();   /* (a copy of what's shown: the starting point) */
		editing = pc.nlayouts++;
	}
	snprintf(pc.layouts[editing].name, sizeof pc.layouts[0].name, "%s", n);
	snprintf(pc.layouts[editing].match, sizeof pc.layouts[0].match, "%.255s", match_e->text);
	cur = editing;
	ui_close(dlg);
	fill_choosers();
	show_values();
	changed();
	ui_redraw(sheet->win);
}

static void dlg_cancel(Widget *wd)
{
	(void)wd;
	ui_close(dlg);
}

/* which of the programs recently in front what's typed would apply to, as it's typed (a name that's off by a letter
 * or in quotes it shouldn't be shows at once, not when the game's started and the layout isn't used) */
static void match_typed(Widget *wd)
{
	(void)wd;
	char t[300] = "";
	size_t k = 0;
	int hits = 0;
	for (int i = 0; i < nrecent; i++) {
		char names[8][128];   /* (a recent line is the names joined by ", ", as padcfg_names_text made it) */
		int n = 0;
		for (const char *p = recent[i]; *p && n < 8;) {
			size_t len = strcspn(p, ",");
			const char *s = p;
			while (*s == ' ')
				s++;
			snprintf(names[n++], sizeof names[0], "%.*s", (int)(p + len - s), s);
			p += len + (p[len] == ',');
		}
		if (!padcfg_matches(match_e->text, names, n))
			continue;
		if (hits++ < 3) {
			int show = 0;   /* (the game's name, rather than Steam's number for it) */
			while (show < n - 1 && !strncmp(names[show], "steam_app_", 10))
				show++;
			int w = snprintf(t + k, sizeof t - k, "%s%s", k ? "; " : "", names[show]);
			k = w < 0 ? k : (size_t)w < sizeof t - k ? k + (size_t)w : sizeof t - 1;
		}
	}
	char line[400];
	if (!*match_e->text || !nrecent)
		*line = 0;
	else if (!hits)
		snprintf(line, sizeof line, "%s", _("It applies to none of the programs recently in front."));
	else
		snprintf(line, sizeof line, _("It applies to: %s%s"), t, hits > 3 ? "..." : "");
	if (strcmp(line, hint_l->text)) {
		ui_set_text(hint_l, line);
		ui_damage(hint_l);
	}
}

static void recent_chosen(Widget *wd)
{
	if (wd->value > 0 && wd->value <= nrecent) {
		ui_set_text(match_e, recent[wd->value - 1]);
		ui_damage(match_e);
		match_typed(match_e);
	}
}

/* Pick a window: the pointer becomes a cross until a window's clicked */
static int picking;
static Cursor cross;

static Window client_of(Display *d, Window w)
{
	Atom wm_state = XInternAtom(d, "WM_STATE", True), type;
	int fmt;
	unsigned long items, after;
	unsigned char *data = NULL;
	if (wm_state && XGetWindowProperty(d, w, wm_state, 0, 0, False, AnyPropertyType, &type, &fmt, &items, &after,
	                                   &data) == Success && type != None) {
		if (data)
			XFree(data);
		return w;
	}
	if (data)
		XFree(data);
	Window root, parent, *kids = NULL, found = None;
	unsigned nk;
	if (!XQueryTree(d, w, &root, &parent, &kids, &nk))
		return None;
	for (unsigned i = 0; i < nk && !found; i++)
		found = client_of(d, kids[i]);
	if (kids)
		XFree(kids);
	return found;
}

static int pick_hook(XEvent *e)
{
	if (!picking || (e->type != ButtonPress && e->type != KeyPress))
		return cpl_side_buttons(e);   /* (the toolkit has one hook: the main window's side buttons go on working) */
	Display *d = ui_display();
	picking = 0;
	XUngrabPointer(d, CurrentTime);
	XUngrabKeyboard(d, CurrentTime);
	if (e->type == ButtonPress && e->xbutton.subwindow && dlg) {
		Window w = client_of(d, e->xbutton.subwindow);
		char names[8][128], t[256] = "";
		int n = w ? padcfg_window_names(d, w, names, 8) : 0;
		padcfg_names_text(names, n, t, sizeof t);
		if (n) {
			ui_set_text(match_e, t);
			if (!*name_e->text)
				ui_set_text(name_e, names[0]);
			match_typed(match_e);
			ui_redraw(dlg);
		}
	}
	return 1;
}

static void pick(Widget *wd)
{
	(void)wd;
	Display *d = ui_display();
	if (!cross)
		cross = XCreateFontCursor(d, XC_crosshair);
	if (XGrabPointer(d, DefaultRootWindow(d), False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, cross,
	                 CurrentTime) != GrabSuccess)
		return;
	XGrabKeyboard(d, DefaultRootWindow(d), False, GrabModeAsync, GrabModeAsync, CurrentTime);   /* (Escape: never mind) */
	picking = 1;
	ui_event_hook(pick_hook);
}

static void read_recent(void)
{
	char path[1024];
	padcfg_state_path(path, sizeof path);
	Config *c = config_load(path);
	nrecent = 0;
	for (int i = 0; i < 8; i++) {
		char key[16];
		snprintf(key, sizeof key, "recent%d", i + 1);
		const char *v = config_get(c, "service", key, NULL);
		if (v && *v)
			snprintf(recent[nrecent++], sizeof recent[0], "%s", v);
	}
	config_free(c);
}

static void layout_dialog(int which)
{
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	editing = which;
	int w = 380, h = 256;
	dlg = ui_window(which < 0 ? _("New Layout for a Game") : _("Layout for a Game"), w, h, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 16, 70, 16, _("Name:"));
	name_e = ui_add(dlg, UI_EDIT, 86, 12, w - 98, 21, which >= 0 ? pc.layouts[which].name : "");
	ui_add(dlg, UI_LABEL, 12, 46, 70, 16, _("For:"));
	match_e = ui_add(dlg, UI_EDIT, 86, 42, w - 98, 21, which >= 0 ? pc.layouts[which].match : "");
	ui_add(dlg, UI_LABEL, 86, 68, w - 98, 44,
	       _("Window classes or program names, separated by commas: steam_app_1245620, eldenring.exe. "
	         "* and ? match any letters."));
	read_recent();
	const char *items[9];
	items[0] = _("(recently in front)");
	for (int i = 0; i < nrecent; i++)
		items[i + 1] = recent[i];
	ui_add(dlg, UI_LABEL, 12, 124, 70, 16, _("Use:"));
	recent_c = ui_add(dlg, UI_COMBO, 86, 120, w - 98 - 110, 21, "");
	ui_set_items(recent_c, items, nrecent + 1);
	recent_c->value = 0;
	recent_c->disabled = !nrecent;
	recent_c->on_change = recent_chosen;
	Widget *p = ui_add(dlg, UI_BUTTON, w - 12 - 102, 119, 102, 23, _("Pick a Window"));
	p->on_change = pick;
	ui_add(dlg, UI_LABEL, 86, 148, w - 98, 30, _("Pick a Window: click the game's window (Esc: never mind)."));
	hint_l = ui_add(dlg, UI_LABEL, 86, 182, w - 98, 30, "");
	match_e->on_change = match_typed;
	match_typed(match_e);
	dlg_ok = ui_add(dlg, UI_BUTTON, w - 12 - 75 - 6 - 75, h - 35, 75, 23, _("OK"));
	dlg_ok->is_default = 1;
	dlg_ok->on_change = dlg_ok_clicked;
	Widget *c = ui_add(dlg, UI_BUTTON, w - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = dlg_cancel;
	dlg->focus = name_e;
	ui_show(dlg);
}

static void new_layout(Widget *wd)
{
	(void)wd;
	layout_dialog(-1);
}

static void edit_layout(Widget *wd)
{
	(void)wd;
	if (cur >= 0)
		layout_dialog(cur);
}

static void delete_answer(int yes, void *arg)
{
	int i = (int)(intptr_t)arg;   /* (the one asked about, whichever's chosen by now) */
	if (!yes || !sheet || i >= pc.nlayouts)
		return;
	if (dlg)   /* (New's or Edit's: the layouts after this one move up) */
		ui_close(dlg);
	memmove(&pc.layouts[i], &pc.layouts[i + 1], sizeof pc.layouts[0] * (size_t)(pc.nlayouts - i - 1));
	pc.nlayouts--;
	cur = -1;
	fill_choosers();
	show_values();
	changed();
	ui_redraw(sheet->win);
}

static void delete_layout(Widget *wd)
{
	(void)wd;
	if (cur < 0)
		return;
	char t[200];
	snprintf(t, sizeof t, _("Delete the layout \"%s\"?"), pc.layouts[cur].name);
	ui_confirm(_("Game Controllers"), t, "dialog-question", _("Yes"), _("No"), delete_answer, (void *)(intptr_t)cur);
}

static void chooser_row(int page, int px, int py, int pw)
{
	on(page, ui_add(sheet->win, UI_LABEL, px, py + 4, 120, 16, _("Settings for:")));
	chooser[page] = on(page, ui_add(sheet->win, UI_COMBO, px + 124, py, pw - 124, 21, ""));
	chooser[page]->on_change = chosen;
	static const char *const labels[3] = {N_("New..."), N_("Edit..."), N_("Delete")};
	static void (*const fns[3])(Widget *) = {new_layout, edit_layout, delete_layout};
	for (int i = 0; i < 3; i++) {
		Widget *b = on(page, ui_add(sheet->win, UI_BUTTON, px + pw - (3 - i) * 76 + 4, py + 27, 72, 23, _(labels[i])));
		b->on_change = fns[i];
		if (i == 1)
			edit_btn[page] = b;
		if (i == 2)
			del_btn[page] = b;
	}
}

/* ---------- Buttons ---------- */

static Widget *map_list, *map_target, *t_click, *t_swipes, *t_stick;

static void fill_map(void)
{
	char rows[PS_NSOURCES][160];
	const char *items[PS_NSOURCES];
	for (int i = 0; i < PS_NSOURCES; i++) {
		int t = L()->map[i] < XB_NTARGETS ? L()->map[i] : XB_NONE;
		snprintf(rows[i], sizeof rows[i], "%s\t%s", _(source_labels[i]), _(target_labels[t]));
		items[i] = rows[i];
	}
	int keep = map_list->value;
	ui_set_items(map_list, items, PS_NSOURCES);
	map_list->value = keep;
}

static void map_selected(Widget *wd)
{
	map_target->disabled = wd->value < 0;
	if (wd->value >= 0)
		map_target->value = L()->map[wd->value];
	ui_damage(map_target);
}

static void target_chosen(Widget *wd)
{
	int s = map_list->value;
	if (s < 0 || wd->value < 0)
		return;
	L()->map[s] = (unsigned char)wd->value;
	fill_map();
	ui_damage(map_list);
	changed();
}

static void touch_changed(Widget *wd)
{
	(void)wd;
	L()->touch.click = t_click->value;
	L()->touch.swipes = t_swipes->value;
	L()->touch.stick = t_stick->value;
	changed();
}

static void buttons_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	chooser_row(P_BUTTONS, px, py, pw);
	int y = py + 58;
	map_list = on(P_BUTTONS, ui_add(uw, UI_LIST, px, y, pw, 128, ""));
	map_list->view = UI_VIEW_DETAILS;
	map_list->full_row = 1;
	map_list->sort_col = -1;
	const char *const cols[] = {_("Button"), _("Games get")};
	const int widths[] = {190, pw - 194}, right[] = {0, 0};
	ui_list_columns(map_list, cols, widths, right, 2);
	map_list->value = 0;
	map_list->on_change = map_selected;
	on(P_BUTTONS, ui_add(uw, UI_LABEL, px, y + 140, 120, 16, _("When pressed:")));
	map_target = on(P_BUTTONS, ui_add(uw, UI_COMBO, px + 124, y + 136, pw - 124, 21, ""));
	const char *t[XB_NTARGETS];
	for (int i = 0; i < XB_NTARGETS; i++)
		t[i] = _(target_labels[i]);
	ui_set_items(map_target, t, XB_NTARGETS);
	map_target->on_change = target_chosen;
	y += 168;
	on(P_BUTTONS, ui_add(uw, UI_GROUP, px, y, pw, 94, _("Touchpad")));
	on(P_BUTTONS, ui_add(uw, UI_LABEL, px + 12, y + 24, 110, 16, _("Its click:")));
	t_click = on(P_BUTTONS, ui_add(uw, UI_COMBO, px + 124, y + 20, pw - 136, 21, ""));
	const char *const clicks[] = {_("The whole touchpad is one button"), _("Left and right halves"), _("Four corners")};
	ui_set_items(t_click, clicks, 3);
	on(P_BUTTONS, ui_add(uw, UI_LABEL, px + 12, y + 50, 110, 16, _("As a stick:")));
	t_stick = on(P_BUTTONS, ui_add(uw, UI_COMBO, px + 124, y + 46, pw - 136, 21, ""));
	const char *const sticks[] = {_("No"), _("The left stick"), _("The right stick")};
	ui_set_items(t_stick, sticks, 3);
	t_swipes = on(P_BUTTONS, ui_add(uw, UI_CHECK, px + 12, y + 72, pw - 24, 18, _("Swipes are buttons too (see the list)")));
	t_click->on_change = t_stick->on_change = t_swipes->on_change = touch_changed;
}

/* ---------- Gyro ---------- */

static Widget *g_out, *g_mode, *g_button, *g_space, *g_sens, *g_sens_l, *g_speed, *g_speed_l, *g_dz, *g_dz_l;
static Widget *g_inv_x, *g_inv_y, *g_auto;

/* what can switch it on: a real button, or touching the touchpad */
static int activator_index(int button)
{
	return button == PS_TOUCH ? PS_NBUTTONS : button;
}

static void gyro_labels(void)
{
	char t[48];
	snprintf(t, sizeof t, _("%g per degree"), g_sens->value / 2.0);
	ui_set_text(g_sens_l, t);
	snprintf(t, sizeof t, _("%d °/s"), g_speed->value);
	ui_set_text(g_speed_l, t);
	snprintf(t, sizeof t, "%d%%", g_dz->value);
	ui_set_text(g_dz_l, t);
	int o = g_out->value;
	g_mode->disabled = g_button->disabled = g_space->disabled = g_inv_x->disabled = g_inv_y->disabled = g_auto->disabled = !o;
	g_button->disabled |= g_mode->value == GYRO_ALWAYS;
	g_sens->disabled = o != GYRO_MOUSE;
	g_speed->disabled = g_dz->disabled = o != GYRO_STICK;
}

static void gyro_changed(Widget *wd)
{
	(void)wd;
	PadGyro *g = &L()->gyro;
	g->output = g_out->value, g->mode = g_mode->value, g->space = g_space->value;
	g->button = g_button->value == PS_NBUTTONS ? PS_TOUCH : g_button->value;
	g->sens = g_sens->value / 2.0;
	g->stick_speed = g_speed->value, g->stick_dz = g_dz->value;
	g->invert_x = g_inv_x->value, g->invert_y = g_inv_y->value, g->auto_cal = g_auto->value;
	gyro_labels();
	ui_redraw(sheet->win);
	changed();
}

static int service_pid(void);

static void calibrate_now(Widget *wd)
{
	(void)wd;
	int pid = service_pid();
	if (pid > 0 && kill(pid, SIGUSR1) == 0)
		ui_message(_("Game Controllers"), _("Calibrating: leave the controllers lying still for two seconds."));
	else
		ui_message(_("Game Controllers"), _("The controller service isn't running: turn it on in the Advanced tab, "
		                                    "and click Apply."));
}

static int row_col = 110;   /* (the labels' column: wider where a page's labels need it) */

static Widget *row_combo(int page, int px, int y, int pw, const char *label, const char *const *items, int n)
{
	on(page, ui_add(sheet->win, UI_LABEL, px + 12, y + 4, row_col, 16, label));
	Widget *c = on(page, ui_add(sheet->win, UI_COMBO, px + 14 + row_col, y, pw - 26 - row_col, 21, ""));
	ui_set_items(c, items, n);
	return c;
}

static Widget *row_track(int page, int px, int y, int pw, const char *label, int lo, int hi, int step, Widget **value_l)
{
	on(page, ui_add(sheet->win, UI_LABEL, px + 12, y + 6, row_col, 16, label));
	Widget *t = on(page, ui_add(sheet->win, UI_TRACKBAR, px + 14 + row_col, y, pw - 120 - row_col, 28, ""));
	t->min = lo, t->max = hi, t->step = step;
	*value_l = on(page, ui_add(sheet->win, UI_LABEL, px + pw - 102, y + 6, 92, 16, ""));
	return t;
}

static void gyro_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	chooser_row(P_GYRO, px, py, pw);
	int y = py + 58;
	on(P_GYRO, ui_add(uw, UI_GROUP, px, y, pw, 278, _("Gyro aiming")));
	const char *rl[7] = {_("Aim with it:"), _("When:"), _("Button:"), _("Turning:"), _("Mouse speed:"), _("Full stick at:"),
	                     _("Game's dead zone:")};
	row_col = 110;
	for (int i = 0; i < 7; i++)
		row_col = ui_text_w(rl[i], 0) + 2 > row_col ? ui_text_w(rl[i], 0) + 2 : row_col;
	const char *const outs[] = {_("Off"), _("As a mouse (the most precise)"), _("As the right stick (works in every game)")};
	g_out = row_combo(P_GYRO, px, y + 20, pw, _("Aim with it:"), outs, 3);
	const char *const modes[] = {_("Always"), _("While holding"), _("Press to switch on and off"), _("Off while holding")};
	g_mode = row_combo(P_GYRO, px, y + 46, pw, _("When:"), modes, 4);
	const char *b[PS_NBUTTONS + 1];
	for (int i = 0; i < PS_NBUTTONS; i++)
		b[i] = _(source_labels[i]);
	b[PS_NBUTTONS] = _("Touching the touchpad");
	g_button = row_combo(P_GYRO, px, y + 72, pw, _("Button:"), b, PS_NBUTTONS + 1);
	const char *const spaces[] = {_("Around the way you face, however you hold it"), _("Turning it flat (yaw)"),
	                              _("Tilting it sideways (roll)")};
	g_space = row_combo(P_GYRO, px, y + 98, pw, _("Turning:"), spaces, 3);
	g_sens = row_track(P_GYRO, px, y + 124, pw, _("Mouse speed:"), 1, 120, 1, &g_sens_l);
	g_speed = row_track(P_GYRO, px, y + 154, pw, _("Full stick at:"), 30, 720, 10, &g_speed_l);
	g_dz = row_track(P_GYRO, px, y + 184, pw, _("Game's dead zone:"), 0, 50, 5, &g_dz_l);
	int iw = ui_text_w(_("Invert left and right"), 0) + 19, cw = ui_text_w(_("Calibrate Now"), 0) + 16;
	iw = iw < 156 ? 156 : iw, cw = cw < 110 ? 110 : cw;
	g_inv_x = on(P_GYRO, ui_add(uw, UI_CHECK, px + 12, y + 216, iw, 18, _("Invert left and right")));
	g_inv_y = on(P_GYRO, ui_add(uw, UI_CHECK, px + 14 + iw, y + 216, pw - 26 - iw, 18, _("Invert up and down")));
	g_auto = on(P_GYRO, ui_add(uw, UI_CHECK, px + 12, y + 244, pw - 30 - cw, 18, _("Calibrate while it lies still")));
	Widget *cal = on(P_GYRO, ui_add(uw, UI_BUTTON, px + pw - 12 - cw, y + 241, cw, 23, _("Calibrate Now")));
	cal->on_change = calibrate_now;
	Widget *all[] = {g_out, g_mode, g_button, g_space, g_sens, g_speed, g_dz, g_inv_x, g_inv_y, g_auto};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		all[i]->on_change = gyro_changed;
}

/* ---------- Triggers ---------- */

static Widget *tr_mode[2], *tr_from[2], *tr_to[2], *tr_strength[2], *tr_freq[2];

static void triggers_changed(Widget *wd)
{
	(void)wd;
	for (int i = 0; i < 2; i++) {
		PadTrigger *t = &L()->trig[i];
		t->mode = tr_mode[i]->value, t->start = tr_from[i]->value, t->end = tr_to[i]->value;
		t->strength = tr_strength[i]->value, t->frequency = tr_freq[i]->value;
		tr_from[i]->disabled = tr_strength[i]->disabled = t->mode == TRIG_OFF;
		tr_to[i]->disabled = t->mode != TRIG_WEAPON;
		tr_freq[i]->disabled = t->mode != TRIG_VIBRATION;
	}
	ui_redraw(sheet->win);
	changed();
}

static Widget *small_track(int x, int y, int w, const char *label, int lo, int hi)
{
	on(P_TRIGGERS, ui_add(sheet->win, UI_LABEL, x, y + 6, 62, 16, label));
	Widget *t = on(P_TRIGGERS, ui_add(sheet->win, UI_TRACKBAR, x + 62, y, w - 62, 28, ""));
	t->min = lo, t->max = hi, t->step = 1;
	t->on_change = triggers_changed;
	return t;
}

static void triggers_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	chooser_row(P_TRIGGERS, px, py, pw);
	row_col = 110;
	const char *const modes[] = {_("Normal"), _("Resistance"), _("Click (like a gun)"), _("Shaking")};
	const char *const titles[2] = {_("L2 trigger"), _("R2 trigger")};
	int half = (pw - 24) / 2;
	for (int i = 0; i < 2; i++) {
		int y = py + 58 + i * 112;
		on(P_TRIGGERS, ui_add(uw, UI_GROUP, px, y, pw, 104, titles[i]));
		tr_mode[i] = row_combo(P_TRIGGERS, px, y + 20, pw, _("Effect:"), modes, 4);
		tr_mode[i]->on_change = triggers_changed;
		tr_from[i] = small_track(px + 12, y + 44, half - 6, _("From:"), 0, 9);
		tr_to[i] = small_track(px + 12 + half + 6, y + 44, half - 6, _("To:"), 1, 9);
		tr_strength[i] = small_track(px + 12, y + 72, half - 6, _("Strength:"), 1, 8);
		tr_freq[i] = small_track(px + 12 + half + 6, y + 72, half - 6, _("Shaking:"), 1, 80);
	}
	on(P_TRIGGERS, ui_add(uw, UI_LABEL, px, py + 286, pw, 44,
	                      _("For the DualSense: how the triggers push back, as in PS5 games. Resistance from a point "
	                        "of the pull on; a click between two points, like a gun's; or shaking.")));
}

/* ---------- Advanced ---------- */

static Widget *s_on, *s_emulate, *s_hide, *s_tmouse, *s_bt, *s_usb, *s_status;

static void service_changed(Widget *wd)
{
	(void)wd;
	pc.enabled = s_on->value;
	pc.emulate = s_emulate->value == 0;
	pc.hide_real = s_hide->value;
	pc.touchpad_mouse = s_tmouse->value;
	pc.bt_poll_ms = rates[s_bt->value >= 0 && s_bt->value < NRATES ? s_bt->value : 0];
	s_emulate->disabled = s_hide->disabled = s_tmouse->disabled = s_bt->disabled = !pc.enabled;
	s_hide->disabled |= !pc.emulate;
	s_tmouse->disabled |= !pc.emulate;
	ui_redraw(sheet->win);
	changed();
}

/* the pid the file names, if it is the controller service's, and ours (a pid left in an old file may be another
   program's by now, and it's sent signals that end most programs) */
static int service_pid_in(const Config *c)
{
	int pid = config_int(c, "service", "pid", 0);
	char p[64], exe[PATH_MAX];
	struct stat st;
	snprintf(p, sizeof p, "/proc/%d", pid);
	if (pid <= 0 || stat(p, &st) != 0 || st.st_uid != getuid())
		return 0;
	snprintf(p, sizeof p, "/proc/%d/exe", pid);
	ssize_t n = readlink(p, exe, sizeof exe - 1);
	if (n <= 0)
		return 0;
	exe[n] = 0;
	char *del = strstr(exe, " (deleted)");   /* (still running after an update replaced it) */
	if (del && !del[10])
		*del = 0;
	const char *b = strrchr(exe, '/');
	return !strcmp(b ? b + 1 : exe, "deskpad-pads") ? pid : 0;
}

static int service_pid(void)
{
	char path[1024];
	padcfg_state_path(path, sizeof path);
	Config *c = config_load(path);
	int pid = service_pid_in(c);
	config_free(c);
	return pid;
}

/* what the service says it's doing */
static void show_status(void *arg)
{
	(void)arg;
	if (!sheet)
		return;
	char path[1024], t[1024];
	padcfg_state_path(path, sizeof path);
	Config *c = config_load(path);
	size_t k = 0;
	int running = service_pid_in(c) > 0;
	if (padcfg_xcontrol_pid())   /* (only one can have the controllers) */
		snprintf(t, sizeof t, "%s", _("XControl's controller service is using the controllers. Deskpad's takes "
		                              "them over when it stops."));
	else if (running && !strcmp(config_get(c, "service", "xcontrol", ""), "starting"))
		snprintf(t, sizeof t, "%s", _("Waiting for XControl's controller service, which is set to start at "
		                              "login. If it doesn't, Deskpad's takes the controllers in a moment."));
	else if (!running)
		snprintf(t, sizeof t, "%s", _("The controller service isn't running."));
	else {
		const char *layout = config_get(c, "service", "layout", "");
		k += (size_t)snprintf(t, sizeof t, _("Running. Layout in use: %s."), *layout ? layout : _("every game's"));
		int n = 0;
		for (int i = 1; i <= 4 && k < sizeof t; i++) {
			char sec[16];
			snprintf(sec, sizeof sec, "pad %d", i);
			const char *name = config_get(c, sec, "name", NULL);
			if (!name)
				break;
			n++;
			const char *err = config_get(c, sec, "error", ""), *herr = config_get(c, sec, "hide_error", "");
			k += (size_t)snprintf(t + k, sizeof t - k, "\n%s (%s): %d %s%s%s%s%s", name,
			                      !strcmp(config_get(c, sec, "bus", ""), "bluetooth") ? "Bluetooth" : "USB",
			                      config_int(c, sec, "rate", 0), _("reports a second"),
			                      config_bool(c, sec, "virtual", 0) ? _(", an Xbox controller for games") : "",
			                      config_bool(c, sec, "hidden", 0) ? _(", hidden") : "", *err ? "; " : "", err);
			if (*herr && k < sizeof t)
				k += (size_t)snprintf(t + k, sizeof t - k, _("; couldn't hide it: %s"), herr);
		}
		if (!n && k < sizeof t)
			snprintf(t + k, sizeof t - k, "\n%s", _("No DualShock 4 or DualSense is connected."));
	}
	config_free(c);
	if (strcmp(s_status->text, t)) {
		ui_set_text(s_status, t);
		ui_damage(s_status);
	}
	ui_timer(2000, show_status, NULL);
}

static void usb_done(int code, const char *out, void *arg)
{
	(void)arg;
	if (code == 0)
		ui_message(_("Game Controllers"), _("The USB report rate was changed."));
	else if (code != 126 && code != 127) {   /* (126: the password dialog was cancelled) */
		char t[600];
		snprintf(t, sizeof t, _("The USB report rate couldn't be changed.\n\n%s"), out);
		ui_message(_("Game Controllers"), t);
	}
}

static void usb_apply(Widget *wd)
{
	(void)wd;
	char ms[8];
	snprintf(ms, sizeof ms, "%d", rates[s_usb->value >= 0 && s_usb->value < NRATES ? s_usb->value : 0]);
	char *argv[] = {"pkexec", USB_HELPER, "usbpoll", ms, NULL};
	if (sys_run_bg(argv, usb_done, NULL) < 0)
		ui_message(_("Game Controllers"), _("pkexec couldn't be started."));
}

static int rate_index(int ms)
{
	for (int i = 0; i < NRATES; i++)
		if (rates[i] == ms)
			return i;
	return 0;
}

static void advanced_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	int page = P_TRIGGERS + 1;
	Widget *sg = on(page, ui_add(uw, UI_GROUP, px, py, pw, 120, _("Controller service")));
	s_on = on(page, ui_add(uw, UI_CHECK, px + 12, py + 20, pw - 24, 18,
	                       _("Use Deskpad for DualShock 4 and DualSense controllers")));
	int gw = ui_text_w(_("Games see:"), 0) + 6;
	const char *const em[] = {_("An Xbox 360 controller (works in almost every game)"), _("The controller as it is")};
	on(page, ui_add(uw, UI_LABEL, px + 30, py + 46, gw, 16, _("Games see:")));
	if (ui_text_w(em[0], 0) + 24 <= pw - 42 - gw)
		s_emulate = on(page, ui_add(uw, UI_COMBO, px + 30 + gw, py + 42, pw - 42 - gw, 21, ""));
	else {   /* (under its label, the whole row's width, where its choice is too long beside it) */
		s_emulate = on(page, ui_add(uw, UI_COMBO, px + 30, py + 64, pw - 42, 21, ""));
		sg->h += 24;
		py += 24;
	}
	ui_set_items(s_emulate, em, 2);
	s_hide = on(page, ui_add(uw, UI_CHECK, px + 30, py + 70, pw - 42, 18, _("Hide the real controller, so games don't see two")));
	s_tmouse = on(page, ui_add(uw, UI_CHECK, px + 30, py + 92, pw - 42, 18, _("The touchpad moves the mouse pointer")));
	on(page, ui_add(uw, UI_GROUP, px, py + 130, pw, 82, _("Report rate")));
	const char *bt[NRATES] = {_("The driver's own (250 Hz)"), _("1 ms (1000 Hz)"), _("2 ms (500 Hz)"), _("4 ms (250 Hz)"), _("8 ms (125 Hz)")};
	/* (the combo boxes after the longer label, in whatever language) */
	const char *btl = _("Bluetooth (DualShock 4):"), *usbl = _("USB (every gamepad):");
	int lw = ui_text_w(btl, 0), l2 = ui_text_w(usbl, 0);
	lw = (lw > l2 ? lw : l2) + 6;
	on(page, ui_add(uw, UI_LABEL, px + 12, py + 154, lw, 16, btl));
	s_bt = on(page, ui_add(uw, UI_COMBO, px + 12 + lw, py + 150, pw - 24 - lw, 21, ""));
	ui_set_items(s_bt, bt, NRATES);
	const char *usb[NRATES] = {_("The controller's own (250 Hz)"), _("1 ms (1000 Hz)"), _("2 ms (500 Hz)"), _("4 ms (250 Hz)"), _("8 ms (125 Hz)")};
	on(page, ui_add(uw, UI_LABEL, px + 12, py + 182, lw, 16, usbl));
	s_usb = on(page, ui_add(uw, UI_COMBO, px + 12 + lw, py + 178, pw - 24 - lw - 82, 21, ""));
	ui_set_items(s_usb, usb, NRATES);
	FILE *f = fopen("/sys/module/usbhid/parameters/jspoll", "r");
	int jspoll = 0;
	if (f) {
		if (fscanf(f, "%d", &jspoll) != 1)
			jspoll = 0;
		fclose(f);
	}
	s_usb->value = rate_index(jspoll);
	s_usb->disabled = !f;
	Widget *ua = on(page, ui_add(uw, UI_BUTTON, px + pw - 12 - 76, py + 177, 76, 23, _("Set...")));
	ua->on_change = usb_apply;
	ua->disabled = !f;
	s_status = on(page, ui_add(uw, UI_LABEL, px, py + 222, pw, 66, ""));
	on(page, ui_add(uw, UI_LABEL, px, py + 292, pw, 44,
	                _("Rumble reaches the controller. Steam reads controllers its own way: to use these settings "
	                  "in a game, turn off Steam Input for it.")));
	Widget *all[] = {s_on, s_emulate, s_hide, s_tmouse, s_bt};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		all[i]->on_change = service_changed;
}

/* ---------- the values shown ---------- */

static void show_values(void)
{
	PadLayout *l = L();
	fill_map();
	map_selected(map_list);
	t_click->value = l->touch.click, t_swipes->value = l->touch.swipes, t_stick->value = l->touch.stick;
	g_out->value = l->gyro.output, g_mode->value = l->gyro.mode, g_space->value = l->gyro.space;
	g_button->value = activator_index(l->gyro.button);
	g_sens->value = (int)(l->gyro.sens * 2 + 0.5);
	g_speed->value = l->gyro.stick_speed, g_dz->value = l->gyro.stick_dz;
	g_inv_x->value = l->gyro.invert_x, g_inv_y->value = l->gyro.invert_y, g_auto->value = l->gyro.auto_cal;
	gyro_labels();
	for (int i = 0; i < 2; i++) {
		PadTrigger *t = &l->trig[i];
		tr_mode[i]->value = t->mode, tr_from[i]->value = t->start, tr_to[i]->value = t->end;
		tr_strength[i]->value = t->strength, tr_freq[i]->value = t->frequency > 80 ? 80 : t->frequency;
		tr_from[i]->disabled = tr_strength[i]->disabled = t->mode == TRIG_OFF;
		tr_to[i]->disabled = t->mode != TRIG_WEAPON;
		tr_freq[i]->disabled = t->mode != TRIG_VIBRATION;
	}
}

/* ---------- the sheet's ---------- */

void padservice_pages(UiSheet *s, int first)
{
	sheet = s;
	first_tab = first;
	padcfg_load(&pc);
	cur = -1;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	buttons_page(px, py, pw);
	gyro_page(px, py, pw);
	triggers_page(px, py, pw);
	advanced_page(px, py, pw);
	fill_choosers();
	show_values();
	s_on->value = pc.enabled;
	s_emulate->value = pc.emulate ? 0 : 1;
	s_hide->value = pc.hide_real;
	s_tmouse->value = pc.touchpad_mouse;
	s_bt->value = rate_index(pc.bt_poll_ms);
	s_emulate->disabled = s_hide->disabled = s_tmouse->disabled = s_bt->disabled = !pc.enabled;
	s_hide->disabled |= !pc.emulate;
	s_tmouse->disabled |= !pc.emulate;
	show_status(NULL);
}

void padservice_apply(void)
{
	if (padcfg_save(&pc) != 0) {
		ui_message(_("Game Controllers"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	int pid = service_pid();
	if (pid > 0)
		kill(pid, SIGHUP);   /* (it reads them again; turned off, it goes away) */
	if (pc.enabled)
		ui_deskpad_command("reload");   /* (Deskpad starts it when it isn't running) */
	ui_timer_cancel(show_status, NULL);
	ui_timer(1000, show_status, NULL);
}

void padservice_forget(void)
{
	ui_timer_cancel(show_status, NULL);
	if (dlg)
		ui_close(dlg);
	sheet = NULL;
}
