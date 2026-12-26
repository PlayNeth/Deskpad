/* deskpad-welcome: classic Windows 2000-style First-Run Setup Wizard for Deskpad.
 * Walks new users through Taskbar & Workspaces, Appearance & Scaling, and Summary, then writes
 * deskpad.conf (marking welcomed = true) and reloads Deskpad live via deskpadctl. */
#include "ui.h"
#include "config.h"
#include "i18n.h"
#include "version.h"
#include "sys.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WIN_W 536
#define WIN_H 390
#define BANNER_W 160
#define HEADER_H 58
#define FOOTER_H 46

enum { PG_WELCOME = 0, PG_TASKBAR, PG_LOOK, PG_SUMMARY, NPAGES };

static UiWindow *win;
static Widget *chrome;
static Widget *b_back, *b_next, *b_cancel;

/* Page 0 */
static Widget *p0_title, *p0_body, *p0_hide;
/* Page 1 */
static Widget *p1_edge_lbl, *p1_edge, *p1_desk_lbl, *p1_desk;
static Widget *p1_autohide, *p1_multimon, *p1_ql, *p1_note;
/* Page 2 */
static Widget *p2_dpi_lbl, *p2_dpi, *p2_shadow, *p2_ffm, *p2_note;
/* Page 3 */
static Widget *p3_title, *p3_summary, *p3_hint;

static Widget *page_widgets[NPAGES][12];
static int npage_w[NPAGES];
static int page;
static int dpi_was;   /* (the scaling the list began at) */
static BFont *title_font;

static void add_pw(int p, Widget *w)
{
	if (p >= 0 && p < NPAGES && npage_w[p] < 12)
		page_widgets[p][npage_w[p]++] = w;
}

static void refresh_summary(void)
{
	static const char *const edges[] = {N_("Bottom"), N_("Top"), N_("Left"), N_("Right")};
	static const int dpis[] = {96, 120, 144, 192};
	int e = p1_edge->value; if (e < 0 || e > 3) e = 0;
	int d = p1_desk->value + 1; if (d < 1) d = 1;
	int di = p2_dpi->value; if (di < 0 || di > 3) di = 0;

	char txt[512];
	snprintf(txt, sizeof txt,
	         _("Deskpad will apply these settings:\n\n"
	           "• Taskbar position: %s%s%s\n"
	           "• Virtual desktops: %d\n"
	           "• Display scaling: %d%% (%d DPI)\n"
	           "• Menu shadows: %s\n"
	           "• Edge and corner window snapping: %s"),
	         _(edges[e]),
	         p1_autohide->value ? _(" (auto-hide)") : "",
	         p1_multimon->value ? _(", all monitors") : "",
	         d,
	         dpis[di] * 100 / 96, dpis[di],
	         p2_shadow->value ? _("On") : _("Off"),
	         p2_ffm->value ? _("On") : _("Off"));
	ui_set_text(p3_summary, txt);
}

static void show_page(int p)
{
	if (p < 0) p = 0;
	if (p >= NPAGES) p = NPAGES - 1;
	page = p;
	if (page == PG_SUMMARY)
		refresh_summary();

	for (int k = 0; k < NPAGES; k++)
		for (int i = 0; i < npage_w[k]; i++)
			page_widgets[k][i]->hidden = (k != page);

	b_back->disabled = (page == 0);
	ui_set_text(b_next, page == NPAGES - 1 ? _("Finish") : _("Next >"));
	ui_redraw(win);
}

static void draw_chrome(Widget *wd, Surface *s)
{
	(void)wd;
	fill(s->pm, 0, 0, WIN_W, WIN_H, C_FACE);

	if (page == PG_WELCOME || page == PG_SUMMARY) {
		/* Classic Wizard 97 full-height white right pane + navy left watermark */
		gradient(s, 0, 0, BANNER_W, WIN_H - FOOTER_H, (RGB){10, 36, 106}, (RGB){58, 110, 165}, 1);
		fill(s->pm, BANNER_W, 0, WIN_W - BANNER_W, WIN_H - FOOTER_H, C_WINDOW);

		/* Decorative classic window graphic in the left banner */
		int gx = 24, gy = 34;
		fill(s->pm, gx + 12, gy + 12, 100, 74, (RGB){24, 56, 128});
		fill(s->pm, gx, gy, 104, 76, C_FACE);
		bevel(s->pm, gx, gy, 104, 76, BEVEL_RAISED);
		gradient(s, gx + 3, gy + 3, 98, 15, C_ACTIVE1, C_ACTIVE2, 0);
		fill(s->pm, gx + 4, gy + 21, 96, 51, C_WINDOW);
		fill(s->pm, gx + 4, gy + 58, 96, 14, C_FACE);
		fill(s->pm, gx + 6, gy + 60, 26, 10, C_FACE);
		bevel(s->pm, gx + 6, gy + 60, 26, 10, BEVEL_RAISED);

		BFont *bf = ui_font(1);
		font_draw(title_font, s, 20, 146, (RGB){255, 255, 255}, "Deskpad", -1);
		font_draw(bf, s, 20, 168, (RGB){210, 228, 255}, DESKPAD_VERSION, -1);
		line(s->pm, 20, 180, BANNER_W - 20, 180, (RGB){140, 180, 225});
	} else {
		/* Interior Wizard 97 page: white header strip + etched divider */
		fill(s->pm, 0, 0, WIN_W, HEADER_H, C_WINDOW);
		line(s->pm, 0, HEADER_H - 2, WIN_W, HEADER_H - 2, C_SHADOW);
		line(s->pm, 0, HEADER_H - 1, WIN_W, HEADER_H - 1, C_HILIGHT);

		const char *hdr = page == PG_TASKBAR ? _("Taskbar and Virtual Desktops") : _("Appearance and Display");
		const char *sub = page == PG_TASKBAR
		                  ? _("Choose where the taskbar sits and how many workspaces you want.")
		                  : _("Adjust scaling and visual behavior for your monitor.");
		BFont *bf = ui_font(1), *f = ui_font(0);
		font_draw(bf, s, 20, 16 + font_ascent(bf), C_TEXT, hdr, -1);
		font_draw(f, s, 32, 34 + font_ascent(f), C_TEXT, sub, -1);
	}

	/* Footer etched rule */
	int fy = WIN_H - FOOTER_H;
	line(s->pm, 0, fy, WIN_W, fy, C_SHADOW);
	line(s->pm, 0, fy + 1, WIN_W, fy + 1, C_HILIGHT);
}

/* XLibre has each display's scaling on the display itself (its DPI property), saved as [display] dpi.OUTPUT: the main
   one's (0: there's no such thing, as on X.Org). want: every display's set to it, on them and in c */
static int displays_dpi(Config *c, int want)
{
	Display *d = ui_display();
	Window root = DefaultRootWindow(d);
	Atom a = XInternAtom(d, "DPI", False), type;
	int ev, err, dpi = 0;
	if (!XRRQueryExtension(d, &ev, &err))
		return 0;
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(d, root);
	RROutput primary = XRRGetOutputPrimary(d, root);
	for (int i = 0; res && i < res->noutput; i++) {
		XRROutputInfo *info = XRRGetOutputInfo(d, res, res->outputs[i]);
		unsigned char *data = NULL;
		unsigned long n = 0, after;
		int fmt;
		if (info && info->connection == RR_Connected &&
		    XRRGetOutputProperty(d, res->outputs[i], a, 0, 1, False, False, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success &&
		    data && n == 1 && fmt == 32 && type == XA_INTEGER && *(long *)data > 0) {
			if (!dpi || res->outputs[i] == primary)
				dpi = (int)*(long *)data;
			if (want) {
				long v = want;
				char key[96];
				XRRChangeOutputProperty(d, res->outputs[i], a, XA_INTEGER, 32, PropModeReplace, (unsigned char *)&v, 1);
				snprintf(key, sizeof key, "dpi.%.80s", info->name);
				config_set_int(c, "display", key, want);
			}
		}
		if (data)
			XFree(data);
		if (info)
			XRRFreeOutputInfo(info);
	}
	if (res)
		XRRFreeScreenResources(res);
	return dpi;
}

static void save_and_finish(void)
{
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);

	static const char *const edge_keys[] = {"bottom", "top", "left", "right"};
	static const char *const dpi_vals[] = {"96", "120", "144", "192"};
	int e = p1_edge->value; if (e < 0 || e > 3) e = 0;
	int d = p1_desk->value + 1; if (d < 1 || d > 9) d = 1;
	int di = p2_dpi->value; if (di < 0 || di > 3) di = 0;

	config_set_bool(c, "deskpad", "welcomed", p0_hide->value);
	config_set(c, "taskbar", "edge", edge_keys[e]);
	config_set_bool(c, "taskbar", "auto_hide", p1_autohide->value);
	config_set_bool(c, "taskbar", "multi_monitor", p1_multimon->value);
	config_set_bool(c, "taskbar", "show_quick_launch", p1_ql->value);
	config_set_int(c, "desktops", "count", d);
	if (di != dpi_was) {   /* (one between the list's, set in Display Properties, isn't rounded to it) */
		config_set(c, "display", "dpi", dpi_vals[di]);
		displays_dpi(c, atoi(dpi_vals[di]));
	}
	config_set_bool(c, "effects", "menu_shadow", p2_shadow->value);
	config_set_bool(c, "windows", "snap", p2_ffm->value);

	config_save(c, path);
	config_free(c);

	sys_spawn((char *const[]){"deskpadctl", "reload", NULL});
	ui_quit();
}

static void on_back(Widget *wd) { (void)wd; show_page(page - 1); }
static void on_next(Widget *wd)
{
	(void)wd;
	if (page == NPAGES - 1)
		save_and_finish();
	else
		show_page(page + 1);
}
static void on_cancel(Widget *wd)
{
	(void)wd;
	/* Still mark welcomed if the user kept "Don't show again" ticked */
	if (p0_hide && p0_hide->value) {
		char path[PATH_MAX];
		config_path(path, sizeof path, "deskpad.conf");
		Config *c = config_load(path);
		config_set_bool(c, "deskpad", "welcomed", 1);
		config_save(c, path);
		config_free(c);
	}
	ui_quit();
}
static void on_close(UiWindow *uw) { (void)uw; on_cancel(NULL); }

int main(void)
{
	ui_set_class("deskpad-welcome");
	if (ui_init()) {
		fprintf(stderr, "deskpad-welcome: can't open the display\n");
		return 1;
	}
	title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=18:bold");
	if (!title_font) title_font = ui_font(1);

	/* Load any existing values as initial wizard defaults */
	char path[PATH_MAX];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int init_edge = 0, init_desk = 1, init_ah = 0, init_mm = 0, init_ql = 1;
	int init_dpi = 0, init_sh = 1, init_ffm = 1;
	if (c) {
		const char *pos = config_get(c, "taskbar", "edge", "bottom");
		if (!strcmp(pos, "top")) init_edge = 1;
		else if (!strcmp(pos, "left")) init_edge = 2;
		else if (!strcmp(pos, "right")) init_edge = 3;
		init_ah = config_bool(c, "taskbar", "auto_hide", 0);
		init_mm = config_bool(c, "taskbar", "multi_monitor", 0);
		init_ql = config_bool(c, "taskbar", "show_quick_launch", 1);
		init_desk = config_int(c, "desktops", "count", 1);
		if (init_desk < 1) init_desk = 1;
		if (init_desk > 9) init_desk = 9;
		int dpi = displays_dpi(NULL, 0);
		dpi = dpi ? dpi : config_int(c, "display", "dpi", 96);
		if (dpi >= 180) init_dpi = 3;
		else if (dpi >= 132) init_dpi = 2;
		else if (dpi >= 108) init_dpi = 1;
		init_sh = config_bool(c, "effects", "menu_shadow", 1);
		init_ffm = config_bool(c, "windows", "snap", 1);
		config_free(c);
	}

	win = ui_window(_("Deskpad Setup Wizard"), WIN_W, WIN_H, 1);
	if (!win) return 1;
	ui_window_icon_named(win, "computer");
	win->on_close = on_close;

	chrome = ui_add(win, UI_CUSTOM, 0, 0, WIN_W, WIN_H, "");
	chrome->draw = draw_chrome;

	/* Page 0: Welcome */
	int rx = BANNER_W + 20, rw = WIN_W - rx - 20;
	p0_title = ui_add(win, UI_LABEL, rx, 24, rw, 24, _("Welcome to Deskpad"));
	p0_title->value = 1;
	p0_body = ui_add(win, UI_LABEL, rx, 58, rw, 190,
	                 _("This wizard helps you configure the basics of your desktop:\n\n"
	                   "• Taskbar edge, auto-hide and virtual desktops\n"
	                   "• Monitor scaling and visual effects\n\n"
	                   "You can change any of these settings later from Control Panel.\n\n"
	                   "Click Next to continue."));
	p0_hide = ui_add(win, UI_CHECK, rx, WIN_H - FOOTER_H - 32, rw, 20, _("Don't show this wizard again"));
	p0_hide->value = 1;
	add_pw(PG_WELCOME, p0_title);
	add_pw(PG_WELCOME, p0_body);
	add_pw(PG_WELCOME, p0_hide);

	/* Page 1: Taskbar & Workspaces */
	int y = HEADER_H + 22, lx = 28, cx = 210, cw = 290;
	p1_edge_lbl = ui_add(win, UI_LABEL, lx, y + 3, 174, 18, _("Taskbar position:"));
	p1_edge = ui_add(win, UI_COMBO, cx, y, cw, 22, "");
	const char *edges[] = {_("Bottom"), _("Top"), _("Left"), _("Right")};
	ui_set_items(p1_edge, edges, 4);
	p1_edge->value = init_edge;
	y += 34;

	p1_desk_lbl = ui_add(win, UI_LABEL, lx, y + 3, 174, 18, _("Virtual desktops:"));
	p1_desk = ui_add(win, UI_COMBO, cx, y, 120, 22, "");
	const char *desks[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
	ui_set_items(p1_desk, desks, 9);
	p1_desk->value = init_desk - 1;
	y += 36;

	p1_autohide = ui_add(win, UI_CHECK, lx, y, WIN_W - lx * 2, 20, _("Auto-hide the taskbar"));
	p1_autohide->value = init_ah;
	y += 28;
	p1_multimon = ui_add(win, UI_CHECK, lx, y, WIN_W - lx * 2, 20, _("Show a taskbar on secondary monitors"));
	p1_multimon->value = init_mm;
	y += 28;
	p1_ql = ui_add(win, UI_CHECK, lx, y, WIN_W - lx * 2, 20, _("Show Quick Launch bar"));
	p1_ql->value = init_ql;
	y += 34;
	p1_note = ui_add(win, UI_LABEL, lx, y, WIN_W - lx * 2, 36,
	                 _("Tip: Switch virtual desktops anytime with Ctrl+Win+Left / Right, or add one with Ctrl+Win+D."));
	add_pw(PG_TASKBAR, p1_edge_lbl); add_pw(PG_TASKBAR, p1_edge);
	add_pw(PG_TASKBAR, p1_desk_lbl); add_pw(PG_TASKBAR, p1_desk);
	add_pw(PG_TASKBAR, p1_autohide); add_pw(PG_TASKBAR, p1_multimon);
	add_pw(PG_TASKBAR, p1_ql);       add_pw(PG_TASKBAR, p1_note);

	/* Page 2: Appearance & Scaling */
	y = HEADER_H + 22;
	p2_dpi_lbl = ui_add(win, UI_LABEL, lx, y + 3, 174, 18, _("Display scaling:"));
	p2_dpi = ui_add(win, UI_COMBO, cx, y, cw, 22, "");
	const char *dpis[] = {"100% (96 DPI)", "125% (120 DPI)", "150% (144 DPI)", "200% (192 DPI)"};
	ui_set_items(p2_dpi, dpis, 4);
	p2_dpi->value = dpi_was = init_dpi;
	y += 38;

	p2_shadow = ui_add(win, UI_CHECK, lx, y, WIN_W - lx * 2, 20, _("Show shadows under menus"));
	p2_shadow->value = init_sh;
	y += 28;
	p2_ffm = ui_add(win, UI_CHECK, lx, y, WIN_W - lx * 2, 20, _("Snap windows to screen edges and corners"));
	p2_ffm->value = init_ffm;
	y += 38;
	p2_note = ui_add(win, UI_LABEL, lx, y, WIN_W - lx * 2, 48,
	                 _("For fonts, color schemes, wallpapers, keyboard layouts and per-app window rules, open Control Panel from the Start menu."));
	add_pw(PG_LOOK, p2_dpi_lbl); add_pw(PG_LOOK, p2_dpi);
	add_pw(PG_LOOK, p2_shadow);  add_pw(PG_LOOK, p2_ffm);
	add_pw(PG_LOOK, p2_note);

	/* Page 3: Finish / Summary */
	p3_title = ui_add(win, UI_LABEL, rx, 24, rw, 24, _("Ready to Finish"));
	p3_title->value = 1;
	p3_summary = ui_add(win, UI_LABEL, rx, 58, rw, 180, "");
	p3_hint = ui_add(win, UI_LABEL, rx, WIN_H - FOOTER_H - 42, rw, 34,
	                 _("Click Finish to save your settings and apply them immediately."));
	add_pw(PG_SUMMARY, p3_title);
	add_pw(PG_SUMMARY, p3_summary);
	add_pw(PG_SUMMARY, p3_hint);

	/* Footer buttons */
	int by = WIN_H - FOOTER_H + 11, bw = 88, bh = 24;
	b_cancel = ui_add(win, UI_BUTTON, WIN_W - 14 - bw, by, bw, bh, _("Cancel"));
	b_cancel->is_cancel = 1;
	b_cancel->on_change = on_cancel;
	b_next = ui_add(win, UI_BUTTON, WIN_W - 14 - bw * 2 - 12, by, bw, bh, _("Next >"));
	b_next->is_default = 1;
	b_next->on_change = on_next;
	b_back = ui_add(win, UI_BUTTON, WIN_W - 14 - bw * 3 - 18, by, bw, bh, _("< Back"));
	b_back->on_change = on_back;

	show_page(PG_WELCOME);
	ui_show(win);
	ui_run();
	return 0;
}
