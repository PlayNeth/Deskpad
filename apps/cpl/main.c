/* deskpad-control: the Control Panel window, a folder of applets (as in Windows 2000), each opening
 * its Properties sheet. `deskpad-control <applet>` opens one straight away (display, taskbar...). */
#include "cpl.h"
#include "folderopts.h"
#include "applets.h"
#include "icons.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANE_W 190   /* the description pane on the left (Windows 2000's "web view") */

typedef struct {
	const char *name, *id, *description;
	int glyph;   /* (G_THEME: the icon's picture instead) */
	void (*open)(void);
	const char *icon;
} Applet;

/* Network Connections and Bluetooth Devices: deskpad-connections' own windows */
static void network_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-connections", "network", NULL});
}

static void bluetooth_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-connections", "bluetooth", NULL});
}

/* Firewall and Security Center: programs of their own */
static void firewall_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-firewall", NULL});
}

static void programs_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-programs", NULL});
}

static void fonts_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-fonts", NULL});
}

static void security_applet_open(void)
{
	sys_spawn((char *const[]){"deskpad-security", NULL});
}

static void folders_applet_open(void)   /* (the same sheet as Explorer's Tools > Folder Options) */
{
	folderopts_open(0, NULL);
}

/* (common/applets.h: the list the Start menu's search shares) */
#define APPLET(name, id, desc, glyph, open, icon) {name, id, desc, glyph, open, icon},
static const Applet applets[] = {DESKPAD_APPLETS(APPLET)};
#undef APPLET
#define NAPPLETS ((int)(sizeof applets / sizeof *applets))

static UiWindow *win;
static Widget *pane, *list, *status;
static const Applet *shown[NAPPLETS];   /* the list's order: by (translated) name */
static BFont *title_font;

Config *cpl_deskpad_config(char *path, size_t n)
{
	config_path(path, n, "deskpad.conf");
	return config_load(path);
}

/* the left pane: the folder's name big, a rule, then what the selected applet does */
static void draw_pane(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	int x = wd->x + 12, y = wd->y + 16;
	glyph_draw(G_SYSTEM, s->pm, x, y);   /* (Windows showed the folder's icon here) */
	font_draw(title_font, s, x, y + 32 + 6 + font_ascent(title_font), C_TEXT, _("Control Panel"), -1);
	y += 32 + 12 + font_height(title_font);
	gradient(s, x, y, wd->w - 24, 2, C_ACTIVE1, C_WINDOW, 0);   /* (the rule fades out, as in the web view) */
	y += 12;
	BFont *f = ui_font(0), *b = ui_font(1);
	const char *text;
	if (list->value >= 0) {
		font_draw(b, s, x, y + font_ascent(b), C_TEXT, _(shown[list->value]->name), -1);
		y += font_height(b) + 6;
		text = _(shown[list->value]->description);
	} else
		text = _("Use the settings in Control Panel to personalize your computer.\n\nSelect an item to view its description.");
	/* the description, word-wrapped to the pane */
	int maxw = wd->w - 24, lh = font_height(f) + 2;
	const char *p = text;
	while (*p) {
		if (*p == '\n') {
			y += lh;
			p++;
			continue;
		}
		int take = 0, last_sp = -1;
		while (p[take] && p[take] != '\n') {
			int next = take + 1;
			while (p[next] && ((unsigned char)p[next] & 0xc0) == 0x80)
				next++;
			if (font_width(f, p, next) > maxw)
				break;
			if (p[take] == ' ')
				last_sp = take;
			take = next;
		}
		if (p[take] && p[take] != '\n' && last_sp > 0)
			take = last_sp;
		else if (take == 0) {
			take = 1;
			while (p[take] && ((unsigned char)p[take] & 0xc0) == 0x80)
				take++;
		}
		char ln[256];
		snprintf(ln, sizeof ln, "%.*s", take, p);
		font_draw(f, s, x, y + font_ascent(f), C_TEXT, ln, -1);
		y += lh;
		p += take;
		while (*p == ' ')
			p++;
	}
	if (list->value >= 0 && !shown[list->value]->open) {
		y += 8;
		font_draw(f, s, x, y + font_ascent(f), C_GRAYTEXT, _("(coming in a later version)"), -1);
	}
}

/* the applets' icons in the list: the drawn ones (list items carry no theme names) */
static void draw_list_icon(Widget *wd, Surface *s)
{
	const Applet *a = shown[wd->value];
	Picture p = a->glyph == G_THEME ? icons_lookup(a->icon, 32) : 0;
	if (p)
		icons_draw(s, p, wd->x, wd->y, 32);
	else if (a->glyph != G_THEME)
		glyph_draw(a->glyph, s->pm, wd->x, wd->y);
}

static void selected(Widget *wd)
{
	char st[64];
	if (wd->value >= 0)
		snprintf(st, sizeof st, "%s", _(shown[wd->value]->name));
	else
		snprintf(st, sizeof st, P_("%d object", "%d objects", NAPPLETS), NAPPLETS);
	ui_set_text(status, st);
	ui_damage(pane);   /* (its text follows the selection; the toolkit can't see that) */
}

static void open_applet(int i)
{
	if (shown[i]->open)
		shown[i]->open();
	else
		ui_message(_(shown[i]->name), _("This part of the Control Panel is still being written.\nIt arrives in a later version."));
}

static void activated(Widget *wd)
{
	if (wd->value >= 0)
		open_applet(wd->value);
}

static void draw_status(Widget *wd, Surface *s)
{
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	font_draw_fit(ui_font(0), s, wd->x + 4, wd->y + (wd->h - font_height(ui_font(0))) / 2 + font_ascent(ui_font(0)),
	              wd->w - 8, C_TEXT, wd->text);
}

static void layout(UiWindow *uw)
{
	int sh = 20;   /* the status bar */
	pane->x = 0, pane->y = 0, pane->w = PANE_W, pane->h = uw->h - sh - 2;
	list->x = PANE_W, list->y = 0, list->w = uw->w - PANE_W, list->h = uw->h - sh - 2;
	status->x = 2, status->y = uw->h - sh, status->w = uw->w - 4, status->h = sh - 2;
}

static void closed(UiWindow *uw)
{
	ui_quit();   /* (the Control Panel's own window: closing it ends the program, applets and all) */
	(void)uw;
}

static int by_name(const void *a, const void *b)
{
	return i18n_collate(_((*(const Applet *const *)a)->name), _((*(const Applet *const *)b)->name));
}

static int open_by_id(const char *id)
{
	if (!strcmp(id, "shutdown")) {   /* (the Start menu's dialogs: not applets, but this program's) */
		shutdown_dialog_open();
		return 1;
	}
	if (!strcmp(id, "logoff")) {
		logoff_dialog_open();
		return 1;
	}
	if (!strcmp(id, "tray")) {   /* (the tray's arrow's Customize...: the dialog on its own) */
		tray_customize_open();
		return 1;
	}
	for (int i = 0; i < NAPPLETS; i++)
		if (!strcmp(applets[i].id, id) && applets[i].open) {
			applets[i].open();
			return 1;
		}
	return 0;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (ui_init()) {
		fprintf(stderr, "deskpad-control: can't open the display\n");
		return 1;
	}
	if (argc > 1) {   /* one applet on its own: the program ends when it closes */
		if (!open_by_id(argv[1])) {
			fprintf(stderr, "deskpad-control: no applet called %s\n", argv[1]);
			return 2;
		}
		ui_run();
		return 0;
	}
	title_font = font_open(ui_display(), "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=17:bold");
	if (!title_font)
		title_font = ui_font(1);
	win = ui_window(_("Control Panel"), 620, 400, 0);
	if (!win)
		return 1;
	glyph_set_window_icon(win, G_SYSTEM);
	pane = ui_add(win, UI_CUSTOM, 0, 0, PANE_W, 0, "");
	pane->draw = draw_pane;
	list = ui_add(win, UI_LIST, PANE_W, 0, 0, 0, "");
	const char *names[NAPPLETS];
	for (int i = 0; i < NAPPLETS; i++)
		shown[i] = &applets[i];
	qsort(shown, NAPPLETS, sizeof *shown, by_name);
	for (int i = 0; i < NAPPLETS; i++)
		names[i] = _(shown[i]->name);
	ui_set_items(list, names, NAPPLETS);
	list->view = UI_VIEW_ICONS;
	list->draw = draw_list_icon;
	list->on_change = selected;
	list->on_activate = activated;
	status = ui_add(win, UI_CUSTOM, 0, 0, 0, 0, "");
	status->draw = draw_status;
	selected(list);
	win->on_resize = layout;
	win->on_close = closed;
	layout(win);
	win->focus = list;
	ui_show(win);
	ui_run();
	return 0;
}
