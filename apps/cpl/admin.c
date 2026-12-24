/* Administrative Tools, as Windows' folder of them is: the programs for looking after the computer (its devices,
 * services, log and disks), each opened with a double-click; what each does in the status bar. */
#include "cpl.h"
#include "icons.h"
#include "sys.h"

#include <X11/keysym.h>
#include <stdlib.h>
#include <stdio.h>

static const struct { const char *name, *program, *icon, *what; } tools[] = {
	{N_("Device Manager"), "deskpad-devices", "deskpad-devices", N_("Shows the hardware and the drivers it uses.")},
	{N_("Disk Cleanup"), "deskpad-cleanup", "deskpad-cleanup", N_("Frees space on a disk: the Trash, caches, old files.")},
	{N_("Disk Defragmenter"), "deskpad-defrag", "deskpad-defrag", N_("Optimizes disks: defragments and trims them.")},
	{N_("Disk Management"), "deskpad-disks", "drive-harddisk", N_("Partitions and formats disks, and checks their health.")},
	{N_("Event Viewer"), "deskpad-events", "deskpad-events", N_("Shows the system's log: errors, warnings, events.")},
	{N_("Services"), "deskpad-services", "deskpad-services", N_("Starts, stops and sets up the system's services.")},
	{N_("System Information"), "deskpad-sysinfo", "deskpad-sysinfo", N_("Describes the computer in full.")},
	{N_("Task Manager"), "deskpad-taskmgr", "utilities-system-monitor", N_("Shows the programs running, and how busy the "
	                                                                        "computer is.")},
};
#define NTOOLS (int)(sizeof tools / sizeof *tools)

static UiWindow *win;
static Widget *list, *status;
static int order[NTOOLS];

static void gone(UiWindow *uw)
{
	(void)uw;
	win = NULL;
}

static void chosen(Widget *w)
{
	char t[200] = "";
	if (w->value >= 0 && w->value < NTOOLS)
		snprintf(t, sizeof t, "%s", _(tools[order[w->value]].what));
	else
		snprintf(t, sizeof t, P_("%d object", "%d objects", NTOOLS), NTOOLS);
	ui_set_text(status, t);
	ui_damage(status);
}

static void opened(Widget *w)
{
	if (w->value >= 0 && w->value < NTOOLS)
		sys_spawn((char *const[]){(char *)tools[order[w->value]].program, NULL});
}

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x + 4, wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f), wd->w - 8, C_TEXT, wd->text);
}

static void layout(UiWindow *uw)
{
	list->x = 0, list->y = 0, list->w = uw->w, list->h = uw->h - 22;
	status->x = 2, status->y = uw->h - 20, status->w = uw->w - 4, status->h = 18;
}

static int by_name(const void *a, const void *b)
{
	return i18n_collate(_(tools[*(const int *)a].name), _(tools[*(const int *)b].name));
}

void admin_applet_open(void)
{
	if (win) {
		XRaiseWindow(ui_display(), win->xwin);
		return;
	}
	win = ui_window(_("Administrative Tools"), 480, 300, 0);
	if (!win)
		return;
	ui_window_icon_named(win, "deskpad-admin");
	win->on_destroy = gone;
	win->on_resize = layout;
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_ICONS;
	const char *names[NTOOLS], *icons[NTOOLS];
	for (int i = 0; i < NTOOLS; i++)
		order[i] = i;
	qsort(order, NTOOLS, sizeof *order, by_name);
	for (int i = 0; i < NTOOLS; i++)
		names[i] = _(tools[order[i]].name), icons[i] = tools[order[i]].icon;
	ui_set_items(list, names, NTOOLS);
	ui_set_item_icons(list, icons, NTOOLS);
	list->value = -1;
	list->on_change = chosen;
	list->on_activate = opened;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	layout(win);
	chosen(list);
	win->focus = list;
	ui_show(win);
}
