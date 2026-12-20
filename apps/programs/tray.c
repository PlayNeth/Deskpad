/* Daily update check tray icon (deskpad-programs --tray): checks once shortly after session start and once
 * every 24 hours thereafter (via checkupdates + yay -Qua). Can show only when updates are available, stay
 * permanently in the tray, or be disabled via programs.conf [programs] tray_mode. */
#define _GNU_SOURCE
#include "programs.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "icons.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ICON 16
#define DAY_SECS 86400
#define TICK_MS (3600 * 1000)   /* (hourly check of wall-clock elapsed time: survives suspend/resume) */

enum { TM_OPEN = 1, TM_CHECK, TM_HIDE, TM_QUIT };

static Display *dpy;
static Window root, sel_win, tray_win, tip_win;
static UiWindow *owner;
static Atom a_tray_sel, a_opcode, a_manager, a_xembed_info, a_me, a_ctrl;
static Surface buf;
static int tray_mode, nupdates, hidden_by_user, repo_ok, manual_check, hide_after_tip;
static time_t last_check;
static Job *tjob;
static PkgList tpkgs, tnext;

static void tip_hide(void);
static void tip_show(void *arg);
static void start_check(void);

int tray_mode_from_config(const Config *c)
{
	const char *s = config_get(c, "programs", "tray_mode", NULL);
	if (s) {
		if (!strcmp(s, "always"))
			return TRAY_ALWAYS;
		if (!strcmp(s, "hide") || !strcmp(s, "off"))
			return TRAY_HIDE;
		if (!strcmp(s, "updates"))
			return TRAY_ON_UPDATES;
		int m = atoi(s);
		if (m >= TRAY_ON_UPDATES && m <= TRAY_HIDE)
			return m;
		return TRAY_ON_UPDATES;
	}
	return config_bool(c, "programs", "tray_check", 1) ? TRAY_ON_UPDATES : TRAY_HIDE;
}

static int load_tray_mode(void)
{
	char path[1024];
	config_path(path, sizeof path, "programs.conf");
	Config *c = config_load(path);
	int m = tray_mode_from_config(c);
	config_free(c);
	return m;
}

static int has_text(const char *s)
{
	while (s && *s) {
		if (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n')
			return 1;
		s++;
	}
	return 0;
}

static void spawn_updates(void)
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execlp("deskpad-programs", "deskpad-programs", "updates", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

static void draw_icon(void)
{
	if (!tray_win)
		return;
	surface_ensure(&buf, ICON, ICON);
	fill(buf.pm, 0, 0, ICON, ICON, C_FACE);
	Picture p = icons_lookup(nupdates > 0 ? "deskpad-programs-update" : "deskpad-programs", ICON);
	if (p)
		icons_draw(&buf, p, 0, 0, ICON);
	else {   /* (drawn fallback: a small Windows 2000-style update box) */
		fill(buf.pm, 2, 2, 12, 12, nupdates > 0 ? (RGB){255, 220, 64} : C_FACE);
		bevel(buf.pm, 2, 2, 12, 12, BEVEL_RAISED);
		fill(buf.pm, 7, 4, 2, 6, C_TEXT);
		fill(buf.pm, 5, 8, 6, 2, C_TEXT);
	}
	dcopy(buf.pm, tray_win, draw_gc(), 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, 0);
}

static void dock_icon(void)
{
	Window tray = XGetSelectionOwner(dpy, a_tray_sel);
	if (!tray || !tray_win)
		return;
	XClientMessageEvent e = {.type = ClientMessage, .window = tray, .message_type = a_opcode, .format = 32};
	e.data.l[0] = CurrentTime;
	e.data.l[1] = 0;   /* SYSTEM_TRAY_REQUEST_DOCK */
	e.data.l[2] = (long)tray_win;
	XSendEvent(dpy, tray, False, NoEventMask, (XEvent *)&e);
	XFlush(dpy);
}

static void sync_icon(void)
{
	int want = tray_mode == TRAY_ALWAYS || (tray_mode == TRAY_ON_UPDATES && nupdates > 0 && !hidden_by_user);
	if (want && !tray_win) {
		XSetWindowAttributes a = {0};
		a.background_pixel = pixel(C_FACE);
		a.event_mask = ExposureMask | ButtonPressMask | EnterWindowMask | LeaveWindowMask | StructureNotifyMask;
		tray_win = XCreateWindow(dpy, root, 0, 0, (unsigned)dpx(ICON), (unsigned)dpx(ICON), 0, CopyFromParent, InputOutput, CopyFromParent,
		                         CWBackPixel | CWEventMask, &a);
		long info[2] = {0, 1};
		XChangeProperty(dpy, tray_win, a_xembed_info, a_xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);
		XClassHint ch = {"deskpad-updates", "Deskpad"};
		XSetClassHint(dpy, tray_win, &ch);
		XStoreName(dpy, tray_win, _("Updates"));
		dock_icon();
	} else if (!want && tray_win) {
		tip_hide();
		XDestroyWindow(dpy, tray_win);
		tray_win = None;
		surface_free(&buf);
	}
	draw_icon();
}

static void tip_timeout(void *arg)
{
	(void)arg;
	tip_hide();
	if (hide_after_tip) {
		hide_after_tip = 0;
		sync_icon();
	}
}

static void tip_hide(void)
{
	ui_timer_cancel(tip_show, NULL);
	ui_timer_cancel(tip_timeout, NULL);
	if (tip_win)
		XDestroyWindow(dpy, tip_win);
	tip_win = None;
}

static void tip_show_text(const char *t, int ms)
{
	tip_hide();
	if (!tray_win || !t || !*t)
		return;
	BFont *f = ui_font(0);
	int W = font_width(f, t, -1) + 8, H = font_height(f) + 6, rx, ry, sw, sh;
	Window child;
	XTranslateCoordinates(dpy, tray_win, root, 0, 0, &rx, &ry, &child);
	rx = dlx(rx), ry = dlx(ry);   /* (the screen's: logical) */
	ui_screen_size(&sw, &sh);
	int x = rx + ICON / 2 - W / 2, y = ry - H - 4;
	x = x + W > sw ? sw - W : x < 0 ? 0 : x;
	const RGB bg = {255, 255, 225};
	XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel(bg)};
	tip_win = XCreateWindow(dpy, root, dpx(x), dpx(y < 0 ? ry + ICON + 4 : y), (unsigned)dpx(W), (unsigned)dpx(H), 1, CopyFromParent,
	                        InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &a);
	XMapRaised(dpy, tip_win);
	Surface s = {0};
	surface_ensure(&s, W, H);
	fill(s.pm, 0, 0, W, H, bg);
	font_draw(f, &s, 4, 3 + font_ascent(f), C_TEXT, t, -1);
	dcopy(s.pm, tip_win, draw_gc(), 0, 0, W, H, 0, 0);
	surface_free(&s);
	ui_timer(ms, tip_timeout, NULL);
}

static void tip_show(void *arg)
{
	(void)arg;
	if (!tray_win || hide_after_tip)
		return;
	char t[128];
	if (tjob)
		snprintf(t, sizeof t, "%s", _("Checking for updates..."));
	else if (nupdates > 0)
		snprintf(t, sizeof t, P_("%d update available", "%d updates available", nupdates), nupdates);
	else if (last_check > 0)
		snprintf(t, sizeof t, "%s", _("Your computer is up to date."));
	else
		snprintf(t, sizeof t, "%s", _("Updates"));
	tip_show_text(t, 6000);
}

static void save_last_check(time_t when)
{
	char path[1024];
	config_path(path, sizeof path, "programs.conf");
	Config *c = config_load(path);
	config_set_int(c, "programs", "last_tray_check", (int)when);
	config_save(c, path);
	config_free(c);
}

static char *repo_text;   /* (what the repositories' check said, kept until the AUR's is in) */

static void aur_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int st = tjob ? job_status(tjob) : 0;
	int aur_ok = ok || (st == 1 && !has_text(out));
	tjob = NULL;
	int was_manual = manual_check;
	manual_check = 0;
	if (!repo_ok || !aur_ok) {
		/* (transient AUR failure: still keep official repo updates if found, else preserve previous state) */
		if (repo_ok && tnext.n > 0) {
			pkgs_free(&tpkgs);
			tpkgs = tnext;
			memset(&tnext, 0, sizeof tnext);
			int prev = nupdates;
			nupdates = tpkgs.n;
			if (nupdates > prev)
				hidden_by_user = 0;
			hide_after_tip = 0;
			sync_icon();
		} else
			pkgs_free(&tnext);
		if (was_manual && tray_win)
			tip_show_text(_("Couldn't check for updates."), 5000);
		return;
	}
	pkgdb_updates_save(repo_text ? repo_text : "", out);   /* (the window, opened soon, needn't check again) */
	pkgdb_parse_updates(out, &tnext, "aur");
	pkgs_free(&tpkgs);
	tpkgs = tnext;
	memset(&tnext, 0, sizeof tnext);
	int prev = nupdates;
	nupdates = tpkgs.n;
	if (nupdates > prev)
		hidden_by_user = 0;   /* (more updates arrived: show again even if hidden earlier) */
	last_check = time(NULL);
	save_last_check(last_check);
	if (was_manual && nupdates == 0 && tray_win) {
		if (tray_mode == TRAY_ON_UPDATES)
			hide_after_tip = 1;   /* (tell the user why the icon is about to hide) */
		else {
			hide_after_tip = 0;
			sync_icon();
		}
		tip_show_text(_("Your computer is up to date."), 3000);
		return;
	}
	hide_after_tip = 0;
	sync_icon();
	if (was_manual && nupdates > 0 && tray_win)
		tip_show(NULL);
}

static void repo_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int st = tjob ? job_status(tjob) : -1, cu = pkgdb_has("checkupdates");
	repo_ok = ok || (cu ? st == 2 : (st == 1 && !has_text(out)));
	tjob = NULL;
	pkgs_free(&tnext);
	if (!repo_ok) {
		aur_done(1, "", NULL);
		return;
	}
	pkgdb_parse_updates(out, &tnext, "");
	free(repo_text);
	repo_text = strdup(out ? out : "");
	if (pkgdb_has("yay")) {
		char **argv = calloc(3, sizeof *argv);
		if (argv) {
			argv[0] = strdup("yay"), argv[1] = strdup("-Qua");
			if (!argv[0] || !argv[1]) {
				argv_free(argv);
				argv = NULL;
			}
		}
		tjob = argv ? job_run(argv, "/", NULL, 1, NULL, aur_done, NULL) : NULL;
		if (!tjob)
			aur_done(0, "error", NULL);
		return;
	}
	aur_done(1, "", NULL);
}

static void start_check(void)
{
	if (tjob)
		return;
	if (!pkgdb_has("pacman")) {
		if (manual_check && tray_win)
			tip_show_text(_("Couldn't check for updates."), 5000);
		manual_check = 0;
		return;
	}
	char **argv = calloc(3, sizeof *argv);
	if (argv) {
		argv[0] = strdup(pkgdb_has("checkupdates") ? "checkupdates" : "pacman");
		argv[1] = strdup(pkgdb_has("checkupdates") ? "--nocolor" : "-Qu");
		if (!argv[0] || !argv[1]) {
			argv_free(argv);
			argv = NULL;
		}
	}
	tjob = argv ? job_run(argv, "/", NULL, 1, NULL, repo_done, NULL) : NULL;
	if (!tjob) {
		if (manual_check && tray_win)
			tip_show_text(_("Couldn't check for updates."), 5000);
		manual_check = 0;
	}
}

static void tick_timer(void *arg)
{
	(void)arg;
	if (time(NULL) - last_check >= DAY_SECS)
		start_check();
	ui_timer(TICK_MS, tick_timer, NULL);
}

static void first_timer(void *arg)
{
	(void)arg;
	start_check();
	ui_timer(TICK_MS, tick_timer, NULL);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case TM_OPEN: spawn_updates(); break;
	case TM_CHECK:
		hidden_by_user = 0;
		hide_after_tip = 0;
		manual_check = 1;
		tip_show_text(_("Checking for updates..."), 15000);
		start_check();
		break;
	case TM_HIDE:
		hide_after_tip = 0;
		hidden_by_user = 1;
		sync_icon();
		break;
	case TM_QUIT:
		ui_quit();
		break;
	}
}

static int hook(XEvent *e)
{
	if (e->type == ClientMessage && e->xclient.message_type == a_manager && (Atom)e->xclient.data.l[1] == a_tray_sel) {
		dock_icon();
		return 0;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_ctrl) {
		long code = e->xclient.data.l[0];
		if (code == 0)   /* (setting turned off) */
			ui_quit();
		else if (code == 1) {   /* (re-check after updates installed) */
			hidden_by_user = 0;
			hide_after_tip = 0;
			start_check();
		} else if (code == 2) {   /* (tray mode changed in settings) */
			tray_mode = load_tray_mode();
			if (tray_mode == TRAY_HIDE) {
				ui_quit();
				return 1;
			}
			hidden_by_user = 0;
			hide_after_tip = 0;
			sync_icon();
			if (!last_check && !tjob)
				start_check();
		}
		return 1;
	}
	if (e->type == SelectionClear && e->xselectionclear.selection == a_me) {
		ui_quit();
		return 1;
	}
	if (!tray_win || e->xany.window != tray_win)
		return 0;
	switch (e->type) {
	case Expose:
		if (!e->xexpose.count)
			draw_icon();
		break;
	case ReparentNotify:
		if (e->xreparent.parent == root)   /* (the tray went away: unmap until a new one sends MANAGER) */
			XUnmapWindow(dpy, tray_win);
		break;
	case EnterNotify:
		if (!hide_after_tip) {
			ui_timer_cancel(tip_show, NULL);
			ui_timer(500, tip_show, NULL);
		}
		break;
	case LeaveNotify:
		ui_timer_cancel(tip_show, NULL);
		if (!hide_after_tip && !manual_check)
			tip_hide();
		break;
	case ButtonPress:
		tip_hide();
		if (e->xbutton.button == Button1) {
			spawn_updates();
			if (hide_after_tip) {
				hide_after_tip = 0;
				sync_icon();
			}
		} else if (e->xbutton.button == Button3) {
			hide_after_tip = 0;
			UiMenuItem m[5];
			int nm = 0;
			m[nm++] = (UiMenuItem){.label = _("Open Updates"), .id = TM_OPEN, .bold = 1};
			m[nm++] = (UiMenuItem){.label = _("Check Now"), .id = TM_CHECK};
			m[nm++] = (UiMenuItem){.separator = 1};
			if (tray_mode == TRAY_ON_UPDATES)
				m[nm++] = (UiMenuItem){.label = _("Hide"), .id = TM_HIDE};
			m[nm++] = (UiMenuItem){.label = _("Quit"), .id = TM_QUIT};
			ui_menu(owner, m, nm, e->xbutton.x_root, e->xbutton.y_root, menu_chosen);
		}
		break;
	}
	return 1;
}

static void spawn_tray(int immediate)
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			if (immediate)
				setenv("DESKPAD_TRAY_NOW", "1", 1);
			execlp("deskpad-programs", "deskpad-programs", "--tray", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

static void send_tray_ctrl(Display *d, Window cur, Atom ctrl, long code)
{
	XClientMessageEvent e = {.type = ClientMessage, .window = cur, .message_type = ctrl, .format = 32};
	e.data.l[0] = code;
	XSendEvent(d, cur, False, NoEventMask, (XEvent *)&e);
	XFlush(d);
}

void tray_sync_setting(int mode)
{
	Display *d = ui_display();
	if (!d)
		return;
	Atom me = XInternAtom(d, "_DESKPAD_UPDATES_TRAY", False);
	Atom ctrl = XInternAtom(d, "_DESKPAD_UPDATES_CTRL", False);
	Window cur = XGetSelectionOwner(d, me);
	if (mode == TRAY_HIDE) {
		if (cur != None)
			send_tray_ctrl(d, cur, ctrl, 0);
		return;
	}
	if (cur != None) {
		send_tray_ctrl(d, cur, ctrl, 2);
		return;
	}
	spawn_tray(1);
}

void tray_notify_updated(void)
{
	Display *d = ui_display();
	if (!d)
		return;
	Atom me = XInternAtom(d, "_DESKPAD_UPDATES_TRAY", False);
	Atom ctrl = XInternAtom(d, "_DESKPAD_UPDATES_CTRL", False);
	Window cur = XGetSelectionOwner(d, me);
	if (cur != None)
		send_tray_ctrl(d, cur, ctrl, 1);
}

int tray_main(void)
{
	signal(SIGPIPE, SIG_IGN);
	tray_mode = load_tray_mode();
	if (tray_mode == TRAY_HIDE)
		return 0;
	ui_set_class("deskpad-updates");
	if (ui_init())
		return 1;
	dpy = ui_display();
	root = DefaultRootWindow(dpy);
	a_me = XInternAtom(dpy, "_DESKPAD_UPDATES_TRAY", False);
	a_ctrl = XInternAtom(dpy, "_DESKPAD_UPDATES_CTRL", False);
	if (XGetSelectionOwner(dpy, a_me) != None)
		return 0;   /* (already running) */
	sel_win = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
	XSetSelectionOwner(dpy, a_me, sel_win, CurrentTime);
	if (XGetSelectionOwner(dpy, a_me) != sel_win)
		return 0;

	char sname[40];
	snprintf(sname, sizeof sname, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
	a_tray_sel = XInternAtom(dpy, sname, False);
	a_opcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
	a_manager = XInternAtom(dpy, "MANAGER", False);
	a_xembed_info = XInternAtom(dpy, "_XEMBED_INFO", False);

	XWindowAttributes ra;
	XGetWindowAttributes(dpy, root, &ra);
	XSelectInput(dpy, root, ra.your_event_mask | StructureNotifyMask);
	owner = ui_window("deskpad-updates", 1, 1, 1);
	ui_event_hook(hook);
	sync_icon();   /* (permanent mode docks immediately at session start) */

	const char *now = getenv("DESKPAD_TRAY_NOW");
	int delay_ms = now && !strcmp(now, "1") ? 100 : 60000;
	ui_timer(delay_ms, first_timer, NULL);
	ui_run();

	if (tjob)
		job_cancel(tjob);
	pkgs_free(&tnext);
	pkgs_free(&tpkgs);
	tip_hide();
	if (tray_win)
		XDestroyWindow(dpy, tray_win);
	surface_free(&buf);
	if (sel_win)
		XDestroyWindow(dpy, sel_win);
	return 0;
}
