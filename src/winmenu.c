/* The window menu, as Windows 2000's: Restore, Move, Size, Minimize, Maximize, Close (in bold: the default,
 * what double-clicking the window's icon does), with Always on Top and, with more than one monitor, Move to
 * Another Monitor. It opens from the title bar (right-click), the window's icon, Alt+Space and its taskbar
 * button, which also has End Process. */
#include "deskpad.h"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static Client *menu_client;   /* the window the open menu is about */
static struct { Client *c; Time at; } icon_click;   /* (the icon clicked, for a double click) */

static int alive(const Client *c)
{
	for (const Client *k = clients; k; k = k->next)
		if (k == c)
			return 1;
	return 0;
}

static Client *target(void)
{
	return alive(menu_client) ? menu_client : NULL;
}

static void do_restore(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (!c)
		return;
	if (c->maximized && !c->iconic)
		client_toggle_max(c);
	else if (c->snapped && !c->iconic)
		client_snap(c, SNAP_NONE, 0);
	client_activate(c);
}

static void do_move(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (c) {
		client_activate(c);
		frame_keyboard(c, 0);
	}
}

static void do_size(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (c) {
		client_activate(c);
		frame_keyboard(c, 1);
	}
}

static void do_minimize(const MenuItem *it)
{
	(void)it;
	client_iconify(target());
}

static void do_maximize(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (!c)
		return;
	client_activate(c);
	if (!c->maximized)
		client_toggle_max(c);
}

static void do_on_top(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (c)
		client_set_above(c, !c->above);
}

static void do_own_title_bar(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (c)
		client_keep_own_title_bar(c, client_own_title_bar(c) != 2);
}

static void do_all_desktops(const MenuItem *it)
{
	(void)it;
	Client *c = target();
	if (c)
		client_set_desktop(c, c->desktop < 0 ? cur_desktop : -1);
}

static void do_move_desktop(const MenuItem *it)
{
	Client *c = target();
	if (c)
		client_set_desktop(c, (int)(intptr_t)it->data);
}

static void do_monitor(const MenuItem *it)
{
	Client *c = target();
	if (c)
		client_to_monitor(c, it->data ? -1 : 1);
}

static void do_end(const MenuItem *it)
{
	(void)it;
	client_end_process(target());
}

static void do_close(const MenuItem *it)
{
	(void)it;
	client_close(target());
}

/* the program's process ended, as Task Manager's End Process: asked first (TERM), made to (KILL) if it's still
   there two seconds on. A window whose process can't be known (another machine's): its connection cut. */
void client_end_process(Client *c)
{
	long pid;
	if (!c)
		return;
	if (!client_pid(c, &pid) || pid == (long)getpid()) {
		XKillClient(dpy, c->win);
		return;
	}
	char cmd[200];
	snprintf(cmd, sizeof cmd, "kill -TERM %ld 2>/dev/null; sleep 2; kill -0 %ld 2>/dev/null && kill -KILL %ld", pid,
	         pid, pid);
	spawn(cmd);
}

void winmenu_open(Client *c, int x, int y, int from_taskbar)
{
	static MenuItem items[17];
	static MenuItem desk_items[9];
	static char desk_labels[9][32];
	static char close_keys[64];
	if (!c)
		return;
	menu_client = c;
	int fixed = c->dialog || (c->maxw && c->maxw == c->minw && c->maxh == c->minh);
	int still = c->maximized || c->fullscreen;   /* (Windows 2000: a maximized window doesn't move or size) */
	hotkey_text(HK_CLOSE, close_keys, sizeof close_keys);
	int n = 0;
	items[n++] = (MenuItem){.label = _("Restore"), .action = do_restore,
	                        .disabled = !c->iconic && !c->maximized && !c->snapped};
	items[n++] = (MenuItem){.label = _("Move"), .action = do_move, .disabled = still || c->iconic};
	items[n++] = (MenuItem){.label = _("Size"), .action = do_size, .disabled = still || c->iconic || fixed};
	items[n++] = (MenuItem){.label = _("Minimize"), .action = do_minimize, .disabled = c->iconic};
	items[n++] = (MenuItem){.label = _("Maximize"), .action = do_maximize,
	                        .disabled = fixed || (c->maximized && !c->iconic)};
	items[n++] = (MenuItem){.separator = 1};
	items[n++] = (MenuItem){.label = _("Always on Top"), .action = do_on_top, .checked = c->above};
	items[n++] = (MenuItem){.label = _("On All Desktops"), .action = do_all_desktops, .checked = c->desktop < 0};
	int own = client_own_title_bar(c);
	if (own)   /* (a program that draws its own buttons, and got Deskpad's title bar as well) */
		items[n++] = (MenuItem){.label = _("Use the Program's Own Title Bar"), .action = do_own_title_bar,
		                        .checked = own == 2};
	if (num_desktops > 1) {
		for (int i = 0; i < num_desktops && i < 9; i++) {
			snprintf(desk_labels[i], sizeof desk_labels[i], _("Desktop %d"), i + 1);
			desk_items[i] = (MenuItem){.label = desk_labels[i], .action = do_move_desktop,
			                           .data = (const void *)(intptr_t)i, .checked = c->desktop == i};
		}
		items[n++] = (MenuItem){.label = _("Move to Desktop"), .sub = desk_items, .nsub = num_desktops};
	}
	if (monitor_count() > 1) {
		items[n++] = (MenuItem){.label = _("Move to the Next Monitor"), .action = do_monitor,
		                        .disabled = c->fullscreen};
		items[n++] = (MenuItem){.label = _("Move to the Previous Monitor"), .action = do_monitor, .data = c,
		                        .disabled = c->fullscreen};
	}
	items[n++] = (MenuItem){.separator = 1};
	if (from_taskbar)
		items[n++] = (MenuItem){.label = _("End Process"), .action = do_end};
	items[n++] = (MenuItem){.label = _("Close"), .action = do_close, .bold = 1, .keys = *close_keys ? close_keys : NULL};
	menu_popup(items, n, x, y);
}

/* the icon clicked: its menu, under the icon (a second click there, soon enough: the window closed) */
void winmenu_icon(Client *c, Time t)
{
	int l, r, tp, b;
	frame_extents(c, &l, &r, &tp, &b);
	icon_click.c = c, icon_click.at = t;
	/* (right to left the icon's at the caption's right end, and x is where the menu's right edge goes) */
	winmenu_open(c, wm_rtl ? c->x + c->w + r - BORDER : c->x - l + BORDER, c->y - tp + BORDER + TITLE_H, 0);
}

int winmenu_double_click(XButtonEvent *e)
{
	Client *c = icon_click.c;
	if (e->button != Button1 || !c || !alive(c) || e->time - icon_click.at >= (Time)input_double_click())
		return 0;
	int l, r, t, b;
	frame_extents(c, &l, &r, &t, &b);
	int fx = e->x_root - (c->x - l), fy = e->y_root - (c->y - t);
	if (frame_hit(c, fx, fy) != HIT_ICON)
		return 0;
	icon_click.c = NULL;
	menu_close();
	client_close(c);
	return 1;
}
