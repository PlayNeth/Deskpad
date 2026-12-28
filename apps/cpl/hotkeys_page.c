/* Keyboard > Hot Keys: Deskpad's shortcuts (change them, or turn them off) and shortcuts of your own that run
 * a command. Saved in deskpad.conf [hotkeys] (common/hotkeys.c); Deskpad grabs them. */
#define _GNU_SOURCE
#include "cpl.h"
#include "hotkeys.h"

#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static UiSheet *sheet;
static int tab;
static Widget *list, *change_b, *none_b, *remove_b;

static const char *const labels[HK_NACTIONS] = {
    N_("Open the Start menu"), N_("Close the window"), N_("Switch between windows"), N_("Run..."),
    N_("Show the desktop"), N_("Open Explorer"), N_("Open the Control Panel"), N_("Maximize or restore the window"),
    N_("Minimize the window"), N_("Lock the computer"), N_("Volume up"), N_("Volume down"), N_("Mute"),
    N_("Task Manager"), N_("Screenshot of an area"), N_("Screenshot of the window"), N_("Screenshot of the screen"),
    N_("Quick screenshot (save and copy)"), N_("Quick screenshot to clipboard"),
    N_("Copy text from the screen"), N_("Pick a color from the screen"),
    N_("Clipboard history"), N_("Window menu"), N_("Always on top"), N_("Snap the window left"),
    N_("Snap the window right"), N_("Move the window to the left monitor"), N_("Move the window to the right monitor"),
    N_("Play or pause"), N_("Stop"), N_("Previous track"), N_("Next track"), N_("Mute the microphone"),
    N_("Open Media Player"), N_("Open My Computer"), N_("Open the web browser"), N_("Open the email program"),
    N_("Open Calculator"), N_("Search"), N_("Open System Properties"), N_("Minimize all windows"),
    N_("Cycle through windows"), N_("Previous desktop"), N_("Next desktop"), N_("New desktop"),
    N_("Close current desktop"), N_("Recorder"), N_("Start or stop recording the screen"),
    N_("Pause or resume the recording"), N_("Open Command Prompt"), N_("Emoji")};

/* what's shown and saved: Deskpad's actions, then the custom ones */
static char keys[HK_NACTIONS][64];
typedef struct { char keys[64], command[512]; } Custom;
static Custom custom[32];
static int ncustom, dirty;

static void load(void)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	for (int a = 0; a < HK_NACTIONS; a++)
		snprintf(keys[a], sizeof keys[a], "%s", config_get(c, "hotkeys", hotkey_ids[a], hotkey_defaults[a]));
	ncustom = 0;
	for (int i = 1; i <= 32; i++) {
		char key[16], v[640];
		snprintf(key, sizeof key, "custom.%d", i);
		snprintf(v, sizeof v, "%s", config_get(c, "hotkeys", key, ""));
		char *sp = strchr(v, ' ');
		if (!sp)
			continue;
		*sp = 0;
		snprintf(custom[ncustom].keys, sizeof custom[0].keys, "%.63s", v);
		snprintf(custom[ncustom].command, sizeof custom[0].command, "%.511s", sp + 1);
		ncustom++;
	}
	config_free(c);
}

static const char *shown_keys(const char *k)
{
	return !strcasecmp(k, "none") || !*k ? _("(none)") : k;
}

static void fill_list(void)
{
	int n = HK_NACTIONS + ncustom;
	char rows[HK_NACTIONS + 32][900];
	const char *items[HK_NACTIONS + 32] = {0};
	for (int a = 0; a < HK_NACTIONS; a++) {
		snprintf(rows[a], sizeof rows[a], "%.300s\t%.500s", _(labels[a]), shown_keys(keys[a]));
		items[a] = rows[a];
	}
	for (int i = 0; i < ncustom; i++) {
		char run[600];
		snprintf(run, sizeof run, _("Run: %s"), custom[i].command);
		snprintf(rows[HK_NACTIONS + i], sizeof rows[0], "%.599s\t%.63s", run, custom[i].keys);
		items[HK_NACTIONS + i] = rows[HK_NACTIONS + i];
	}
	int keep = list->value;
	ui_list_refill(list, items, n);
	list->value = keep >= 0 && keep < n ? keep : 0;
}

static void selected(Widget *w)
{
	remove_b->disabled = w->value < HK_NACTIONS;
	none_b->disabled = w->value < 0 || (w->value < HK_NACTIONS && !strcasecmp(keys[w->value], "none"));
	change_b->disabled = w->value < 0;
	ui_redraw(sheet->win);
}

static void changed(void)
{
	dirty = 1;
	fill_list();
	selected(list);
	ui_sheet_changed(sheet);
}

/* another hot key with these keys (its row), or -1 */
static int taken(const char *k, int except)
{
	KeySym s1;
	unsigned m1;
	if (hotkey_parse(k, &s1, &m1) != 0)
		return -1;
	for (int i = 0; i < HK_NACTIONS + ncustom; i++) {
		const char *o = i < HK_NACTIONS ? keys[i] : custom[i - HK_NACTIONS].keys;
		if (i != except && hotkey_in(o, s1, m1))
			return i;
	}
	return -1;
}

/* ---------- the key sequence dialog: press the keys ---------- */

static UiWindow *dlg;
static Widget *keys_l, *cmd_e, *ok_b;
static char typed[64];
static int editing;   /* the row; -1: a new custom one */

static void grab_keyboard(void *arg);

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	ui_timer_cancel(grab_keyboard, NULL);
	XUngrabKeyboard(ui_display(), CurrentTime);
}

static int dlg_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	unsigned mods = state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
	if ((cmd_e && dlg->focus == cmd_e) || (!mods && (sym == XK_Escape || sym == XK_Return || sym == XK_KP_Enter)))
		return 0;   /* (typing the command; Escape and Enter alone: Cancel and OK) */
	if (sym == XK_Shift_L || sym == XK_Shift_R || sym == XK_Control_L || sym == XK_Control_R || sym == XK_Alt_L ||
	    sym == XK_Alt_R || sym == XK_Super_L || sym == XK_Super_R || sym == XK_Meta_L || sym == XK_Meta_R ||
	    sym == XK_ISO_Level3_Shift || sym == XK_Caps_Lock || sym == XK_Num_Lock)
		return 1;   /* (a modifier alone: waiting for the key) */
	if (IsKeypadKey(sym)) {   /* (with Num Lock on it's KP_1: kept as KP_End, as Deskpad knows its keys, whatever Num Lock is) */
		KeyCode code = XKeysymToKeycode(ui_display(), sym);
		KeySym plain = code ? XkbKeycodeToKeysym(ui_display(), code, 0, 0) : NoSymbol;
		sym = plain != NoSymbol ? plain : sym;
	}
	KeySym lower, upper;
	XConvertCase(sym, &lower, &upper);
	hotkey_format(lower, mods, typed, sizeof typed);
	ui_set_text(keys_l, typed);
	ok_b->disabled = 0;
	ui_redraw(dlg);
	return 1;
}

static void dlg_ok(Widget *w)
{
	(void)w;
	if (!*typed)
		return;
	if (editing < 0 && (!cmd_e || !*cmd_e->text)) {
		ui_message(_("Keyboard Properties"), _("Type the command to run."));
		return;
	}
	int other = taken(typed, editing);
	if (other >= 0) {
		char t[300];
		snprintf(t, sizeof t, _("%s is already used for \"%s\". Choose other keys, or change that one first."), typed,
		         other < HK_NACTIONS ? _(labels[other]) : custom[other - HK_NACTIONS].command);
		ui_message(_("Keyboard Properties"), t);
		return;
	}
	if (editing < 0) {
		if (ncustom == 32) {
			ui_message(_("Keyboard Properties"), _("No more hot keys can be added. Remove one first."));
			return;
		}
		snprintf(custom[ncustom].keys, sizeof custom[0].keys, "%s", typed);
		snprintf(custom[ncustom].command, sizeof custom[0].command, "%s", cmd_e->text);
		list->value = HK_NACTIONS + ncustom++;
	} else if (editing < HK_NACTIONS)
		snprintf(keys[editing], sizeof keys[0], "%s", typed);
	else {
		snprintf(custom[editing - HK_NACTIONS].keys, sizeof custom[0].keys, "%s", typed);
		if (cmd_e && *cmd_e->text)
			snprintf(custom[editing - HK_NACTIONS].command, sizeof custom[0].command, "%s", cmd_e->text);
	}
	ui_close(dlg);
	changed();
}

static void dlg_cancel(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

static void key_area_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
}

static int key_area_event(Widget *w, XEvent *e)
{
	if (e->type == ButtonPress) {
		w->win->focus = NULL;   /* (the keys pressed go to the box again) */
		ui_redraw(w->win);
	}
	return 1;
}

/* the keyboard ours while it's open: Deskpad's own hot keys come here too, to be picked (tried again until the
   window manager has shown the window: a grab needs it on the screen) */
static int grab_tries;

static void grab_keyboard(void *arg)
{
	(void)arg;
	if (!dlg)
		return;
	if (XGrabKeyboard(ui_display(), dlg->xwin, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess &&
	    ++grab_tries < 40)
		ui_timer(50, grab_keyboard, NULL);
}

static void open_dialog(int row)
{
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	editing = row;
	int custom_row = row < 0 || row >= HK_NACTIONS, w = 360, h = custom_row ? 200 : 150;
	dlg = ui_window(row < 0 ? _("Add Hot Key") : _("Change Key Sequence"), w, h, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	dlg->on_key = dlg_key;
	char t[640];
	if (row >= 0 && row < HK_NACTIONS)
		snprintf(t, sizeof t, _("Press the keys for \"%s\" (Ctrl, Alt, Shift and the Windows key with another key)."),
		         _(labels[row]));
	else
		snprintf(t, sizeof t, "%s", _("Press the keys (Ctrl, Alt, Shift and the Windows key with another key), then type "
		                              "the command they run."));
	ui_add(dlg, UI_LABEL, 12, 12, w - 24, 30, t);
	Widget *area = ui_add(dlg, UI_CUSTOM, 12, 48, w - 24, 26, "");
	area->draw = key_area_draw;
	area->event = key_area_event;
	snprintf(typed, sizeof typed, "%s", row < 0 ? "" : row < HK_NACTIONS ? (strcasecmp(keys[row], "none") ? keys[row] : "")
	                                                                    : custom[row - HK_NACTIONS].keys);
	keys_l = ui_add(dlg, UI_LABEL, 18, 53, w - 36, 16, typed);
	keys_l->value = 1;
	cmd_e = NULL;
	if (custom_row) {
		ui_add(dlg, UI_LABEL, 12, 92, 70, 16, _("Command:"));
		cmd_e = ui_add(dlg, UI_EDIT, 84, 88, w - 96, 21, row < 0 ? "" : custom[row - HK_NACTIONS].command);
		ui_add(dlg, UI_LABEL, 84, 114, w - 96, 30, _("Click here to type it; click the keys box to press keys again."));
	}
	ok_b = ui_add(dlg, UI_BUTTON, w - 12 - 75 - 6 - 75, h - 35, 75, 23, _("OK"));
	ok_b->is_default = 1;
	ok_b->on_change = dlg_ok;
	ok_b->disabled = !*typed;
	Widget *c = ui_add(dlg, UI_BUTTON, w - 12 - 75, h - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = dlg_cancel;
	dlg->focus = NULL;
	XSetTransientForHint(ui_display(), dlg->xwin, sheet->win->xwin);   /* (kept over the sheet) */
	ui_show(dlg);
	dlg->focus = NULL;   /* (ui_show gave it to the first control: the keys go to the box first) */
	ui_redraw(dlg);
	grab_tries = 0;
	grab_keyboard(NULL);
}

static void change_clicked(Widget *w)
{
	(void)w;
	if (list->value >= 0)
		open_dialog(list->value);
}

static void none_clicked(Widget *w)
{
	(void)w;
	int i = list->value;
	if (i < 0)
		return;
	if (i < HK_NACTIONS)
		snprintf(keys[i], sizeof keys[0], "none");
	else {   /* (a custom one with no keys: gone) */
		memmove(&custom[i - HK_NACTIONS], &custom[i - HK_NACTIONS + 1], sizeof *custom * (size_t)(ncustom - (i - HK_NACTIONS) - 1));
		ncustom--;
	}
	changed();
}

static void add_clicked(Widget *w)
{
	(void)w;
	open_dialog(-1);
}

static void defaults_clicked(Widget *w)
{
	(void)w;
	for (int a = 0; a < HK_NACTIONS; a++)
		snprintf(keys[a], sizeof keys[a], "%s", hotkey_defaults[a]);
	changed();
}

void hotkeys_page_add(UiSheet *s, int t)
{
	sheet = s, tab = t;
	dirty = 0;
	load();
	UiWindow *uw = sheet->win;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	const char *intro = _("Keys that work everywhere: Deskpad's own, and your own shortcuts that run a program. The "
	                      "Windows key alone always opens the Start menu.");
	int ih = ui_label_h(intro, pw) > 30 ? ui_label_h(intro, pw) : 30;   /* (the list shorter where it takes three lines) */
	Widget *l = ui_add(uw, UI_LABEL, px, py, pw, ih, intro);
	ui_on_page(l, sheet->tabs, tab);
	list = ui_add(uw, UI_LIST, px, py + ih + 6, pw, ph - ih - 6 - 64, "");
	ui_on_page(list, sheet->tabs, tab);
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->sort_col = -1;
	const char *const cols[] = {_("Action"), _("Key sequence")};
	/* (each column as wide as its widest: "XF86AudioPlay, XF86AudioPause" whole, sideways when it doesn't fit) */
	int aw = 0, kw = 0;
	for (int a = 0; a < HK_NACTIONS; a++) {
		int t = ui_text_w(_(labels[a]), 0), k = ui_text_w(shown_keys(keys[a]), 0);
		aw = t > aw ? t : aw, kw = k > kw ? k : kw;
	}
	for (int i = 0; i < ncustom; i++) {
		int k = ui_text_w(custom[i].keys, 0);
		kw = k > kw ? k : kw;
	}
	aw += 24, kw += 16;
	if (aw + kw < pw - 4 - UI_SCROLL_W)   /* (room to spare: the actions' column takes it) */
		aw = pw - 4 - UI_SCROLL_W - kw;
	const int widths[] = {aw, kw}, right[] = {0, 0};
	ui_list_columns(list, cols, widths, right, 2);
	list->on_change = selected;
	list->on_activate = change_clicked;
	int y = py + ph - 56;
	int cw = ui_text_w(_("Change Key Sequence..."), 0) + 16;
	cw = cw < 140 ? 140 : cw;
	change_b = ui_add(uw, UI_BUTTON, px + pw - cw, y, cw, 23, _("Change Key Sequence..."));
	none_b = ui_add(uw, UI_BUTTON, px, y + 30, 80, 23, _("None"));
	Widget *add_b = ui_add(uw, UI_BUTTON, px, y, 80, 23, _("Add..."));
	remove_b = ui_add(uw, UI_BUTTON, px + 86, y, 80, 23, _("Remove"));
	int dw = ui_text_w(_("Restore Defaults"), 0) + 16;
	dw = dw < 140 ? 140 : dw;
	Widget *def = ui_add(uw, UI_BUTTON, px + pw - dw, y + 30, dw, 23, _("Restore Defaults"));
	Widget *all[] = {change_b, none_b, add_b, remove_b, def};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		ui_on_page(all[i], sheet->tabs, tab);
	change_b->on_change = change_clicked;
	none_b->on_change = remove_b->on_change = none_clicked;
	add_b->on_change = add_clicked;
	def->on_change = defaults_clicked;
	list->value = 0;
	fill_list();
	selected(list);
}

/* 1 when something was saved (Deskpad's to be told) */
int hotkeys_page_apply(void)
{
	if (!dirty)
		return 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	for (int a = 0; a < HK_NACTIONS; a++) {
		if (!strcmp(keys[a], hotkey_defaults[a]))
			config_unset(c, "hotkeys", hotkey_ids[a]);   /* (the default: not written, so a new default follows) */
		else
			config_set(c, "hotkeys", hotkey_ids[a], keys[a]);
	}
	for (int i = 1; i <= 32; i++) {
		char key[16];
		snprintf(key, sizeof key, "custom.%d", i);
		config_unset(c, "hotkeys", key);
	}
	for (int i = 0; i < ncustom; i++) {
		char key[24], v[700];
		snprintf(key, sizeof key, "custom.%d", i + 1);
		snprintf(v, sizeof v, "%.63s %.511s", custom[i].keys, custom[i].command);
		config_set(c, "hotkeys", key, v);
	}
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Keyboard Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	dirty = 0;
	return ok;
}

void hotkeys_page_forget(void)
{
	if (dlg)
		ui_close(dlg);
	sheet = NULL;
}
