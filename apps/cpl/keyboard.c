/* Keyboard Properties, as Windows 2000 laid them out (ported from XControl's Keyboard):
 *   Speed:          the repeat delay and rate (with a box to try them), and the cursor's blink
 *   Input Locales:  the keyboard layouts (up to four, each with its variant), the keys that switch between
 *                   them, what Caps Lock and the Compose key do (XKB's options), and the input method (fcitx, ibus)
 *   Hardware:       the keyboards
 * Saved in deskpad.conf [keyboard] (only what's changed here); Deskpad puts them in place: at once, at login,
 * and when a keyboard is plugged in (common/input.c). The layouts' names: XKB's own list (evdev.lst). */
#define _GNU_SOURCE
#include "cpl.h"
#include "input.h"
#include "inputmethod.h"
#include "sys.h"

#include <X11/XKBlib.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LAYOUTS 4

enum { P_SPEED, P_LOCALES, P_HOTKEYS, P_HARDWARE };

static UiSheet *sheet;
static Widget *delay_t, *rate_t, *blink_t, *blink_view, *loc_list, *remove_btn, *props_btn, *add_btn;
static Widget *switch_c, *caps_c, *compose_c, *method_c, *method_btn, *method_note;
static int dirty_repeat, dirty_blink, dirty_layouts, dirty_method, blink_on;

/* ---------- XKB's lists: layouts, variants, options (evdev.lst) ---------- */

typedef struct { char *name, *desc, *layout; } Xkb;   /* (layout: a variant's) */
static Xkb *layouts, *variants, *options;
static int nlayouts, nvariants, noptions, lists_loaded;

static void add(Xkb **v, int *n, const char *name, const char *desc, const char *layout)
{
	Xkb *nv = realloc(*v, (size_t)(*n + 1) * sizeof **v);
	if (!nv)
		return;
	*v = nv;
	nv[*n] = (Xkb){strdup(name), strdup(desc), layout ? strdup(layout) : NULL};
	if (nv[*n].name && nv[*n].desc)
		(*n)++;
}

static int by_desc(const void *a, const void *b)
{
	return i18n_collate(((const Xkb *)a)->desc, ((const Xkb *)b)->desc);
}

static void load_lists(void)
{
	if (lists_loaded)
		return;
	lists_loaded = 1;
	static const char *const files[] = {"/usr/share/X11/xkb/rules/evdev.lst", "/usr/share/X11/xkb/rules/base.lst",
	                                    "/usr/local/share/X11/xkb/rules/evdev.lst"};
	FILE *f = NULL;
	for (size_t i = 0; !f && i < sizeof files / sizeof *files; i++)
		f = fopen(files[i], "r");
	char line[512], section[32] = "";
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (line[0] == '!') {
			char *sec = line + 1;
			while (*sec == ' ')
				sec++;
			snprintf(section, sizeof section, "%.31s", sec);
			continue;
		}
		char *p = line;
		while (*p == ' ')
			p++;
		char *sp = p;
		while (*sp && *sp != ' ')
			sp++;
		if (!*sp || sp == p)
			continue;
		*sp++ = 0;
		while (*sp == ' ')
			sp++;
		if (!strcmp(section, "layout"))
			add(&layouts, &nlayouts, p, sp, NULL);
		else if (!strcmp(section, "variant")) {   /* "abnt2  br: Portuguese (Brazil, ABNT2)" */
			char *colon = strchr(sp, ':');
			if (colon) {
				*colon = 0;
				char *desc = colon + 1;
				while (*desc == ' ')
					desc++;
				add(&variants, &nvariants, p, desc, sp);
			}
		} else if (!strcmp(section, "option") && strchr(p, ':'))
			add(&options, &noptions, p, sp, NULL);
	}
	if (f)
		fclose(f);
	qsort(layouts, (size_t)nlayouts, sizeof *layouts, by_desc);
	qsort(variants, (size_t)nvariants, sizeof *variants, by_desc);
}

static const char *layout_desc(const char *name)
{
	for (int i = 0; i < nlayouts; i++)
		if (!strcmp(layouts[i].name, name))
			return layouts[i].desc;
	return name;
}

static const char *variant_desc(const char *layout, const char *name)
{
	if (!*name)
		return _("(standard)");
	for (int i = 0; i < nvariants; i++)
		if (!strcmp(variants[i].name, name) && !strcmp(variants[i].layout, layout))
			return variants[i].desc;
	return name;
}

/* ---------- the layouts chosen ---------- */

static char lay[MAX_LAYOUTS][32], var[MAX_LAYOUTS][64], other_opts[512];
static int nlay;

static void split(const char *s, char out[][64], int max, int *n, size_t w)
{
	*n = 0;
	const char *p = s;
	while (*n < max) {
		size_t l = strcspn(p, ",");
		snprintf((char *)out + (size_t)*n * w, w, "%.*s", (int)l, p);
		(*n)++;
		if (!p[l])
			break;
		p += l + 1;
	}
}

/* the layouts saved, else what X has now (setxkbmap -query) */
static void load_layouts(const Config *c, char *opts, size_t on)
{
	char l[256] = "", v[256] = "", o[512] = "";
	if (config_get(c, "keyboard", "layouts", NULL)) {
		snprintf(l, sizeof l, "%s", config_get(c, "keyboard", "layouts", ""));
		snprintf(v, sizeof v, "%s", config_get(c, "keyboard", "variants", ""));
		snprintf(o, sizeof o, "%s", config_get(c, "keyboard", "options", ""));
	} else {
		char out[2048];
		sys_capture("setxkbmap -query", out, sizeof out);
		for (char *save, *ln = strtok_r(out, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
			char *val = strchr(ln, ':');
			if (!val)
				continue;
			*val++ = 0;
			while (*val == ' ')
				val++;
			if (!strcmp(ln, "layout"))
				snprintf(l, sizeof l, "%s", val);
			else if (!strcmp(ln, "variant"))
				snprintf(v, sizeof v, "%s", val);
			else if (!strcmp(ln, "options"))
				snprintf(o, sizeof o, "%s", val);
		}
	}
	if (!*l)
		snprintf(l, sizeof l, "us");
	char tmp[MAX_LAYOUTS][64];
	int nv;
	split(l, tmp, MAX_LAYOUTS, &nlay, sizeof tmp[0]);
	for (int i = 0; i < nlay; i++)
		snprintf(lay[i], sizeof lay[i], "%.31s", tmp[i]);
	split(v, tmp, MAX_LAYOUTS, &nv, sizeof tmp[0]);
	for (int i = 0; i < MAX_LAYOUTS; i++)
		snprintf(var[i], sizeof var[i], "%.63s", i < nv ? tmp[i] : "");
	snprintf(opts, on, "%s", o);
}

static void fill_locales(int keep)
{
	char rows[MAX_LAYOUTS][256];
	const char *items[MAX_LAYOUTS], *icons[MAX_LAYOUTS];
	for (int i = 0; i < nlay; i++) {
		snprintf(rows[i], sizeof rows[i], "%.120s\t%.120s", layout_desc(lay[i]), variant_desc(lay[i], var[i]));
		items[i] = rows[i];
		icons[i] = "input-keyboard";
	}
	ui_list_refill(loc_list, items, nlay);
	ui_set_item_icons(loc_list, icons, nlay);
	loc_list->value = keep < nlay ? keep : nlay - 1;
	if (loc_list->value >= 0)
		ui_list_select(loc_list, loc_list->value, 1);
	remove_btn->disabled = nlay <= 1 || loc_list->value < 0;
	props_btn->disabled = loc_list->value < 0;
	add_btn->disabled = nlay >= MAX_LAYOUTS;
	switch_c->disabled = nlay < 2;
	ui_redraw(sheet->win);
}

static void loc_picked(Widget *wd)
{
	(void)wd;
	remove_btn->disabled = nlay <= 1 || loc_list->value < 0;
	props_btn->disabled = loc_list->value < 0;
	ui_redraw(sheet->win);
}

static void layouts_changed(void)
{
	dirty_layouts = 1;
	ui_sheet_changed(sheet);
}

static void remove_layout(Widget *wd)
{
	(void)wd;
	int i = loc_list->value;
	if (i < 0 || i >= nlay || nlay <= 1)
		return;
	for (int k = i; k < nlay - 1; k++) {
		memcpy(lay[k], lay[k + 1], sizeof lay[k]);
		memcpy(var[k], var[k + 1], sizeof var[k]);
	}
	nlay--;
	var[nlay][0] = 0;
	fill_locales(i);
	layouts_changed();
}

/* Add / Properties: a layout and its variant */
static UiWindow *dlg;
static Widget *dlg_layout, *dlg_variant;
static int dlg_index;   /* (-1: adding) */
static int dlg_vars[1024], ndlg_vars;

static void fill_variants(const char *layout, const char *current)
{
	const char *names[1025];
	names[0] = _("(standard)");
	ndlg_vars = 0;
	int sel = 0;
	for (int i = 0; i < nvariants && ndlg_vars < 1024; i++)
		if (!strcmp(variants[i].layout, layout)) {
			if (current && !strcmp(variants[i].name, current))
				sel = ndlg_vars + 1;
			dlg_vars[ndlg_vars] = i;
			names[++ndlg_vars] = variants[i].desc;
		}
	ui_set_items(dlg_variant, names, ndlg_vars + 1);
	dlg_variant->value = sel;
	dlg_variant->disabled = !ndlg_vars;
}

static void dlg_layout_chosen(Widget *wd)
{
	if (wd->value >= 0 && wd->value < nlayouts)
		fill_variants(layouts[wd->value].name, NULL);
	ui_redraw(dlg);
}

static void dlg_ok(Widget *wd)
{
	(void)wd;
	int l = dlg_layout->value, v = dlg_variant->value;
	if (l < 0 || l >= nlayouts)
		return;
	int i = dlg_index < 0 ? nlay : dlg_index;
	if (i >= MAX_LAYOUTS)
		return;
	snprintf(lay[i], sizeof lay[i], "%.31s", layouts[l].name);
	snprintf(var[i], sizeof var[i], "%.63s", v > 0 && v <= ndlg_vars ? variants[dlg_vars[v - 1]].name : "");
	if (dlg_index < 0)
		nlay++;
	ui_close(dlg);
	fill_locales(i);
	layouts_changed();
}

static void dlg_cancel(Widget *wd)
{
	(void)wd;
	ui_close(dlg);
}

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
}

static void layout_dialog(int index)
{
	if (dlg)
		ui_close(dlg);
	dlg_index = index;
	dlg = ui_window(index < 0 ? _("Add Input Locale") : _("Input Locale Properties"), 360, 150, 1);
	if (!dlg)
		return;
	dlg->on_destroy = dlg_gone;
	ui_add(dlg, UI_LABEL, 12, 16, 110, 16, _("Keyboard layout:"));
	dlg_layout = ui_add(dlg, UI_COMBO, 124, 12, 224, 21, "");
	const char **names = malloc((size_t)(nlayouts ? nlayouts : 1) * sizeof *names);
	int sel = 0;
	for (int i = 0; names && i < nlayouts; i++) {
		names[i] = layouts[i].desc;
		if (index >= 0 && !strcmp(layouts[i].name, lay[index]))
			sel = i;
		else if (index < 0 && !strcmp(layouts[i].name, "us"))
			sel = i;
	}
	if (names)
		ui_set_items(dlg_layout, names, nlayouts);
	free(names);
	dlg_layout->value = sel;
	dlg_layout->on_change = dlg_layout_chosen;
	ui_add(dlg, UI_LABEL, 12, 52, 110, 16, _("Variant:"));
	dlg_variant = ui_add(dlg, UI_COMBO, 124, 48, 224, 21, "");
	fill_variants(nlayouts ? layouts[sel].name : "", index >= 0 ? var[index] : NULL);
	Widget *b = ui_add(dlg, UI_BUTTON, 360 - 12 - 75 * 2 - 6, 112, 75, 23, _("OK"));
	b->is_default = 1;
	b->on_change = dlg_ok;
	b = ui_add(dlg, UI_BUTTON, 360 - 12 - 75, 112, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = dlg_cancel;
	dlg->focus = dlg_layout;
	ui_show(dlg);
}

static void add_layout(Widget *wd)
{
	(void)wd;
	if (nlay < MAX_LAYOUTS)
		layout_dialog(-1);
}

static void layout_props(Widget *wd)
{
	(void)wd;
	if (loc_list->value >= 0 && loc_list->value < nlay)
		layout_dialog(loc_list->value);
}

/* the option combos: XKB's choices for a group ("grp:", "caps:"...), and none */
typedef struct { const char *group; int idx[96]; int n; } OptCombo;
static OptCombo opt_switch = {.group = "grp"}, opt_caps = {.group = "caps"}, opt_compose = {.group = "compose"};

static void fill_option(Widget *c, OptCombo *o, const char *none, const char *current_opts)
{
	const char *names[97];
	names[0] = none;
	o->n = 0;
	c->value = 0;
	size_t gl = strlen(o->group);
	for (int i = 0; i < noptions && o->n < 96; i++)
		if (!strncmp(options[i].name, o->group, gl) && options[i].name[gl] == ':') {
			o->idx[o->n] = i;
			names[++o->n] = options[i].desc;
			/* (chosen when it's among the options set now) */
			const char *p = current_opts;
			size_t ol = strlen(options[i].name);
			while ((p = strstr(p, options[i].name))) {
				if ((p == current_opts || p[-1] == ',') && (p[ol] == ',' || !p[ol]))
					c->value = o->n;
				p += ol;
			}
		}
	ui_set_items(c, names, o->n + 1);
}

static void option_chosen(Widget *wd)
{
	(void)wd;
	layouts_changed();
}

/* the options to save: the chosen three, and whatever else was set (kept as it was) */
static void options_string(char *out, size_t n)
{
	out[0] = 0;
	size_t o = 0;
	OptCombo *combos[] = {&opt_switch, &opt_caps, &opt_compose};
	Widget *ws[] = {switch_c, caps_c, compose_c};
	for (int k = 0; k < 3; k++) {
		int v = ws[k]->value;
		if (v > 0 && v <= combos[k]->n && o < n)
			o += (size_t)snprintf(out + o, n - o, "%s%s", o ? "," : "", options[combos[k]->idx[v - 1]].name);
	}
	char tmp[512];
	snprintf(tmp, sizeof tmp, "%s", other_opts);
	for (char *save, *t = strtok_r(tmp, ",", &save); t && o < n; t = strtok_r(NULL, ",", &save))
		o += (size_t)snprintf(out + o, n - o, "%s%s", o ? "," : "", t);
}

/* ---------- the input method ---------- */

/* what this session's programs have been told (IM_NONE: none; IM_AUTO: another, name saying which) */
static int method_now(char *name, size_t n)
{
	const char *m = getenv("XMODIFIERS"), *at = m ? strstr(m, "@im=") : NULL;
	snprintf(name, n, "%.*s", at ? (int)strcspn(at + 4, "@") : 0, at ? at + 4 : "");
	if (!*name || !strcmp(name, "none"))
		return IM_NONE;
	for (int im = IM_FCITX; im <= IM_IBUS; im++)
		if (!strcmp(name, im_id(im))) {
			snprintf(name, n, "%s", im_title(im));
			return im;
		}
	return IM_AUTO;
}

static int method_meant(void)   /* (the one chosen, or what Automatic comes to) */
{
	return method_c->value == IM_AUTO ? im_find() : method_c->value;
}

static void method_chosen(Widget *wd)
{
	(void)wd;
	dirty_method = 1;
	method_btn->disabled = !im_installed(method_meant());
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

/* its own settings: the languages, the keys that turn it on and off */
static void method_settings(Widget *wd)
{
	(void)wd;
	static const struct { int im; const char *need, *prog; } ways[] = {   /* (fcitx5-configtool, the script, only finds one of the first three) */
		{IM_FCITX, "fcitx5-config-qt", "fcitx5-config-qt"}, {IM_FCITX, "kcmshell6", "fcitx5-configtool"}, {IM_FCITX, "kcmshell5", "fcitx5-configtool"},
		{IM_FCITX, "fcitx-configtool", "fcitx-configtool"}, {IM_IBUS, "ibus-setup", "ibus-setup"}};
	int im = method_meant();
	for (size_t i = 0; i < sizeof ways / sizeof *ways; i++)
		if (ways[i].im == im && config_in_path(ways[i].need) && config_in_path(ways[i].prog)) {
			sys_spawn((char *[]){(char *)ways[i].prog, NULL});
			return;
		}
	char t[512];
	snprintf(t, sizeof t, _("The settings of %s are a program of their own, which isn't installed.\nInstall the %s package."), im_title(im),
	         im == IM_IBUS ? "ibus" : "fcitx5-configtool");
	ui_message(_("Keyboard Properties"), t);
}

static void method_fill(const Config *c)
{
	char rows[IM_CHOICES][160], now[64], t[400];
	const char *items[IM_CHOICES], *own = getenv("DESKPAD_INPUT_METHOD");
	int in_use = method_now(now, sizeof now), found = im_find();
	if (own && !strcmp(own, "own") && in_use != IM_NONE)   /* (set by hand: Automatic leaves it alone) */
		snprintf(rows[IM_AUTO], sizeof rows[0], _("Automatic: %s"), now);
	else if (found == IM_NONE)
		snprintf(rows[IM_AUTO], sizeof rows[0], "%s", _("Automatic"));
	else
		snprintf(rows[IM_AUTO], sizeof rows[0], _("Automatic: %s"), im_title(found));
	for (int im = IM_FCITX; im <= IM_IBUS; im++)
		snprintf(rows[im], sizeof rows[0], im_installed(im) ? "%s" : _("%s (not installed)"), im_title(im));
	snprintf(rows[IM_NONE], sizeof rows[0], "%s", _("No input method"));
	for (int i = 0; i < IM_CHOICES; i++)
		items[i] = rows[i];
	ui_set_items(method_c, items, IM_CHOICES);
	method_c->value = im_choice(c);
	method_btn->disabled = !im_installed(method_meant());
	size_t o = in_use == IM_NONE ? (size_t)snprintf(t, sizeof t, "%s", _("For Chinese, Japanese, Korean and the like. None is in use now."))
	                             : (size_t)snprintf(t, sizeof t, _("For Chinese, Japanese, Korean and the like. In use now: %s."), now);
	snprintf(t + o, sizeof t - o, " %s", _("A change takes effect the next time you log on."));
	ui_set_text(method_note, t);
}

/* ---------- Speed ---------- */

static int delay_ms(int v) { return 1000 - v * 85; }          /* (0..10: long 1000 ms .. short 150 ms) */
static int rate_hz(int v) { return 5 + v * 5; }               /* (0..10: 5 .. 55 a second) */
static int blink_ms(int v) { return v ? 1700 - v * 120 : 0; } /* (0: none; 1..10: slow .. fast) */

static void repeat_moved(Widget *wd)
{
	(void)wd;
	dirty_repeat = 1;
	ui_sheet_changed(sheet);
	/* (tried at once, as Windows did: the test box uses it; Cancel puts the old one back) */
	XkbSetAutoRepeatRate(ui_display(), XkbUseCoreKbd, (unsigned)delay_ms(delay_t->value), 1000u / (unsigned)rate_hz(rate_t->value));
}

static void blink_tick(void *arg);

static void blink_moved(Widget *wd)
{
	(void)wd;
	dirty_blink = 1;
	ui_sheet_changed(sheet);
	ui_timer_cancel(blink_tick, NULL);
	blink_on = 1;
	ui_damage(blink_view);
	if (blink_t->value)
		ui_timer(blink_ms(blink_t->value) / 2, blink_tick, NULL);
}

static void blink_tick(void *arg)
{
	(void)arg;
	if (!sheet || !blink_t->value)
		return;
	blink_on = !blink_on;
	ui_damage(blink_view);
	ui_timer(blink_ms(blink_t->value) / 2, blink_tick, NULL);
}

static void draw_blink(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	if (blink_on || !blink_t->value)
		fill(s->pm, wd->x + wd->w / 2, wd->y + 2, 1, wd->h - 4, C_TEXT);
}

static unsigned was_delay, was_interval;

/* ---------- the sheet ---------- */

static Widget *on(Widget *w, int page)
{
	ui_on_page(w, sheet->tabs, page);
	return w;
}

static void draw_keyboard(Widget *wd, Surface *s)
{
	icons_show(s, "preferences-desktop-keyboard", wd->x, wd->y, 32);
}

static void apply(UiWindow *uw)
{
	(void)uw;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	if (dirty_repeat) {
		config_set_int(c, "keyboard", "repeat_delay", delay_ms(delay_t->value));
		config_set_int(c, "keyboard", "repeat_rate", rate_hz(rate_t->value));
		was_delay = (unsigned)delay_ms(delay_t->value);   /* (what Cancel goes back to from now on) */
		was_interval = 1000u / (unsigned)rate_hz(rate_t->value);
	}
	if (dirty_blink)
		config_set_int(c, "keyboard", "cursor_blink", blink_ms(blink_t->value));
	if (dirty_layouts) {
		char l[256] = "", v[512] = "", o[1024];
		size_t ll = 0, vl = 0;
		int any_var = 0;
		for (int i = 0; i < nlay; i++) {
			ll += (size_t)snprintf(l + ll, sizeof l - ll, "%s%s", i ? "," : "", lay[i]);
			vl += (size_t)snprintf(v + vl, sizeof v - vl, "%s%s", i ? "," : "", var[i]);
			any_var |= var[i][0] != 0;
		}
		options_string(o, sizeof o);
		config_set(c, "keyboard", "layouts", l);
		config_set(c, "keyboard", "variants", any_var ? v : "");
		config_set(c, "keyboard", "options", o);
	}
	if (dirty_method)
		config_set(c, "keyboard", "input_method", im_id(method_c->value));
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok) {
		ui_message(_("Keyboard Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	dirty_repeat = dirty_blink = dirty_layouts = dirty_method = 0;
	hotkeys_page_apply();
	input_reload();   /* (this program's own caret too) */
	if (deskpad_running())
		ui_deskpad_command("reload");
	else
		input_apply(ui_display(), 0);
}

static void forget(UiWindow *uw)
{
	(void)uw;
	if (dirty_repeat)   /* (closed without applying: the repeat tried out goes back) */
		XkbSetAutoRepeatRate(ui_display(), XkbUseCoreKbd, was_delay, was_interval);
	ui_timer_cancel(blink_tick, NULL);
	if (dlg)
		ui_close(dlg);
	hotkeys_page_forget();
	sheet = NULL;
}

static int nearest(int want, int (*f)(int), int max)
{
	int best = 0;
	for (int v = 1; v <= max; v++)
		if (abs(f(v) - want) < abs(f(best) - want))
			best = v;
	return best;
}

static void speed_page(const Config *c, int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	was_delay = 660;
	was_interval = 40;
	XkbGetAutoRepeatRate(ui_display(), XkbUseCoreKbd, &was_delay, &was_interval);
	on(ui_add(uw, UI_GROUP, px, py, pw, 190, _("Character repeat")), P_SPEED);
	Widget *pic = on(ui_add(uw, UI_CUSTOM, px + 12, py + 24, 32, 32, ""), P_SPEED);
	pic->draw = draw_keyboard;
	/* (the sliders between their words, however long they are in the user's language) */
	int lw = 40, rw = 40;
	const char *lefts[] = {_("Long"), _("Slow")}, *rights[] = {_("Short"), _("Fast")};
	for (int i = 0; i < 2; i++) {
		int l = ui_text_w(lefts[i], 0) + 2, r = ui_text_w(rights[i], 0) + 2;
		lw = l > lw ? l : lw, rw = r > rw ? r : rw;
	}
	on(ui_add(uw, UI_LABEL, px + 56, py + 20, pw - 68, 16, _("Repeat delay:")), P_SPEED);
	on(ui_add(uw, UI_LABEL, px + 56, py + 44, lw, 16, lefts[0]), P_SPEED);
	delay_t = on(ui_add(uw, UI_TRACKBAR, px + 56 + lw, py + 38, pw - 70 - lw - rw, 28, ""), P_SPEED);
	on(ui_add(uw, UI_LABEL, px + pw - 10 - rw, py + 44, rw, 16, rights[0]), P_SPEED);
	on(ui_add(uw, UI_LABEL, px + 56, py + 74, pw - 68, 16, _("Repeat rate:")), P_SPEED);
	on(ui_add(uw, UI_LABEL, px + 56, py + 98, lw, 16, lefts[1]), P_SPEED);
	rate_t = on(ui_add(uw, UI_TRACKBAR, px + 56 + lw, py + 92, pw - 70 - lw - rw, 28, ""), P_SPEED);
	on(ui_add(uw, UI_LABEL, px + pw - 10 - rw, py + 98, rw, 16, rights[1]), P_SPEED);
	delay_t->min = rate_t->min = 0;
	delay_t->max = rate_t->max = 10;
	delay_t->step = rate_t->step = 1;
	delay_t->value = nearest(config_int(c, "keyboard", "repeat_delay", (int)was_delay), delay_ms, 10);
	rate_t->value = nearest(config_int(c, "keyboard", "repeat_rate", was_interval ? 1000 / (int)was_interval : 25), rate_hz, 10);
	delay_t->on_change = rate_t->on_change = repeat_moved;
	/* (two lines' room: in other languages the sentence is longer) */
	on(ui_add(uw, UI_LABEL, px + 12, py + 130, pw - 24, 30, _("Click here and hold down a key to test repeat rate:")), P_SPEED);
	on(ui_add(uw, UI_EDIT, px + 12, py + 163, pw - 24, 21, ""), P_SPEED);
	on(ui_add(uw, UI_GROUP, px, py + 202, pw, 70, _("Cursor blink rate")), P_SPEED);
	blink_view = on(ui_add(uw, UI_CUSTOM, px + 16, py + 226, 12, 24, ""), P_SPEED);
	blink_view->draw = draw_blink;
	on(ui_add(uw, UI_LABEL, px + 44, py + 232, 58, 16, _("None")), P_SPEED);
	blink_t = on(ui_add(uw, UI_TRACKBAR, px + 104, py + 226, pw - 118 - rw, 28, ""), P_SPEED);
	on(ui_add(uw, UI_LABEL, px + pw - 10 - rw, py + 232, rw, 16, rights[1]), P_SPEED);
	blink_t->min = 0;
	blink_t->max = 10;
	blink_t->step = 1;
	int b = config_int(c, "keyboard", "cursor_blink", 1060);
	blink_t->value = b <= 0 ? 0 : nearest(b, blink_ms, 10) ? nearest(b, blink_ms, 10) : 1;
	blink_t->on_change = blink_moved;
	blink_on = 1;
	if (blink_t->value)
		ui_timer(blink_ms(blink_t->value) / 2, blink_tick, NULL);
}

static void locales_page(const Config *c, int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	load_layouts(c, other_opts, sizeof other_opts);
	char current_opts[512];
	snprintf(current_opts, sizeof current_opts, "%s", other_opts);
	on(ui_add(uw, UI_GROUP, px, py, pw, 154, _("Installed input locales")), P_LOCALES);
	loc_list = on(ui_add(uw, UI_LIST, px + 10, py + 20, pw - 20, 92, ""), P_LOCALES);
	loc_list->view = UI_VIEW_DETAILS;
	loc_list->full_row = 1;
	loc_list->sort_col = -1;
	const char *const cols[] = {_("Keyboard layout"), _("Variant")};
	const int widths[] = {178, 166}, right[] = {0, 0};
	ui_list_columns(loc_list, cols, widths, right, 2);
	loc_list->on_change = loc_picked;
	loc_list->on_activate = layout_props;
	add_btn = on(ui_add(uw, UI_BUTTON, px + pw - 10 - 86 * 3 - 12, py + 121, 86, 23, _("Add...")), P_LOCALES);
	remove_btn = on(ui_add(uw, UI_BUTTON, px + pw - 10 - 86 * 2 - 6, py + 121, 86, 23, _("Remove")), P_LOCALES);
	props_btn = on(ui_add(uw, UI_BUTTON, px + pw - 10 - 86, py + 121, 86, 23, _("Properties...")), P_LOCALES);
	add_btn->on_change = add_layout;
	remove_btn->on_change = remove_layout;
	props_btn->on_change = layout_props;
	on(ui_add(uw, UI_GROUP, px, py + 160, pw, 101, _("Keys")), P_LOCALES);
	/* (the combos moved over where a label needs more room) */
	const char *kl[3] = {_("Switch layouts with:"), _("Caps Lock key:"), _("Compose key:")};
	int klw = 120;
	for (int i = 0; i < 3; i++)
		klw = ui_text_w(kl[i], 0) + 4 > klw ? ui_text_w(kl[i], 0) + 4 : klw;
	on(ui_add(uw, UI_LABEL, px + 10, py + 183, klw, 16, kl[0]), P_LOCALES);
	switch_c = on(ui_add(uw, UI_COMBO, px + 14 + klw, py + 179, pw - 24 - klw, 21, ""), P_LOCALES);
	on(ui_add(uw, UI_LABEL, px + 10, py + 209, klw, 16, kl[1]), P_LOCALES);
	caps_c = on(ui_add(uw, UI_COMBO, px + 14 + klw, py + 205, pw - 24 - klw, 21, ""), P_LOCALES);
	on(ui_add(uw, UI_LABEL, px + 10, py + 235, klw, 16, kl[2]), P_LOCALES);
	compose_c = on(ui_add(uw, UI_COMBO, px + 14 + klw, py + 231, pw - 24 - klw, 21, ""), P_LOCALES);
	fill_option(switch_c, &opt_switch, _("(none)"), current_opts);
	fill_option(caps_c, &opt_caps, _("Caps Lock (as usual)"), current_opts);
	fill_option(compose_c, &opt_compose, _("(none)"), current_opts);
	switch_c->on_change = caps_c->on_change = compose_c->on_change = option_chosen;
	{   /* (the options not in the three combos: kept as they are) */
		char keep[512] = "", tmp[512];
		size_t o = 0;
		snprintf(tmp, sizeof tmp, "%s", current_opts);
		for (char *save, *t = strtok_r(tmp, ",", &save); t; t = strtok_r(NULL, ",", &save))
			if (strncmp(t, "grp:", 4) && strncmp(t, "caps:", 5) && strncmp(t, "compose:", 8) && o < sizeof keep)
				o += (size_t)snprintf(keep + o, sizeof keep - o, "%s%s", o ? "," : "", t);
		snprintf(other_opts, sizeof other_opts, "%s", keep);
	}
	on(ui_add(uw, UI_GROUP, px, py + 267, pw, 90, _("Input method")), P_LOCALES);
	int bw = ui_text_w(_("Settings..."), 0) + 20 > 86 ? ui_text_w(_("Settings..."), 0) + 20 : 86;
	method_c = on(ui_add(uw, UI_COMBO, px + 10, py + 286, pw - 26 - bw, 21, ""), P_LOCALES);
	method_btn = on(ui_add(uw, UI_BUTTON, px + pw - 10 - bw, py + 285, bw, 23, _("Settings...")), P_LOCALES);
	method_note = on(ui_add(uw, UI_LABEL, px + 10, py + 312, pw - 20, 42, ""), P_LOCALES);
	method_c->on_change = method_chosen;
	method_btn->on_change = method_settings;
	method_fill(c);
	fill_locales(0);
}

static void hardware_page(int px, int py, int pw)
{
	UiWindow *uw = sheet->win;
	InputDev devs[INPUT_MAX];
	int n = input_devices(ui_display(), devs, INPUT_MAX), k = 0;
	on(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Devices:")), P_HARDWARE);
	Widget *l = on(ui_add(uw, UI_LIST, px, py + 20, pw, 200, ""), P_HARDWARE);
	l->view = UI_VIEW_DETAILS;
	l->full_row = 1;
	l->sort_col = -1;
	const char *const hcols[] = {_("Name"), _("Type")};
	const int hw[] = {260, 110}, hr[] = {0, 0};
	ui_list_columns(l, hcols, hw, hr, 2);
	char rows[INPUT_MAX][200];
	const char *items[INPUT_MAX], *icons[INPUT_MAX];
	for (int i = 0; i < n; i++)
		if (devs[i].keyboard) {
			snprintf(rows[k], sizeof rows[k], "%.150s\t%s", devs[i].name, _("Keyboard"));
			items[k] = rows[k];
			icons[k++] = "input-keyboard";
		}
	ui_set_items(l, items, k);
	ui_set_item_icons(l, icons, k);
	on(ui_add(uw, UI_LABEL, px, py + 230, pw, 46,
	          _("(Power buttons and video buses show up as keyboards too: they send keys, as the volume keys do.)")),
	   P_HARDWARE);
}

void keyboard_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	load_lists();
	const char *const tabs[] = {_("Speed"), _("Input Locales"), _("Hot Keys"), _("Hardware")};
	sheet = ui_sheet(_("Keyboard Properties"), tabs, 4, 400, 440, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-desktop-keyboard");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	dirty_repeat = dirty_blink = dirty_layouts = dirty_method = 0;
	speed_page(c, px, py, pw);
	locales_page(c, px, py, pw);
	hotkeys_page_add(sheet, P_HOTKEYS);
	hardware_page(px, py, pw);
	config_free(c);
	uw->focus = sheet->tabs;
	ui_show(uw);
}

void keyboard_hotkeys_open(void)
{
	keyboard_applet_open();
	if (sheet) {
		sheet->tabs->value = P_HOTKEYS;
		ui_redraw(sheet->win);
	}
}
