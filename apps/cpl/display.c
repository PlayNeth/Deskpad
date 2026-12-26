/* Display Properties: Background, Screen Saver, Appearance, Settings. Settings: the screen's
 * resolution (a slider that snaps to the modes the monitor has) and refresh rate, through xrandr;
 * a change that isn't confirmed within 15 seconds is undone. And each display's scaling: its DPI (XLibre's
 * "DPI" output property, set at once and again at each login by Deskpad: deskpad.conf [display] dpi.OUTPUT;
 * on X.Org, one for every display: [display] dpi), which programs scale their text and more to. */
#include "cpl.h"
#include "xrandr.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define REVERT_SECONDS 15

static Output outs[MAX_OUTPUTS];
static int nouts;

static UiSheet *sheet;
static Widget *monitor_pic, *out_combo, *main_check, *res_slider, *res_label, *rate_combo, *dpi_combo, *dpi_note;
static int dpi_now[MAX_OUTPUTS], dpi_want[MAX_OUTPUTS];   /* (each display's DPI: as it is, as chosen; 0: none) */
static int dpi_own;                                       /* (the scaling list's last entry, when it's none of the usual) */
static int per_display;                                   /* (the X server has the DPI property: XLibre) */
static const int dpis[] = {96, 120, 144, 168, 192, 240, 288};
#define NDPIS ((int)(sizeof dpis / sizeof *dpis))
static int sel_out;            /* the output shown (index into outs) */
static int main_out;           /* the main one, as it is or as chosen (-1: none is) */
static int mode_touched;       /* (a resolution or a rate was picked for it: only then does Apply set one) */

/* the confirmation after a change, and what to go back to */
static UiWindow *confirm;
static Widget *confirm_label;
static int countdown;
static struct { char name[64], mode[48]; double rate; } before;

/* ---- xrandr ---- */

static void query(void)
{
	nouts = xrandr_query(outs, MAX_OUTPUTS);
}

static int main_now(void)
{
	for (int i = 0; i < nouts; i++)
		if (outs[i].primary)
			return i;
	return -1;
}

static int set_mode(const char *name, const char *mode, double rate)
{
	if (!xrandr_safe_name(name) || !xrandr_safe_name(mode))
		return -1;
	char cmd[256];
	if (rate > 0)
		snprintf(cmd, sizeof cmd, "xrandr --output %s --mode %s --rate %.2f", name, mode, rate);
	else
		snprintf(cmd, sizeof cmd, "xrandr --output %s --mode %s", name, mode);
	return system(cmd);
}

/* what's on the screen now, kept for the next login (Deskpad sets it again then) */
static void save_mode(const char *output)
{
	for (int i = 0; i < nouts; i++) {
		if (strcmp(outs[i].name, output) || !*outs[i].cur_mode)
			continue;
		char path[1024], key[96], v[96];
		Config *c = cpl_deskpad_config(path, sizeof path);
		snprintf(key, sizeof key, "mode.%s", output);
		snprintf(v, sizeof v, "%s@%.2f", outs[i].cur_mode, outs[i].cur_rate);
		config_set(c, "display", key, v);
		config_save(c, path);
		config_free(c);
	}
}

/* ---- the Settings page ---- */

/* ---- scaling (DPI) ---- */

static Atom dpi_atom(void)
{
	return XInternAtom(ui_display(), "DPI", False);
}

/* an output's RandR id, by name (None: not found) */
static RROutput output_id(const char *name)
{
	Display *d = ui_display();
	RROutput id = None;
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(d, DefaultRootWindow(d));
	for (int i = 0; res && i < res->noutput && !id; i++) {
		XRROutputInfo *info = XRRGetOutputInfo(d, res, res->outputs[i]);
		if (info && !strcmp(info->name, name))
			id = res->outputs[i];
		if (info)
			XRRFreeOutputInfo(info);
	}
	if (res)
		XRRFreeScreenResources(res);
	return id;
}

static int read_dpi(const char *name)
{
	RROutput o = output_id(name);
	Atom type;
	int fmt, v = 0;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (o && XRRGetOutputProperty(ui_display(), o, dpi_atom(), 0, 1, False, False, AnyPropertyType, &type, &fmt, &n,
	                              &after, &data) == Success && data && n == 1 && fmt == 32 && type == XA_INTEGER)
		v = (int)*(long *)data;
	if (data)
		XFree(data);
	return v;
}

static void read_dpis(void)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int global = config_int(c, "display", "dpi", 96);
	config_free(c);
	per_display = 0;
	for (int i = 0; i < nouts; i++) {
		dpi_now[i] = read_dpi(outs[i].name);
		per_display |= dpi_now[i] > 0;
	}
	for (int i = 0; i < nouts; i++) {
		if (!per_display)   /* (X.Org: the one setting, the same on each) */
			dpi_now[i] = global >= 48 && global <= 960 ? global : 96;
		dpi_want[i] = dpi_now[i];
	}
}

/* the scaling list: the usual steps, and the display's own when it's another */
static void show_dpi(void)
{
	static char labels[NDPIS + 1][48];
	const char *items[NDPIS + 1];
	int n = 0, pick = -1, want = nouts ? dpi_want[sel_out] : 96;
	for (int i = 0; i < NDPIS; i++) {
		snprintf(labels[n], sizeof labels[0], _("%d%% (%d DPI)"), dpis[i] * 100 / 96, dpis[i]);
		if (dpis[i] == want)
			pick = n;
		items[n] = labels[n];
		n++;
	}
	if (pick < 0) {
		snprintf(labels[n], sizeof labels[0], _("%d%% (%d DPI)"), want * 100 / 96, want);
		items[n] = labels[n];
		pick = n++;
		dpi_own = want;
	}
	ui_set_items(dpi_combo, items, n);
	dpi_combo->value = pick;
	dpi_combo->disabled = !nouts;
}

static void dpi_chosen(Widget *wd)
{
	if (!nouts)
		return;
	int v = wd->value >= 0 && wd->value < NDPIS ? dpis[wd->value] : dpi_own;
	if (per_display)
		dpi_want[sel_out] = v;
	else
		for (int i = 0; i < nouts; i++)   /* (one for every display) */
			dpi_want[i] = v;
	ui_sheet_changed(sheet);
	ui_redraw(wd->win);
}

static void apply_dpi(void)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int saved = 0;
	for (int i = 0; i < nouts; i++) {
		if (dpi_want[i] == dpi_now[i])
			continue;
		if (per_display) {   /* (on the display now, and again at each login) */
			RROutput o = output_id(outs[i].name);
			long v = dpi_want[i];
			if (o)
				XRRChangeOutputProperty(ui_display(), o, dpi_atom(), XA_INTEGER, 32, PropModeReplace,
				                        (unsigned char *)&v, 1);
			char key[96];
			snprintf(key, sizeof key, "dpi.%.80s", outs[i].name);
			config_set_int(c, "display", key, dpi_want[i]);
		} else
			config_set_int(c, "display", "dpi", dpi_want[i]);
		dpi_now[i] = dpi_want[i];
		saved = 1;
	}
	if (saved) {
		config_save(c, path);
		XFlush(ui_display());
		ui_deskpad_command("reload");   /* (X.Org: Deskpad gives programs the new one) */
	}
	config_free(c);
}

static void list_outputs(void);
static void show_output(void);

/* the main one: the taskbar's; now, and again at each login */
static void apply_main(void)
{
	if (main_out < 0 || main_out == main_now() || !xrandr_safe_name(outs[main_out].name))
		return;
	char cmd[128], path[1024];
	snprintf(cmd, sizeof cmd, "xrandr --output %s --primary", outs[main_out].name);
	if (system(cmd) != 0) {
		main_out = main_now();
		ui_message(_("Display Properties"), _("The main display couldn't be changed."));
	} else {
		for (int i = 0; i < nouts; i++)
			outs[i].primary = i == main_out;
		Config *c = cpl_deskpad_config(path, sizeof path);
		config_set(c, "display", "main", outs[main_out].name);
		config_save(c, path);
		config_free(c);
	}
	if (sheet) {
		list_outputs();
		show_output();
		ui_redraw(sheet->win);
	}
}

static Output *cur(void)
{
	return nouts ? &outs[sel_out] : NULL;
}

static void list_outputs(void)
{
	const char *names[MAX_OUTPUTS];
	char labels[MAX_OUTPUTS][64];
	for (int i = 0; i < nouts; i++) {
		snprintf(labels[i], sizeof labels[i], "%.40s%s", outs[i].name, outs[i].primary ? _(" (main screen)") : "");
		names[i] = labels[i];
	}
	ui_set_items(out_combo, names, nouts);
	out_combo->value = nouts ? sel_out : -1;
}

static void show_rates(void)
{
	Output *o = cur();
	if (!o || !o->nmodes) {
		ui_set_items(rate_combo, NULL, 0);
		return;
	}
	Mode *m = &o->modes[res_slider->value];
	const char *names[MAX_RATES];
	char buf[MAX_RATES][32];
	int pick = 0;
	for (int i = 0; i < m->nrates; i++) {
		double r = m->rates[i], frac = r - (int)(r + 0.5);
		/* whole rates as "60 Hertz"; others exactly ("59.94 Hertz"), so neighbours can be told apart */
		char num[24];
		snprintf(buf[i], sizeof buf[i], _("%s Hertz"), i18n_number(num, sizeof num, r, frac > -0.005 && frac < 0.005 ? 0 : 2));
		names[i] = buf[i];
		if (m->w == o->cur_w && m->h == o->cur_h && m->rates[i] > o->cur_rate - 0.005 && m->rates[i] < o->cur_rate + 0.005)
			pick = i;
	}
	ui_set_items(rate_combo, names, m->nrates);
	rate_combo->value = m->nrates ? pick : -1;
}

static void show_size_label(void)
{
	Output *o = cur();
	char t[64] = "";
	if (o && o->nmodes)
		snprintf(t, sizeof t, _("%d by %d pixels"), o->modes[res_slider->value].w, o->modes[res_slider->value].h);
	int tw = font_width(ui_font(0), t, -1);
	res_label->x = res_slider->x + (res_slider->w - tw) / 2;   /* (centred under the slider, as Windows had it) */
	ui_set_text(res_label, t);
}

static void show_output(void)
{
	Output *o = cur();
	if (!o)
		return;
	mode_touched = 0;
	res_slider->min = 0;
	res_slider->max = o->nmodes > 1 ? o->nmodes - 1 : 1;
	res_slider->step = 1;
	res_slider->value = 0;
	for (int i = 0; i < o->nmodes; i++)
		if (o->modes[i].w == o->cur_w && o->modes[i].h == o->cur_h)
			res_slider->value = i;
	/* (a connected screen that's switched off: turning it on belongs with the layout, later) */
	res_slider->disabled = o->nmodes < 2 || !o->active;
	rate_combo->disabled = !o->active;
	main_check->value = sel_out == main_out;
	main_check->disabled = !o->active || sel_out == main_now();   /* (the one there is stays till another's chosen) */
	show_size_label();
	show_rates();
	show_dpi();
}

/* the displays' modes read again (Advanced added one, or took one away): what was picked here and not applied stays picked */
void display_modes_changed(void)
{
	static Output now[MAX_OUTPUTS];
	Output *o = cur();
	if (!sheet || !o || confirm)
		return;
	int w = 0, h = 0, touched = mode_touched && o->nmodes, n = xrandr_query(now, MAX_OUTPUTS);
	double rate = 0;
	if (touched) {
		const Mode *m = &o->modes[res_slider->value];
		w = m->w, h = m->h;
		rate = rate_combo->value >= 0 && rate_combo->value < m->nrates ? m->rates[rate_combo->value] : 0;
	}
	for (int i = 0; i < nouts; i++)
		for (int k = 0; k < n; k++)
			if (!strcmp(outs[i].name, now[k].name))
				outs[i] = now[k];
	show_output();
	for (int i = 0; touched && i < o->nmodes; i++)
		if (o->modes[i].w == w && o->modes[i].h == h) {
			mode_touched = 1;
			res_slider->value = i;
			show_size_label();
			show_rates();
			for (int k = 0; k < o->modes[i].nrates; k++)
				if (o->modes[i].rates[k] > rate - 0.005 && o->modes[i].rates[k] < rate + 0.005)
					rate_combo->value = k;
		}
	ui_redraw(sheet->win);
}

static void res_moved(Widget *wd)
{
	mode_touched = 1;
	show_size_label();
	show_rates();
	ui_sheet_changed(sheet);
	ui_redraw(wd->win);
}

static void rate_chosen(Widget *wd)
{
	mode_touched = 1;
	ui_sheet_changed(sheet);
	ui_redraw(wd->win);
}

static void main_chosen(Widget *wd)
{
	main_out = wd->value ? sel_out : main_now();
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
}

static void out_chosen(Widget *wd)
{
	sel_out = wd->value < 0 ? 0 : wd->value;
	show_output();
	ui_redraw(wd->win);
}

/* a monitor with the chosen size's proportions on its screen (the taskbar's on the main one) */
static void draw_monitor(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int sx, sy, sw, sh;
	monitor_case(wd, s, &sx, &sy, &sw, &sh);
	fill(pm, sx, sy, sw, sh, C_DESKTOP);
	Output *o = cur();
	if (o && o->nmodes) {   /* the desktop at that resolution: a taskbar, a window, their sizes to scale */
		Mode *m = &o->modes[res_slider->value];
		int tb = sh * 28 / (m->h > 0 ? m->h : 768);
		if (tb < 3)
			tb = 3;
		if (nouts < 2 || main_out < 0 || main_out == sel_out) {
			fill(pm, sx, sy + sh - tb, sw, tb, C_FACE);
			line(pm, sx, sy + sh - tb, sx + sw - 1, sy + sh - tb, C_HILIGHT);
		} else
			tb = 0;
		int ww = sw * 420 / (m->w > 0 ? m->w : 1024), wh = sh * 300 / (m->h > 0 ? m->h : 768);
		if (ww > sw - 12)   /* (a 420 x 300 window is bigger than a 320 x 200 screen: it fills it, on the screen) */
			ww = sw - 12;
		if (wh > sh - tb - 12)
			wh = sh - tb - 12;
		if (ww > 0 && wh > 0) {
			fill(pm, sx + 6, sy + 6, ww, wh, C_FACE);
			fill(pm, sx + 6, sy + 6, ww, wh > 8 ? 3 : 1, C_ACTIVE1);
		}
	}
}

/* ---- keep or undo ---- */

static void revert_tick(void *arg);

static void keep(Widget *wd)
{
	ui_timer_cancel(revert_tick, NULL);
	UiWindow *uw = confirm;
	confirm = NULL;
	ui_close(uw);
	query();
	save_mode(before.name);
	if (sheet) {   /* (OK may have closed the sheet already: its widgets are gone then) */
		show_output();
		ui_redraw(sheet->win);
	}
	(void)wd;
}

static void undo(Widget *wd)
{
	ui_timer_cancel(revert_tick, NULL);
	set_mode(before.name, before.mode, before.rate);
	if (confirm) {
		UiWindow *uw = confirm;
		confirm = NULL;
		ui_close(uw);
	}
	query();
	if (sheet) {
		show_output();
		ui_sheet_changed(sheet);   /* (what's chosen differs from the screen again) */
		ui_redraw(sheet->win);
	}
	(void)wd;
}

static void confirm_text(void)
{
	char t[160];
	snprintf(t, sizeof t, _("Your screen settings have changed. Do you want to keep them?\n\n"
	                      "Going back to the old settings in %d seconds."), countdown);
	ui_set_text(confirm_label, t);
	ui_redraw(confirm);
}

static void revert_tick(void *arg)
{
	(void)arg;
	if (!confirm)
		return;
	if (--countdown <= 0) {
		undo(NULL);   /* (no answer: maybe nothing can be seen; go back) */
		return;
	}
	confirm_text();
	ui_timer(1000, revert_tick, NULL);
}

static void confirm_closed(UiWindow *uw)
{
	(void)uw;
	undo(NULL);   /* (closing it is "no") */
}

static void ask_keep(void)
{
	confirm = ui_window(_("Monitor Settings"), 380, 128, 1);
	if (!confirm) {
		undo(NULL);
		return;
	}
	ui_window_icon_named(confirm, "preferences-desktop-display");
	confirm->on_close = confirm_closed;
	Widget *ic = ui_add(confirm, UI_ICON, 14, 14, 32, 32, "");
	ic->draw = NULL;
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-question");
	confirm_label = ui_add(confirm, UI_LABEL, 56, 16, 310, 60, "");
	Widget *yes = ui_add(confirm, UI_BUTTON, 380 / 2 - 80, 128 - 36, 75, 23, _("Yes"));
	Widget *no = ui_add(confirm, UI_BUTTON, 380 / 2 + 5, 128 - 36, 75, 23, _("No"));
	yes->on_change = keep;
	no->on_change = undo;
	no->is_default = 1;   /* (Enter keeps the old settings: the safe answer if the screen is unreadable) */
	no->is_cancel = 1;
	countdown = REVERT_SECONDS;
	confirm_text();
	confirm->focus = no;
	ui_show(confirm);
	ui_timer(1000, revert_tick, NULL);
}

/* ---------- Appearance: the look of GTK programs (and through GTK, Qt ones), the icons, the pointers ----------
 * Deskpad hands these to programs (XSETTINGS; the pointers every other way too: src/pointers.c). Choices: every
 * theme found in the usual places, and "(as set in GTK's settings)" to leave it to settings.ini. (The pointers'
 * size, and what a theme's pointers look like: the Mouse's Pointers tab.)
 * Deskpad's icons are two themes, but one in the list: the check box beside it says which. */

#define MODERN_ICONS "deskpad"
#define CLASSIC_ICONS "deskpad-classic"   /* (pixel by pixel, as Windows 2000's) */

static Theme gtk_themes[MAX_THEMES], icon_themes[MAX_THEMES], pointer_themes[MAX_THEMES];
static int ngtk, nicons, npointers;
static int have_classic;   /* (its theme is installed) */
static Widget *gtk_combo, *icon_combo, *classic_check, *pointer_combo, *adw_check, *css_note, *css_off;
static int appearance_changed;

static const char *icons_chosen(void)   /* (the list's, "": GTK's settings') */
{
	return icon_combo->value > 0 ? icon_themes[icon_combo->value - 1].name : "";
}

static void appearance_chosen(Widget *wd)
{
	if (wd == icon_combo) {   /* (only Deskpad's own have a classic version) */
		classic_check->disabled = !have_classic || strcmp(icons_chosen(), MODERN_ICONS) != 0;
		ui_redraw(sheet->win);
	}
	appearance_changed = 1;
	ui_sheet_changed(sheet);
}

/* The login screen's icons follow Classic icons: it runs before anyone has logged on, so it reads the system's
   greeter.conf, which only root writes (deskpad-greeter-helper, through pkexec: the password is asked for). Nothing
   is done where the login screen isn't Deskpad's, or already has these. */
#define GREETER_HELPER DESKPAD_LIBDIR "/deskpad-greeter-helper"
#define GREETER_CONF SYSCONFDIR "/deskpad/greeter.conf"

static void greeter_icons_done(int code, const char *out, void *arg)
{
	(void)arg;
	if (code == 0 || code == 126 || code == 127)   /* (done; or pkexec's: the password dialog dismissed, no pkexec) */
		return;
	char msg[700];
	snprintf(msg, sizeof msg, _("The login screen's icons couldn't be changed.\n\n%s"), out);
	ui_message(_("Display Properties"), msg);
}

static int greeter_classic = -1;   /* (what Classic icons was when the page was made, or last applied) */

static void greeter_icons(int classic)
{
	if (classic == greeter_classic)   /* (only when it's the box that was changed: no password for another setting) */
		return;
	greeter_classic = classic;
	if (access(GREETER_HELPER, X_OK) != 0 || access(GREETER_CONF, R_OK) != 0)
		return;
	Config *g = config_load(GREETER_CONF);
	int was = !strcmp(config_get(g, "greeter", "icons", "smooth"), "classic");
	config_free(g);
	if (was == classic)
		return;
	char *argv[] = {"pkexec", GREETER_HELPER, "icons", classic ? "classic" : "smooth", NULL};
	sys_run_bg(argv, greeter_icons_done, NULL);
}

static void apply_appearance(void)
{
	if (!appearance_changed)
		return;
	appearance_changed = 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "appearance", "gtk_theme", gtk_combo->value > 0 ? gtk_themes[gtk_combo->value - 1].name : "");
	int classic = classic_check->value && !classic_check->disabled;
	config_set(c, "appearance", "icon_theme", classic ? CLASSIC_ICONS : icons_chosen());
	config_set(c, "appearance", "cursor_theme",
	           pointer_combo->value > 0 ? pointer_themes[pointer_combo->value - 1].name : "");
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok) {
		ui_message(_("Display Properties"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	if (adw_check->value != adwaita_colours_on() && adwaita_colours_set(adw_check->value) != 0)
		ui_message(_("Display Properties"), _("libadwaita's colors couldn't be changed.\nCheck that ~/.config/gtk-4.0 "
		                                      "can be written to."));
	looks_write_files();   /* (the toolkits' own files too: for programs started without Deskpad's settings) */
	ui_deskpad_command("reload");
	if (!classic_check->disabled)
		greeter_icons(classic);
}

/* a gtk.css of the user's own over every theme: said, with a way to turn it off */
static void css_check(void)
{
	if (!sheet)
		return;   /* (Display Properties closed meanwhile) */
	char a[1100], b[1100], t[2400];
	int k3 = looks_user_css(0, a, sizeof a), k4 = looks_user_css(1, b, sizeof b);
	css_note->hidden = css_off->hidden = !k3 && !k4;
	if (k3 || k4) {
		char files[2300];
		snprintf(files, sizeof files, "%s%s%s", k3 ? a : "", k3 && k4 ? _(" and ") : "", k4 ? b : "");
		snprintf(t, sizeof t, _("%s changes the look of every GTK program, whatever theme is chosen here."), files);
		ui_set_text(css_note, t);
	}
	ui_redraw(sheet->win);
}

static void css_off_clicked(Widget *wd)
{
	(void)wd;
	if (!looks_user_css_off())
		ui_message(_("Display Properties"), _("There was nothing to turn off."));
	else
		ui_message(_("Display Properties"), _("Renamed, nothing deleted (they end in .deskpad-off now). Programs that "
		                                      "are open take it when they're started again."));
	adw_check->value = adwaita_colours_on();
	css_check();
}

static void fonts_clicked(Widget *wd)
{
	(void)wd;
	looks_dialog(sheet->win, NULL);
}

static void advanced_clicked(Widget *wd)
{
	(void)wd;
	winfonts_dialog(sheet->win);
}

static void check_clicked(Widget *wd)
{
	(void)wd;
	appcheck_run(sheet->win, css_check);   /* (a fix there may turn one off) */
}

static int button_w(const char *t, int min)   /* (its words and a margin, but no narrower than Windows made it) */
{
	int w = ui_text_w(t, 0) + 20;
	return w < min ? min : w;
}

#define APPEARANCE_INTRO _("How programs look: GTK programs draw themselves with the theme chosen here, and Qt programs " \
                           "follow GTK's. Deskpad's own windows look like Windows 2000; their fonts are under Advanced.")
#define APPEARANCE_ADW _("Use deskpad-gtk's colors in GNOME's libadwaita programs")

static int appearance_more(int pw)   /* (what its wrapped lines add to the page's height) */
{
	int ih = ui_label_h(APPEARANCE_INTRO, pw);
	return (ih > 44 ? ih - 44 : 0) + ui_check_h(APPEARANCE_ADW, pw) - 18;
}

static void appearance_page(UiWindow *uw, int px, int py, int pw, int ph)
{
	ngtk = themes_scan(THEME_GTK, gtk_themes, MAX_THEMES);
	nicons = themes_scan(THEME_ICONS, icon_themes, MAX_THEMES);
	have_classic = themes_drop(icon_themes, &nicons, CLASSIC_ICONS);
	npointers = themes_scan(THEME_CURSORS, pointer_themes, MAX_THEMES);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	Widget *w[16];
	int n = 0;
	int ih = ui_label_h(APPEARANCE_INTRO, pw), ch = ui_check_h(APPEARANCE_ADW, pw);
	ih = ih < 44 ? 44 : ih;
	w[n++] = ui_add(uw, UI_LABEL, px, py + 4, pw, ih, APPEARANCE_INTRO);
	py += ih - 44;   /* (the rest below it, however many lines it took) */
	w[n++] = ui_add(uw, UI_LABEL, px, py + 60, pw, 16, _("Windows and buttons:"));
	w[n++] = gtk_combo = ui_add(uw, UI_COMBO, px, py + 78, pw, 21, "");
	themes_fill(gtk_combo, gtk_themes, &ngtk, config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	w[n++] = ui_add(uw, UI_LABEL, px, py + 110, pw, 16, _("Icons:"));
	const char *kl = _("Classic icons"), *icons = config_get(c, "appearance", "icon_theme", MODERN_ICONS);
	int kw = ui_text_w(kl, 0) + 24, classic = have_classic && !strcmp(icons, CLASSIC_ICONS);
	w[n++] = icon_combo = ui_add(uw, UI_COMBO, px, py + 128, pw - kw - 10, 21, "");
	themes_fill(icon_combo, icon_themes, &nicons, classic ? MODERN_ICONS : icons);
	w[n++] = classic_check = ui_add(uw, UI_CHECK, px + pw - kw, py + 130, kw, 18, kl);
	classic_check->value = classic;
	classic_check->disabled = !have_classic || strcmp(icons_chosen(), MODERN_ICONS) != 0;
	greeter_classic = classic_check->value && !classic_check->disabled;
	w[n++] = ui_add(uw, UI_LABEL, px, py + 160, pw, 16, _("Mouse pointers:"));
	w[n++] = pointer_combo = ui_add(uw, UI_COMBO, px, py + 178, pw, 21, "");
	themes_fill(pointer_combo, pointer_themes, &npointers, config_get(c, "appearance", "cursor_theme", "deskpad"));
	w[n++] = adw_check = ui_add(uw, UI_CHECK, px, py + 210, pw, ch, APPEARANCE_ADW);
	py += ch - 18;
	adw_check->value = adwaita_colours_on();
	adw_check->disabled = !adw_check->value && !adwaita_colours_available();
	w[n++] = ui_add(uw, UI_LABEL, px, py + 236, pw, 30,
	                _("Programs already open may keep the old look until they are started again."));
	const char *off = _("Turn It Off");
	int ow = ui_text_w(off, 0) + 20;
	ow = ow < 75 ? 75 : ow;
	w[n++] = css_note = ui_add(uw, UI_LABEL, px, py + 272, pw - ow - 8, 44, "");
	css_note->clip = 1;
	w[n++] = css_off = ui_add(uw, UI_BUTTON, px + pw - ow, py + 274, ow, 23, off);
	css_off->on_change = css_off_clicked;
	py -= appearance_more(pw);   /* (the buttons at the page's foot, which grew as much) */
	const char *fl = _("Fonts and Effects..."), *cl = _("Check a Program...");
	int fw = button_w(fl, 100), cw = button_w(cl, 100);
	Widget *b = ui_add(uw, UI_BUTTON, px + pw - fw, py + ph - 24, fw, 23, fl);
	b->on_change = fonts_clicked;
	w[n++] = b;
	b = ui_add(uw, UI_BUTTON, px + pw - fw - 6 - cw, py + ph - 24, cw, 23, cl);
	b->on_change = check_clicked;
	w[n++] = b;
	const char *al = _("Advanced...");   /* (Deskpad's own windows' fonts) */
	int aw = button_w(al, 75);
	b = ui_add(uw, UI_BUTTON, px, py + ph - 24, aw, 23, al);
	b->on_change = advanced_clicked;
	w[n++] = b;
	config_free(c);
	gtk_combo->on_change = icon_combo->on_change = classic_check->on_change = appearance_chosen;
	pointer_combo->on_change = adw_check->on_change = appearance_chosen;
	for (int i = 0; i < n; i++)
		ui_on_page(w[i], sheet->tabs, 2);
	appearance_changed = 0;
	css_check();
}

static void apply(UiWindow *uw)
{
	apply_appearance();
	background_apply();
	screensaver_apply();
	effects_apply();
	apply_dpi();
	apply_main();
	Output *o = cur();
	if (!o || !o->nmodes || !mode_touched || confirm)   /* (one change at a time: the last one is still being asked about) */
		return;
	Mode *m = &o->modes[res_slider->value];
	double rate = rate_combo->value >= 0 && rate_combo->value < m->nrates ? m->rates[rate_combo->value] : 0;
	if (m->w == o->cur_w && m->h == o->cur_h && rate > o->cur_rate - 0.005 && rate < o->cur_rate + 0.005)
		return;   /* (nothing to change) */
	snprintf(before.name, sizeof before.name, "%s", o->name);
	snprintf(before.mode, sizeof before.mode, "%s", o->cur_mode);
	before.rate = o->cur_rate;
	int ri = rate_combo->value >= 0 && rate_combo->value < m->nrates ? rate_combo->value : 0;
	if (set_mode(o->name, m->nrates ? m->names[ri] : "", rate) != 0) {
		ui_message(_("Display Properties"), _("The screen couldn't be changed to that resolution."));
		return;
	}
	ask_keep();
	(void)uw;
}

static void forget(UiWindow *uw)
{
	desktop_pages_forget();
	sheet = NULL;
	(void)uw;
}

static void advanced(Widget *wd)
{
	(void)wd;
	advdisplay_open();
}

void display_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Background"), _("Screen Saver"), _("Appearance"), _("Effects"), _("Settings")};
	/* (wider where Appearance's three buttons need it, taller where Appearance's or Screen Saver's lines wrap) */
	int sw = 30 + button_w(_("Advanced..."), 75) + 6 + button_w(_("Check a Program..."), 100) + 6 +
	         button_w(_("Fonts and Effects..."), 100);
	sw = sw < 400 ? 400 : sw;
	int grow = appearance_more(sw - 30), ss_more = screensaver_page_more(sw - 30);
	grow = grow > ss_more ? grow : ss_more;
	sheet = ui_sheet(_("Display Properties"), tabs, 5, sw, 440 + grow, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-desktop-display");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	sheet->tabs->value = 0;

	appearance_page(uw, px, py, pw, ph);
	background_page_add(sheet, 0);
	screensaver_page_add(sheet, 1);
	effects_page_add(sheet, 3);

	query();
	main_out = main_now();
	sel_out = main_out < 0 ? 0 : main_out;
	monitor_pic = ui_add(uw, UI_CUSTOM, px, py + 4, pw, 126, "");
	monitor_pic->draw = draw_monitor;
	Widget *dl = ui_add(uw, UI_LABEL, px, py + 142, ui_text_w(_("Display:"), 0) + 8, 16, _("Display:"));
	out_combo = ui_add(uw, UI_COMBO, px, py + 158, pw, 21, "");
	list_outputs();
	out_combo->disabled = nouts < 2;
	out_combo->on_change = out_chosen;
	const char *mt = _("Main screen, with the taskbar");
	int mcw = ui_text_w(mt, 0) + 24;
	mcw = mcw > pw - dl->w - 8 ? pw - dl->w - 8 : mcw;
	main_check = ui_add(uw, UI_CHECK, px + pw - mcw, py + 139, mcw, 18, mt);
	main_check->hidden = nouts < 2;
	main_check->on_change = main_chosen;

	int gw = (pw - 8) / 2;
	Widget *g1 = ui_add(uw, UI_GROUP, px, py + 190, gw, 84, _("Screen area"));
	/* (the slider between the two words, however long they are in the user's language) */
	int lw = font_width(ui_font(0), _("Less"), -1) + 2, mw = font_width(ui_font(0), _("More"), -1) + 2;
	if (lw < 26)
		lw = 26;
	if (mw < 26)
		mw = 26;
	Widget *less = ui_add(uw, UI_LABEL, px + 10, py + 212, lw, 16, _("Less"));
	Widget *more = ui_add(uw, UI_LABEL, px + gw - 10 - mw, py + 212, mw, 16, _("More"));
	res_slider = ui_add(uw, UI_TRACKBAR, px + 14 + lw, py + 208, gw - 28 - lw - mw, 28, "");
	res_slider->on_change = res_moved;
	res_label = ui_add(uw, UI_LABEL, px + 10, py + 246, gw - 20, 16, "");
	Widget *g2 = ui_add(uw, UI_GROUP, px + gw + 8, py + 190, gw, 84, _("Refresh rate"));
	rate_combo = ui_add(uw, UI_COMBO, px + gw + 18, py + 212, gw - 20, 21, "");
	rate_combo->on_change = rate_chosen;
	read_dpis();
	/* (X.Org with more than one display: the one setting for them all, said where it's chosen, the display picked
	   above being no matter to it) */
	const char *sl = !per_display && nouts > 1 ? _("Scaling (all displays):") : _("Scaling:");
	int slw = font_width(ui_font(0), sl, -1) + 8, cw = pw - slw < 170 ? pw - slw : 170;
	Widget *dpi_l = ui_add(uw, UI_LABEL, px, py + 289, slw, 16, sl);
	dpi_combo = ui_add(uw, UI_COMBO, px + slw, py + 286, cw, 21, "");
	dpi_combo->on_change = dpi_chosen;
	/* (beside the Advanced button, not under it: as many lines as the language needs) */
	int aw = button_w(_("Advanced..."), 80);
	dpi_note = ui_add(uw, UI_LABEL, px, py + 314, pw - aw - 10, ph - 314,
	                  per_display ? _("Programs that scale to each display use this one's; the others use the main "
	                                  "screen's. Open programs may need restarting.")
	                              : _("For every display (this X server has no setting for each). Open programs may "
	                                  "need restarting."));
	Widget *adv = ui_add(uw, UI_BUTTON, px + pw - aw, py + ph - 24, aw, 23, _("Advanced..."));
	adv->on_change = advanced;
	Widget *page3[] = {monitor_pic, dl, out_combo, main_check, g1, less, more, res_slider, res_label, g2, rate_combo, dpi_l, dpi_combo,
	                   dpi_note, adv};
	for (size_t i = 0; i < sizeof page3 / sizeof *page3; i++)
		ui_on_page(page3[i], sheet->tabs, 4);
	if (!nouts) {
		Widget *none = ui_add(uw, UI_LABEL, px, py + 286, pw, 30, _("No screen settings could be read (is xrandr installed?)."));
		ui_on_page(none, sheet->tabs, 4);
		res_slider->disabled = rate_combo->disabled = 1;
	} else
		show_output();
	uw->focus = res_slider;
	ui_show(uw);
}
