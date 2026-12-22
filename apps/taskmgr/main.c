/* deskpad-taskmgr: Task Manager. Its window: the menus, the four tabs, the status bar; sampling on a timer (View >
 * Update Speed); Options > Always On Top (_NET_WM_STATE_ABOVE, on at first, as Windows had it). One runs at a time:
 * starting another brings it up. With --not-responding PID TITLE: only the question whether to end a program that
 * doesn't answer (the window manager asks it). */
#define _GNU_SOURCE
#include "taskmgr.h"
#include "config.h"
#include "input.h"
#include "util.h"
#include "version.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

UiWindow *win;
Widget *tabs;
int tiny_footprint;
static Widget *menubar, *status;
static int on_top = 1, min_on_use, speed = 1;   /* (speed: 0 high, 1 normal, 2 low, 3 paused) */
static int ctrl_held, tick_skipped;
static const int speed_ms[3] = {500, 1000, 4000};
static Atom a_state, a_above, a_active;

int minimize_on_use(void)
{
	return min_on_use;
}

/* a program started on its own (its own session; the signals Task Manager ignores back to normal for it) */
void launch(char *const argv[])
{
	if (fork() == 0) {
		signal(SIGCHLD, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		setsid();
		execvp(argv[0], argv);
		_exit(127);
	}
}

/* ---------- text ---------- */

void size_text(char *out, size_t n, double b)
{
	static const char *const unit[] = {"B", "KB", "MB", "GB", "TB", "PB"};
	int u = 0;
	while (b >= 1024 && u < 5)
		b /= 1024, u++;
	char t[32];
	snprintf(out, n, "%s %s", u ? i18n_number(t, sizeof t, b, b >= 100 ? 0 : 1) : (snprintf(t, sizeof t, "%.0f", b), t),
	         unit[u]);
}

void rate_text(char *out, size_t n, double bps)
{
	static const char *const unit[] = {"Kbps", "Mbps", "Gbps", "Tbps"};
	double v = bps / 1000;
	int u = 0;
	while (v >= 1000 && u < 3)
		v /= 1000, u++;
	char t[32];
	snprintf(out, n, "%s %s", i18n_number(t, sizeof t, v, v == 0 || v >= 100 ? 0 : 1), unit[u]);
}

/* ---------- ending processes ---------- */

typedef struct {
	int n;
	pid_t pid[];
} KillList;

/* still the process that was asked to end (not a new one given its number) */
static unsigned long long start_of(pid_t p)
{
	char path[64], buf[1024];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)p);
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	size_t len = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[len] = 0;
	char *rp = strrchr(buf, ')');
	unsigned long long s = 0;
	if (rp)
		sscanf(rp + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", &s);
	return s;
}

typedef struct {
	int n;
	pid_t pid[64];
	unsigned long long start[64];
} Pending;

/* those that didn't quit when asked, three seconds on: stopped */
static void kill_hard(void *arg)
{
	Pending *p = arg;
	for (int i = 0; i < p->n; i++)
		if (p->start[i] && start_of(p->pid[i]) == p->start[i])
			kill(p->pid[i], SIGKILL);
	free(p);
}

static void as_admin(int yes, void *arg)
{
	KillList *k = arg;
	if (yes) {
		char cmd[4000], list[1800] = "";
		size_t u = 0;
		for (int i = 0; i < k->n && u + 12 < sizeof list; i++)
			u += (size_t)snprintf(list + u, sizeof list - u, " %d", (int)k->pid[i]);
		snprintf(cmd, sizeof cmd, "kill -TERM%s; sleep 3; kill -KILL%s 2>/dev/null; true", list, list);
		char *argv[] = {"pkexec", "sh", "-c", cmd, NULL};
		launch(argv);
	}
	free(k);
}

static void do_kill(int yes, void *arg)
{
	KillList *k = arg;
	if (!yes) {
		free(k);
		return;
	}
	Pending *p = calloc(1, sizeof *p);
	KillList *denied = calloc(1, sizeof *denied + (size_t)k->n * sizeof(pid_t));
	int err = 0;
	for (int i = 0; i < k->n; i++) {
		unsigned long long s = start_of(k->pid[i]);
		if (kill(k->pid[i], SIGTERM) != 0) {
			if (errno == EPERM && denied)
				denied->pid[denied->n++] = k->pid[i];
			else if (errno != ESRCH)
				err = errno;
			continue;
		}
		if (p && p->n < 64)
			p->pid[p->n] = k->pid[i], p->start[p->n++] = s;
	}
	free(k);
	if (p && p->n)
		ui_timer(3000, kill_hard, p);
	else
		free(p);
	if (denied && denied->n)
		ui_confirm(_("Unable to Terminate Process"),
		           _("Access is denied: the process belongs to another user, or to the system.\n\nEnd it as an "
		             "administrator?"),
		           "dialog-warning", _("End as Administrator"), _("Cancel"), as_admin, denied);
	else {
		free(denied);
		if (err)
			ui_message(_("Unable to Terminate Process"), strerror(err));
	}
}

void kill_ask(const pid_t *pids, int n, const char *tree)
{
	if (n < 1)
		return;
	if (n == 1)   /* (a tree with nothing under it: the plain question) */
		tree = NULL;
	KillList *k = malloc(sizeof *k + (size_t)n * sizeof(pid_t));
	if (!k)
		return;
	k->n = n;
	memcpy(k->pid, pids, (size_t)n * sizeof(pid_t));
	char t[700];
	if (tree)
		snprintf(t, sizeof t, P_("WARNING: Ending \"%s\" also ends the process it started. Each one is asked to quit, "
		                         "and stopped if it hasn't after 3 seconds: unsaved data may be lost.\n\nAre you sure "
		                         "you want to end this process tree?",
		                         "WARNING: Ending \"%s\" also ends the %d processes it started. Each one is asked to "
		                         "quit, and stopped if it hasn't after 3 seconds: unsaved data may be lost.\n\nAre you "
		                         "sure you want to end this process tree?", n - 1),
		         tree, n - 1);
	else {
		const Proc *p = proc_find(pids[0]);
		snprintf(t, sizeof t, _("WARNING: Ending a process can lose its unsaved data, and ending one the system needs "
		                        "can make it unstable. \"%s\" is asked to quit, and stopped if it hasn't after 3 "
		                        "seconds.\n\nAre you sure you want to end this process?"),
		         p ? p->name : "?");
	}
	ui_confirm(_("Task Manager Warning"), t, "dialog-warning", _("Yes"), _("No"), do_kill, k);
}

/* ---------- Create New Task ---------- */

static UiWindow *run_win;
static Widget *run_edit;

static int in_path(const char *prog)
{
	const char *path = getenv("PATH");
	if (!path || !*prog)
		return 0;
	char dir[4096], full[8192];
	for (const char *p = path; *p;) {
		size_t l = strcspn(p, ":");
		snprintf(dir, sizeof dir, "%.*s", (int)l, p);
		snprintf(full, sizeof full, "%s/%s", *dir ? dir : ".", prog);
		if (access(full, X_OK) == 0)
			return 1;
		p += l + (p[l] == ':');
	}
	return 0;
}

static void run_ok(Widget *w)
{
	(void)w;
	const char *s = run_edit->text;
	while (isspace((unsigned char)*s))
		s++;
	if (!*s)
		return;
	char first[1024];
	snprintf(first, sizeof first, "%.*s", (int)strcspn(s, " \t"), s);
	/* a program (as typed, with its arguments), else whatever opens it: a folder, a file, an address */
	int prog = strchr(first, '/') ? access(first, X_OK) == 0 : in_path(first);
	char *sh[] = {"/bin/sh", "-c", (char *)s, NULL}, *open[] = {"xdg-open", (char *)s, NULL};
	launch(prog ? sh : open);
	ui_close(run_win);
}

static void run_cancel(Widget *w)
{
	(void)w;
	ui_close(run_win);
}

static void run_closed(UiWindow *uw)
{
	(void)uw;
	run_win = NULL;
}

void new_task(void)
{
	if (run_win) {
		XRaiseWindow(ui_display(), run_win->xwin);
		return;
	}
	run_win = ui_window(_("Create New Task"), 360, 140, 1);
	if (!run_win)
		return;
	XSetTransientForHint(ui_display(), run_win->xwin, win->xwin);
	run_win->on_destroy = run_closed;
	Widget *ic = ui_add(run_win, UI_ICON, 12, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "system-run");
	ui_add(run_win, UI_LABEL, 56, 14, 292, 30,
	       _("Type the name of a program, folder, document or Internet resource, and Deskpad will open it for you."));
	ui_add(run_win, UI_LABEL, 12, 60, 40, 16, _("Open:"));
	run_edit = ui_add(run_win, UI_EDIT, 56, 57, 292, 21, "");
	run_edit->on_activate = run_ok;
	Widget *ok = ui_add(run_win, UI_BUTTON, 192, 104, 75, 23, _("OK"));
	Widget *cancel = ui_add(run_win, UI_BUTTON, 273, 104, 75, 23, _("Cancel"));
	ok->is_default = 1;
	cancel->is_cancel = 1;
	ok->on_change = run_ok;
	cancel->on_change = run_cancel;
	run_win->focus = run_edit;
	ui_show(run_win);
}

/* ---------- settings ---------- */

void settings_save(void)
{
	char path[4096];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_bool(c, "taskmgr", "always_on_top", on_top);
	config_set_bool(c, "taskmgr", "minimize_on_use", min_on_use);
	config_set_int(c, "taskmgr", "update_speed", speed);
	config_set_bool(c, "taskmgr", "cpu_per_core", cpu_per_core);
	config_set_int(c, "taskmgr", "tab", tabs->value);
	config_set_int(c, "taskmgr", "apps_sort", apps_list()->sort_col);   /* (-1: none chosen) */
	config_set_bool(c, "taskmgr", "apps_sort_desc", apps_list()->sort_desc);
	config_set_int(c, "taskmgr", "procs_sort", procs_list()->sort_col);
	config_set_bool(c, "taskmgr", "procs_sort_desc", procs_list()->sort_desc);
	config_save(c, path);
	config_free(c);
}

static void load_settings(void)
{
	char path[4096];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	on_top = config_bool(c, "taskmgr", "always_on_top", 1);
	min_on_use = config_bool(c, "taskmgr", "minimize_on_use", 0);
	speed = config_int(c, "taskmgr", "update_speed", 1);
	if (speed < 0 || speed > 3)
		speed = 1;
	cpu_per_core = config_bool(c, "taskmgr", "cpu_per_core", 0);
	int t = config_int(c, "taskmgr", "tab", TAB_APPS);
	tabs->value = t >= TAB_APPS && t <= TAB_SENSORS ? t : TAB_APPS;
	Widget *l = apps_list();   /* (each list sorted as it was last) */
	int sc = config_int(c, "taskmgr", "apps_sort", l->sort_col);
	l->sort_col = sc >= -1 && sc < l->ncols ? sc : -1;
	l->sort_desc = config_bool(c, "taskmgr", "apps_sort_desc", l->sort_desc);
	l = procs_list();
	sc = config_int(c, "taskmgr", "procs_sort", l->sort_col);
	l->sort_col = sc >= -1 && sc < l->ncols ? sc : l->sort_col;
	l->sort_desc = config_bool(c, "taskmgr", "procs_sort_desc", l->sort_desc);
	config_free(c);
}

/* ---------- always on top ---------- */

static void set_on_top(int on)
{
	Display *d = ui_display();
	on_top = on;
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = win->xwin;
	e.xclient.message_type = a_state;
	e.xclient.format = 32;
	e.xclient.data.l[0] = on ? 1 : 0;
	e.xclient.data.l[1] = (long)a_above;
	e.xclient.data.l[3] = 2;
	XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(d);
	settings_save();
}

/* ---------- sampling ---------- */

static void refresh_tab(void)
{
	switch (tabs->value) {
	case TAB_APPS: apps_refresh(); break;
	case TAB_PROCS: procs_refresh(); break;
	case TAB_PERF: perf_refresh(); break;
	default: sensors_refresh(); break;
	}
	status_update();
}

static void sample(void)
{
	static double last;
	double t = now_s();
	stats_sample();
	procs_sample(last ? t - last : 0);
	last = t;
	graph_tick++;
	refresh_tab();
}

static int ctrl_down(void)
{
	Display *d = ui_display();
	if (!d)
		return 0;
	char keys[32];
	XQueryKeymap(d, keys);
	KeyCode cl = XKeysymToKeycode(d, XK_Control_L), cr = XKeysymToKeycode(d, XK_Control_R);
	return (cl && (keys[cl / 8] & (1 << (cl % 8)))) || (cr && (keys[cr / 8] & (1 << (cr % 8))));
}

static void tick(void *arg)
{
	(void)arg;
	if (ctrl_down()) {   /* (holding Ctrl freezes updates until released) */
		ctrl_held = 1;
		tick_skipped = 1;
		if (speed < 3)
			ui_timer(speed_ms[speed], tick, NULL);
		return;
	}
	ctrl_held = 0;
	tick_skipped = 0;
	sample();
	if (speed < 3)
		ui_timer(speed_ms[speed], tick, NULL);
}

static void restart_timer(void)
{
	ui_timer_cancel(tick, NULL);
	if (speed < 3)
		ui_timer(speed_ms[speed], tick, NULL);
}

/* ---------- the status bar ---------- */

static void draw_status(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	fill(pm, w->x, w->y, w->w, w->h, C_FACE);
	char t[3][96];
	snprintf(t[0], sizeof t[0], _("Processes: %d"), nprocs);
	snprintf(t[1], sizeof t[1], _("CPU Usage: %.0f%%"), st.cpu.total);
	char used[32], total[32];
	size_text(used, sizeof used, (double)(st.mem.total - st.mem.avail));
	size_text(total, sizeof total, (double)st.mem.total);
	snprintf(t[2], sizeof t[2], _("Physical Memory: %s / %s"), used, total);
	int widths[3] = {120, 120, 0};
	widths[2] = w->w - widths[0] - widths[1] - 4;
	int x = w->x;
	BFont *f = ui_font(0);
	for (int i = 0; i < 3; i++) {
		int pw = widths[i];
		if (pw < 20)
			break;
		bevel(pm, x, w->y + 2, pw, w->h - 2, BEVEL_THIN_IN);
		font_draw_fit(f, s, x + 4, w->y + 2 + (w->h - 2 - font_height(f)) / 2 + font_ascent(f), pw - 8, C_TEXT, t[i]);
		x += pw + 2;
	}
}

void status_update(void)
{
	ui_damage(status);
}

/* ---------- the window ---------- */

static void layout(UiWindow *uw)
{
	int w = uw->w, h = uw->h;
	menubar->x = 0, menubar->y = 0, menubar->w = w, menubar->h = 20;
	status->x = 0, status->y = h - 22, status->w = w, status->h = 22;
	int px, py, pw, ph;
	if (tiny_footprint) {
		tabs->x = 0, tabs->y = 0, tabs->w = w, tabs->h = h;
		px = 4, py = 4, pw = w - 8, ph = h - 8;
	} else {
		tabs->x = 6, tabs->y = 26, tabs->w = w - 12, tabs->h = h - 26 - 22 - 6;
		px = tabs->x + 10, py = tabs->y + 18 + 10, pw = tabs->w - 20, ph = tabs->h - 18 - 20;
	}
	apps_layout(px, py, pw, ph);
	procs_layout(px, py, pw, ph);
	perf_layout(px, py, pw, ph);
	sensors_layout(px, py, pw, ph);
}

void taskmgr_toggle_tiny(void)
{
	tiny_footprint = !tiny_footprint;
	menubar->hidden = tiny_footprint;
	status->hidden = tiny_footprint;
	tabs->hide_tabs = tiny_footprint;
	layout(win);
	ui_redraw(win);
}

static void tab_changed(Widget *w)
{
	(void)w;
	refresh_tab();
	ui_redraw(win);
}

enum {
	M_NEW = 1, M_EXIT, M_ON_TOP, M_MIN_USE, M_REFRESH, M_SPEED, M_ONE_GRAPH = M_SPEED + 4, M_PER_CPU, M_ABOUT,
};

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_NEW: new_task(); break;
	case M_EXIT: settings_save(); ui_close(win); break;
	case M_ON_TOP: set_on_top(!on_top); break;
	case M_MIN_USE: min_on_use = !min_on_use, settings_save(); break;
	case M_REFRESH: sample(); break;
	case M_ONE_GRAPH: case M_PER_CPU:
		cpu_per_core = id == M_PER_CPU;
		settings_save();
		perf_refresh();
		break;
	case M_ABOUT: {
		char t[200];
		snprintf(t, sizeof t, _("Deskpad Task Manager\nVersion %s"), DESKPAD_VERSION);
		ui_message(_("About Task Manager"), t);
		break;
	}
	default:
		if (id >= M_SPEED && id < M_SPEED + 4) {
			speed = id - M_SPEED;
			settings_save();
			restart_timer();
		}
	}
}

static void menubar_clicked(Widget *w)
{
	switch (w->value) {
	case 0: {
		UiMenuItem m[] = {{.label = _("New Task (Run...)"), .id = M_NEW}, {.separator = 1},
		                  {.label = _("Exit Task Manager"), .id = M_EXIT}};
		ui_menubar_open(w, m, 3, menu_chosen);
		break;
	}
	case 1: {
		UiMenuItem m[] = {{.label = _("Always On Top"), .id = M_ON_TOP, .checked = on_top},
		                  {.label = _("Minimize On Use"), .id = M_MIN_USE, .checked = min_on_use}};
		ui_menubar_open(w, m, 2, menu_chosen);
		break;
	}
	case 2: {
		static UiMenuItem sp[4], hist[2];
		static const char *const names[4] = {N_("High"), N_("Normal"), N_("Low"), N_("Paused")};
		for (int i = 0; i < 4; i++)
			sp[i] = (UiMenuItem){.label = _(names[i]), .id = M_SPEED + i, .radio = 1, .checked = speed == i};
		hist[0] = (UiMenuItem){.label = _("One Graph, All CPUs"), .id = M_ONE_GRAPH, .radio = 1, .checked = !cpu_per_core};
		hist[1] = (UiMenuItem){.label = _("One Graph Per CPU"), .id = M_PER_CPU, .radio = 1, .checked = cpu_per_core};
		UiMenuItem m[] = {{.label = _("Refresh Now"), .id = M_REFRESH}, {.label = _("Update Speed"), .sub = sp, .nsub = 4},
		                  {.separator = 1}, {.label = _("CPU History"), .sub = hist, .nsub = 2}};
		ui_menubar_open(w, m, 4, menu_chosen);
		break;
	}
	default: {
		UiMenuItem m[] = {{.label = _("About Task Manager"), .id = M_ABOUT}};
		ui_menubar_open(w, m, 1, menu_chosen);
	}
	}
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (sym == XK_Escape && tiny_footprint) {
		taskmgr_toggle_tiny();
		return 1;
	}
	if (sym == XK_F5) {
		sample();
		return 1;
	}
	if (sym == XK_Delete && !(state & (ControlMask | Mod1Mask))) {
		if (tabs->value == TAB_APPS)
			apps_key_delete();
		else if (tabs->value == TAB_PROCS)
			procs_key_delete();
		else
			return 0;
		return 1;
	}
	if (tabs->value == TAB_PERF && !(state & (ControlMask | Mod1Mask)))
		return perf_key(sym);
	return 0;
}

static void closed(UiWindow *uw)
{
	settings_save();
	ui_close(uw);
}

/* the window's icon: a little monitor showing a green graph */
static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	fill(d, x + 2, y + 3, 28, 21, C_FACE);
	bevel(d, x + 2, y + 3, 28, 21, BEVEL_RAISED);
	fill(d, x + 5, y + 6, 22, 15, (RGB){0, 0, 0});
	for (int gx = x + 9; gx < x + 27; gx += 6)
		line(d, gx, y + 6, gx, y + 20, (RGB){0, 128, 64});
	static const int pts[] = {18, 14, 16, 9, 12, 13, 8, 10};
	for (int i = 0; i + 1 < 8; i++)
		line(d, x + 5 + i * 3, y + pts[i], x + 8 + i * 3, y + pts[i + 1], (RGB){0, 255, 0});
	fill(d, x + 12, y + 24, 8, 3, C_SHADOW);
	fill(d, x + 8, y + 27, 16, 2, C_SHADOW);
}

static int quiet_error(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;   /* (a window gone while it was looked at: nothing to do) */
	return 0;
}

static int in_tab_empty_strip(int x, int y)
{
	if (tiny_footprint)
		return x < 4 || y < 4 || x >= win->w - 4 || y >= win->h - 4;
	if (y >= tabs->y && y < tabs->y + 18 && x >= tabs->x && x < tabs->x + tabs->w) {
		int tx = tabs->x + 2;
		for (int i = 0; i < tabs->nitems; i++)
			tx += ui_text_w(tabs->items[i], 0) + 12;
		return x >= tx;
	}
	return (y >= tabs->y + 18 && y < tabs->y + 28) || (x < tabs->x + 10 && y >= tabs->y) ||
	       (x >= tabs->x + tabs->w - 10 && y >= tabs->y);
}

static int hook(XEvent *e)
{
	if (e->type == KeyPress || e->type == KeyRelease) {
		KeySym sym = XLookupKeysym(&e->xkey, 0);
		if (sym == XK_Control_L || sym == XK_Control_R) {
			if (e->type == KeyPress)
				ctrl_held = 1;
			else if (ctrl_held && !ctrl_down()) {
				ctrl_held = 0;
				if (tick_skipped && speed < 3) {
					tick_skipped = 0;
					sample();
					restart_timer();
				}
			}
		}
	} else if (e->type == ButtonPress && e->xbutton.window == win->xwin && e->xbutton.button == Button1 &&
	           in_tab_empty_strip(e->xbutton.x, e->xbutton.y)) {
		static Time last;
		if (last && e->xbutton.time - last < (Time)input_double_click()) {
			last = 0;
			taskmgr_toggle_tiny();
			return 1;
		}
		last = e->xbutton.time;
	}
	return apps_event(e);
}

/* --not-responding PID TITLE (the window manager's, when a window it asked to close doesn't answer): as
   Windows did, End Now or Cancel */
static void end_now(int yes, void *arg)
{
	if (yes)
		kill((pid_t)(long)arg, SIGKILL);
}

static int not_responding(const char *pid_s, const char *title)
{
	char *end;
	long pid = strtol(pid_s, &end, 10);
	if (*end || pid <= 1 || pid == (long)getpid())
		return 2;
	ui_confirm(*title ? title : _("Program"),
	           _("This program is not responding.\n\nIf you end it now, anything not saved in it will be lost."),
	           "dialog-warning", _("End Now"), _("Cancel"), end_now, (void *)pid);
	ui_run();
	return 0;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);   /* (what New Task starts: nothing to wait for) */
	ui_set_class("deskpad-taskmgr");
	if (ui_init()) {
		fprintf(stderr, "deskpad-taskmgr: can't open the display\n");
		return 1;
	}
	if (argc == 4 && !strcmp(argv[1], "--not-responding"))
		return not_responding(argv[2], argv[3]);
	Display *d = ui_display();
	XSetErrorHandler(quiet_error);
	a_state = XInternAtom(d, "_NET_WM_STATE", False);
	a_above = XInternAtom(d, "_NET_WM_STATE_ABOVE", False);
	a_active = XInternAtom(d, "_NET_ACTIVE_WINDOW", False);
	/* one at a time: a second brings the first up */
	Atom me = XInternAtom(d, "_DESKPAD_TASKMGR", False);
	Window owner = XGetSelectionOwner(d, me);
	if (owner != None) {
		XEvent e = {0};
		e.xclient.type = ClientMessage;
		e.xclient.window = owner;
		e.xclient.message_type = a_active;
		e.xclient.format = 32;
		e.xclient.data.l[0] = 2;
		XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
		XFlush(d);
		return 0;
	}
	win = ui_window(_("Deskpad Task Manager"), 760, 560, 0);
	if (!win)
		return 1;
	ui_main_window(win);
	XWindowAttributes wa;
	XGetWindowAttributes(d, win->xwin, &wa);
	XSelectInput(d, win->xwin, wa.your_event_mask | KeyReleaseMask);
	XSetSelectionOwner(d, me, win->xwin, CurrentTime);
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("Options"), _("View"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	tabs = ui_add(win, UI_TABS, 0, 0, 10, 10, "");
	const char *const names[] = {_("Applications"), _("Processes"), _("Performance"), _("Sensors")};
	ui_set_items(tabs, names, 4);
	tabs->on_change = tab_changed;
	apps_page(tabs, TAB_APPS);
	procs_page(tabs, TAB_PROCS);
	perf_page(tabs, TAB_PERF);
	sensors_page(tabs, TAB_SENSORS);
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	load_settings();
	layout(win);
	if (on_top)   /* (set before it's mapped: the window manager reads it then) */
		XChangeProperty(d, win->xwin, a_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)&a_above, 1);
	ui_event_hook(hook);
	sample();   /* (twice, a moment apart: the first only sets where the counts start) */
	ui_timer(250, tick, NULL);
	ui_show(win);
	ui_run();
	return 0;
}
