/* Taskbar and Start Menu Properties: Deskpad's own settings (deskpad.conf), applied live through
 * `deskpadctl reload`. Tabs: General (taskbar), Advanced (Start menu, moving windows), Windows (title bars). */
#include "cpl.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static UiSheet *sheet;
static Widget *preview, *on_top, *auto_hide, *multi_mon, *edge_c, *desk_c, *quick, *clock_, *clock24, *seconds, *weeks,
              *show_run, *show_logoff, *frame_gtk, *nf_list, *nf_edit, *nf_add, *nf_remove,
              *style_icons, *style_labels, *snap, *alt_drag, *remember, *mid_close;
static Widget *rule_list, *rule_cls, *rule_nf, *rule_above, *rule_desk, *rule_add, *rule_rm;
static char *no_frame[128];   /* the classes in ~/.config/deskpad/no-frame */
static int nno_frame, no_frame_dirty;

#define MAX_RULES 128   /* (as many as Deskpad reads: src/rules.c) */
/* (no_frame and above: -1 not said; desktop: 0 not said, -1 all; monitor: 0 not said, kept as the file has it) */
typedef struct { char cls[64]; int no_frame, above, desktop, monitor; } RuleEntry;
static RuleEntry rules[MAX_RULES];
static int nrules, rules_dirty;   /* (the two files are written only when they're changed here) */

/* a little desktop: a window, the taskbar as set, the window over it if the taskbar may be covered */
static void draw_preview(Widget *wd, Surface *s)
{
	Pixmap pm = s->pm;
	int x = wd->x, y = wd->y, w = wd->w, h = wd->h;
	fill(pm, x, y, w, h, C_DESKTOP);
	bevel(pm, x, y, w, h, BEVEL_SUNKEN);
	int tb_h = 22, tb_y = y + h - 2 - tb_h, bx = x + 2, bw = w - 4;
	/* the taskbar */
	fill(pm, bx, tb_y, bw, tb_h, C_FACE);
	line(pm, bx, tb_y, bx + bw - 1, tb_y, C_HILIGHT);
	BFont *f = ui_font(0), *b = ui_font(1);
	int cy = tb_y + tb_h / 2 + 1;
	int start_w = 18 + font_width(b, _("Start"), -1) + 5;   /* (Start: as wide as its caption needs) */
	if (start_w < 46)
		start_w = 46;
	bevel(pm, bx + 2, tb_y + 3, start_w, tb_h - 5, BEVEL_RAISED);
	fill(pm, bx + 6, tb_y + 7, 9, 9, (RGB){255, 230, 110});
	font_draw(b, s, bx + 18, cy - font_height(b) / 2 + font_ascent(b), C_TEXT, _("Start"), -1);
	int px = bx + start_w + 6;
	static const RGB c[3] = {{0, 150, 60}, {0, 90, 200}, {220, 80, 30}};
	if (style_icons->value) {   /* modern: three program buttons, the first running (pressed: active) */
		for (int i = 0; i < 3; i++) {
			int gx = px + 4 + i * 26;
			if (i == 0) {
				dither(pm, gx, tb_y + 3, 24, tb_h - 5);
				bevel(pm, gx, tb_y + 3, 24, tb_h - 5, BEVEL_PRESSED);
			}
			fill(pm, gx + 7 + (i == 0), tb_y + 6 + (i == 0), 11, 11, c[i]);
		}
	} else {
		if (quick->value) {   /* Quick Launch: three little icons */
			for (int i = 0; i < 3; i++)
				fill(pm, px + 4 + i * 16, tb_y + 6, 11, 11, c[i]);
			px += 52;
		}
		bevel(pm, px + 2, tb_y + 3, 110, tb_h - 5, BEVEL_PRESSED);
		dither(pm, px + 4, tb_y + 5, 106, tb_h - 9);
		font_draw(b, s, px + 8, cy - font_height(b) / 2 + font_ascent(b), C_TEXT, _("Untitled - Notepad"), -1);
	}
	int right = bx + bw - 10;   /* (the show desktop button) */
	line(pm, right, tb_y + 3, right, tb_y + tb_h - 3, C_SHADOW);
	if (clock_->value) {
		char t[40];
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		(seconds->value ? i18n_clock_seconds : i18n_clock)(t, sizeof t, &tm, clock24->value);
		int tw = font_width(f, t, -1) + 16;
		bevel(pm, right - 3 - tw, tb_y + 3, tw, tb_h - 5, BEVEL_THIN_IN);
		font_draw(f, s, right - 3 - tw + 8, cy - font_height(f) / 2 + font_ascent(f), C_TEXT, t, -1);
	}
	/* a window: kept above the taskbar, or reaching over it when the taskbar can be covered */
	int wx = x + 30, wy = y + 12, ww = w - 120, wh = on_top->value ? tb_y - wy - 4 : h - 20;
	fill(pm, wx, wy, ww, wh, C_FACE);
	bevel(pm, wx, wy, ww, wh, BEVEL_WINDOW);
	gradient(s, wx + 3, wy + 3, ww - 6, 14, C_ACTIVE1, C_ACTIVE2, 0);
	font_draw(b, s, wx + 6, wy + 3 + 7 - font_height(b) / 2 + font_ascent(b), C_CAPTEXT, _("Untitled - Notepad"), -1);
	fill(pm, wx + 4, wy + 19, ww - 8, wh - 23, C_WINDOW);
	bevel(pm, wx + 4, wy + 19, ww - 8, wh - 23, BEVEL_SUNKEN);
}

static void changed(Widget *wd)
{
	clock24->disabled = seconds->disabled = weeks->disabled = !clock_->value;
	quick->disabled = style_icons->value;   /* (modern: pinned programs are on the taskbar itself) */
	nf_remove->disabled = nf_list->value < 0;
	if (rule_rm && rule_list)
		rule_rm->disabled = rule_list->value < 0;
	ui_sheet_changed(sheet);
	ui_redraw(sheet->win);
	(void)wd;
}

static void rules_refresh(void)
{
	char rows[MAX_RULES][256];
	const char *items[MAX_RULES];
	for (int i = 0; i < nrules; i++) {
		char d[32];
		if (rules[i].desktop == -1)
			snprintf(d, sizeof d, "%s", _("All"));
		else if (rules[i].desktop >= 1)
			snprintf(d, sizeof d, "%d", rules[i].desktop);
		else
			snprintf(d, sizeof d, "-");
		snprintf(rows[i], sizeof rows[0], "%.63s\t%.31s\t%.31s\t%.31s", rules[i].cls,
		         rules[i].no_frame > 0 ? _("Yes") : "-", rules[i].above > 0 ? _("Yes") : "-", d);
		items[i] = rows[i];
	}
	ui_set_items(rule_list, items, nrules);
	rule_rm->disabled = rule_list->value < 0;
}

static void rules_load_cpl(void)
{
	nrules = 0;
	char path[1024], line[256];
	config_path(path, sizeof path, "rules.conf");
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	RuleEntry *cur = NULL;
	while (fgets(line, sizeof line, f)) {
		char *s = line;
		while (*s == ' ' || *s == '\t')
			s++;
		s[strcspn(s, "\r\n")] = 0;
		if (!*s || *s == '#' || *s == ';')
			continue;
		if (*s == '[') {
			char *end = strchr(s + 1, ']');
			if (!end || nrules >= MAX_RULES) {
				cur = NULL;
				continue;
			}
			*end = 0;
			cur = &rules[nrules++];
			*cur = (RuleEntry){.no_frame = -1, .above = -1};
			snprintf(cur->cls, sizeof cur->cls, "%s", s + 1);
			continue;
		}
		if (!cur)
			continue;
		char *eq = strchr(s, '=');
		if (!eq)
			continue;
		*eq = 0;
		char *k = s, *v = eq + 1;
		while (eq > k && (eq[-1] == ' ' || eq[-1] == '\t'))
			*--eq = 0;
		v = trimmed(v);
		if (!strcasecmp(k, "no_frame"))
			cur->no_frame = !strcasecmp(v, "true") || !strcmp(v, "1");
		else if (!strcasecmp(k, "above"))
			cur->above = !strcasecmp(v, "true") || !strcmp(v, "1");
		else if (!strcasecmp(k, "desktop"))
			cur->desktop = !strcasecmp(v, "all") || !strcmp(v, "-1") ? -1 : atoi(v);
		else if (!strcasecmp(k, "monitor"))
			cur->monitor = atoi(v);
	}
	fclose(f);
}

static int rules_save_cpl(void)
{
	char path[1024], tmp[1100];
	config_path(path, sizeof path, "rules.conf");
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "# Per-application window rules (matched by WM_CLASS)\n");
	for (int i = 0; i < nrules; i++) {
		fprintf(f, "[%s]\n", rules[i].cls);
		if (rules[i].no_frame >= 0)
			fprintf(f, "no_frame = %s\n", rules[i].no_frame ? "true" : "false");
		if (rules[i].above >= 0)
			fprintf(f, "above = %s\n", rules[i].above ? "true" : "false");
		if (rules[i].desktop == -1)
			fprintf(f, "desktop = all\n");
		else if (rules[i].desktop >= 1)
			fprintf(f, "desktop = %d\n", rules[i].desktop);
		if (rules[i].monitor >= 1)
			fprintf(f, "monitor = %d\n", rules[i].monitor);
	}
	if (ferror(f) || fclose(f) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static void rule_selected(Widget *wd)
{
	rule_rm->disabled = wd->value < 0;
	ui_redraw(wd->win);
}

static void rule_do_add(Widget *wd)
{
	char name[64];
	snprintf(name, sizeof name, "%.63s", rule_cls->text);
	name[strcspn(name, "[]")] = 0;
	char *s = trimmed(name);   /* (a class may have spaces in it: "Microsoft Teams") */
	if (!*s)
		return;
	int idx = nrules;
	for (int i = 0; i < nrules; i++)
		if (!strcasecmp(rules[i].cls, s)) {
			idx = i;
			break;
		}
	if (idx == nrules) {
		if (nrules >= MAX_RULES)
			return;
		rules[nrules++] = (RuleEntry){.no_frame = -1, .above = -1};
	}
	snprintf(rules[idx].cls, sizeof rules[idx].cls, "%s", s);
	/* (a box left clear: what the file says against it, "false", stays) */
	rules[idx].no_frame = rule_nf->value ? 1 : rules[idx].no_frame == 0 ? 0 : -1;
	rules[idx].above = rule_above->value ? 1 : rules[idx].above == 0 ? 0 : -1;
	rules_dirty = 1;
	rules[idx].desktop = rule_desk->value == 1 ? -1 : rule_desk->value >= 2 ? rule_desk->value - 1 : 0;
	ui_set_text(rule_cls, "");
	rules_refresh();
	changed(wd);
}

static void rule_do_remove(Widget *wd)
{
	int i = rule_list->value;
	if (i < 0 || i >= nrules)
		return;
	memmove(rules + i, rules + i + 1, (size_t)(nrules - i - 1) * sizeof *rules);
	nrules--;
	rules_dirty = 1;
	rule_list->value = -1;
	rules_refresh();
	changed(wd);
}

static void list_refresh(void)
{
	ui_set_items(nf_list, (const char *const *)no_frame, nno_frame);
	nf_remove->disabled = nf_list->value < 0;
}

static void nf_selected(Widget *wd)
{
	nf_remove->disabled = wd->value < 0;
	ui_redraw(wd->win);
}

static void nf_do_add(Widget *wd)
{
	char name[sizeof nf_edit->text];
	snprintf(name, sizeof name, "%s", nf_edit->text);
	char *s = trimmed(name);   /* (a WM_CLASS, which may have spaces in it) */
	if (!*s || nno_frame == 128)
		return;
	for (int i = 0; i < nno_frame; i++)
		if (!strcasecmp(no_frame[i], s))
			return;
	char *dup = strdup(s);
	if (!dup)
		return;
	no_frame[nno_frame++] = dup;
	no_frame_dirty = 1;
	ui_set_text(nf_edit, "");
	list_refresh();
	changed(wd);
}

static void nf_do_remove(Widget *wd)
{
	int i = nf_list->value;
	if (i < 0 || i >= nno_frame)
		return;
	free(no_frame[i]);
	memmove(no_frame + i, no_frame + i + 1, (size_t)(nno_frame - i - 1) * sizeof *no_frame);
	nno_frame--;
	no_frame_dirty = 1;
	nf_list->value = -1;
	list_refresh();
	changed(wd);
}

static void no_frame_load(void)
{
	for (int i = 0; i < nno_frame; i++)
		free(no_frame[i]);
	nno_frame = 0;
	char path[1024], line[256];
	config_path(path, sizeof path, "no-frame");
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	while (nno_frame < 128 && fgets(line, sizeof line, f)) {
		char *s = trimmed(line);   /* (the whole line is the class, as Deskpad reads it) */
		if (*s && *s != '#') {
			char *dup = strdup(s);
			if (dup)
				no_frame[nno_frame++] = dup;
		}
	}
	fclose(f);
}

static int no_frame_save(void)
{
	char path[1024], tmp[1100];
	config_path(path, sizeof path, "no-frame");
	/* (the folder exists: deskpad.conf was just saved beside it) */
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "# Programs that keep their own title bar (their WM_CLASS, one a line). Edited by the\n"
	           "# Control Panel (Taskbar and Start Menu > Windows) or by hand.\n");
	for (int i = 0; i < nno_frame; i++)
		fprintf(f, "%s\n", no_frame[i]);
	if (ferror(f) || fclose(f) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static void apply(UiWindow *uw)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	static const char *const edges[4] = {"bottom", "top", "left", "right"};
	config_set_bool(c, "taskbar", "always_on_top", on_top->value);
	config_set_bool(c, "taskbar", "auto_hide", auto_hide->value);
	config_set_bool(c, "taskbar", "multi_monitor", multi_mon->value);
	config_set(c, "taskbar", "edge", edges[edge_c->value >= 0 && edge_c->value < 4 ? edge_c->value : 0]);
	config_set_int(c, "desktops", "count", (desk_c->value >= 0 ? desk_c->value : 0) + 1);
	config_set_bool(c, "taskbar", "show_quick_launch", quick->value);
	config_set(c, "taskbar", "buttons", style_icons->value ? "icons" : "labels");
	config_set_bool(c, "taskbar", "show_clock", clock_->value);
	config_set_bool(c, "taskbar", "clock_24h", clock24->value);
	config_set_bool(c, "taskbar", "clock_seconds", seconds->value);
	config_set_bool(c, "taskbar", "week_numbers", weeks->value);
	config_set_bool(c, "start", "show_run", show_run->value);
	config_set_bool(c, "start", "show_log_off", show_logoff->value);
	config_set_bool(c, "windows", "frame_gtk_apps", frame_gtk->value);
	config_set_bool(c, "windows", "snap", snap->value);
	config_set_bool(c, "windows", "alt_drag", alt_drag->value);
	config_set_bool(c, "taskbar", "middle_click_closes", mid_close->value);
	config_set_bool(c, "windows", "remember_places", remember->value);
	int ok = config_save(c, path) == 0 && (!no_frame_dirty || no_frame_save() == 0) && (!rules_dirty || rules_save_cpl() == 0);
	config_free(c);
	if (!ok) {
		ui_message(_("Taskbar and Start Menu"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
		return;
	}
	no_frame_dirty = rules_dirty = 0;
	ui_deskpad_command("reload");
	(void)uw;
}

static void forget(UiWindow *uw)   /* (the toolkit frees the sheet when it closes) */
{
	for (int i = 0; i < nno_frame; i++)
		free(no_frame[i]);
	nno_frame = 0;
	sheet = NULL;
	(void)uw;
}

/* ---- Customize Notifications: which tray icons show, which wait behind the arrow ([tray] hidden) ---- */

static UiWindow *tc_win;
static Widget *tc_list, *tc_disk;
static char tc_names[32][64], tc_labels[32][96], tc_checks[32];
static int tc_n;

static const char *tray_label(const char *name, const char **icon)
{
	static const struct { const char *name, *label, *icon; } own[] = {
	    {"deskpad-volume", N_("Volume"), "audio-volume-high"}, {"deskpad-network", N_("Network"), "network-wired"},
	    {"deskpad-battery", N_("Battery"), "battery"}, {"deskpad-bluetooth", N_("Bluetooth"), "bluetooth"},
	    {"deskpad-updates", N_("Updates"), "system-software-update"}, {"deskpad-awake", N_("Keep Awake"), "deskpad-awake"}};
	for (size_t i = 0; i < sizeof own / sizeof *own; i++)
		if (!strcmp(own[i].name, name)) {
			*icon = own[i].icon;
			return _(own[i].label);
		}
	*icon = name;   /* (a program's icon is usually named as it is) */
	return name;
}

static void tc_check(Widget *w, int item)
{
	if (item >= 0 && item < tc_n)
		tc_checks[item] = !tc_checks[item];
	ui_redraw(w->win);
}

static void tc_gone(UiWindow *uw)
{
	(void)uw;
	tc_win = NULL;
}

static void tc_ok(Widget *w)
{
	char path[1024], list[1024] = "";
	size_t o = 0;
	for (int i = 0; i < tc_n; i++)
		if (!tc_checks[i] && o + strlen(tc_names[i]) + 2 < sizeof list)
			o += (size_t)snprintf(list + o, sizeof list - o, "%s%s", o ? "," : "", tc_names[i]);
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set(c, "tray", "hidden", list);
	config_set_bool(c, "notifications", "low_disk", tc_disk->value);
	config_save(c, path);
	config_free(c);
	ui_deskpad_command("reload");
	cpl_tell_notify();
	ui_close(w->win);
}

static void tc_cancel(Widget *w)
{
	ui_close(w->win);
}

void tray_customize_open(void)
{
	if (tc_win) {
		XRaiseWindow(ui_display(), tc_win->xwin);
		return;
	}
	/* the icons there are now (Deskpad says, on the root), and the ones hidden before that aren't there now */
	Display *d = ui_display();
	Atom real;
	int fmt;
	unsigned long n = 0, after;
	unsigned char *data = NULL;
	char path[1024], hidden[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	snprintf(hidden, sizeof hidden, "%s", config_get(c, "tray", "hidden", ""));
	int low_disk = config_bool(c, "notifications", "low_disk", 1);
	config_free(c);
	tc_n = 0;
	if (XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "_DESKPAD_TRAY_ICONS", False), 0, 1024, False,
	                       AnyPropertyType, &real, &fmt, &n, &after, &data) == Success && data && fmt == 8) {
		char *save = NULL;
		for (char *t = strtok_r((char *)data, "\n", &save); t && tc_n < 32; t = strtok_r(NULL, "\n", &save)) {
			int dup = 0;
			for (int i = 0; i < tc_n && !dup; i++)
				dup = !strcmp(tc_names[i], t);
			if (!dup && *t)
				snprintf(tc_names[tc_n++], sizeof tc_names[0], "%.63s", t);
		}
	}
	if (data)
		XFree(data);
	char hl[1024];
	snprintf(hl, sizeof hl, "%s", hidden);
	char *save = NULL;
	for (char *t = strtok_r(hl, ",", &save); t && tc_n < 32; t = strtok_r(NULL, ",", &save)) {
		int dup = 0;
		for (int i = 0; i < tc_n && !dup; i++)
			dup = !strcmp(tc_names[i], t);
		if (!dup && *t)
			snprintf(tc_names[tc_n++], sizeof tc_names[0], "%.63s", t);
	}
	const char *labels[32], *icons[32];
	for (int i = 0; i < tc_n; i++) {
		size_t l = strlen(tc_names[i]);
		int hid = 0;
		for (const char *p = hidden; (p = strstr(p, tc_names[i])); p += l)
			hid |= (p == hidden || p[-1] == ',') && (p[l] == ',' || !p[l]);
		tc_checks[i] = !hid;
		snprintf(tc_labels[i], sizeof tc_labels[i], "%s", tray_label(tc_names[i], &icons[i]));
		labels[i] = tc_labels[i];
	}
	const char *warn = _("Warn me when a disk is running out of space");
	int W = 340, dh = ui_check_h(warn, W - 24), H = 308 + dh;
	tc_win = ui_window(_("Customize Notifications"), W, H, 1);
	if (!tc_win)
		return;
	tc_win->on_destroy = tc_gone;
	ui_window_icon_named(tc_win, "deskpad-taskbar");
	ui_add(tc_win, UI_LABEL, 12, 12, W - 24, 30,
	       _("Ticked icons show in the notification area; the others wait behind its arrow."));
	tc_list = ui_add(tc_win, UI_LIST, 12, 48, W - 24, H - 48 - 54 - dh, "");
	tc_list->view = UI_VIEW_SMALL;
	ui_set_items(tc_list, labels, tc_n);
	ui_set_item_icons(tc_list, icons, tc_n);
	tc_list->checks = tc_checks;
	tc_list->on_check = tc_check;
	if (!tc_n)
		ui_add(tc_win, UI_LABEL, 20, 56, W - 40, 16, _("No program has an icon there now."));
	tc_disk = ui_add(tc_win, UI_CHECK, 12, H - 46 - dh, W - 24, dh, warn);
	tc_disk->value = low_disk;
	Widget *ok = ui_add(tc_win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	Widget *cn = ui_add(tc_win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	ok->is_default = 1, cn->is_cancel = 1;
	ok->on_change = tc_ok, cn->on_change = tc_cancel;
	tc_win->focus = tc_list;
	if (sheet)
		XSetTransientForHint(d, tc_win->xwin, sheet->win->xwin);
	ui_show(tc_win);
}

static void tray_customize_clicked(Widget *w)
{
	(void)w;
	tray_customize_open();
}

/* where a page is in the window */
typedef struct { int x, y, w, h; } PageRect;

/* how General's words fit: its location and desktops side by side, or one under the other where their words don't fit; its
   radio buttons two lines where theirs need them, and the clock's seconds under its 24 hours (the window's taller by as
   much) */
typedef struct {
	const char *modern, *classic;
	int elw, one_row, r1, r2;   /* (the location's label's width; the radio buttons' heights) */
	int sec_x;                  /* (where the seconds' check box starts beside the other; 0: it doesn't fit there) */
} GeneralFit;

static GeneralFit general_fit(void)
{
	const char *modern = _("A button per program, with pinned programs (modern)"),
	           *classic = _("A button per window, with Quick Launch (classic)");
	int elw = ui_text_w(_("Taskbar location:"), 0) + 4, dlw = ui_text_w(_("Desktops:"), 0) + 4;
	elw = elw < 110 ? 110 : elw;
	int one_row = elw + 4 + 92 + 10 + dlw + 4 + 52 <= 420 - 30;
	int r1 = ui_check_h(modern, 420 - 30 - 12), r2 = ui_check_h(classic, 420 - 30 - 12);
	int sec_x = 18 + ui_text_w(_("Use a 24-hour clock"), 0) + 19 + 14;
	if (sec_x + ui_text_w(_("Show seconds"), 0) + 19 > 420 - 30)
		sec_x = 0;
	return (GeneralFit){modern, classic, elw, one_row, r1, r2, sec_x};
}

/* General: the taskbar's picture, its buttons' style; the y after them */
static int general_style(UiWindow *uw, const Config *c, PageRect p, const GeneralFit *fit)
{
	int px = p.x, py = p.y, pw = p.w, r1 = fit->r1, r2 = fit->r2;
	preview = ui_add(uw, UI_CUSTOM, px, py, pw, 102, "");
	preview->draw = draw_preview;
	ui_on_page(preview, sheet->tabs, 0);
	int y = py + 110;
	Widget *bl = ui_add(uw, UI_LABEL, px, y, pw, 16, _("Taskbar buttons:"));
	ui_on_page(bl, sheet->tabs, 0);
	style_icons = ui_add(uw, UI_RADIO, px + 12, y + 18, pw - 12, r1, fit->modern);
	style_labels = ui_add(uw, UI_RADIO, px + 12, y + 20 + r1, pw - 12, r2, fit->classic);
	style_icons->value = strcmp(config_get(c, "taskbar", "buttons", "icons"), "labels") != 0;
	style_labels->value = !style_icons->value;
	return y + 62 + r1 - 18 + r2 - 18;
}

/* its location, and how many desktops */
static int general_place(UiWindow *uw, const Config *c, PageRect p, const GeneralFit *fit, int y)
{
	int px = p.x, pw = p.w, elw = fit->elw;
	Widget *el = ui_add(uw, UI_LABEL, px, y + 3, elw, 16, _("Taskbar location:"));
	edge_c = ui_add(uw, UI_COMBO, px + elw + 4, y, 92, 21, "");
	const char *const enames[] = {_("Bottom"), _("Top"), _("Left"), _("Right")};
	ui_set_items(edge_c, enames, 4);
	const char *ev = config_get(c, "taskbar", "edge", "bottom");
	edge_c->value = !strcmp(ev, "top") ? 1 : !strcmp(ev, "left") ? 2 : !strcmp(ev, "right") ? 3 : 0;
	Widget *dl;
	if (fit->one_row) {
		int dx = elw + 4 + 92 + 10;
		dl = ui_add(uw, UI_LABEL, px + dx, y + 3, pw - 56 - dx, 16, _("Desktops:"));
		desk_c = ui_add(uw, UI_COMBO, px + pw - 52, y, 52, 21, "");
	} else {
		y += 28;
		dl = ui_add(uw, UI_LABEL, px, y + 3, elw, 16, _("Desktops:"));
		desk_c = ui_add(uw, UI_COMBO, px + elw + 4, y, 52, 21, "");
	}
	const char *const dnames[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
	ui_set_items(desk_c, dnames, 9);
	int nd = config_int(c, "desktops", "count", 1);
	desk_c->value = nd >= 1 && nd <= 9 ? nd - 1 : 0;
	ui_on_page(el, sheet->tabs, 0);
	ui_on_page(dl, sheet->tabs, 0);
	return y + 28;
}

/* the check boxes, and the notification area's icons */
static void general_options(UiWindow *uw, const Config *c, PageRect p, const GeneralFit *fit, int y)
{
	int px = p.x, pw = p.w;
	on_top = ui_add(uw, UI_CHECK, px, y, pw, 18, _("Keep the taskbar on top of other windows"));
	auto_hide = ui_add(uw, UI_CHECK, px, y + 22, pw, 18, _("Auto-hide the taskbar"));
	multi_mon = ui_add(uw, UI_CHECK, px, y + 44, pw, 18, _("Show taskbar on secondary monitors"));
	quick = ui_add(uw, UI_CHECK, px + 18, y + 66, pw - 18, 18, _("Show Quick Launch (classic buttons)"));
	clock_ = ui_add(uw, UI_CHECK, px, y + 88, pw, 18, _("Show the clock"));
	clock24 = ui_add(uw, UI_CHECK, px + 18, y + 110, (fit->sec_x ? fit->sec_x - 8 : pw) - 18, 18, _("Use a 24-hour clock"));
	int sx = fit->sec_x ? fit->sec_x : 18;
	y += fit->sec_x ? 0 : 22;
	seconds = ui_add(uw, UI_CHECK, px + sx, y + 110, pw - sx, 18, _("Show seconds"));
	y += 22;
	weeks = ui_add(uw, UI_CHECK, px + 18, y + 110, pw - 18, 18, _("Show week numbers in the calendar"));
	on_top->value = config_bool(c, "taskbar", "always_on_top", 1);
	auto_hide->value = config_bool(c, "taskbar", "auto_hide", 0);
	multi_mon->value = config_bool(c, "taskbar", "multi_monitor", 0);
	quick->value = config_bool(c, "taskbar", "show_quick_launch", 1);
	clock_->value = config_bool(c, "taskbar", "show_clock", 1);
	clock24->value = config_bool(c, "taskbar", "clock_24h", 1);
	seconds->value = config_bool(c, "taskbar", "clock_seconds", 0);
	weeks->value = config_bool(c, "taskbar", "week_numbers", 0);
	clock24->disabled = seconds->disabled = weeks->disabled = !clock_->value;
	quick->disabled = style_icons->value;
	Widget *general[] = {on_top, auto_hide, multi_mon, edge_c, desk_c, quick, clock_, clock24, seconds, weeks, style_icons, style_labels};
	for (int i = 0; i < 12; i++) {
		ui_on_page(general[i], sheet->tabs, 0);
		general[i]->on_change = changed;
	}
	int cbw = ui_text_w(_("Customize..."), 0) + 16;
	cbw = cbw < 86 ? 86 : cbw;
	Widget *nl = ui_add(uw, UI_LABEL, px, y + 140, pw - cbw - 8, 16, _("Notification area icons:"));
	Widget *nb = ui_add(uw, UI_BUTTON, px + pw - cbw, y + 136, cbw, 23, _("Customize..."));
	nb->on_change = tray_customize_clicked;
	ui_on_page(nl, sheet->tabs, 0);
	ui_on_page(nb, sheet->tabs, 0);
	Widget *hint = ui_add(uw, UI_LABEL, px, y + 168, pw, 30,
	                      _("Tip: right-click a program in the Start menu, or its button on the taskbar, to pin it."));
	ui_on_page(hint, sheet->tabs, 0);
}

/* Advanced: what the Start menu has, and the keys there are */
static void advanced_start(UiWindow *uw, const Config *c, PageRect p)
{
	int px = p.x, py = p.y, pw = p.w;
	Widget *g = ui_add(uw, UI_GROUP, px, py, pw, 82, _("Start menu"));
	ui_on_page(g, sheet->tabs, 1);
	show_run = ui_add(uw, UI_CHECK, px + 12, py + 22, pw - 24, 18, _("Show Run..."));
	show_logoff = ui_add(uw, UI_CHECK, px + 12, py + 46, pw - 24, 18, _("Show Log Off"));
	show_run->value = config_bool(c, "start", "show_run", 1);
	show_logoff->value = config_bool(c, "start", "show_log_off", 1);
	Widget *adv[] = {show_run, show_logoff};
	for (int i = 0; i < 2; i++) {
		ui_on_page(adv[i], sheet->tabs, 1);
		adv[i]->on_change = changed;
	}
	Widget *keys = ui_add(uw, UI_GROUP, px, py + 96, pw, 104, _("Keyboard shortcuts"));
	ui_on_page(keys, sheet->tabs, 1);
	Widget *kl = ui_add(uw, UI_LABEL, px + 12, py + 118, pw - 24, 80,
	                    _("Windows key: open the Start menu\nWindows+R: Run...\nWindows+D: show the desktop\n"
	                    "Alt+Tab: switch windows    Alt+F4: close a window"));
	ui_on_page(kl, sheet->tabs, 1);
}

static void advanced_windows(UiWindow *uw, const Config *c, PageRect p)
{
	int px = p.x, py = p.y, pw = p.w;
	Widget *gw = ui_add(uw, UI_GROUP, px, py + 214, pw, 96, _("Moving windows"));
	ui_on_page(gw, sheet->tabs, 1);
	const char *mt[3] = {_("Snap windows dragged to the edge of the screen"),
	                     _("Alt+drag moves a window, Alt+right-drag sizes it"), _("Open programs where they were last time")};
	Widget *mw[3];
	int y = py + 236;
	for (int i = 0; i < 3; i++) {   /* (each a line, or two where its words need them) */
		int h = ui_check_h(mt[i], pw - 24);
		mw[i] = ui_add(uw, UI_CHECK, px + 12, y, pw - 24, h, mt[i]);
		y += h + 6;
	}
	gw->h = y + 2 - gw->y;
	snap = mw[0], alt_drag = mw[1], remember = mw[2];
	snap->value = config_bool(c, "windows", "snap", 1);
	alt_drag->value = config_bool(c, "windows", "alt_drag", 1);
	remember->value = config_bool(c, "windows", "remember_places", 1);
	const char *mc = _("A middle-click on a taskbar button closes the window");
	mid_close = ui_add(uw, UI_CHECK, px, gw->y + gw->h + 12, pw, ui_check_h(mc, pw), mc);
	mid_close->value = config_bool(c, "taskbar", "middle_click_closes", 0);
	Widget *mv[] = {snap, alt_drag, remember, mid_close};
	for (int i = 0; i < 4; i++) {
		ui_on_page(mv[i], sheet->tabs, 1);
		mv[i]->on_change = changed;
	}
}

/* Windows: title bars */
static void windows_page(UiWindow *uw, const Config *c, PageRect p)
{
	int px = p.x, py = p.y, pw = p.w, ph = p.h;
	const char *gtk_note = _("GTK programs leave out their own minimize, maximize\nand close buttons, and get "
	                         "Deskpad's title bar instead.\nTakes effect for programs started afterwards.");
	int nh = ui_label_h(gtk_note, pw - 42) > 46 ? ui_label_h(gtk_note, pw - 42) : 46, dy = nh - 46;
	Widget *g2 = ui_add(uw, UI_GROUP, px, py, pw, 96 + dy, _("Title bars"));
	ui_on_page(g2, sheet->tabs, 2);
	frame_gtk = ui_add(uw, UI_CHECK, px + 12, py + 22, pw - 24, 18, _("Give GTK programs a Windows title bar"));
	frame_gtk->value = config_bool(c, "windows", "frame_gtk_apps", 1);
	frame_gtk->on_change = changed;
	ui_on_page(frame_gtk, sheet->tabs, 2);
	Widget *l2 = ui_add(uw, UI_LABEL, px + 30, py + 44, pw - 42, nh, gtk_note);
	ui_on_page(l2, sheet->tabs, 2);
	Widget *g3 = ui_add(uw, UI_GROUP, px, py + 108 + dy, pw, ph - 108 - dy, _("Programs that keep their own title bar"));
	ui_on_page(g3, sheet->tabs, 2);
	Widget *l3 = ui_add(uw, UI_LABEL, px + 12, py + 128 + dy, pw - 24, 30,
	                    _("For programs that draw their own buttons (some Electron\napps). Their window class, e.g. discord."));
	ui_on_page(l3, sheet->tabs, 2);
	nf_list = ui_add(uw, UI_LIST, px + 12, py + 162 + dy, pw - 24 - 87, ph - 162 - 12 - dy, "");
	nf_list->view = UI_VIEW_LIST;
	nf_list->on_change = nf_selected;
	nf_edit = ui_add(uw, UI_EDIT, px + pw - 12 - 80, py + 162 + dy, 80, 21, "");
	nf_add = ui_add(uw, UI_BUTTON, px + pw - 12 - 80, py + 189 + dy, 80, 23, _("Add"));
	nf_remove = ui_add(uw, UI_BUTTON, px + pw - 12 - 80, py + 217 + dy, 80, 23, _("Remove"));
	nf_add->on_change = nf_do_add;
	nf_remove->on_change = nf_do_remove;
	Widget *w3[] = {nf_list, nf_edit, nf_add, nf_remove};
	for (int i = 0; i < 4; i++)
		ui_on_page(w3[i], sheet->tabs, 2);
	no_frame_load();
	no_frame_dirty = 0;
	list_refresh();
}

static void rules_page(UiWindow *uw, PageRect p)
{
	int px = p.x, py = p.y, pw = p.w, ph = p.h;
	Widget *rl = ui_add(uw, UI_LABEL, px, py, pw, 30,
	                    _("Match programs by window class (e.g. firefox, mpv) to apply rules when they open."));
	ui_on_page(rl, sheet->tabs, 3);
	rule_list = ui_add(uw, UI_LIST, px, py + 34, pw, ph - 168, "");
	rule_list->view = UI_VIEW_DETAILS;
	rule_list->full_row = 1;
	const char *const rcols[] = {_("Class"), _("No Frame"), _("On Top"), _("Desktop")};
	const int rwidths[] = {150, 74, 68, 70}, rright[] = {0, 0, 0, 0};
	ui_list_columns(rule_list, rcols, rwidths, rright, 4);
	rule_list->on_change = rule_selected;
	int ry = py + ph - 126;
	int clw = ui_text_w(_("Window class:"), 0) + 4, rdw = ui_text_w(_("Desktop:"), 0) + 4;   /* (beside the longer) */
	clw = clw > rdw ? clw : rdw;
	clw = clw < 90 ? 90 : clw;
	Widget *cl = ui_add(uw, UI_LABEL, px, ry + 3, clw, 16, _("Window class:"));
	rule_cls = ui_add(uw, UI_EDIT, px + clw + 4, ry, pw - clw - 4, 21, "");
	rule_nf = ui_add(uw, UI_CHECK, px, ry + 28, pw / 2, 18, _("No title bar"));
	rule_above = ui_add(uw, UI_CHECK, px + pw / 2, ry + 28, pw / 2, 18, _("Always on top"));
	Widget *rdl = ui_add(uw, UI_LABEL, px, ry + 55, clw, 16, _("Desktop:"));
	rule_desk = ui_add(uw, UI_COMBO, px + clw + 4, ry + 52, 110, 21, "");
	const char *const rdnames[] = {_("Current"), _("All"), "1", "2", "3", "4", "5", "6", "7", "8", "9"};
	ui_set_items(rule_desk, rdnames, 11);
	rule_desk->value = 0;
	rule_add = ui_add(uw, UI_BUTTON, px + pw - 166, ry + 84, 80, 23, _("Add"));
	rule_rm = ui_add(uw, UI_BUTTON, px + pw - 80, ry + 84, 80, 23, _("Remove"));
	rule_add->on_change = rule_do_add;
	rule_rm->on_change = rule_do_remove;
	Widget *w4[] = {rule_list, cl, rule_cls, rule_nf, rule_above, rdl, rule_desk, rule_add, rule_rm};
	for (int i = 0; i < 9; i++)
		ui_on_page(w4[i], sheet->tabs, 3);
	rules_load_cpl();
	rules_dirty = 0;
	rules_refresh();
}

void taskbar_applet_open(void)
{
	if (sheet) {   /* (already open: bring it forward) */
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("General"), _("Advanced"), _("Windows"), _("Window Rules")};
	GeneralFit fit = general_fit();
	sheet = ui_sheet(_("Taskbar and Start Menu Properties"), tabs, 4, 420,
	                 512 + (fit.one_row ? 0 : 28) + (fit.sec_x ? 0 : 22) + fit.r1 - 18 + fit.r2 - 18, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "deskpad-taskbar");
	uw->on_destroy = forget;
	PageRect p;
	ui_sheet_page_rect(sheet, &p.x, &p.y, &p.w, &p.h);
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int y = general_style(uw, c, p, &fit);
	y = general_place(uw, c, p, &fit, y);
	general_options(uw, c, p, &fit, y);
	advanced_start(uw, c, p);
	advanced_windows(uw, c, p);
	windows_page(uw, c, p);
	rules_page(uw, p);
	config_free(c);
	uw->focus = sheet->tabs;
	ui_show(uw);
}

