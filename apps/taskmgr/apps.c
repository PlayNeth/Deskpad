/* The Applications tab: the windows on the taskbar (_NET_CLIENT_LIST), whether each is answering (_NET_WM_PING),
 * and End Task, Switch To and New Task, as Windows had them. */
#define _GNU_SOURCE
#include "taskmgr.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PING_LATE 5.0   /* (seconds without an answer: Not Responding) */

typedef struct {
	Window w;
	double ping_sent, pong;   /* (monotonic seconds; ping_sent 0: none waiting) */
	int pings;                /* (it takes _NET_WM_PING) */
	int iconed, has_icon;     /* (its icon looked for, and registered for the list) */
	int seen;
} AppWin;

static Widget *list, *end_btn, *switch_btn, *new_btn;
static AppWin *wins;
static int nwins;
static Atom a_client_list, a_net_name, a_utf8, a_type, a_state, a_skip, a_protocols, a_ping, a_pid, a_icon,
    a_active, a_close, a_max_v, a_max_h;

static void atoms(void)
{
	Display *d = ui_display();
	if (a_client_list)
		return;
	a_client_list = XInternAtom(d, "_NET_CLIENT_LIST", False);
	a_net_name = XInternAtom(d, "_NET_WM_NAME", False);
	a_utf8 = XInternAtom(d, "UTF8_STRING", False);
	a_type = XInternAtom(d, "_NET_WM_WINDOW_TYPE", False);
	a_state = XInternAtom(d, "_NET_WM_STATE", False);
	a_skip = XInternAtom(d, "_NET_WM_STATE_SKIP_TASKBAR", False);
	a_protocols = XInternAtom(d, "WM_PROTOCOLS", False);
	a_ping = XInternAtom(d, "_NET_WM_PING", False);
	a_pid = XInternAtom(d, "_NET_WM_PID", False);
	a_icon = XInternAtom(d, "_NET_WM_ICON", False);
	a_active = XInternAtom(d, "_NET_ACTIVE_WINDOW", False);
	a_close = XInternAtom(d, "_NET_CLOSE_WINDOW", False);
	a_max_v = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	a_max_h = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
}

static unsigned char *prop(Window w, Atom a, Atom type, unsigned long *n)
{
	Atom at;
	int fmt;
	unsigned long after;
	unsigned char *data = NULL;
	*n = 0;
	if (XGetWindowProperty(ui_display(), w, a, 0, 1 << 20, False, type, &at, &fmt, n, &after, &data) != Success || !data ||
	    fmt != (type == a_utf8 ? 8 : 32)) {   /* (a window can say anything: only what's the size it's read as) */
		if (data)
			XFree(data);
		*n = 0;
		return NULL;
	}
	return data;
}

static int has_atom(Window w, Atom a, Atom which)
{
	unsigned long n;
	Atom *v = (Atom *)prop(w, a, XA_ATOM, &n);
	int r = 0;
	for (unsigned long i = 0; i < n; i++)
		if (v[i] == which)
			r = 1;
	if (v)
		XFree(v);
	return r;
}

/* a program's window: not a panel, the desktop, a menu or a dialog, nor one asking to be left off the taskbar */
static int listed(Window w)
{
	static const char *const skip[] = {"_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_DOCK",
	                                   "_NET_WM_WINDOW_TYPE_TOOLBAR", "_NET_WM_WINDOW_TYPE_MENU",
	                                   "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_UTILITY",
	                                   "_NET_WM_WINDOW_TYPE_NOTIFICATION"};
	Window owner;
	if (has_atom(w, a_state, a_skip) || (XGetTransientForHint(ui_display(), w, &owner) && owner))
		return 0;   /* (dialogs belong to their window: not listed, as Windows left owned windows out) */
	for (size_t i = 0; i < sizeof skip / sizeof *skip; i++)
		if (has_atom(w, a_type, XInternAtom(ui_display(), skip[i], False)))
			return 0;
	return 1;
}

static void title_of(Window w, char *out, size_t n)
{
	unsigned long len;
	unsigned char *t = prop(w, a_net_name, a_utf8, &len);
	if (t && len) {
		snprintf(out, n, "%.*s", (int)len, t);
		XFree(t);
		return;
	}
	if (t)
		XFree(t);
	char *name = NULL;
	if (XFetchName(ui_display(), w, &name) && name) {
		snprintf(out, n, "%s", name);
		XFree(name);
	} else
		snprintf(out, n, "%s", "");
}

static pid_t pid_of(Window w)
{
	unsigned long n;
	unsigned long *v = (unsigned long *)prop(w, a_pid, XA_CARDINAL, &n);
	pid_t p = n ? (pid_t)v[0] : 0;
	if (v)
		XFree(v);
	return p;
}

/* the window's own icon, the smallest of its sizes that's at least 16 (registered as "#w<id>") */
static void register_icon(AppWin *a)
{
	unsigned long n;
	unsigned long *v = (unsigned long *)prop(a->w, a_icon, XA_CARDINAL, &n);
	a->iconed = 1;
	if (!v)
		return;
	unsigned long best = 0, bw = 0, i = 0;
	while (i + 2 <= n) {
		unsigned long w = v[i], h = v[i + 1];
		if (!w || !h || w > 1024 || h > 1024 || i + 2 + w * h > n)
			break;
		if (!bw || (w >= 16 && (bw < 16 || w < bw)) || (bw < 16 && w > bw))
			best = i, bw = w;
		i += 2 + w * h;
	}
	if (bw) {
		unsigned long w = v[best], h = v[best + 1];
		uint32_t *px = malloc(w * h * sizeof *px);
		if (px) {
			icons_from_longs(v + best + 2, px, w * h);
			char name[32];
			snprintf(name, sizeof name, "#w%lx", a->w);
			icons_register(name, 16, px, (int)w, (int)h);
			a->has_icon = 1;
			free(px);
		}
	}
	XFree(v);
}

/* ---------- not responding ---------- */

static void ping(AppWin *a)
{
	if (!a->pings || a->ping_sent)
		return;
	Display *d = ui_display();
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = a->w;
	e.xclient.message_type = a_protocols;
	e.xclient.format = 32;
	e.xclient.data.l[0] = (long)a_ping;
	e.xclient.data.l[1] = CurrentTime;
	e.xclient.data.l[2] = (long)a->w;
	XSendEvent(d, a->w, False, NoEventMask, &e);
	a->ping_sent = now_sec();
}

static int hung(const AppWin *a)
{
	return a->ping_sent && now_sec() - a->ping_sent > PING_LATE;
}

/* the answers come to the root window (every program's: the window manager's own pings' too) */
int apps_event(XEvent *e)
{
	if (e->type != ClientMessage || e->xclient.message_type != a_protocols || (Atom)e->xclient.data.l[0] != a_ping ||
	    e->xclient.window != DefaultRootWindow(ui_display()))
		return 0;
	for (int i = 0; i < nwins; i++)
		if (wins[i].w == (Window)e->xclient.data.l[2]) {
			wins[i].ping_sent = 0;
			wins[i].pong = now_sec();
		}
	return 0;
}

/* ---------- the list ---------- */

static AppWin *find(Window w)
{
	for (int i = 0; i < nwins; i++)
		if (wins[i].w == w)
			return &wins[i];
	return NULL;
}

void apps_refresh(void)
{
	atoms();
	Display *d = ui_display();
	unsigned long n;
	Window *cl = (Window *)prop(DefaultRootWindow(d), a_client_list, XA_WINDOW, &n);
	for (int i = 0; i < nwins; i++)
		wins[i].seen = 0;
	Window was = list->value >= 0 && list->value < nwins ? wins[list->value].w : None;
	for (unsigned long i = 0; i < n; i++) {
		AppWin *a = find(cl[i]);
		if (!a) {
			if (!listed(cl[i]))
				continue;
			AppWin *g = realloc(wins, (size_t)(nwins + 1) * sizeof *wins);
			if (!g)
				break;
			wins = g;
			a = &wins[nwins++];
			memset(a, 0, sizeof *a);
			a->w = cl[i];
			a->pings = has_atom(cl[i], a_protocols, a_ping);
		}
		a->seen = 1;
	}
	if (cl)
		XFree(cl);
	for (int i = 0; i < nwins; i++)
		if (!wins[i].seen) {
			memmove(&wins[i], &wins[i + 1], (size_t)(nwins - i - 1) * sizeof *wins);
			nwins--, i--;
		}
	char **items = calloc((size_t)(nwins ? nwins : 1), sizeof *items);
	char **icons = calloc((size_t)(nwins ? nwins : 1), sizeof *icons);
	if (!items || !icons) {
		free(items);
		free(icons);
		return;
	}
	int sel = -1;
	for (int i = 0; i < nwins; i++) {
		AppWin *a = &wins[i];
		if (!a->iconed)
			register_icon(a);
		ping(a);
		char title[300], t[400];
		title_of(a->w, title, sizeof title);
		snprintf(t, sizeof t, "%s\t%s", title, hung(a) ? _("Not Responding") : _("Running"));
		items[i] = strdup(t);
		icons[i] = malloc(32);
		if (icons[i] && a->has_icon)
			snprintf(icons[i], 32, "#w%lx", a->w);
		else if (icons[i])   /* (none of its own: a program's) */
			snprintf(icons[i], 32, "applications-other");
		if (a->w == was)
			sel = i;
	}
	int scroll = list->scroll;
	ui_set_items(list, (const char *const *)items, nwins);
	ui_set_item_icons(list, (const char *const *)icons, nwins);
	list->value = sel;
	list->scroll = scroll;
	for (int i = 0; i < nwins; i++)
		free(items[i]), free(icons[i]);
	free(items);
	free(icons);
	end_btn->disabled = switch_btn->disabled = sel < 0;
	ui_damage(list);
	ui_damage(end_btn);
	ui_damage(switch_btn);
}

static Window picked_win(void)
{
	return list->value >= 0 && list->value < nwins ? wins[list->value].w : None;
}

static void root_message(Window w, Atom type, long a0, long a1, long a2, long a3)
{
	Display *d = ui_display();
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = w;
	e.xclient.message_type = type;
	e.xclient.format = 32;
	e.xclient.data.l[0] = a0;
	e.xclient.data.l[1] = a1;
	e.xclient.data.l[2] = a2;
	e.xclient.data.l[3] = a3;
	XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(d);
}

/* Switch To: that window up (and Task Manager out of the way, with Minimize On Use) */
static void activate(Window x)
{
	if (!x)
		return;
	root_message(x, a_active, 2, CurrentTime, 0, 0);
	if (minimize_on_use()) {
		XIconifyWindow(ui_display(), win->xwin, DefaultScreen(ui_display()));
		XFlush(ui_display());
	}
}

static void switch_to(Widget *w)
{
	(void)w;
	activate(picked_win());
}

/* End Now: a program that doesn't answer is stopped (its process), as Windows offered */
static void end_now(int yes, void *arg)
{
	pid_t p = (pid_t)(intptr_t)arg;
	if (yes && p > 1 && kill(p, SIGKILL) != 0)
		ui_message(_("Task Manager"), _("The program could not be ended: access is denied."));
}

static void ask_end_now(Window w)
{
	char title[300], t[600];
	title_of(w, title, sizeof title);
	pid_t p = pid_of(w);
	if (p <= 1) {
		ui_message(title, _("This program is not responding, and which process it is can't be told."));
		return;
	}
	snprintf(t, sizeof t, _("This program is not responding.\n\n%s\n\nTo return to Deskpad and check the status of the "
	                        "program, click Cancel.\n\nIf you choose to end the program immediately, you will lose any "
	                        "unsaved data. To end the program now, click End Now."),
	         title);
	ui_confirm(_("End Program"), t, "dialog-warning", _("End Now"), _("Cancel"), end_now, (void *)(intptr_t)p);
}

static void close_check(void *arg)
{
	Window w = (Window)(uintptr_t)arg;
	AppWin *a = find(w);
	if (a && hung(a))   /* (still there, and not answering: it's stuck) */
		ask_end_now(w);
}

static void end_window(Window w)
{
	AppWin *a = find(w);
	if (!a)
		return;
	if (hung(a)) {
		ask_end_now(w);
		return;
	}
	root_message(w, a_close, CurrentTime, 2, 0, 0);
	ui_timer((int)(PING_LATE * 1000) + 1500, close_check, (void *)(uintptr_t)w);
}

static void end_task(Widget *wd)
{
	(void)wd;
	end_window(picked_win());
}

void apps_key_delete(void)
{
	end_task(NULL);
}

static void new_task_btn(Widget *w)
{
	(void)w;
	new_task();
}

static void picked(Widget *w)
{
	end_btn->disabled = switch_btn->disabled = w->value < 0;
	ui_damage(end_btn);
	ui_damage(switch_btn);
}

enum { M_SWITCH = 1, M_MIN, M_MAX, M_END, M_PROC };
static Window menu_win;

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	Display *d = ui_display();
	if (!find(menu_win))
		return;
	switch (id) {
	case M_SWITCH: activate(menu_win); break;
	case M_MIN: XIconifyWindow(d, menu_win, DefaultScreen(d)); XFlush(d); break;
	case M_MAX: root_message(menu_win, a_state, 1, (long)a_max_v, (long)a_max_h, 2); break;
	case M_END: end_window(menu_win); break;
	case M_PROC: {
		pid_t p = pid_of(menu_win);
		if (p > 0) {
			tabs->value = TAB_PROCS;
			if (tabs->on_change)
				tabs->on_change(tabs);
			procs_select(p);
		}
		break;
	}
	}
}

static void context(Widget *w, int item, int x, int y)
{
	(void)w;
	if (item < 0 || item >= nwins)
		return;
	menu_win = wins[item].w;
	UiMenuItem m[] = {{.label = _("Switch To"), .id = M_SWITCH, .bold = 1}, {.separator = 1},
	                  {.label = _("Minimize"), .id = M_MIN}, {.label = _("Maximize"), .id = M_MAX},
	                  {.separator = 1}, {.label = _("End Task"), .id = M_END}, {.separator = 1},
	                  {.label = _("Go To Process"), .id = M_PROC, .disabled = pid_of(menu_win) <= 0}};
	ui_menu(win, m, (int)(sizeof m / sizeof *m), x, y, menu_chosen);
}

void apps_page(Widget *t, int page)
{
	atoms();
	/* (pings are answered to the root: heard there) */
	XWindowAttributes wa;
	Display *d = ui_display();
	if (XGetWindowAttributes(d, DefaultRootWindow(d), &wa))
		XSelectInput(d, DefaultRootWindow(d), wa.your_event_mask | SubstructureNotifyMask);
	list = ui_add(win, UI_LIST, 0, 0, 10, 10, "");
	list->view = UI_VIEW_DETAILS;
	list->full_row = 1;
	list->value = -1;
	list->sort_col = -1;
	ui_on_page(list, t, page);
	const char *cols[] = {_("Task"), _("Status")};
	const int widths[] = {300, 100};
	ui_list_columns(list, cols, widths, NULL, 2);
	list->on_change = picked;
	list->on_activate = switch_to;
	list->on_context = context;
	end_btn = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("End Task"));
	end_btn->on_change = end_task;
	switch_btn = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("Switch To"));
	switch_btn->on_change = switch_to;
	new_btn = ui_add(win, UI_BUTTON, 0, 0, 80, 23, _("New Task..."));
	new_btn->on_change = new_task_btn;
	Widget *b[] = {end_btn, switch_btn, new_btn};
	for (int i = 0; i < 3; i++)
		ui_on_page(b[i], t, page);
	end_btn->disabled = switch_btn->disabled = 1;
}

void apps_layout(int x, int y, int w, int h)
{
	list->x = x, list->y = y, list->w = w, list->h = h - 33;
	list->col_w[0] = w - 124 > 150 ? w - 124 : 150;   /* (the rest of the width, by the scroll bar) */
	list->col_w[1] = 100;
	Widget *b[] = {new_btn, switch_btn, end_btn};   /* (right to left, each as wide as its words need) */
	int bx = x + w;
	for (int i = 0; i < 3; i++) {
		int bw = ui_text_w(b[i]->text, 0) + 20;
		b[i]->w = bw < 80 ? 80 : bw;
		bx -= b[i]->w;
		b[i]->x = bx, b[i]->y = y + h - 23;
		bx -= 6;
	}
}
