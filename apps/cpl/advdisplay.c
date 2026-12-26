/* Display Properties > Settings > Advanced..., as Windows 2000's (ported from XControl):
 *   Adapter:   the X driver for each GPU (modesetting, amdgpu, intel...: automatic, or the one you pick), only
 *              the first GPU showing screens (SingleDriver), and the drivers' options (TearFree, VariableRefresh,
 *              AccelMethod...: what its manual lists, and any other by name), for every card of a kernel driver
 *              or, when cards share one, for one card alone (in its own Device section, which wins)
 *   Monitor:   custom resolutions (CVT, reduced blanking, GTF, or a modeline), added with xrandr now and again
 *              at each login (deskpad.conf [display] custom.N)
 *   Color:     night light (deskpad.conf [night]; Deskpad does it: src/screen.c)
 *   X Server:  which X server runs, the modules it loaded, and its server-wide options (ServerFlags)
 * The X server's settings are saved through deskpad-xorg-helper (it asks for the password); X uses them the
 * next time it starts. (xserver.c reads the log, the manuals and the files.) A log only root can read (X started
 * by a display manager) is read through deskpad-xlog-helper, which asks for the password too. */
#define _GNU_SOURCE
#include "cpl.h"
#include "xrandr.h"
#include "modelines.h"
#include "xserver.h"


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef DESKPAD_LIBDIR
#define DESKPAD_LIBDIR "/usr/lib/deskpad"
#endif
#define HELPER DESKPAD_LIBDIR "/deskpad-xorg-helper"
#define LOG_HELPER DESKPAD_LIBDIR "/deskpad-xlog-helper"

static UiSheet *sheet;
static XLog *xlog;
static int have_log, log_locked;   /* (locked: the log is there, for root alone) */
static XSettings set, was, sent;   /* (as edited, as read: what changed on Apply; and as given to the helper) */
static XGpu gpus[4];
static int ngpus;
static char installed[16][32];
static int ninstalled;
static Widget *driver_c[4];
static char choices[4][16][32];
static int nchoices[4];
static int blocked;   /* (a Device section of the user's own: Deskpad doesn't add one) */
static int xc_found;  /* (XControl's files: shown here, and replaced by Deskpad's at Apply) */
/* whose options the Adapter page shows: a kernel driver's cards (key: the kernel driver), or, for cards sharing
   one, a card alone (key: "amdgpu@PCI:3:0:0"); g: the card whose X driver's manual lists them */
static struct { char key[48], label[96]; int g; } scopes[12];
static int nscopes, scope;
static Widget *scope_c, *single_c;
static char blocked_file[512], blocked_id[64], blocked_driver[32];

enum { T_ADAPTER, T_MONITOR, T_COLOR, T_SERVER, NTABS };

static Widget *on(int tab, Widget *w)
{
	ui_on_page(w, sheet->tabs, tab);
	return w;
}

static void changed(void)
{
	ui_sheet_changed(sheet);
}

/* the X driver in use on GPU g (from the log), or "" */
static const char *in_use(int g)
{
	const XModule *v[8];
	int n = have_log ? xlog_video_in_use(xlog, v, 8) : 0;
	for (int i = 0; i < n; i++)
		for (int c = 0; c < v[i]->ncards; c++)
			if (!strcmp(gpus[g].card, v[i]->cards[c]))
				return v[i]->name;
	if (n == 1 && ngpus == 1)   /* (the log names no card: one driver, one GPU) */
		return v[0]->name;
	return "";
}

static const char *picked(int g)
{
	return xsettings_pick_gpu(&set, gpus, ngpus, g);
}

/* what will run on a GPU: the pick, else what runs now, else what X picks itself */
static const char *will_run(int g)
{
	const char *p = picked(g), *now = in_use(g);
	return *p ? p : *now ? now : xdriver_auto(gpus[g].kdriver, installed, ninstalled);
}

/* ---------- an options list: the documented ones, then the others set ---------- */

typedef struct {
	int tab;
	char key[48], scope[48];   /* (the settings' key: a kernel driver, or "" for the server; the log's scope) */
	XOption *opts;
	int nopts;
	char extra[24][48];
	int nextra;
	Widget *list, *desc, *combo, *edit, *other;
} Editor;

static Editor drv_ed, srv_ed;
static void pin_card(void);

static const char *row_name(const Editor *e, int i)
{
	return i < e->nopts ? e->opts[i].name : i - e->nopts < e->nextra ? e->extra[i - e->nopts] : "";
}

static int is_bool(const Editor *e, int i)
{
	return i < e->nopts && !strcasecmp(e->opts[i].type, "boolean");
}

static void fill_rows(Editor *e)
{
	/* the others set (not in the manual): rows of their own */
	e->nextra = 0;
	for (int i = 0; i < set.nopts && e->nextra < 24; i++) {
		if (strcmp(set.opts[i].key, e->key))
			continue;
		int known = 0;
		for (int k = 0; k < e->nopts && !known; k++)
			known = !strcasecmp(e->opts[k].name, set.opts[i].name);
		if (!known)
			snprintf(e->extra[e->nextra++], 48, "%s", set.opts[i].name);
	}
	int n = e->nopts + e->nextra;
	char **rows = calloc((size_t)n + 1, sizeof *rows);
	if (!rows)
		return;
	for (int i = 0; i < n; i++) {
		const char *name = row_name(e, i), *mine = xsettings_get(&set, e->key, name);
		const XUsed *u = have_log ? xlog_used(xlog, e->scope, name) : NULL;
		char now[160];
		if (u && u->config)
			snprintf(now, sizeof now, "%s", *u->value ? u->value : _("on"));
		else
			snprintf(now, sizeof now, "%s", _("(default)"));
		rows[i] = malloc(400);
		if (rows[i])
			snprintf(rows[i], 400, "%s\t%s\t%s", name, mine ? mine : _("(default)"), now);
	}
	int keep = e->list->value;
	ui_set_items(e->list, (const char *const *)rows, n);
	for (int i = 0; i < n; i++)
		free(rows[i]);
	free(rows);
	e->list->value = keep >= 0 && keep < n ? keep : n ? 0 : -1;
}

static void show_row(Editor *e)
{
	int i = e->list->value;
	char d[2048];
	if (i < 0) {
		ui_set_text(e->desc, "");
		e->combo->hidden = 0, e->edit->hidden = 1;
		e->combo->disabled = 1;
		ui_redraw(sheet->win);
		return;
	}
	const char *name = row_name(e, i), *mine = xsettings_get(&set, e->key, name);
	const char *man = strcmp(e->scope, "server") ? e->scope : "xorg.conf";
	if (i < e->nopts)
		snprintf(d, sizeof d, "%s%s%s%s", e->opts[i].name, *e->opts[i].type ? " (" : "", xoption_type(e->opts[i].type),
		         *e->opts[i].type ? ")" : "");
	else
		snprintf(d, sizeof d, "%s", name);
	size_t k = strlen(d);
	const char *desc = xoption_desc(man, name, i < e->nopts ? e->opts[i].desc : NULL);
	snprintf(d + k, sizeof d - k, ": %s", desc && *desc ? desc : _("Not in the manual: an option you added by name."));
	for (char *c = d; *c; c++)
		if (*c == '\n')
			*c = ' ';
	ui_set_text(e->desc, d);
	int b = is_bool(e, i);
	e->combo->hidden = !b, e->edit->hidden = b;
	e->combo->disabled = 0;
	if (b) {
		const char *v = mine ? mine : "";
		e->combo->value = !*v ? 0 : (!strcasecmp(v, "true") || !strcasecmp(v, "on") || !strcmp(v, "1") ||
		                             !strcasecmp(v, "yes")) ? 1 : 2;
	} else
		ui_set_text(e->edit, mine ? mine : "");
	ui_redraw(sheet->win);
}

static Editor *editor_of(Widget *w)
{
	return w->data;
}

static void row_chosen(Widget *w)
{
	show_row(editor_of(w));
}

static void combo_chosen(Widget *w)
{
	Editor *e = editor_of(w);
	int i = e->list->value;
	if (i < 0)
		return;
	static const char *const v[3] = {"", "true", "false"};
	if (e == &drv_ed && w->value > 0)
		pin_card();
	xsettings_set(&set, e->key, row_name(e, i), v[w->value >= 0 && w->value < 3 ? w->value : 0]);
	fill_rows(e);
	ui_damage(e->list);
	changed();
}

static void edit_changed(Widget *w)
{
	Editor *e = editor_of(w);
	int i = e->list->value;
	if (i < 0 || !xvalue_ok(w->text))
		return;   /* (spaces, quotes and the like: not taken; the row keeps what it had) */
	if (e == &drv_ed && *w->text)
		pin_card();
	xsettings_set(&set, e->key, row_name(e, i), w->text);
	fill_rows(e);
	ui_damage(e->list);
	changed();
}

/* Other...: an option the manual doesn't list, by name */
static UiWindow *other_dlg;
static Widget *other_name, *other_value;
static Editor *other_for;

static void other_gone(UiWindow *uw)
{
	(void)uw;
	other_dlg = NULL;
}

static void other_ok(Widget *w)
{
	(void)w;
	if (!xname_ok(other_name->text) || !*other_value->text || !xvalue_ok(other_value->text)) {
		ui_message(_("Advanced Display Properties"),
		           _("Names are letters, digits and _ (starting with a letter); values can't have spaces or quotes."));
		return;
	}
	if (other_for == &drv_ed)
		pin_card();
	xsettings_set(&set, other_for->key, other_name->text, other_value->text);
	fill_rows(other_for);
	for (int i = 0; i < other_for->nopts + other_for->nextra; i++)
		if (!strcasecmp(row_name(other_for, i), other_name->text))
			other_for->list->value = i;
	show_row(other_for);
	changed();
	ui_close(other_dlg);
}

static void other_cancel(Widget *w)
{
	(void)w;
	ui_close(other_dlg);
}

static void other_clicked(Widget *w)
{
	if (other_dlg) {
		XRaiseWindow(ui_display(), other_dlg->xwin);
		return;
	}
	other_for = editor_of(w);
	other_dlg = ui_window(_("Other Option"), 330, 150, 1);
	if (!other_dlg)
		return;
	other_dlg->on_destroy = other_gone;
	ui_add(other_dlg, UI_LABEL, 12, 12, 306, 30,
	       _("An option the manual doesn't list. Deskpad can't check it: only add what you know the driver takes."));
	ui_add(other_dlg, UI_LABEL, 12, 54, 60, 16, _("Option:"));
	other_name = ui_add(other_dlg, UI_EDIT, 76, 50, 242, 21, "");
	ui_add(other_dlg, UI_LABEL, 12, 82, 60, 16, _("Value:"));
	other_value = ui_add(other_dlg, UI_EDIT, 76, 78, 242, 21, "");
	Widget *ok = ui_add(other_dlg, UI_BUTTON, 330 - 12 - 75 - 6 - 75, 150 - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = other_ok;
	Widget *c = ui_add(other_dlg, UI_BUTTON, 330 - 12 - 75, 150 - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = other_cancel;
	other_dlg->focus = other_name;
	ui_show(other_dlg);
}

static void editor_add(Editor *e, int tab, int x, int y, int w, int list_h)
{
	UiWindow *uw = sheet->win;
	e->tab = tab;
	e->list = on(tab, ui_add(uw, UI_LIST, x, y, w, list_h, ""));
	e->list->view = UI_VIEW_DETAILS;
	e->list->full_row = 1;
	e->list->sort_col = -1;
	const char *const cols[] = {_("Option"), _("Setting"), _("At X's last start")};
	const int widths[] = {150, 110, w - 270}, right[] = {0, 0, 0};
	ui_list_columns(e->list, cols, widths, right, 3);
	e->list->data = e;
	e->list->on_change = row_chosen;
	e->desc = on(tab, ui_add(uw, UI_LABEL, x, y + list_h + 6, w, 58, ""));
	e->desc->clip = 1;   /* (a long one ends in "...": the setting's row is right below) */
	const char *sl = _("Setting:");
	int slw = font_width(ui_font(0), sl, -1) + 6;
	on(tab, ui_add(uw, UI_LABEL, x, y + list_h + 72, slw, 16, sl));
	e->combo = on(tab, ui_add(uw, UI_COMBO, x + slw + 4, y + list_h + 68, 160, 21, ""));
	const char *const b[] = {_("Default"), _("On"), _("Off")};
	ui_set_items(e->combo, b, 3);
	e->combo->data = e;
	e->combo->on_change = combo_chosen;
	e->edit = on(tab, ui_add(uw, UI_EDIT, x + slw + 4, y + list_h + 68, 160, 21, ""));
	e->edit->data = e;
	e->edit->on_change = edit_changed;
	e->edit->hidden = 1;
	e->other = on(tab, ui_add(uw, UI_BUTTON, x + w - 96, y + list_h + 67, 96, 23, _("Other...")));
	e->other->data = e;
	e->other->on_change = other_clicked;
	e->list->value = 0;
	fill_rows(e);
	show_row(e);
}

/* ---------- Adapter ---------- */

static Widget *drv_group;

static void read_scopes(void)
{
	nscopes = 0;
	for (int g = 0; g < ngpus && nscopes < 12; g++) {
		int first = 1, shared = 0;
		for (int i = 0; i < ngpus; i++) {
			shared += !strcmp(gpus[i].kdriver, gpus[g].kdriver);
			if (i < g && !strcmp(gpus[i].kdriver, gpus[g].kdriver))
				first = 0;
		}
		const char *card = strrchr(gpus[g].card, '/') + 1;
		if (first) {   /* (the kernel driver's: every card of it) */
			snprintf(scopes[nscopes].key, sizeof scopes[0].key, "%s", gpus[g].kdriver);
			if (shared > 1)
				snprintf(scopes[nscopes].label, sizeof scopes[0].label, _("Every %s card"), gpus[g].kdriver);
			else
				snprintf(scopes[nscopes].label, sizeof scopes[0].label, "%s (%s)", card, gpus[g].kdriver);
			scopes[nscopes++].g = g;
		}
		if (shared > 1 && *gpus[g].busid && nscopes < 12) {
			snprintf(scopes[nscopes].key, sizeof scopes[0].key, "%s@%s", gpus[g].kdriver, gpus[g].busid);
			snprintf(scopes[nscopes].label, sizeof scopes[0].label, _("%s alone (%s, %s)"), card, gpus[g].kdriver,
			         gpus[g].busid);
			scopes[nscopes++].g = g;
		}
	}
	if (scope >= nscopes)
		scope = 0;
}

/* the options listed are the manual's of the X driver that will run on the chosen scope's card */
static void load_driver_options(void)
{
	xoptions_free(drv_ed.opts, drv_ed.nopts);
	drv_ed.opts = NULL, drv_ed.nopts = 0;
	if (!ngpus || !nscopes)
		return;
	int g = scopes[scope].g;
	const char *x = will_run(g);
	snprintf(drv_ed.key, sizeof drv_ed.key, "%s", scopes[scope].key);
	snprintf(drv_ed.scope, sizeof drv_ed.scope, "%s", x);
	drv_ed.nopts = xoptions_read(x, 4, NULL, &drv_ed.opts);
	char t[128];
	snprintf(t, sizeof t, _("Options for the %s driver"), x);
	ui_set_text(drv_group, t);
}

/* a card's own options need its own Device section, which names its X driver: the one that would run is kept */
static void pin_card(void)
{
	if (!strchr(drv_ed.key, '@'))
		return;
	int g = scopes[scope].g;
	if (*xsettings_pick_gpu(&set, gpus, ngpus, g))
		return;
	char x[32];
	snprintf(x, sizeof x, "%s", will_run(g));
	xsettings_set_pick_gpu(&set, gpus, ngpus, g, x);
	for (int i = 0; i < nchoices[g]; i++)
		if (!strcmp(choices[g][i], x))
			driver_c[g]->value = i + 1;
	ui_damage(driver_c[g]);
}

/* a card set back to Automatic: no Device section of its own, so its own options can't stay */
static void unpin_card(int g)
{
	char key[64];
	snprintf(key, sizeof key, "%s@%s", gpus[g].kdriver, gpus[g].busid);
	for (int i = 0; i < set.nopts; i++)
		if (!strcmp(set.opts[i].key, key))
			set.opts[i--] = set.opts[--set.nopts];
}

static void scope_chosen(Widget *w)
{
	scope = w->value;
	load_driver_options();
	drv_ed.list->value = 0;
	fill_rows(&drv_ed);
	show_row(&drv_ed);
}

static void single_toggled(Widget *w)
{
	xsettings_set(&set, "", "SingleDriver", w->value ? "true" : "");
	changed();
}

static void remember(const char *xdriver, const char *kdriver);
static void recall(const char *xdriver, const char *kdriver);

static void driver_chosen(Widget *w)
{
	int g = (int)(long)w->data;
	const char *x = w->value <= 0 ? "" : choices[g][w->value - 1];
	char from[32];
	snprintf(from, sizeof from, "%s", will_run(g));
	xsettings_set_pick_gpu(&set, gpus, ngpus, g, x);
	if (!*x)
		unpin_card(g);
	if (strcmp(from, will_run(g))) {   /* (the options set for the old one kept, the new one's brought back) */
		remember(from, gpus[g].kdriver);
		recall(will_run(g), gpus[g].kdriver);
	}
	if (drv_group && nscopes && scopes[scope].g == g) {
		load_driver_options();
		drv_ed.list->value = 0;
		fill_rows(&drv_ed);
		show_row(&drv_ed);
	}
	changed();
}

static void adapter_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	char t[512];
	if (have_log)
		snprintf(t, sizeof t, _("%s X Server %s. What's set here takes effect the next time X starts (log out and "
		                        "back in)."), xlog->server[0] ? xlog->server : "X", xlog->version);
	else if (log_locked)
		snprintf(t, sizeof t, "%s", _("X's log can only be read by root, so what X uses now can't be shown. What's "
		                              "set here takes effect the next time X starts."));   /* (the X Server page names it) */
	else
		snprintf(t, sizeof t, "%s", _("No X server log was found for this display, so what X uses now can't be "
		                              "shown. What's set here takes effect the next time X starts."));
	on(T_ADAPTER, ui_add(uw, UI_LABEL, px, py, pw, 30, t));
	int rows = ngpus ? ngpus : 1, gh = 28 + rows * 28 + (blocked || xc_found ? 44 : 0) + (ngpus > 1 ? 24 : 0);
	on(T_ADAPTER, ui_add(uw, UI_GROUP, px, py + 36, pw, gh, _("Graphics adapters")));
	if (!ngpus)
		on(T_ADAPTER, ui_add(uw, UI_LABEL, px + 12, py + 58, pw - 24, 16, _("No graphics adapter was found.")));
	for (int g = 0; g < ngpus; g++) {
		int y = py + 56 + g * 28;
		const char *sl = strrchr(gpus[g].card, '/');
		snprintf(t, sizeof t, "%s (%s):", sl ? sl + 1 : gpus[g].card, gpus[g].kdriver);
		on(T_ADAPTER, ui_add(uw, UI_LABEL, px + 12, y + 4, 120, 16, t));
		driver_c[g] = on(T_ADAPTER, ui_add(uw, UI_COMBO, px + 134, y, pw - 134 - 112, 21, ""));
		nchoices[g] = xdriver_choices(gpus[g].kdriver, installed, ninstalled, choices[g], 16);
		const char *items[17];
		char autolabel[96];
		const char *now = in_use(g), *pick = picked(g);
		/* (picked nothing: what runs now is what "automatic" gives, X's own rules and yours) */
		snprintf(autolabel, sizeof autolabel, _("Automatic (%s)"),
		         !*pick && *now ? now : xdriver_auto(gpus[g].kdriver, installed, ninstalled));
		items[0] = autolabel;
		int sel = 0;
		for (int i = 0; i < nchoices[g]; i++) {
			items[i + 1] = choices[g][i];
			if (!strcmp(pick, choices[g][i]))
				sel = i + 1;
		}
		ui_set_items(driver_c[g], items, nchoices[g] + 1);
		driver_c[g]->value = sel;
		driver_c[g]->data = (void *)(long)g;
		driver_c[g]->on_change = driver_chosen;
		driver_c[g]->disabled = blocked;
		snprintf(t, sizeof t, _("now: %s"), *now ? now : "?");
		on(T_ADAPTER, ui_add(uw, UI_LABEL, px + pw - 106, y + 4, 96, 16, t));
	}
	int below = py + 56 + rows * 28;
	if (ngpus > 1) {   /* (SingleDriver: the others only render for it, PRIME offload) */
		const char *sd = xsettings_get(&set, "", "SingleDriver");
		single_c = on(T_ADAPTER, ui_add(uw, UI_CHECK, px + 12, below, pw - 24, 18,
		                                _("Only the first adapter shows screens (the others render for it)")));
		single_c->value = sd && (!strcasecmp(sd, "true") || !strcasecmp(sd, "on") || !strcmp(sd, "1"));
		single_c->on_change = single_toggled;
		single_c->disabled = blocked;
		below += 24;
	}
	if (blocked) {
		snprintf(t, sizeof t, _("%s has a Device section (\"%s\") of its own, so its Driver line decides (now: %s); "
		                        "Deskpad doesn't add another."), blocked_file, blocked_id, *blocked_driver ? blocked_driver : "?");
		on(T_ADAPTER, ui_add(uw, UI_LABEL, px + 12, below, pw - 24, 40, t));
	} else if (xc_found) {
		on(T_ADAPTER, ui_add(uw, UI_LABEL, px + 12, below, pw - 24, 40,
		                     _("These settings come from XControl's files. Click Apply to move them into Deskpad's "
		                       "own; XControl's are removed then.")));
	}
	int y = py + 36 + gh + 8;
	int h = py + ph - y;
	drv_group = on(T_ADAPTER, ui_add(uw, UI_GROUP, px, y, pw, h, ""));
	read_scopes();
	int top = y + 20;
	if (nscopes > 1) {   /* (whose options: a kernel driver's cards, or a card alone) */
		const char *l = _("Settings for:");
		int lw = font_width(ui_font(0), l, -1) + 8;
		on(T_ADAPTER, ui_add(uw, UI_LABEL, px + 10, top + 3, lw, 16, l));
		scope_c = on(T_ADAPTER, ui_add(uw, UI_COMBO, px + 10 + lw, top, pw - 20 - lw, 21, ""));
		const char *items[12];
		for (int i = 0; i < nscopes; i++)
			items[i] = scopes[i].label;
		ui_set_items(scope_c, items, nscopes);
		scope_c->value = scope;
		scope_c->on_change = scope_chosen;
		top += 28;
	}
	load_driver_options();
	editor_add(&drv_ed, T_ADAPTER, px + 10, top, pw - 20, h - 122 - (top - y - 20));
}

/* ---------- Monitor: custom resolutions ---------- */

static char outputs[8][64];
static int noutputs;
static Widget *out_c, *custom_l, *remove_b, *w_e, *h_e, *hz_e, *std_c, *ml_e, *preview_l, *add_b;
static char custom_keys[32][16], custom_names[32][48];
static int ncustom;

static void read_outputs(void)
{
	static Output outs[8];
	noutputs = xrandr_query(outs, 8);
	for (int i = 0; i < noutputs; i++)
		snprintf(outputs[i], 64, "%.63s", outs[i].name);
}

static const char *output(void)
{
	return out_c && out_c->value >= 0 && out_c->value < noutputs ? outputs[out_c->value] : "";
}

static void fill_custom(void)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	char rows[32][200];
	const char *items[32];
	ncustom = 0;
	for (int i = 1; i <= 32; i++) {
		char key[16], v[512], out[64], name[48];
		double clock;
		int hd, hss, hse, ht, vd, vss, vse, vt;
		snprintf(key, sizeof key, "custom.%d", i);
		snprintf(v, sizeof v, "%s", config_get(c, "display", key, ""));
		if (sscanf(v, "%63s %47s %lf %d %d %d %d %d %d %d %d", out, name, &clock, &hd, &hss, &hse, &ht, &vd, &vss, &vse, &vt) != 11 ||
		    strcmp(out, output()))
			continue;
		snprintf(custom_keys[ncustom], 16, "%s", key);
		snprintf(custom_names[ncustom], 48, "%s", name);
		char hz[24], num[24];
		snprintf(hz, sizeof hz, _("%s Hz"), i18n_number(num, sizeof num, clock * 1e6 / ((double)ht * vt), 2));
		snprintf(rows[ncustom], sizeof rows[0], "%s\t%d x %d\t%s", name, hd, vd, hz);
		items[ncustom] = rows[ncustom];
		ncustom++;
	}
	config_free(c);
	ui_set_items(custom_l, items, ncustom);
	custom_l->value = ncustom ? 0 : -1;
	remove_b->disabled = !ncustom;
}

static void output_chosen(Widget *w)
{
	(void)w;
	fill_custom();
	ui_redraw(sheet->win);
}

static void decimal_points(char *s)   /* (a decimal comma typed: atof wants a point) */
{
	for (; *s; s++)
		if (*s == ',')
			*s = '.';
}

/* the mode the fields describe; 0 when they describe one */
static int current_mode(Modeline *m)
{
	if (std_c->value == ML_MANUAL)
		return modeline_parse(ml_e->text, m);
	int w = atoi(w_e->text), h = atoi(h_e->text);
	char hz[32];
	snprintf(hz, sizeof hz, "%.31s", hz_e->text);
	decimal_points(hz);
	return modeline_generate(std_c->value, w, h, atof(hz), m);
}

static void update_preview(Widget *w)
{
	(void)w;
	Modeline m;
	char t[256], a[16], b[16], c[16];
	int manual = std_c->value == ML_MANUAL;
	ml_e->disabled = !manual;
	w_e->disabled = h_e->disabled = hz_e->disabled = manual;
	if (current_mode(&m) == 0) {
		snprintf(t, sizeof t, _("%d x %d at %s Hz: pixel clock %s MHz, %s kHz horizontal."), m.width, m.height,
		         i18n_number(a, sizeof a, modeline_refresh(&m), 2), i18n_number(b, sizeof b, m.clock_khz / 1000.0, 2),
		         i18n_number(c, sizeof c, (double)m.clock_khz / m.htotal, 2));
		add_b->disabled = !*output();
	} else {
		snprintf(t, sizeof t, "%s", manual ? _("Paste a modeline: clock, then the horizontal and vertical timings.")
		                                   : _("Type a width, a height and a refresh rate."));
		add_b->disabled = 1;
	}
	ui_set_text(preview_l, t);
	ui_redraw(sheet->win);
}

static void add_mode(Widget *w)
{
	(void)w;
	Modeline m;
	if (current_mode(&m) != 0 || !*output())
		return;
	char name[48], args[256], cmd[512];
	modeline_name(&m, name, sizeof name);
	modeline_args(&m, args, sizeof args);
	snprintf(cmd, sizeof cmd, "xrandr --newmode %s %s 2>/dev/null; xrandr --addmode %s %s", name, args, output(), name);
	if (system(cmd) != 0) {
		snprintf(cmd, sizeof cmd, "xrandr --rmmode %s 2>/dev/null", name);
		if (system(cmd)) {
			/* (it wasn't made either) */
		}
		ui_message(_("Advanced Display Properties"), _("The resolution couldn't be added to this display."));
		return;
	}
	char path[1024], key[16], v[512];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int n = 1;
	for (; n <= 32; n++) {   /* (the first free number; the same one again replaces it) */
		snprintf(key, sizeof key, "custom.%d", n);
		const char *old = config_get(c, "display", key, "");
		char o[64], nm[48];
		if (!*old || (sscanf(old, "%63s %47s", o, nm) == 2 && !strcmp(o, output()) && !strcmp(nm, name)))
			break;
	}
	if (n > 32) {
		config_free(c);
		ui_message(_("Advanced Display Properties"), _("No more resolutions can be added. Remove one first."));
		return;
	}
	snprintf(v, sizeof v, "%s %s %s", output(), name, args);
	config_set(c, "display", key, v);
	if (config_save(c, path) != 0)
		ui_message(_("Advanced Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	config_free(c);
	fill_custom();
	ui_redraw(sheet->win);
	display_modes_changed();
}

static void remove_mode(Widget *w)
{
	(void)w;
	int i = custom_l->value;
	if (i < 0 || i >= ncustom)
		return;
	char cmd[256];
	if (xrandr_safe_name(custom_names[i]) && *output()) {   /* (not while it's on the screen: then only at the next login) */
		snprintf(cmd, sizeof cmd, "xrandr --delmode %s %s 2>/dev/null; xrandr --rmmode %s 2>/dev/null", output(),
		         custom_names[i], custom_names[i]);
		if (system(cmd)) {
			/* (in use: it goes at the next login) */
		}
	}
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_unset(c, "display", custom_keys[i]);
	if (config_save(c, path) != 0)
		ui_message(_("Advanced Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	config_free(c);
	fill_custom();
	ui_redraw(sheet->win);
	display_modes_changed();
}

static void mode_list_clicked(Widget *w)
{
	(void)w;
	if (*output())
		edid_override_open(sheet->win, output());
}

static void monitor_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	read_outputs();
	on(T_MONITOR, ui_add(uw, UI_LABEL, px, py + 4, 60, 16, _("Display:")));
	out_c = on(T_MONITOR, ui_add(uw, UI_COMBO, px + 64, py, pw - 64 - 106, 21, ""));
	Widget *ml = on(T_MONITOR, ui_add(uw, UI_BUTTON, px + pw - 100, py - 1, 100, 23, _("Mode List...")));
	ml->on_change = mode_list_clicked;
	ml->disabled = !noutputs;
	const char *items[8];
	for (int i = 0; i < noutputs; i++)
		items[i] = outputs[i];
	ui_set_items(out_c, items, noutputs);
	out_c->value = noutputs ? 0 : -1;
	out_c->on_change = output_chosen;
	on(T_MONITOR, ui_add(uw, UI_GROUP, px, py + 30, pw, 160, _("Custom resolutions")));
	custom_l = on(T_MONITOR, ui_add(uw, UI_LIST, px + 10, py + 50, pw - 20, 100, ""));
	custom_l->view = UI_VIEW_DETAILS;
	custom_l->full_row = 1;
	custom_l->sort_col = -1;
	const char *const cols[] = {_("Name"), _("Size"), _("Refresh rate")};
	const int widths[] = {150, 110, pw - 20 - 264}, right[] = {0, 0, 0};
	ui_list_columns(custom_l, cols, widths, right, 3);
	remove_b = on(T_MONITOR, ui_add(uw, UI_BUTTON, px + pw - 10 - 75, py + 158, 75, 23, _("Remove")));
	remove_b->on_change = remove_mode;
	int y = py + 198;
	on(T_MONITOR, ui_add(uw, UI_GROUP, px, y, pw, 156, _("Add a resolution")));
	/* (each label as wide as its words, its field right after it) */
	BFont *f = ui_font(0);
	const char *wl = _("Width:"), *hl = _("Height:"), *rl = _("Refresh (Hz):"), *tl = _("Timing:");
	int lx = px + 10, lw = font_width(f, wl, -1) + 4;
	on(T_MONITOR, ui_add(uw, UI_LABEL, lx, y + 24, lw, 16, wl));
	w_e = on(T_MONITOR, ui_add(uw, UI_EDIT, lx + lw, y + 20, 56, 21, "1920"));
	lx += lw + 56 + 12, lw = font_width(f, hl, -1) + 4;
	on(T_MONITOR, ui_add(uw, UI_LABEL, lx, y + 24, lw, 16, hl));
	h_e = on(T_MONITOR, ui_add(uw, UI_EDIT, lx + lw, y + 20, 56, 21, "1080"));
	lx += lw + 56 + 12, lw = font_width(f, rl, -1) + 4;
	on(T_MONITOR, ui_add(uw, UI_LABEL, lx, y + 24, lw, 16, rl));
	hz_e = on(T_MONITOR, ui_add(uw, UI_EDIT, lx + lw, y + 20, px + pw - 10 - (lx + lw), 21, "75"));
	lw = font_width(f, tl, -1) + 4;
	on(T_MONITOR, ui_add(uw, UI_LABEL, px + 10, y + 52, lw, 16, tl));
	std_c = on(T_MONITOR, ui_add(uw, UI_COMBO, px + 10 + lw, y + 48, pw - 20 - lw, 21, ""));
	const char *const stds[] = {_("CVT (standard blanking, for any display)"), _("CVT reduced blanking (flat panels: a lower pixel clock)"),
	                            _("CVT reduced blanking v2 (the exact rate, high refresh rates)"), _("GTF (older displays)"),
	                            _("A modeline of your own")};
	ui_set_items(std_c, stds, 5);
	std_c->value = ML_CVT_RB;
	on(T_MONITOR, ui_add(uw, UI_LABEL, px + 10, y + 80, 64, 16, _("Modeline:")));
	ml_e = on(T_MONITOR, ui_add(uw, UI_EDIT, px + 76, y + 76, pw - 86, 21, ""));
	preview_l = on(T_MONITOR, ui_add(uw, UI_LABEL, px + 10, y + 104, pw - 20 - 86, 44, ""));
	add_b = on(T_MONITOR, ui_add(uw, UI_BUTTON, px + pw - 10 - 75, y + 122, 75, 23, _("Add")));
	add_b->on_change = add_mode;
	w_e->on_change = h_e->on_change = hz_e->on_change = std_c->on_change = ml_e->on_change = update_preview;
	on(T_MONITOR, ui_add(uw, UI_LABEL, px, y + 164, pw, ph - (y - py) - 164,
	                     _("An added resolution shows in the Settings tab at once, to try; Deskpad adds it again each "
	                       "time you log in. A display that can't show it stays dark until it's changed back.")));
	fill_custom();
	update_preview(NULL);
}

/* ---------- Color: night light ---------- */

static Widget *n_on, *n_temp, *n_temp_l, *n_mode, *n_from, *n_to, *n_fade, *n_lat, *n_lon, *n_place;
static int night_dirty;

static void night_labels(void)
{
	char t[32];
	snprintf(t, sizeof t, "%d K", n_temp->value);
	ui_set_text(n_temp_l, t);
	int on_ = n_on->value, hours = n_mode->value == 1;
	n_temp->disabled = n_mode->disabled = !on_;
	n_from->disabled = n_to->disabled = n_fade->disabled = !on_ || !hours;
	n_lat->disabled = n_lon->disabled = !on_ || n_mode->value != 0;
}

static void night_changed_w(Widget *w)
{
	(void)w;
	night_dirty = 1;
	night_labels();
	ui_redraw(sheet->win);
	changed();
}

static int hhmm_ok(const char *s)
{
	int h, m;
	char extra;
	return sscanf(s, "%d:%d%c", &h, &m, &extra) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60;
}

static void night_save(void)
{
	night_dirty = 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	static const char *const modes[] = {"sun", "times", "always"};
	config_set_bool(c, "night", "enabled", n_on->value);
	config_set_int(c, "night", "night_temp", n_temp->value);
	config_set(c, "night", "mode", modes[n_mode->value >= 0 && n_mode->value < 3 ? n_mode->value : 0]);
	if (hhmm_ok(n_from->text))
		config_set(c, "night", "start", n_from->text);
	if (hhmm_ok(n_to->text))
		config_set(c, "night", "end", n_to->text);
	int fade = atoi(n_fade->text);
	config_set_int(c, "night", "fade_minutes", fade < 0 ? 0 : fade > 180 ? 180 : fade);
	char lat[32], lon[32];
	snprintf(lat, sizeof lat, "%.31s", n_lat->text), snprintf(lon, sizeof lon, "%.31s", n_lon->text);
	decimal_points(lat), decimal_points(lon);
	double la = atof(lat), lo = atof(lon);
	int place = *lat && *lon && la >= -90 && la <= 90 && lo >= -180 && lo <= 180;
	config_set(c, "night", "latitude", place ? lat : "");
	config_set(c, "night", "longitude", place ? lon : "");
	if (config_save(c, path) != 0)
		ui_message(_("Advanced Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	config_free(c);
	ui_deskpad_command("reload");   /* (Deskpad sets the colors at once) */
}

static void color_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	(void)ph;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	on(T_COLOR, ui_add(uw, UI_GROUP, px, py, pw, 250, _("Night light")));
	n_on = on(T_COLOR, ui_add(uw, UI_CHECK, px + 12, py + 20, pw - 24, 18, _("Warmer colors at night, easier on the eyes")));
	n_on->value = config_bool(c, "night", "enabled", 0);
	on(T_COLOR, ui_add(uw, UI_LABEL, px + 12, py + 52, 90, 16, _("Night color:")));
	n_temp = on(T_COLOR, ui_add(uw, UI_TRACKBAR, px + 104, py + 46, pw - 104 - 70, 28, ""));
	n_temp->min = 1500, n_temp->max = 6500, n_temp->step = 250;
	n_temp->value = config_int(c, "night", "night_temp", 3600);
	n_temp_l = on(T_COLOR, ui_add(uw, UI_LABEL, px + pw - 62, py + 52, 52, 16, ""));
	on(T_COLOR, ui_add(uw, UI_LABEL, px + 104, py + 76, 80, 16, _("Warmer")));
	Widget *cool = on(T_COLOR, ui_add(uw, UI_LABEL, px + pw - 70 - 80, py + 76, 80, 16, _("Cooler")));
	cool->x = px + pw - 70 - font_width(ui_font(0), _("Cooler"), -1);
	on(T_COLOR, ui_add(uw, UI_LABEL, px + 12, py + 104, 90, 16, _("When:")));
	n_mode = on(T_COLOR, ui_add(uw, UI_COMBO, px + 104, py + 100, pw - 116, 21, ""));
	const char *const modes[] = {_("From sunset to sunrise"), _("These hours"), _("All the time")};
	ui_set_items(n_mode, modes, 3);
	const char *m = config_get(c, "night", "mode", "sun");
	n_mode->value = !strcmp(m, "times") ? 1 : !strcmp(m, "always") ? 2 : 0;
	BFont *f = ui_font(0);   /* (each label as wide as its words, its field right after it) */
	const char *fl = _("From:"), *tl = _("To:"), *dl = _("Fade (minutes):");
	int lx = px + 30, lw = font_width(f, fl, -1) + 4;
	on(T_COLOR, ui_add(uw, UI_LABEL, lx, py + 134, lw, 16, fl));
	n_from = on(T_COLOR, ui_add(uw, UI_EDIT, lx + lw, py + 130, 56, 21, config_get(c, "night", "start", "20:00")));
	lx += lw + 56 + 12, lw = font_width(f, tl, -1) + 4;
	on(T_COLOR, ui_add(uw, UI_LABEL, lx, py + 134, lw, 16, tl));
	n_to = on(T_COLOR, ui_add(uw, UI_EDIT, lx + lw, py + 130, 56, 21, config_get(c, "night", "end", "07:00")));
	lx += lw + 56 + 12, lw = font_width(f, dl, -1) + 4;
	on(T_COLOR, ui_add(uw, UI_LABEL, lx, py + 134, lw, 16, dl));
	char fade[16];
	snprintf(fade, sizeof fade, "%d", config_int(c, "night", "fade_minutes", 30));
	n_fade = on(T_COLOR, ui_add(uw, UI_EDIT, lx + lw, py + 130, px + pw - 12 - (lx + lw), 21, fade));
	on(T_COLOR, ui_add(uw, UI_LABEL, px + 30, py + 168, 70, 16, _("Latitude:")));
	n_lat = on(T_COLOR, ui_add(uw, UI_EDIT, px + 104, py + 164, 80, 21, config_get(c, "night", "latitude", "")));
	on(T_COLOR, ui_add(uw, UI_LABEL, px + 196, py + 168, 70, 16, _("Longitude:")));
	n_lon = on(T_COLOR, ui_add(uw, UI_EDIT, px + 270, py + 164, 80, 21, config_get(c, "night", "longitude", "")));
	n_place = on(T_COLOR, ui_add(uw, UI_LABEL, px + 30, py + 194, pw - 42, 44,
	                             _("Sunset and sunrise are worked out for your time zone's city; type a latitude and "
	                               "longitude to use your own place instead.")));
	(void)n_place;
	config_free(c);
	Widget *all[] = {n_on, n_temp, n_mode, n_from, n_to, n_fade, n_lat, n_lon};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		all[i]->on_change = night_changed_w;
	night_labels();
	night_dirty = 0;
}

/* ---------- X Server ---------- */

static void server_page(int px, int py, int pw, int ph)
{
	UiWindow *uw = sheet->win;
	char t[700];
	if (have_log)
		snprintf(t, sizeof t, _("%s X Server %s, from its log: %s"), xlog->server[0] ? xlog->server : "X",
		         xlog->version, xlog->path);
	else if (log_locked)
		snprintf(t, sizeof t, _("X's log (%s) can only be read by root, so its modules can't be shown."), xlog->path);
	else
		snprintf(t, sizeof t, "%s", _("No X server log was found for this display."));
	on(T_SERVER, ui_add(uw, UI_LABEL, px, py, pw, 44, t));
	Widget *mods = on(T_SERVER, ui_add(uw, UI_LIST, px, py + 48, pw, 100, ""));
	mods->view = UI_VIEW_DETAILS;
	mods->full_row = 1;
	mods->sort_col = -1;
	const char *const cols[] = {_("Module"), _("Kind"), _("Version")};
	const int widths[] = {140, 170, pw - 314}, right[] = {0, 0, 0};
	ui_list_columns(mods, cols, widths, right, 3);
	static const char *const kinds[] = {N_("Video driver"), N_("Input driver"), N_("Extension"), N_("Module")};
	int n = have_log ? xlog->nmods : 0;
	char **rows = calloc((size_t)n + 1, sizeof *rows);
	int k = 0;
	for (int order = 0; rows && order < 4; order++)   /* (video drivers first) */
		for (int i = 0; i < n; i++) {
			const XModule *m = &xlog->mods[i];
			if (m->kind != order || !(rows[k] = malloc(300)))
				continue;
			const char *kind = _(kinds[m->kind]);
			if (m->kind == XM_VIDEO)
				kind = m->nscreens && !m->unloaded ? _("Video driver, in use") : _("Video driver, not used");
			snprintf(rows[k++], 300, "%s\t%s\t%s", m->name, kind, m->version);
		}
	ui_set_items(mods, (const char *const *)rows, k);
	for (int i = 0; i < k; i++)
		free(rows[i]);
	free(rows);
	on(T_SERVER, ui_add(uw, UI_GROUP, px, py + 156, pw, ph - 156, _("Server-wide options")));
	snprintf(srv_ed.scope, sizeof srv_ed.scope, "server");
	srv_ed.key[0] = 0;
	srv_ed.nopts = xoptions_read("xorg.conf", 5, "SERVERFLAGS", &srv_ed.opts);
	/* (not the ones that could leave X without a keyboard and mouse, or pick another layout) */
	for (int i = 0; i < srv_ed.nopts; i++)
		if (!strcmp(srv_ed.opts[i].name, "DefaultServerLayout") || !strcmp(srv_ed.opts[i].name, "AutoAddDevices") ||
		    !strcmp(srv_ed.opts[i].name, "AutoEnableDevices")) {
			free(srv_ed.opts[i].desc);
			memmove(&srv_ed.opts[i], &srv_ed.opts[i + 1], sizeof *srv_ed.opts * (size_t)(srv_ed.nopts - i - 1));
			srv_ed.nopts--, i--;
		}
	editor_add(&srv_ed, T_SERVER, px + 10, py + 176, pw - 20, ph - 156 - 122);
}

/* ---------- Apply ---------- */

/* options chosen for an X driver, kept for when it's picked again (deskpad.conf [xserver] X driver.kernel driver) */
static void remember(const char *xdriver, const char *kdriver)
{
	char path[1024], key[96], v[2048] = "";
	Config *c = cpl_deskpad_config(path, sizeof path);
	size_t k = 0;
	for (int i = 0; i < set.nopts; i++)
		if (!strcmp(set.opts[i].key, kdriver) && k < sizeof v)
			k += (size_t)snprintf(v + k, sizeof v - k, "%s%s=%s", k ? " " : "", set.opts[i].name, set.opts[i].value);
	snprintf(key, sizeof key, "%s.%s", xdriver, kdriver);
	config_set(c, "xserver", key, v);
	config_save(c, path);
	config_free(c);
}

static void recall(const char *xdriver, const char *kdriver)
{
	for (int i = 0; i < set.nopts; i++)
		if (!strcmp(set.opts[i].key, kdriver))
			set.opts[i--] = set.opts[--set.nopts];
	char path[1024], key[96], v[2048];
	Config *c = cpl_deskpad_config(path, sizeof path);
	snprintf(key, sizeof key, "%s.%s", xdriver, kdriver);
	snprintf(v, sizeof v, "%s", config_get(c, "xserver", key, ""));
	config_free(c);
	for (char *save = NULL, *o = strtok_r(v, " ", &save); o; o = strtok_r(NULL, " ", &save)) {
		char *eq = strchr(o, '=');
		if (eq) {
			*eq = 0;
			if (xname_ok(o) && xvalue_ok(eq + 1))
				xsettings_set(&set, kdriver, o, eq + 1);
		}
	}
}

static void saved(int code, const char *out, void *arg)
{
	(void)arg;
	if (code == 0) {
		was = sent;   /* (not what's been edited since, while the password was asked for) */
		ui_message(_("Advanced Display Properties"),
		           _("Saved. X uses these settings the next time it starts: log out and back in.\n\nIf X ever won't "
		             "start, undo them from a text console (Ctrl+Alt+F3): sudo rm /etc/X11/xorg.conf.d/*-deskpad*.conf"));
	} else if (code != 126 && code != 127) {   /* (126, 127: the password dialog cancelled, or refused) */
		char t[700];
		snprintf(t, sizeof t, _("The settings couldn't be saved.\n\n%s"), out);
		ui_message(_("Advanced Display Properties"), t);
	}
}

static void apply(UiWindow *uw)
{
	(void)uw;
	if (night_dirty)
		night_save();
	if (!memcmp(&set, &was, sizeof set))
		return;
	if (ngpus)
		snprintf(set.xdriver, sizeof set.xdriver, "%s", will_run(0));
	char **argv = xsettings_helper_args(&set, have_log ? xlog : NULL, HELPER);
	if (!argv) {
		ui_message(_("Advanced Display Properties"),
		           _("Names are letters, digits and _ (starting with a letter); values can't have spaces or quotes."));
		return;
	}
	sent = set;
	if (sys_run_bg(argv, saved, NULL) < 0)
		ui_message(_("Advanced Display Properties"), _("pkexec couldn't be started."));
	if (drv_group) {
		fill_rows(&drv_ed);
		show_row(&drv_ed);
	}
}

static void forget(UiWindow *uw)
{
	(void)uw;
	if (other_dlg)
		ui_close(other_dlg);
	xoptions_free(drv_ed.opts, drv_ed.nopts);
	xoptions_free(srv_ed.opts, srv_ed.nopts);
	memset(&drv_ed, 0, sizeof drv_ed);
	scope_c = single_c = NULL;
	nscopes = scope = 0;
	memset(&srv_ed, 0, sizeof srv_ed);
	free(xlog);
	xlog = NULL;
	sheet = NULL;
	drv_group = NULL;
}

static void build(void);
static int reading;   /* (the log being read through its helper: the window comes when it's done) */

/* the log, read as root (the password asked for): what X uses now can be shown after all */
static void log_read(int code, const char *out, void *arg)
{
	(void)arg;
	reading = 0;
	if (!xlog)
		return;
	if (code == 0 && out && *out) {
		xlog_parse(out, xlog);
		have_log = 1, log_locked = 0;
	}
	build();
}

void advdisplay_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	if (reading || !(xlog = calloc(1, sizeof *xlog)))
		return;
	int lr = xlog_read(xlog);
	have_log = lr == 0, log_locked = lr == -2;
	if (log_locked && !strncmp(xlog->path, "/var/log/", 9)) {   /* (a display manager's X: root's log) */
		char *argv[] = {"pkexec", LOG_HELPER, "read", xlog->path, NULL};
		if (sys_run_bg_all(argv, 64u << 20, log_read, NULL) == 0) {
			reading = 1;
			return;
		}
	}
	build();
}

static void build(void)
{
	xsettings_read(&set);
	was = set;
	xc_found = set.xcontrol;
	set.xcontrol = 0;   /* (so Apply has something to save: Deskpad's files in place of XControl's) */
	ngpus = xgpus(gpus, 4);
	ninstalled = xdrivers_installed(have_log ? xlog : NULL, installed, 16);
	blocked = xconfig_device_elsewhere(blocked_file, sizeof blocked_file, blocked_id, sizeof blocked_id,
	                                   blocked_driver, sizeof blocked_driver);
	const char *const tabs[NTABS] = {_("Adapter"), _("Monitor"), _("Color"), _("X Server")};
	sheet = ui_sheet(_("Advanced Display Properties"), tabs, NTABS, 460, 520, apply);
	if (!sheet) {
		free(xlog);
		xlog = NULL;
		return;
	}
	ui_window_icon_named(sheet->win, "preferences-desktop-display");
	sheet->win->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	adapter_page(px, py, pw, ph);
	monitor_page(px, py, pw, ph);
	color_page(px, py, pw, ph);
	server_page(px, py, pw, ph);
	if (xc_found)
		ui_sheet_changed(sheet);   /* (Apply ready: XControl's files to take over) */
	sheet->win->focus = sheet->tabs;
	ui_show(sheet->win);
}
