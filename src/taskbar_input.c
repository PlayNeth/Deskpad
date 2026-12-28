/* The taskbar: the pointer on it (pressing, releasing, moving, leaving) and the number keys. */
#include "taskbar_internal.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>

/* ---- input ---- */

static int task_index(int x, int y)
{
	for (int i = 0; i < tb_ntasks; i++)
		if (x >= tb_tasks[i].x && x < tb_tasks[i].x + tb_tasks[i].w && y >= tb_tasks[i].y &&
		    y < tb_tasks[i].y + tb_tasks[i].h)
			return i;
	return -1;
}

static Client *task_at(int x, int y)
{
	int i = task_index(x, y);
	return i >= 0 ? tb_tasks[i].c : NULL;
}

/* the wheel over a program's button with several windows: from one to the next (down) or back (up), each
   brought to the front in turn */
static void group_wheel(int g, int down)
{
	Group *gr = &tb_groups[g];
	if (gr->nwin < 2)
		return;
	int at = -1;
	for (int i = 0; i < gr->nwin; i++)
		if (gr->win[i] == active)
			at = i;
	int to = at < 0 ? (down ? 0 : gr->nwin - 1) : (at + (down ? 1 : gr->nwin - 1)) % gr->nwin;
	client_activate(gr->win[to]);
	taskbar_draw();
}

/* a point across a bar (the main one or another monitor's) as it's drawn: right to left, from its right */
static int across(Window w, int px)
{
	if (!wm_rtl)
		return px;
	int x, y, bw, bh;
	tb_bar_rect(&x, &y, &bw, &bh);
	for (int s = 0; s < tb_nsub_bars; s++)
		if (tb_sub_bars[s].w == w)
			bw = tb_sub_bars[s].bw;
	return wm_flip(px, bw);
}

/* a place along the main bar, logical, on the screen (right to left, the bar's laid out from its right) */
static int on_screen(int x)
{
	const MonRect *m = taskbar_mon();
	return wm_rtl ? m->x + m->w - wm_px(x) : m->x + wm_px(x);
}

/* the taskbar's events in its own, logical, pixels (it's drawn in them); x_root and y_root stay the screen's */
static XButtonEvent logical_button(const XButtonEvent *e)
{
	XButtonEvent l = *e;
	l.x = wm_lx(across(l.window, l.x)), l.y = wm_lx(l.y);
	return l;
}

void taskbar_press(XButtonEvent *e0)
{
	XButtonEvent ev = logical_button(e0), *e = &ev;
	for (int s = 0; s < tb_nsub_bars; s++) {
		if (tb_sub_bars[s].w == e->window) {
			SubBar *sb = &tb_sub_bars[s];
			for (int i = 0; i < sb->nt; i++)
				if (e->x >= sb->tx[i] && e->x < sb->tx[i] + sb->tw[i]) {
					Client *c = sb->t[i];
					if (e->button == Button1) {
						if (c == active && !c->iconic)
							client_iconify(c);
						else
							client_activate(c);
					} else if (e->button == Button3)
						winmenu_open(c, e->x_root, e->y_root, 1);
					taskbar_draw();
					return;
				}
			return;
		}
	}
	if (settings.auto_hide && tb_hidden) {
		taskbar_enter(tb_bar);
		return;
	}
	tb_tip_hide();
	if (!tb_is_vertical() && settings.modern && (e->button == Button4 || e->button == Button5)) {
		int g = tb_group_at(e->x, e->y);
		if (g >= 0)
			group_wheel(g, e->button == Button5);
		return;
	}
	if (!tb_is_vertical() && settings.modern && e->button == Button2) {   /* (middle-click: a new window of that program) */
		if ((tb_g_pressed = tb_group_at(e->x, e->y)) >= 0) {
			tb_g_hover = tb_g_pressed;
			tb_g_button = Button2;
		}
		return;
	}
	if (e->button == Button2 && settings.middle_close && !settings.modern) {   /* (the labels: that window closed) */
		Client *c = task_at(e->x, e->y);
		if (c)
			client_close(c);
		return;
	}
	if (e->button != Button1)
		return;   /* (a right-click acts on release, below) */
	if (tb_is_vertical()) {
		if (e->x >= 4 && e->x < L_TASKBAR_SIDE_W - 4 && e->y >= 4 && e->y < 4 + TASK_H) {
			taskbar_start_menu();
			return;
		}
	} else {
		int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;
		if (e->x >= 2 && e->x < 2 + START_W && e->y >= by && e->y < by + TASK_H) {
			taskbar_start_menu();
			return;
		}
	}
	if (tb_pager_x0 >= 0 && e->x >= tb_pager_x0 && e->x < tb_pager_x1 && e->y >= tb_pager_y0 && e->y < tb_pager_y1) {
		int pw = tb_is_vertical() ? (tb_pager_x1 - tb_pager_x0) / num_desktops : 20;
		if (tb_is_vertical() && pw < 14)
			pw = 14;
		if (pw < 1)
			pw = 1;
		int d = (e->x - tb_pager_x0) / pw;
		if (d >= 0 && d < num_desktops)
			desktop_switch(d);
		return;
	}
	if (!tb_is_vertical() && tb_clock_x0 >= 0 && e->x >= tb_clock_x0 && e->x < tb_clock_x1) {
		/* (from the notification area's end: right to left, its left end, the calendar opening rightwards) */
		calendar_toggle(on_screen(tb_area_right + 2), tb_popup_y() + (settings.tb_edge == EDGE_TOP ? wm_px(220) : 0));
		return;
	}
	if (!tb_is_vertical() && tb_desk_at(e->x, e->y)) {
		tb_desk_pressed = tb_desk_hover = 1;
		taskbar_draw();
		return;
	}
	if (!tb_is_vertical() && settings.modern) {
		if ((tb_g_pressed = tb_group_at(e->x, e->y)) >= 0) {
			tb_g_hover = tb_g_pressed;
			tb_g_button = (int)e->button;
			tb_pin_press_x = tb_groups[tb_g_pressed].pinned ? e->x : -1;
			tb_pin_dragging = 0;
			taskbar_draw();
		}
		return;
	}
	if (!tb_is_vertical() && (tb_ql_pressed = tb_ql_at(e->x, e->y)) >= 0) {
		tb_ql_hover = tb_ql_pressed;
		tb_pin_press_x = e->x;
		tb_pin_dragging = 0;
		taskbar_draw();
		return;
	}
	tb_pressed_task = task_at(e->x, e->y);
	if (tb_pressed_task)
		taskbar_draw();
}

/* the modern buttons: a click opens the program (nothing running), shows or minimizes its window
 * (one), or lists its windows (several); middle- or Shift+click opens another one */
static void group_release(XButtonEvent *e)
{
	int g = tb_group_at(e->x, e->y), was = tb_g_pressed;
	tb_g_pressed = -1;
	tb_pin_press_x = -1;
	if (tb_pin_dragging) {   /* (a pin dragged to its new place: kept there) */
		tb_pin_dragging = 0;
		tb_ql_save();
		taskbar_draw();
		return;
	}
	if (e->button == Button3) {   /* (Shift+right-click: the window's own menu, as Windows 7 had it) */
		if (g >= 0 && (e->state & ShiftMask) && tb_groups[g].nwin)
			winmenu_open(tb_groups[g].win[tb_groups[g].nwin - 1], e->x_root, e->y_root, 1);
		else if (g >= 0)
			tb_group_context(&tb_groups[g], e->x_root);
		else if (e->x >= 2 + START_W)
			tb_bar_menu(e->x_root, e->y_root);
		return;
	}
	if (g < 0 || g != was || (int)e->button != tb_g_button) {
		taskbar_draw();
		return;
	}
	Group *gr = &tb_groups[g];
	if (e->button == Button2 && settings.middle_close && gr->nwin)
		client_close(tb_group_last_used(gr));   /* (set to close: the program's window; of several, the last used) */
	else if (e->button == Button2 || (e->state & ShiftMask) || !gr->nwin)
		tb_group_launch(gr);
	else if (gr->nwin == 1) {
		Client *c = gr->win[0];
		if (c == active && !c->iconic)
			client_iconify(c);
		else
			client_activate(c);
	} else
		tb_window_list(gr, on_screen(gr->x));   /* (its left; right to left, its right) */
	taskbar_draw();
}

/* Super+1..9, 0: the program on the taskbar's nth button (the classic taskbar: Quick Launch's nth icon), as
   Windows 7 had it: opened when it isn't running; its window brought up, or minimized when it's in front; with
   several, the last one used, then the next at each press. With Shift: another one opened. */
int taskbar_number_key(int n, int shift)
{
	if (!settings.modern) {
		int idx[MAX_PINNED], np = tb_ql_visible(idx);
		const char *name, *cmd, *icon;
		if (n >= np || !settings.show_quick_launch || !apps_find(tb_pinned[idx[n]], &name, &cmd, &icon))
			return 0;
		spawn(cmd);
		return 1;
	}
	tb_build_groups();
	if (n >= tb_ngroups)
		return 0;
	Group *g = &tb_groups[n];
	if (shift || !g->nwin)
		tb_group_launch(g);
	else if (g->nwin == 1 && g->win[0] == active && !active->iconic)
		client_iconify(active);
	else if (tb_group_active(g))
		group_wheel(n, 1);
	else
		client_activate(tb_group_last_used(g));
	taskbar_draw();
	return 1;
}

void taskbar_release(XButtonEvent *e0)
{
	XButtonEvent ev = logical_button(e0), *e = &ev;
	if (e->window != tb_bar)
		return;
	if (!tb_is_vertical() && settings.modern && !tb_desk_pressed && (e->button == Button3 || tb_g_pressed >= 0)) {
		group_release(e);
		return;
	}
	if (e->button == Button3) {   /* right-click: a Quick Launch button's or a window's menu */
		int q = tb_is_vertical() ? -1 : tb_ql_at(e->x, e->y), idx[MAX_PINNED];
		Client *c = task_at(e->x, e->y);
		if (q >= 0 && q < tb_ql_visible(idx)) {
			const char *name, *cmd, *icon;
			if (apps_find(tb_pinned[idx[q]], &name, &cmd, &icon))
				tb_app_context(tb_pinned[idx[q]], cmd, e->x_root, e->y_root);
		} else if (c)
			winmenu_open(c, e->x_root, e->y_root, 1);
		else if (tb_is_vertical() ? e->y >= 4 + TASK_H : e->x >= 2 + START_W)
			tb_bar_menu(e->x_root, e->y_root);
		return;
	}
	if (e->button != Button1)
		return;
	if (tb_desk_pressed) {
		tb_desk_pressed = 0;
		if (tb_desk_at(e->x, e->y))
			taskbar_show_desktop();
		taskbar_draw();
		return;
	}
	if (tb_ql_pressed >= 0) {
		int q = tb_ql_pressed, idx[MAX_PINNED], n = tb_ql_visible(idx);
		tb_ql_pressed = -1;
		tb_pin_press_x = -1;
		if (tb_pin_dragging) {
			tb_pin_dragging = 0;
			tb_ql_save();
			taskbar_draw();
			return;
		}
		if (tb_ql_at(e->x, e->y) == q && q < n) {
			const char *name, *cmd, *icon;
			if (apps_find(tb_pinned[idx[q]], &name, &cmd, &icon))
				spawn(cmd);
		}
		taskbar_draw();
		return;
	}
	Client *c = tb_pressed_task;
	tb_pressed_task = NULL;
	if (!c)
		return;
	/* the window may have closed while the button was held */
	if (client_alive(c) && task_at(e->x, e->y) == c) {
		if (c == active && !c->iconic)
			client_iconify(c);   /* clicking the active window's button minimizes it */
		else
			client_activate(c);
	}
	taskbar_draw();
}

void taskbar_motion(XMotionEvent *e0)
{
	XMotionEvent ev = *e0, *e = &ev;
	ev.x = wm_lx(across(ev.window, ev.x)), ev.y = wm_lx(ev.y);
	if (e->window != tb_bar)
		return;
	/* a pin held and moved: dragged along to a new place (Quick Launch's, or the pinned programs') */
	if (!tb_is_vertical() && tb_pin_press_x >= 0 && (e->state & Button1Mask) && (tb_pin_dragging ||
	                                                                             abs(e->x - tb_pin_press_x) > 5)) {
		int from = settings.modern ? tb_g_pressed : tb_ql_pressed;
		if (!tb_pin_dragging)
			tb_tip_hide();
		tb_pin_dragging = 1;
		if (from >= 0) {
			int to = settings.modern ? tb_pin_slot(e->x, tb_ngroups ? tb_groups[0].x : 0, GROUP_W) : tb_pin_slot(e->x,
			                                                                                                     tb_ql_x, QL_W);
			if (to != from) {
				tb_pin_move(from, to);
				if (settings.modern)
					tb_g_pressed = tb_g_hover = to;
				else
					tb_ql_pressed = tb_ql_hover = to;
				taskbar_draw();
			}
		}
		return;
	}
	int d = tb_is_vertical() ? 0 : tb_desk_at(e->x, e->y);
	if (d != tb_desk_hover) {
		tb_desk_hover = d;
		taskbar_draw();
	}
	if (d) {
		static const char desk_tip[] = N_("Show desktop");   /* (its address is the tooltip's owner) */
		tb_tip_want(desk_tip, _(desk_tip), e->x_root);
		return;
	}
	if (tb_clock_x0 >= 0 && e->x >= tb_clock_x0 && e->x < tb_clock_x1 && e->y >= tb_clock_y0) {
		if (tb_g_hover >= 0 || tb_ql_hover >= 0) {
			tb_g_hover = tb_ql_hover = -1;
			taskbar_draw();
		}
		tb_clock_tip_want(e->x_root);
		return;
	}
	if (!tb_is_vertical() && settings.modern) {
		int g = tb_group_at(e->x, e->y);
		if (g != tb_g_hover) {
			tb_g_hover = g;
			taskbar_draw();
		}
		if (g < 0) {
			tb_tip_want(NULL, "", 0);
			return;
		}
		/* the tooltip: the program, its window's title, or how many windows it has */
		static char tip[300];
		const Group *gr = &tb_groups[g];
		if (gr->nwin == 1)
			snprintf(tip, sizeof tip, "%s", gr->win[0]->title);
		else if (gr->nwin > 1)
			snprintf(tip, sizeof tip, P_("%s (%d window)", "%s (%d windows)", gr->nwin), tb_group_name(gr), gr->nwin);
		else
			snprintf(tip, sizeof tip, "%s", tb_group_name(gr));
		tb_tip_want(gr->key, tip, e->x_root);
		return;
	}
	int q = tb_is_vertical() ? -1 : tb_ql_at(e->x, e->y);
	if (q != tb_ql_hover) {
		tb_ql_hover = q;
		taskbar_draw();
	}
	if (q >= 0) {   /* the app's name */
		int idx[MAX_PINNED];
		tb_ql_visible(idx);
		const char *name, *cmd, *icon;
		if (apps_find(tb_pinned[idx[q]], &name, &cmd, &icon))
			tb_tip_want(tb_pinned[idx[q]], name, e->x_root);
		return;
	}
	int t = task_index(e->x, e->y);
	if (t >= 0 && tb_tasks[t].cut)   /* a title that didn't fit, whole */
		tb_tip_want(tb_tasks[t].c, tb_tasks[t].c->title, e->x_root);
	else
		tb_tip_want(NULL, "", 0);
}

void taskbar_leave(void)
{
	if (tb_desk_hover && !tb_desk_pressed) {
		tb_desk_hover = 0;
		taskbar_draw();
	}
	if (tb_ql_hover >= 0 && tb_ql_pressed < 0) {
		tb_ql_hover = -1;
		taskbar_draw();
	}
	if (tb_g_hover >= 0 && tb_g_pressed < 0) {
		tb_g_hover = -1;
		taskbar_draw();
	}
	tb_tip_hide();
	if (settings.auto_hide && !tb_hidden)
		tb_hide_due = now_ms() + HIDE_DELAY;
}
