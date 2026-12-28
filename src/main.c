/* Deskpad: setup, the event loop, keys, and commands from deskpadctl. */
#include "deskpad.h"
#include "qtlook.h"
#include "effects.h"
#include "fontpref.h"
#include "image.h"
#include "mime.h"
#include "ui.h"
#include "util.h"


#include <X11/Xatom.h>
#include <X11/Xproto.h>
#include <X11/keysym.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

Display *dpy;
Settings settings;
int screen, sw, sh;
Window root;
Atom atoms[NATOMS];
BFont *font, *font_bold, *font_title, *font_menu, *font_menu_bold;
int wm_title_h = 18;
static char font_pats[5][600];   /* (what each was opened from: opened again only when that changes) */

/* the fonts, as Appearance > Advanced sets them, at the text size; 0 when the windows' text has one (the others,
   when theirs can't be had, are the windows'). One that changes is opened anew and the old one kept: menus and
   the calendar may still hold it, and it's a change made rarely. 1 when the title bars' height changed. */
static int fonts_open(void)
{
	const char *env = getenv("DESKPAD_FONT");
	BFont **slot[5] = {&font, &font_bold, &font_title, &font_menu, &font_menu_bold};
	char pats[5][600];
	FontPref w, t, m;
	fontpref_get(FP_WINDOW, &w);
	fontpref_get(FP_TITLE, &t);
	fontpref_get(FP_MENU, &m);
	fontpref_pattern(&w, 0, pats[0], sizeof pats[0]);
	if (env && *env)
		snprintf(pats[0], sizeof pats[0], "%.590s", env);
	fontpref_pattern(&w, 1, pats[1], sizeof pats[1]);
	fontpref_pattern(&t, t.bold, pats[2], sizeof pats[2]);
	fontpref_pattern(&m, 0, pats[3], sizeof pats[3]);
	fontpref_pattern(&m, 1, pats[4], sizeof pats[4]);
	draw_set_scale(wm_pct);
	for (int i = 0; i < 5; i++)
		if (!*slot[i] || strcmp(pats[i], font_pats[i])) {
			BFont *f = font_open(dpy, pats[i]);
			if (f) {   /* (else the one there was) */
				*slot[i] = f;
				memcpy(font_pats[i], pats[i], sizeof font_pats[i]);
			}
		}
	draw_set_scale(100);
	if (!font || !font_bold)
		return -1;
	if (!font_title)
		font_title = font_bold;
	if (!font_menu || !font_menu_bold)
		font_menu = font, font_menu_bold = font_bold;
	int h = font_height(font_title) + 4, was = wm_title_h;
	wm_title_h = h < 18 ? 18 : h;
	return wm_title_h != was;
}
int running = 1, scanning;

static Window check_win;
static int other_wm;
static int super_alone;   /* Super pressed with nothing after it: opens Start on release */

static const char *atom_names[] = {
    "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_TAKE_FOCUS", "WM_STATE", "WM_CHANGE_STATE", "UTF8_STRING", "_MOTIF_WM_HINTS",
    "_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK", "_NET_CLIENT_LIST", "_NET_CLIENT_LIST_STACKING",
    "_NET_ACTIVE_WINDOW", "_NET_WM_NAME", "_NET_WORKAREA", "_NET_NUMBER_OF_DESKTOPS", "_NET_CURRENT_DESKTOP",
    "_NET_WM_DESKTOP", "_NET_CLOSE_WINDOW", "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_HIDDEN",
    "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_DEMANDS_ATTENTION",
    "_NET_WM_STATE_ABOVE",
    "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DOCK", "_NET_WM_WINDOW_TYPE_DESKTOP",
    "_NET_WM_WINDOW_TYPE_DIALOG", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_NOTIFICATION",
    "_NET_WM_WINDOW_TYPE_UTILITY", "_NET_FRAME_EXTENTS", "_NET_WM_ALLOWED_ACTIONS", "_NET_WM_MOVERESIZE",
    "_NET_WM_PID", "_NET_WM_ICON", "_NET_WM_PING", "_GTK_WORKAREAS",
    "_DESKPAD_COMMAND", SCREENSHOT_TAKEN, "_DESKPAD_OWN_ALT", "_DESKPAD_DRAWN",
    "_GTK_APPLICATION_ID", "_XSETTINGS_SETTINGS", "MANAGER", "_NET_SYSTEM_TRAY_OPCODE",
    "_NET_SYSTEM_TRAY_ORIENTATION", "_NET_SYSTEM_TRAY_VISUAL", "_XEMBED", "_XEMBED_INFO",
};

_Static_assert(sizeof atom_names / sizeof *atom_names == NATOMS, "atom_names must match enum Atom_");

const char *terminal_command(void)   /* (the one chosen in Folder Options > Default Programs, else $TERMINAL or Command Prompt) */
{
	static char cmd[1024];
	mime_terminal(cmd, sizeof cmd);
	return cmd;
}

/* single-quoted for sh -c: 'it'\''s' */
void shell_quote(char *out, size_t n, const char *s)
{
	size_t o = 0;
	if (n < 3) {
		if (n)
			*out = 0;
		return;
	}
	out[o++] = '\'';
	for (; *s && o + 5 < n; s++) {
		if (*s == '\'') {
			memcpy(out + o, "'\\''", 4);
			o += 4;
		} else
			out[o++] = *s;
	}
	out[o++] = '\'';
	out[o] = 0;
}

void spawn(const char *cmd)
{
	client_typing_over();
	pid_t pid = fork();
	if (pid == 0) {
		if (dpy)
			close(ConnectionNumber(dpy));
		setsid();
		/* Deskpad ignores SIGCHLD (no zombies); that would carry over and break the program's own waiting */
		signal(SIGCHLD, SIG_DFL);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

static int on_error(Display *d, XErrorEvent *e)
{
	(void)d;
	/* windows vanish between events all the time: that isn't worth a message */
	if (e->error_code == BadWindow || e->error_code == BadDrawable || e->error_code == BadMatch ||
	    e->error_code == BadValue)
		return 0;
	char msg[128];
	XGetErrorText(dpy, e->error_code, msg, sizeof msg);
	fprintf(stderr, "deskpad: X error: %s (request %d)\n", msg, e->request_code);
	return 0;
}

static int on_startup_error(Display *d, XErrorEvent *e)
{
	(void)d;
	if (e->request_code == X_ChangeWindowAttributes && e->error_code == BadAccess)
		other_wm = 1;
	return 0;
}

static void grab_keys(void);

static void setup_ewmh(void)
{
	check_win = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
	XChangeProperty(dpy, check_win, atoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32, PropModeReplace,
	                (unsigned char *)&check_win, 1);
	XChangeProperty(dpy, check_win, atoms[NET_WM_NAME], atoms[UTF8_STRING], 8, PropModeReplace,
	                (unsigned char *)"Deskpad", 7);
	XChangeProperty(dpy, root, atoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32, PropModeReplace,
	                (unsigned char *)&check_win, 1);
	Atom supported[NATOMS];
	int n = 0;
	for (int i = NET_SUPPORTED; i < DESKPAD_COMMAND; i++)
		supported[n++] = atoms[i];
	XChangeProperty(dpy, root, atoms[NET_SUPPORTED], XA_ATOM, 32, PropModeReplace, (unsigned char *)supported, n);
	long one = 1, zero = 0;
	XChangeProperty(dpy, root, atoms[NET_NUMBER_OF_DESKTOPS], XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)&one, 1);
	XChangeProperty(dpy, root, atoms[NET_CURRENT_DESKTOP], XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)&zero, 1);
	workarea_tell();
}

/* the whole screen's work area, one rectangle for all the monitors: what's beyond the taskbar's inner edge left out,
   unless there's a monitor there (it would lose all of it) */
static void whole_area(int *x, int *y, int *w, int *h)
{
	const MonRect *b = taskbar_mon();
	int mx, my, mw, mh, x1 = sw, y1 = sh;
	monitor_area(taskbar_mon_index(), &mx, &my, &mw, &mh);
	int left = mx > b->x, top = my > b->y, right = mx + mw < b->x + b->w, bottom = my + mh < b->y + b->h;
	for (int i = 0; i < monitor_count(); i++) {
		int ox, oy, ow, oh;
		monitor_rect(i, &ox, &oy, &ow, &oh);
		left &= ox + ow > b->x, right &= ox < b->x + b->w;
		top &= oy + oh > b->y, bottom &= oy < b->y + b->h;
	}
	*x = left ? mx : 0, *y = top ? my : 0;
	if (right)
		x1 = mx + mw;
	if (bottom)
		y1 = my + mh;
	*w = x1 - *x, *h = y1 - *y;
}

/* what's free for windows, for the programs that ask: on the whole screen (_NET_WORKAREA), and on each monitor
   (_GTK_WORKAREAS_Dn, which GTK and Deskpad's own go by); the same on every desktop */
void workarea_tell(void)
{
	int ax, ay, aw, ah;
	whole_area(&ax, &ay, &aw, &ah);
	long wa[36], each[16 * 4];
	int nm = imin(monitor_count(), 16);
	for (int i = 0; i < nm; i++) {
		int x, y, w, h;
		monitor_area(i, &x, &y, &w, &h);
		each[i * 4] = x, each[i * 4 + 1] = y, each[i * 4 + 2] = w, each[i * 4 + 3] = h;
	}
	int nd = num_desktops > 0 && num_desktops <= 9 ? num_desktops : 1;
	for (int i = 0; i < nd; i++) {
		wa[i * 4 + 0] = ax;
		wa[i * 4 + 1] = ay;
		wa[i * 4 + 2] = aw;
		wa[i * 4 + 3] = ah;
	}
	for (int i = 0; i < nd; i++) {
		char name[32];
		snprintf(name, sizeof name, "_GTK_WORKAREAS_D%d", i);
		XChangeProperty(dpy, root, XInternAtom(dpy, name, False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)each,
		                nm * 4);
	}
	XChangeProperty(dpy, root, atoms[NET_WORKAREA], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)wa, nd * 4);
}

/* what Qt programs are told of their look (common/qtlook.c), for those that D-Bus and systemd start: Deskpad's environment isn't
 * theirs. Again when the settings change; at the end taken back, as systemd keeps it for a while after the session, and another
 * desktop's programs would have it. What isn't said is told as "" (D-Bus can't forget one; Qt takes it as not set) */
static void qt_tell(int end)
{
	static char told[QTLOOK_VARS][16];
	char set[200] = "", forget[100] = "", cmd[600];
	if (getenv("DESKPAD_LOCALEDIR"))
		return;
	for (int i = 0; i < QTLOOK_VARS; i++) {
		const char *v = end || !qtlook_ours(i) ? NULL : getenv(qtlook_vars[i]);
		if (!strcmp(v ? v : "", told[i]))
			continue;
		snprintf(told[i], sizeof told[i], "%s", v ? v : "");
		snprintf(set + strlen(set), sizeof set - strlen(set), " %s=%s", qtlook_vars[i], told[i]);
		if (!v)
			snprintf(forget + strlen(forget), sizeof forget - strlen(forget), " %s", qtlook_vars[i]);
	}
	if (!*set)
		return;
	snprintf(cmd, sizeof cmd, "command -v dbus-update-activation-environment >/dev/null 2>&1 && dbus-update-activation-environment --systemd%s%s%s >/dev/null 2>&1",
	         set, *forget ? "; command -v systemctl >/dev/null 2>&1 && systemctl --user unset-environment" : "", forget);
	spawn(cmd);
}

/* what the programs Deskpad starts inherit (the pointer theme too: pointers.c) */
static void session_environment(void)
{
	qtlook_begin();
	qt_tell(0);
	if (!getenv("XDG_CURRENT_DESKTOP"))   /* (a login screen sets it from deskpad.desktop; startx doesn't) */
		setenv("XDG_CURRENT_DESKTOP", "Deskpad", 1);
	input_method_environment();
	/* Export DISPLAY/XDG_CURRENT_DESKTOP and the input method to D-Bus and systemd --user so xdg-desktop-portal picks deskpad-portals.conf */
	if (!getenv("DESKPAD_LOCALEDIR") && !getenv("DESKPAD_PORTAL_ENV")) {
		setenv("DESKPAD_PORTAL_ENV", "1", 1);
		spawn("command -v dbus-update-activation-environment >/dev/null 2>&1 && "
		      "dbus-update-activation-environment --systemd DISPLAY XAUTHORITY XDG_CURRENT_DESKTOP "
		      "${XMODIFIERS:+XMODIFIERS} ${GTK_IM_MODULE:+GTK_IM_MODULE} ${QT_IM_MODULE:+QT_IM_MODULE} && "
		      "command -v systemctl >/dev/null 2>&1 && "
		      "systemctl --user try-restart xdg-desktop-portal.service >/dev/null 2>&1");
	}
}

/* the programs that start with the session (XDG autostart: tray icons, a polkit agent...): once for this X
 * server, not again when Deskpad itself is restarted */
static void autostart(void)
{
	Atom done = XInternAtom(dpy, "_DESKPAD_AUTOSTARTED", False), type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, root, done, 0, 1, False, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success &&
	    type != None) {
		if (data)
			XFree(data);
		return;
	}
	if (data)
		XFree(data);
	long one = 1;
	XChangeProperty(dpy, root, done, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&one, 1);
	session_programs(spawn);
	folders_restore();
}

/* the speaker in the tray: a program of its own (a sound server's trouble never takes the taskbar down);
 * it stays alone, so starting it again (on a reload) does nothing when it's there already */
static void volume_icon(void)
{
	if (settings.volume_icon)
		spawn("command -v deskpad-volume >/dev/null 2>&1 && exec deskpad-volume --tray");
}

/* the network's and Bluetooth's tray icons (deskpad-connections: alone, so started again on a reload too, in case
 * one was turned back on) */
static void connections_tray(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int on = config_bool(c, "connections", "network_icon", 1) || config_bool(c, "connections", "bluetooth_icon", 1);
	config_free(c);
	if (on)
		spawn("command -v deskpad-connections >/dev/null 2>&1 && exec deskpad-connections --tray");
}

/* the desktop's icons: Explorer's (alone too, so started again on a reload; one at a time: it checks) */
static void desktop_icons(void)
{
	spawn("command -v deskpad-explorer >/dev/null 2>&1 && exec deskpad-explorer --desktop");
}

/* the notifications and the battery alarms: a program of its own too (alone as well: started again on a
 * reload, in case it went away) */
static void notifications(void)
{
	spawn("command -v deskpad-notify >/dev/null 2>&1 && exec deskpad-notify");
	spawn("command -v deskpad-clipboard >/dev/null 2>&1 && exec deskpad-clipboard");   /* (the clipboard's history: Win+V) */
	char path[1024];
	config_path(path, sizeof path, "programs.conf");
	Config *c = config_load(path);
	int upd = config_bool(c, "programs", "tray_check", 1);
	config_free(c);
	if (upd)
		spawn("command -v deskpad-programs >/dev/null 2>&1 && command -v pacman >/dev/null 2>&1 && exec deskpad-programs --tray");
}

/* the password prompt for polkit (pkexec, mounting disks...): alone as well; when another agent has the session
 * already (one from the autostart programs), it goes away */
static void polkit_agent(void)
{
	spawn("command -v deskpad-polkit >/dev/null 2>&1 && exec deskpad-polkit");
}

/* the controller service, when it's turned on (Game Controllers > Advanced): alone too, and it goes away by
 * itself when it's turned off */
static void pad_service(void)
{
	char path[1024];
	config_path(path, sizeof path, "controllers.conf");
	Config *c = config_load(path);
	if (config_bool(c, "service", "enabled", 0))
		spawn("command -v deskpad-pads >/dev/null 2>&1 && exec deskpad-pads");
	config_free(c);
}

static void settings_load(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	settings.always_on_top = config_bool(c, "taskbar", "always_on_top", 1);
	settings.show_clock = config_bool(c, "taskbar", "show_clock", 1);
	snprintf(settings.tray_hidden, sizeof settings.tray_hidden, "%s", config_get(c, "tray", "hidden", ""));
	settings.volume_icon = config_bool(c, "taskbar", "volume_icon", 1);
	settings.clock_24h = config_bool(c, "taskbar", "clock_24h", 1);
	settings.clock_seconds = config_bool(c, "taskbar", "clock_seconds", 0);
	settings.week_numbers = config_bool(c, "taskbar", "week_numbers", 0);
	memset(settings.clocks, 0, sizeof settings.clocks);
	for (int i = 0; i < 2; i++) {
		char show[8] = "show1", zone[8] = "zone1", name[8] = "name1";
		show[4] = zone[4] = name[4] = (char)('1' + i);
		if (config_bool(c, "clocks", show, 0)) {
			snprintf(settings.clocks[i].zone, sizeof settings.clocks[i].zone, "%s", config_get(c, "clocks", zone, ""));
			const char *n = config_get(c, "clocks", name, "");
			text_whole(settings.clocks[i].name, sizeof settings.clocks[i].name, n, strlen(n));
		}
	}
	settings.show_quick_launch = config_bool(c, "taskbar", "show_quick_launch", 1);
	settings.modern = strcmp(config_get(c, "taskbar", "buttons", "icons"), "labels") != 0;
	const char *edge = config_get(c, "taskbar", "edge", "bottom");
	settings.tb_edge = !strcmp(edge, "top") ? EDGE_TOP : !strcmp(edge, "left") ? EDGE_LEFT
	                 : !strcmp(edge, "right") ? EDGE_RIGHT : EDGE_BOTTOM;
	settings.auto_hide = config_bool(c, "taskbar", "auto_hide", 0);
	settings.multi_monitor = config_bool(c, "taskbar", "multi_monitor", 0);
	settings.num_desktops = config_int(c, "desktops", "count", 1);
	if (settings.num_desktops < 1)
		settings.num_desktops = 1;
	if (settings.num_desktops > 9)
		settings.num_desktops = 9;
	rules_reload();
	char epath[1024];
	config_path(epath, sizeof epath, "explorer.conf");
	Config *ec = config_load(epath);
	settings.reopen_folders = config_bool(ec, "view", "reopen", 0);
	config_free(ec);
	folders_apply();
	settings.show_run = config_bool(c, "start", "show_run", 1);
	settings.show_log_off = config_bool(c, "start", "show_log_off", 1);
	settings.frame_gtk = config_bool(c, "windows", "frame_gtk_apps", 1);
	settings.snap = config_bool(c, "windows", "snap", 1);
	settings.alt_drag = config_bool(c, "windows", "alt_drag", 1);
	settings.middle_close = config_bool(c, "taskbar", "middle_click_closes", 0);
	settings.middle_paste = config_bool(c, "mouse", "middle_paste", 0);
	settings.remember_places = config_bool(c, "windows", "remember_places", 1);
	snprintf(settings.gtk_theme, sizeof settings.gtk_theme, "%s", config_get(c, "appearance", "gtk_theme", "deskpad-gtk"));
	snprintf(settings.icon_theme, sizeof settings.icon_theme, "%s", config_get(c, "appearance", "icon_theme", "deskpad"));
	snprintf(settings.cursor_theme, sizeof settings.cursor_theme, "%s", config_get(c, "appearance", "cursor_theme", "deskpad"));
	settings.cursor_size = config_int(c, "appearance", "cursor_size", 24);
	snprintf(settings.gtk_font, sizeof settings.gtk_font, "%s", config_get(c, "appearance", "font", ""));
	snprintf(settings.xft_hintstyle, sizeof settings.xft_hintstyle, "%s", config_get(c, "appearance", "hint_style", ""));
	snprintf(settings.xft_rgba, sizeof settings.xft_rgba, "%s", config_get(c, "appearance", "subpixel", ""));
	const char *const flags[] = {"antialias", "hinting", "event_sounds", "input_sounds", "animations"};
	int *const to[] = {&settings.xft_antialias, &settings.xft_hinting, &settings.event_sounds, &settings.input_sounds,
	                   &settings.animations};
	for (int i = 0; i < 5; i++)   /* (-1: not set) */
		*to[i] = config_get(c, "appearance", flags[i], NULL) ? config_bool(c, "appearance", flags[i], 1) : -1;
	if (settings.cursor_size < 8 || settings.cursor_size > 256)
		settings.cursor_size = 24;
	settings.monitor_minutes = config_int(c, "power", "monitor_minutes", 10);
	settings.standby_minutes = config_int(c, "power", "standby_minutes", 0);
	settings.hibernate_minutes = config_int(c, "power", "hibernate_minutes", 0);
	settings.not_while_sound = config_bool(c, "power", "not_while_sound", 1);
	settings.not_while_fullscreen = config_bool(c, "power", "not_while_fullscreen", 1);
	settings.power_button_ask = config_bool(c, "power", "power_button_ask", 0);
	settings.lock_on_sleep = config_bool(c, "screensaver", "lock_on_sleep", 1);
	snprintf(settings.saver, sizeof settings.saver, "%s", config_get(c, "screensaver", "name", "none"));
	settings.saver_minutes = config_int(c, "screensaver", "wait_minutes", 10);
	if (settings.saver_minutes < 1)
		settings.saver_minutes = 1;
	input_reload();
	settings.double_click = input_double_click();
	settings.cursor_blink = config_get(c, "keyboard", "cursor_blink", NULL) ? config_int(c, "keyboard", "cursor_blink", 1200) : -1;
	config_free(c);
}

/* deskpad.conf changed: everything that depends on it follows */
static void settings_apply(void)
{
	menu_close();
	calendar_close();   /* (as wide as what it showed needed) */
	fonts_open();   /* (Appearance > Advanced's fonts: title bars of another height are framed again below) */
	draw_palette_reload();   /* (High Contrast, on or off: every frame drawn again below) */
	if (icons_reload()) {    /* (another icon theme: here, and in every window of Deskpad's) */
		for (Client *c = clients; c; c = c->next) {
			client_update_icon(c);
			client_icons_changed(c->win);
		}
		if (desktop_win)
			client_icons_changed(desktop_win);
		tray_icons_changed();
	}
	for (Client *c = clients; c; c = c->next)
		frame_draw(c);
	if (xsettings_wanted() && !xsettings_active())
		xsettings_init();
	else if (!xsettings_wanted() && xsettings_active())
		xsettings_shutdown();
	else
		xsettings_update();
	pointers_apply();
	xft_resources_apply();
	for (Client *c = clients; c; c = c->next) {
		client_update_motif(c);   /* (GTK apps framed or not, as just decided) */
		frame_alt_grab(c);        /* (Alt+drag, on or off) */
	}
	if (active)
		client_middle_grab(active);
	workarea_tell();
	desktop_set_count(settings.num_desktops);
	taskbar_apply_settings();
	clients_screen_resized();   /* (maximized windows: above the taskbar, or over it) */
	power_apply();
	bell_apply();
	grab_keys();   /* (the hot keys, as they're set now; and the power button's) */
	input_apply(dpy, 0);   /* (the mouse and keyboard settings; the layouts only when they changed) */
	access_apply();        /* (after them: AccessX's keyboard controls) */
	pads_apply_saved();
	night_changed();
	background_draw();   /* (Display Properties' background) */
	taskbar_draw();
}

/* the screen changed size, or its monitors (xrandr, one plugged in, moved or made the main one, the display
 * settings): everything that was laid out against what they were follows */
static void screen_resized(int w, int h)
{
	int sized = w != sw || h != sh;
	sw = w;
	sh = h;
	if (!monitors_update() && !sized)
		return;
	menu_close();   /* (laid out as it was; it reopens right) */
	calendar_close();
	background_draw();   /* (the desktop's picture, the new size) */
	night_changed();   /* (new displays: their gamma) */
	workarea_tell();
	taskbar_resize();
	clients_screen_resized();
}

/* the monitors changed, the screen's size perhaps not: laid out again when it's over (xrandr turns them off, sizes the
   screen and turns them on again, each told of) */
static long mons_due = -1;

void monitors_changed(void)
{
	mons_due = now_ms() + 200;
}

static int monitors_tick(void)
{
	if (mons_due < 0)
		return -1;
	long left = mons_due - now_ms();
	if (left > 0)
		return (int)left;
	mons_due = -1;
	screen_resized(sw, sh);
	return -1;
}

/* the hot keys (Control Panel > Keyboard > Hot Keys: common/hotkeys.c) */
static HotKey hotkeys[HK_MAX];
static int nhotkeys;

/* a key's grab, with Caps Lock and Num Lock too (which would otherwise stop it from matching); with Shift
   as well when asked */
static void grab_code(unsigned code, unsigned mods, int shift_too)
{
	static const unsigned extra[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
	for (unsigned j = 0; j < 4; j++) {
		XGrabKey(dpy, (int)code, mods | extra[j], root, True, GrabModeAsync, GrabModeAsync);
		if (shift_too)
			XGrabKey(dpy, (int)code, mods | ShiftMask | extra[j], root, True, GrabModeAsync, GrabModeAsync);
	}
}

/* every key that is the symbol, not just the first X finds: keyboards send play on more than one (the
   keymap has XF86AudioPlay on three); none that has it unshifted: the one X finds it on (a shifted symbol) */
static void grab_sym(KeySym sym, unsigned mods, int shift_too, const KeySym *map, int lo, int hi, int per)
{
	int found = 0;
	for (int k = lo; map && per > 0 && k <= hi; k++) {
		KeySym lower, upper;
		XConvertCase(map[(k - lo) * per], &lower, &upper);   /* (as hotkey_parse keeps them: "Super+R" is r) */
		if (lower == sym) {
			grab_code((unsigned)k, mods, shift_too);
			found = 1;
		}
	}
	KeyCode code = found ? 0 : XKeysymToKeycode(dpy, sym);
	if (code)
		grab_code(code, mods, shift_too);
}

static void grab_keys(void)
{
	XUngrabKey(dpy, AnyKey, AnyModifier, root);
	nhotkeys = hotkeys_load(hotkeys, HK_MAX);
	int lo, hi, per = 0;
	XDisplayKeycodes(dpy, &lo, &hi);
	KeySym *map = XGetKeyboardMapping(dpy, (KeyCode)lo, hi - lo + 1, &per);
	grab_sym(XK_Super_L, 0, 0, map, lo, hi, per);   /* (the Windows key alone: the Start menu) */
	grab_sym(XK_Super_R, 0, 0, map, lo, hi, per);
	for (int i = 0; i < nhotkeys; i++)   /* (Shift variants: reverse switch/cycle, or restore minimized) */
		grab_sym(hotkeys[i].sym, hotkeys[i].mods, hotkey_has_shift(hotkeys[i].action), map, lo, hi, per);
	if (map)
		XFree(map);
	for (KeySym k = XK_0; k <= XK_9; k++) {   /* (Super+1..0: the taskbar's programs; with Shift, a new one) */
		KeyCode code = XKeysymToKeycode(dpy, k);
		if (code)
			grab_code(code, Mod4Mask, 1);
	}
	power_grab_keys();
}

/* the volume keys: 5% up or down, then the Volume Change sound (after it: heard at the new volume; not again for a
   key held down) */
static void volume_key(int up)
{
	char cmd[2400], v[512], file[1024];
	snprintf(cmd, sizeof cmd, "pactl set-sink-volume @DEFAULT_SINK@ %s5%%", up ? "+" : "-");
	static long long last;
	long long now = now_ms();
	sound_event_value("volume", v, sizeof v);
	if (now - last > 150 && sound_find(v, file, sizeof file) && !strchr(file, '\'')) {
		size_t k = strlen(cmd);
		snprintf(cmd + k, sizeof cmd - k, "; paplay '%s' 2>/dev/null || pw-play '%s' 2>/dev/null", file, file);
	}
	last = now;
	spawn(cmd);
}

/* Super+Left/Right, as Windows 7's: into that half of its monitor; from the other half, back where it was; from
   that half, on to the next monitor's other half that way */
static void snap_key(int side)
{
	Client *c = active;
	if (!c || c->iconic)
		return;
	int other = side == SNAP_LEFT ? SNAP_RIGHT : SNAP_LEFT, m = monitor_of(c);
	if (c->snapped == other)
		client_snap(c, SNAP_NONE, m);
	else if (c->snapped == side) {
		int mx, my, mw, mh, to = -1, best = 0;
		monitor_rect(m, &mx, &my, &mw, &mh);
		for (int i = 0; i < monitor_count(); i++) {   /* (the nearest one on that side) */
			int x, y, w, h;
			monitor_rect(i, &x, &y, &w, &h);
			int d = side == SNAP_LEFT ? mx - (x + w) : x - (mx + mw);
			if (i != m && d >= 0 && (to < 0 || d < best))
				to = i, best = d;
		}
		if (to >= 0)
			client_snap(c, other, to);
	} else
		client_snap(c, side, m);
}

/* a hot key's keys as they're set, for a menu ("" when it's off) */
void hotkey_text(int action, char *out, size_t n)
{
	*out = 0;
	for (int i = 0; i < nhotkeys; i++)
		if (hotkeys[i].action == action) {
			hotkey_format(hotkeys[i].sym, hotkeys[i].mods, out, n);
			return;
		}
}

/* the default program for a type (the web browser's, the email program's), started on its own: from a child,
   so Deskpad doesn't read the programs' list in, and what it starts doesn't inherit Deskpad's signals */
static void open_default(const char *type)
{
	pid_t pid = fork();
	if (pid == 0) {
		if (dpy)
			close(ConnectionNumber(dpy));
		setsid();
		signal(SIGCHLD, SIG_DFL);
		const MimeApp *a = mime_default(type);
		_exit(a && mime_launch(a, NULL, 0) == 0 ? 0 : 1);
	}
}

static void media_key(const char *what)
{
	char cmd[sizeof DESKPAD_LIBDIR + 64];
	snprintf(cmd, sizeof cmd, "exec %s/deskpad-mediakey %s", DESKPAD_LIBDIR, what);
	spawn(cmd);
}

static void hotkey_do(const HotKey *h, unsigned mods)
{
	switch (h->action) {
	case HK_START_MENU: taskbar_start_menu(); break;
	case HK_CLOSE:
		if (active)
			client_close(active);
		else
			spawn("exec deskpad-control shutdown");
		break;
	case HK_SWITCH: {
		Window r, ch;
		int rx, ry, wx, wy;
		unsigned held, hold = h->mods & (Mod1Mask | Mod4Mask);
		switcher_step((mods & ShiftMask) && !(h->mods & ShiftMask) ? -1 : 1);
		/* (Alt let go already, Deskpad having been busy: its release went to a window, and won't be heard here) */
		if (hold && XQueryPointer(dpy, root, &r, &ch, &rx, &ry, &wx, &wy, &held) && !(held & hold))
			switcher_close(1);
		break;
	}
	case HK_RUN: run_open(); break;
	case HK_DESKTOP: taskbar_show_desktop(); break;
	case HK_EXPLORER: spawn("exec deskpad-explorer"); break;
	case HK_CONTROL: spawn("exec deskpad-control"); break;
	case HK_MAXIMIZE:   /* (snapped left/right -> top quarter; bottom quarter -> half; else maximize) */
		if (active) {
			int m = monitor_of(active);
			if (active->snapped == SNAP_LEFT)
				client_snap(active, SNAP_TL, m);
			else if (active->snapped == SNAP_RIGHT)
				client_snap(active, SNAP_TR, m);
			else if (active->snapped == SNAP_BL)
				client_snap(active, SNAP_LEFT, m);
			else if (active->snapped == SNAP_BR)
				client_snap(active, SNAP_RIGHT, m);
			else
				client_toggle_max(active);
		}
		break;
	case HK_MINIMIZE:   /* (snapped left/right -> bottom quarter; top quarter -> half; else unmax/unsnap/minimize) */
		if (active && active->maximized)
			client_toggle_max(active);
		else if (active && active->snapped == SNAP_LEFT)
			client_snap(active, SNAP_BL, monitor_of(active));
		else if (active && active->snapped == SNAP_RIGHT)
			client_snap(active, SNAP_BR, monitor_of(active));
		else if (active && active->snapped == SNAP_TL)
			client_snap(active, SNAP_LEFT, monitor_of(active));
		else if (active && active->snapped == SNAP_TR)
			client_snap(active, SNAP_RIGHT, monitor_of(active));
		else if (active && active->snapped)
			client_snap(active, SNAP_NONE, 0);
		else if (active)
			client_iconify(active);
		break;
	case HK_WINDOW_MENU:
		if (active) {
			int l, r, t, b;
			frame_extents(active, &l, &r, &t, &b);
			/* (under its icon: right to left, x is where the menu's right edge goes) */
			winmenu_open(active, wm_rtl ? active->x + active->w + r - BORDER : active->x - l + BORDER,
			             active->y - t + BORDER + TITLE_H, 0);
		}
		break;
	case HK_ON_TOP:
		if (active)
			client_set_above(active, !active->above);
		break;
	case HK_SNAP_LEFT:
	case HK_SNAP_RIGHT:
		snap_key(h->action == HK_SNAP_LEFT ? SNAP_LEFT : SNAP_RIGHT);
		break;
	case HK_MONITOR_LEFT:
	case HK_MONITOR_RIGHT:
		client_to_monitor(active, h->action == HK_MONITOR_LEFT ? -1 : 1);
		break;
	case HK_LOCK: spawn("exec deskpad-lock"); break;
	case HK_VOLUME_UP:
	case HK_VOLUME_DOWN:
		volume_key(h->action == HK_VOLUME_UP);
		break;
	case HK_MUTE: spawn("exec pactl set-sink-mute @DEFAULT_SINK@ toggle"); break;
	case HK_TASKMGR: spawn("exec deskpad-taskmgr"); break;
	case HK_SHOT: spawn("exec deskpad-screenshot --region"); break;
	case HK_SHOT_WINDOW: spawn("exec deskpad-screenshot --window"); break;
	case HK_SHOT_FULL: spawn("exec deskpad-screenshot --full"); break;
	case HK_SHOT_SAVE: spawn("exec deskpad-screenshot --full --save --copy"); break;
	case HK_SHOT_COPY: spawn("exec deskpad-screenshot --full --copy"); break;
	case HK_SHOT_TEXT: spawn("exec deskpad-screenshot --text"); break;
	case HK_PICK_COLOR: spawn("exec deskpad-magnifier --pick"); break;
	case HK_CLIPBOARD: spawn("exec deskpad-clipboard --show"); break;
	case HK_EMOJI: spawn("exec deskpad-emoji"); break;
	/* (over a game, or anything else that has the whole screen, Recorder is a bar; else its window) */
	case HK_RECORDER:
		spawn(active && active->fullscreen ? "exec deskpad-screenrec --bar" : "exec deskpad-screenrec --show");
		break;
	case HK_RECORD: spawn("exec deskpad-screenrec --record"); break;
	case HK_RECORD_PAUSE: spawn("exec deskpad-screenrec --pause"); break;
	case HK_TERMINAL: {   /* (the terminal chosen in Folder Options; Command Prompt unless another was) */
		char cmd[1100];
		snprintf(cmd, sizeof cmd, "exec %s", terminal_command());
		spawn(cmd);
		break;
	}
	case HK_PLAY_PAUSE: media_key("play-pause"); break;
	case HK_STOP: media_key("stop"); break;
	case HK_PREVIOUS: media_key("previous"); break;
	case HK_NEXT: media_key("next"); break;
	case HK_MIC_MUTE: spawn("exec pactl set-source-mute @DEFAULT_SOURCE@ toggle"); break;
	case HK_MEDIA_PLAYER: spawn("exec deskpad-media"); break;
	case HK_COMPUTER: spawn("exec deskpad-explorer computer:"); break;
	case HK_BROWSER: open_default("x-scheme-handler/http"); break;
	case HK_MAIL: open_default("x-scheme-handler/mailto"); break;
	case HK_CALCULATOR: spawn("exec deskpad-calc"); break;
	case HK_SEARCH:   /* (the Start menu, where typing searches) */
		if (!menu_is_open())
			taskbar_start_menu();
		break;
	case HK_SYSTEM: spawn("exec deskpad-control system"); break;
	case HK_MINIMIZE_ALL:
		taskbar_minimize_all((mods & ShiftMask) && !(h->mods & ShiftMask));
		break;
	case HK_CYCLE:
		focus_cycle((mods & ShiftMask) && !(h->mods & ShiftMask) ? -1 : 1);
		break;
	case HK_DESK_PREV:
		if (cur_desktop > 0)
			desktop_switch(cur_desktop - 1);
		break;
	case HK_DESK_NEXT:
		if (cur_desktop + 1 < num_desktops)
			desktop_switch(cur_desktop + 1);
		break;
	case HK_DESK_NEW:
		desktop_add();
		break;
	case HK_DESK_CLOSE:
		desktop_remove_current();
		break;
	default:
		if (h->action >= HK_CUSTOM && *h->command)
			spawn(h->command);
	}
}

/* 1: shown as it is (a dock, a splash screen, a notification); 2: a desktop (shown under everything) */
static int is_unmanaged_type(Window w)
{
	Atom real, *types = NULL;
	int fmt, skip = 0;
	unsigned long n, after;
	if (XGetWindowProperty(dpy, w, atoms[NET_WM_WINDOW_TYPE], 0, 16, False, XA_ATOM, &real, &fmt, &n, &after,
	                       (unsigned char **)&types) == Success && types) {
		for (unsigned long i = 0; fmt == 32 && i < n && !skip; i++)
			skip = types[i] == atoms[NET_WM_WINDOW_TYPE_DESKTOP] ? 2 :
			       types[i] == atoms[NET_WM_WINDOW_TYPE_DOCK] || types[i] == atoms[NET_WM_WINDOW_TYPE_SPLASH] ||
			       types[i] == atoms[NET_WM_WINDOW_TYPE_NOTIFICATION];
		XFree(types);
	}
	return skip;
}

/* the desktop's icons (deskpad-explorer --desktop): a window of the desktop's type, kept under every other */
Window desktop_win;

static void maybe_manage(Window w)
{
	XWindowAttributes wa;
	Client *c = find_client(w);
	if (c) {   /* a minimized window asking to be shown again */
		if (c->win == w && c->iconic)
			client_activate(c);
		return;
	}
	if (w == taskbar_window() || !XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect)
		return;
	int kind = is_unmanaged_type(w);
	if (kind) {   /* docks, splash screens, notifications: shown as they are; a desktop: under everything */
		XMapWindow(dpy, w);
		if (kind == 2) {
			XLowerWindow(dpy, w);
			desktop_win = w;
		}
		return;
	}
	manage(w, &wa);
}

static void scan(void)
{
	Window d1, d2, *wins = NULL;
	unsigned n = 0;
	if (!XQueryTree(dpy, root, &d1, &d2, &wins, &n))
		return;
	scanning = 1;
	for (unsigned i = 0; i < n; i++) {
		XWindowAttributes wa;
		if (XGetWindowAttributes(dpy, wins[i], &wa) && !wa.override_redirect && wa.map_state == IsViewable)
			maybe_manage(wins[i]);
	}
	scanning = 0;
	if (wins)
		XFree(wins);
}

static void run_command(const char *cmd)
{
	if (!strcmp(cmd, "start-menu"))
		taskbar_start_menu();
	else if (!strcmp(cmd, "run"))
		run_open();
	else if (!strcmp(cmd, "show-desktop"))
		taskbar_show_desktop();
	else if (!strcmp(cmd, "reload")) {
		settings_load();
		qtlook_apply();
		qt_tell(0);
		tray_reload();
		settings_apply();
		dpi_reload();
		volume_icon();   /* (turned on meanwhile: it's started now) */
		connections_tray();
		desktop_icons();
		notifications();
		polkit_agent();
		pad_service();
	}
	else if (!strcmp(cmd, "next-picture"))
		background_next();
	else if (!strcmp(cmd, "quit"))
		running = 0;
	else if (!strncmp(cmd, "end-session ", 12))   /* (logoff, poweroff, reboot: the windows closed first) */
		power_end_session(cmd + 12);
	else if (!strcmp(cmd, "minimize"))
		client_iconify(active);
	else if (!strcmp(cmd, "maximize"))
		client_toggle_max(active);
	else if (!strcmp(cmd, "close"))
		client_close(active);
	else if (!strcmp(cmd, "next"))
		focus_next(1);
	else if (!strncmp(cmd, "activate ", 9)) {
		for (Client *c = clients; c; c = c->next)
			if (strstr(c->title, cmd + 9)) {
				client_activate(c);
				break;
			}
	} else
		fprintf(stderr, "deskpad: unknown command: %s\n", cmd);
}

/* deskpadctl puts a command in a property on the root window */
static void read_command(void)
{
	Atom real;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, root, atoms[DESKPAD_COMMAND], 0, 256, True, atoms[UTF8_STRING], &real, &fmt, &n,
	                       &after, &data) == Success && data && n) {
		char cmd[1025];
		snprintf(cmd, sizeof cmd, "%.*s", (int)n, (char *)data);
		run_command(cmd);
	}
	if (data)
		XFree(data);
}

static void on_client_message(XClientMessageEvent *e)
{
	if (client_pong(e))   /* (a window that was closed is answering: not hung) */
		return;
	if (e->message_type == atoms[NET_CURRENT_DESKTOP]) {
		desktop_switch((int)e->data.l[0]);
		return;
	}
	Client *c = find_client(e->window);
	if (e->message_type == atoms[DESKPAD_DRAWN]) {
		if (c && c->waiting)
			client_appear(c);
		return;
	}
	if (e->message_type == atoms[NET_WM_DESKTOP] && c) {
		client_set_desktop(c, e->data.l[0] == (long)0xFFFFFFFFUL ? -1 : (int)e->data.l[0]);
		return;
	}
	if (e->message_type == atoms[NET_ACTIVE_WINDOW] && c) {
		/* (a program asking for itself, source 1 or none said, while another is being typed in: its button lights
		   up instead. A pager's or the user's own asking, source 2, is done) */
		if (e->data.l[0] != 2 && c != active && client_would_steal(c))
			client_wants_attention(c, 1);
		else
			client_activate(c);
	}
	else if (e->message_type == atoms[NET_ACTIVE_WINDOW] && desktop_win && e->window == desktop_win) {
		client_focus(NULL);   /* (the desktop clicked: no window's active, as in Windows; it has the keyboard) */
		XSetInputFocus(dpy, desktop_win, RevertToPointerRoot, CurrentTime);
	}
	else if (e->message_type == atoms[NET_CLOSE_WINDOW] && c)
		client_close(c);
	else if (e->message_type == atoms[NET_WM_MOVERESIZE] && c)
		frame_moveresize(c, (int)e->data.l[0], (int)e->data.l[1], e->data.l[2]);
	else if (e->message_type == atoms[WM_CHANGE_STATE] && c && e->data.l[0] == IconicState)
		client_iconify(c);
	else if (e->message_type == atoms[NET_WM_STATE] && c) {
		/* data: action (0 remove, 1 add, 2 toggle), then up to two states */
		for (int i = 1; i <= 2; i++) {
			Atom st = (Atom)e->data.l[i];
			int want;
			if (st == atoms[NET_WM_STATE_FULLSCREEN]) {
				want = e->data.l[0] == 2 ? !c->fullscreen : e->data.l[0] == 1;
				client_fullscreen(c, want);
			} else if (st == atoms[NET_WM_STATE_MAXIMIZED_VERT] || st == atoms[NET_WM_STATE_MAXIMIZED_HORZ]) {
				want = e->data.l[0] == 2 ? !c->maximized : e->data.l[0] == 1;
				if (want != c->maximized)
					client_toggle_max(c);
				break;   /* (both come together: one toggle) */
			} else if (st == atoms[NET_WM_STATE_HIDDEN] && e->data.l[0] == 1) {
				client_iconify(c);
			} else if (st == atoms[NET_WM_STATE_ABOVE]) {   /* (always on top: Task Manager's, for one) */
				want = e->data.l[0] == 2 ? !c->above : e->data.l[0] == 1;
				client_set_above(c, want);
			} else if (st == atoms[NET_WM_STATE_DEMANDS_ATTENTION]) {   /* (Qt's way of asking, among others) */
				want = e->data.l[0] == 2 ? !c->attention : e->data.l[0] == 1;
				if (c != active || !want)
					client_wants_attention(c, want);
			}
		}
	}
}

static void on_configure_request(XConfigureRequestEvent *e)
{
	Client *c = find_client(e->window);
	if (!c) {   /* not ours (yet): do what it asks */
		XWindowChanges wc = {e->x, e->y, e->width, e->height, e->border_width, e->above, e->detail};
		XConfigureWindow(dpy, e->window, (unsigned)e->value_mask, &wc);
		return;
	}
	if (c->auto_fullscreen && (((e->value_mask & CWWidth) && e->width < c->w) || ((e->value_mask & CWHeight) && e->height < c->h))) {
		client_fullscreen(c, 0);   /* (the game went back to a window: it gets the size it asks for) */
		c->auto_fullscreen = 0;
	}
	if (!c->maximized && !c->fullscreen) {
		if (e->value_mask & CWX)
			c->x = e->x;
		if (e->value_mask & CWY)
			c->y = e->y;
		if (e->value_mask & CWWidth)
			c->w = e->width;
		if (e->value_mask & CWHeight)
			c->h = e->height;
		client_constrain(c, &c->w, &c->h);
	} else if (c->fullscreen && !c->maximized)
		client_asked_while_full(c, e);
	if (client_covers_screen(c)) {
		client_fullscreen(c, 1);
		c->auto_fullscreen = 1;
	}
	client_apply(c);   /* (also answers windows asking for what they already have) */
	if ((e->value_mask & CWStackMode) && e->detail == Above && !c->iconic)
		client_raise(c);
}

static void on_key(XKeyEvent *e, int press)
{
	static unsigned let_go;   /* (a key held down repeats as let go of and pressed in the same moment) */
	static Time let_go_at;
	int again = press && e->keycode == let_go && e->time == let_go_at;
	if (!press)
		let_go = e->keycode, let_go_at = e->time;
	KeySym k = XLookupKeysym(e, 0);
	unsigned mods = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
	if (k == XK_Super_L || k == XK_Super_R) {
		if (press)
			super_alone = 1;
		else if (super_alone) {
			super_alone = 0;
			taskbar_start_menu();
		}
		return;
	}
	super_alone = 0;
	if (!press)
		return;
	if (power_key(k))
		return;
	const HotKey *h = hotkey_find(hotkeys, nhotkeys, e);
	if (h) {
		if (!again || !hotkey_picks(h->action))
			hotkey_do(h, mods);
		return;
	}
	if ((mods & ~ShiftMask) == Mod4Mask)   /* (by the key: on AZERTY the digits are shifted) */
		for (KeySym d = XK_0; d <= XK_9; d++)
			if (e->keycode == XKeysymToKeycode(dpy, d)) {
				taskbar_number_key(d == XK_0 ? 9 : (int)(d - XK_1), (mods & ShiftMask) != 0);
				return;
			}
}

/* a device plugged in: its settings put on it a moment later (once the driver has it set up; one plug
 * brings several events, and one apply does for them all) */
static long long input_due;   /* (ms on the monotonic clock; 0: nothing pending) */

static int input_tick(void)
{
	if (!input_due)
		return -1;
	long long left = input_due - now_ms();
	if (left > 0)
		return (int)left;
	input_due = 0;
	input_apply(dpy, 1);
	access_apply();
	return -1;
}

/* a screenshot's keys pressed while a menu or the calendar has the keyboard (their keys come to them, not the hot
   keys): the grabs given up so the screenshot can take its own, the menu left up for it to be in the picture,
   and closed once it's taken (the screenshot says so on the root) */
static int shot_pending;

static int shot_through_grab(XEvent *e)
{
	if (e->type == PropertyNotify && e->xproperty.window == root && e->xproperty.atom == atoms[DESKPAD_SHOT_TAKEN]) {
		if (shot_pending) {
			shot_pending = 0;
			menu_close();
			calendar_close();
		}
		return 1;
	}
	if (e->type != KeyPress)
		return 0;
	const HotKey *h = hotkey_find(hotkeys, nhotkeys, &e->xkey);
	if (!h || !hotkey_is_screenshot(h->action))
		return 0;
	XUngrabKeyboard(dpy, e->xkey.time);
	if (!frame_dragging())
		XUngrabPointer(dpy, e->xkey.time);
	super_alone = 0;
	shot_pending = menu_is_open() || calendar_is_open();
	hotkey_do(h, e->xkey.state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask));
	return 1;
}

static void handle(XEvent *e)
{
	if (e->type == ButtonPress && winmenu_double_click(&e->xbutton))
		return;   /* (the window's icon double-clicked, its menu open from the first click: closed) */
	if (e->type == UnmapNotify && e->xunmap.event == root)
		switcher_uncovered();   /* (a window gone from over others: a popup, a menu, a frame) */
	if (frame_key_event(e))
		return;
	if (shot_through_grab(e))
		return;
	if (switcher_handle(e) || menu_handle(e) || calendar_handle(e) || run_handle(e) || tray_handle(e) ||
	    xsettings_handle(e) || bell_handle(e) || access_handle(e) || dpi_handle(e) || power_handle(e))
		return;
	if (e->type == GenericEvent) {
		int code = input_typed(dpy, e);
		if (code) {
			client_typed(code);
			return;
		}
		if (input_added(dpy, e))
			input_due = now_ms() + 500;
		return;
	}
	Client *c;
	switch (e->type) {
	case MapRequest:
		maybe_manage(e->xmaprequest.window);
		break;
	case ConfigureRequest:
		on_configure_request(&e->xconfigurerequest);
		break;
	case ConfigureNotify:
		if (e->xconfigure.window == root)
			screen_resized(e->xconfigure.width, e->xconfigure.height);
		break;
	case UnmapNotify:
		c = find_client(e->xunmap.window);
		/* the real unmap comes through the frame; a synthetic one (to the root) is the app
		 * withdrawing its window (ICCCM 4.1.4) */
		if (c && c->win == e->xunmap.window && (e->xunmap.event == c->frame || e->xunmap.send_event)) {
			if (c->ignore_unmaps > 0 && !e->xunmap.send_event)
				c->ignore_unmaps--;
			else
				unmanage(c, UNMANAGE_RELEASE);   /* the app hid its window: let it go */
		}
		break;
	case DestroyNotify:
		if (e->xdestroywindow.window == desktop_win)
			desktop_win = None;
		c = find_client(e->xdestroywindow.window);
		if (c && c->win == e->xdestroywindow.window)
			unmanage(c, UNMANAGE_DESTROYED);
		break;
	case ReparentNotify:
		/* the app took its window out of the frame itself (into a window of its own: ICCCM 4.1.4 allows it). If
		 * the window was mapped, the unmap that came first may have been taken for one of ours; if it was
		 * minimized, none came at all: either way it's no longer ours, and its DestroyNotify won't come to us */
		c = find_client(e->xreparent.window);
		if (c && c->win == e->xreparent.window && e->xreparent.event == c->frame && e->xreparent.parent != c->frame)
			unmanage(c, UNMANAGE_TAKEN);
		break;
	case PropertyNotify:
		if (e->xproperty.window == root && e->xproperty.atom == atoms[DESKPAD_COMMAND] &&
		    e->xproperty.state == PropertyNewValue) {
			read_command();
			break;
		}
		c = find_client(e->xproperty.window);
		if (!c)
			break;
		if (e->xproperty.atom == XA_WM_NAME || e->xproperty.atom == atoms[NET_WM_NAME]) {
			client_update_title(c);
			frame_draw(c);
			taskbar_draw();
		} else if (e->xproperty.atom == XA_WM_HINTS) {   /* (the urgency hint: it wants to be looked at) */
			XWMHints *wh = XGetWMHints(dpy, c->win);
			if (wh && c != active)
				client_wants_attention(c, (wh->flags & XUrgencyHint) != 0);
			if (wh)
				XFree(wh);
			client_update_hints(c);   /* (whether it takes the keyboard) */
		} else if (e->xproperty.atom == atoms[MOTIF_WM_HINTS]) {
			client_update_motif(c);
		} else if (e->xproperty.atom == atoms[NET_WM_ICON]) {
			client_update_icon(c);
			frame_draw(c);
			taskbar_draw();
		} else if (e->xproperty.atom == XA_WM_NORMAL_HINTS || e->xproperty.atom == atoms[WM_PROTOCOLS]) {
			client_update_hints(c);
		} else if (e->xproperty.atom == atoms[DESKPAD_OWN_ALT])
			frame_alt_grab(c);
		else
			folders_property(c, e->xproperty.atom);
		break;
	case ClientMessage:
		on_client_message(&e->xclient);
		break;
	case Expose:
		if (e->xexpose.count)
			break;
		if (taskbar_is_window(e->xexpose.window))
			taskbar_draw();
		else if ((c = find_client(e->xexpose.window)) && c->frame == e->xexpose.window)
			frame_draw(c);
		break;
	case ButtonPress:
		if (taskbar_is_window(e->xbutton.window)) {
			taskbar_press(&e->xbutton);
		} else if ((c = find_client(e->xbutton.window))) {
			if (c->win == e->xbutton.window)
				client_click(c, &e->xbutton);
			else
				frame_button_press(c, &e->xbutton);
		}
		break;
	case ButtonRelease:
		if (taskbar_is_window(e->xbutton.window))
			taskbar_release(&e->xbutton);
		else
			frame_button_release(&e->xbutton);
		break;
	case MotionNotify:
		while (XCheckTypedWindowEvent(dpy, e->xmotion.window, MotionNotify, e))   /* only the latest position */
			;
		if (taskbar_is_window(e->xmotion.window))
			taskbar_motion(&e->xmotion);
		else
			frame_motion(&e->xmotion);
		break;
	case EnterNotify:
		if (taskbar_is_window(e->xcrossing.window))
			taskbar_enter(e->xcrossing.window);
		break;
	case LeaveNotify:
		if (taskbar_is_window(e->xcrossing.window))
			taskbar_leave();
		else
			frame_leave(&e->xcrossing);
		break;
	case KeyPress:
	case KeyRelease:
		on_key(&e->xkey, e->type == KeyPress);
		break;
	case MappingNotify:
		XRefreshKeyboardMapping(&e->xmapping);
		if (e->xmapping.request == MappingKeyboard)
			grab_keys();
		break;
	}
}

int wm_pct = 100;
int wm_rtl;

void wm_present_part(const Surface *s, Window win, int w, int x, int y, int pw, int ph)
{
	int menus = fx_own_begin(dpy);   /* (an open menu's shadow stays on it: the taskbar's drawn as the clock goes on) */
	if (!s->mirror)
		XCopyArea(dpy, s->pm, win, draw_gc(), x, y, (unsigned)pw, (unsigned)ph, x, y);
	else {
		/* (flipped across its width into a picture of the window: Deskpad's windows all have the screen's visual) */
		Surface to = {.pic = XRenderCreatePicture(dpy, win, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen)), 0, NULL)};
		draw_flipped_part(&to, s->pic, x, y, w - x - pw, y, pw, ph);
		XRenderFreePicture(dpy, to.pic);
	}
	if (menus)
		fx_own_end(dpy);
}

void wm_present(const Surface *s, Window win, int w, int h)
{
	wm_present_part(s, win, w, 0, 0, w, h);
}

/* the display opened, and what there is to know about its screen; -1 when it's of no use */
static int open_display(void)
{
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "deskpad: can't open the display\n");
		return -1;
	}
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	sw = DisplayWidth(dpy, screen);
	sh = DisplayHeight(dpy, screen);
	if (DefaultVisual(dpy, screen)->class != TrueColor) {
		fprintf(stderr, "deskpad: needs a TrueColor display\n");
		return -1;
	}
	return 0;
}

/* the root's events taken, which only one window manager can; -1 when there's one already */
static int become_wm(void)
{
	XSetErrorHandler(on_startup_error);
	/* (StructureNotify: the root's own ConfigureNotify, when the screen changes size) */
	XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | StructureNotifyMask | PropertyChangeMask |
	                            ButtonPressMask);
	XSync(dpy, False);
	if (other_wm) {
		fprintf(stderr, "deskpad: another window manager is running\n");
		return -1;
	}
	XSetErrorHandler(on_error);
	return 0;
}

/* Welcome: the first time, and when it was asked for again */
static void welcome(void)
{
	char wpath[1024];
	config_path(wpath, sizeof wpath, "deskpad.conf");
	int show_welcome = (access(wpath, F_OK) != 0);
	if (!show_welcome) {
		Config *wc = config_load(wpath);
		if (wc) {
			if (config_get(wc, "deskpad", "welcomed", NULL) &&
			    !config_bool(wc, "deskpad", "welcomed", 1))
				show_welcome = 1;
			config_free(wc);
		}
	}
	if (show_welcome)
		spawn("deskpad-welcome");
}

/* what each part of it has to do now, done; how long until the next (ms; -1: nothing's due) */
static int run_ticks(void)
{
	static int (*const parts[])(void) = {taskbar_tick, menu_tick, power_tick, input_tick, gamepads_tick, night_tick, calendar_tick,
	                                     clients_ping_tick, tray_tick, switcher_tick, clients_waiting_tick, background_tick,
	                                     typing_tick, monitors_tick, folders_tick, attention_tick};
	int timeout = apps_tick(!menu_is_open());
	if (timeout == -2) {   /* (the app list was rebuilt: pinned names and icons may have changed) */
		taskbar_draw();
		timeout = -1;
	}
	for (size_t i = 0; i < sizeof parts / sizeof *parts; i++) {
		int t = parts[i]();
		if (t >= 0 && (timeout < 0 || t < timeout))
			timeout = t;
	}
	return timeout;
}

/* the events, till it's told to end */
static void run(void)
{
	struct pollfd pfd[5] = {{ConnectionNumber(dpy), POLLIN, 0}, {apps_watch_fd(), POLLIN, 0}, {gamepads_fd(), POLLIN, 0}, {-1, POLLIN, 0}, {-1, POLLIN, 0}};
	int nfds = 5;   /* (a negative fd is skipped by poll) */
	while (running) {
		pfd[3].fd = run_fd(), pfd[4].fd = typing_fd();
		XFlush(dpy);
		int timeout = run_ticks();
		pfd[1].revents = pfd[2].revents = pfd[3].revents = pfd[4].revents = 0;
		if (!XPending(dpy) && poll(pfd, (nfds_t)nfds, timeout) < 0 && errno != EINTR)
			break;
		if (pfd[1].fd >= 0 && (pfd[1].revents & POLLIN))
			apps_changed();
		if (pfd[2].fd >= 0 && (pfd[2].revents & POLLIN))
			gamepads_read();
		if (pfd[3].fd >= 0 && (pfd[3].revents & (POLLIN | POLLHUP)))
			run_read();
		if (pfd[4].fd >= 0 && (pfd[4].revents & POLLIN))
			typing_read();
		while (running && XPending(dpy)) {
			XEvent e;
			XNextEvent(dpy, &e);
			handle(&e);
		}
	}
}

/* every window given back to the root as it was */
static void let_windows_go(void)
{
	while (clients) {
		if (clients->iconic)   /* a minimized window would be left unmapped and unreachable */
			XMapWindow(dpy, clients->win);
		unmanage(clients, UNMANAGE_RELEASE);
	}
}

int main(int argc, char **argv)
{
	if (argc > 1 && (!strcmp(argv[1], "-v") || !strcmp(argv[1], "--version"))) {
		puts("deskpad " DESKPAD_VERSION);
		return 0;
	}
	i18n_session_locale();   /* (Regional Options' language: for Deskpad and all it starts) */
	i18n_init();
	wm_rtl = ui_language_rtl();
	if (open_display() < 0 || become_wm() < 0)
		return 1;
	monitors_update();

	struct sigaction sa = {0};
	sa.sa_handler = SIG_IGN;
	sa.sa_flags = SA_NOCLDWAIT;   /* programs started from the menu don't become zombies */
	sigaction(SIGCHLD, &sa, NULL);

	XInternAtoms(dpy, (char **)atom_names, NATOMS, False, atoms);
	draw_init(dpy, screen);
	/* (Accessibility Options' text size: Deskpad's own windows drawn bigger; the fonts opened at it, measuring in
	   logical pixels, as the windows that use them are drawn) */
	wm_pct = draw_scale_setting();
	if (fonts_open() < 0) {
		fprintf(stderr, "deskpad: no usable font (fontconfig found none)\n");
		return 1;
	}
	background_draw();
	settings_load();
	session_environment();
	pointers_apply();   /* (before the first pointer is made: the theme's arrow on the desktop) */
	xft_resources_apply();
	setup_ewmh();
	desktop_set_count(settings.num_desktops);
	if (xsettings_wanted())
		xsettings_init();   /* (before taking on windows: whether GTK ones get a frame depends on it) */
	taskbar_init();
	tray_init();
	volume_icon();
	connections_tray();
	user_dirs_make();   /* (before the desktop and the programs that start with the session look for them) */
	desktop_icons();
	notifications();   /* (these first: they usually get there before an autostarted daemon or agent) */
	polkit_agent();
	pad_service();
	display_restore();
	dpi_restore();
	autostart();
	if (!getenv("DESKPAD_SESSION_SOUND")) {   /* (once a session: not again when Deskpad restarts itself) */
		setenv("DESKPAD_SESSION_SOUND", "1", 1);
		sound_event("login");
		if (!getenv("DESKPAD_NO_WELCOME") && !getenv("DESKPAD_LOCALEDIR"))
			welcome();
	}
	grab_keys();
	power_apply();
	bell_apply();
	input_watch(dpy);
	input_watch_keys(dpy);
	input_apply(dpy, 1);
	access_apply();
	gamepads_start();
	scan();
	taskbar_draw();

	run();

	folders_ending(1);
	qt_tell(1);
	bell_restore();
	let_windows_go();
	tray_shutdown();
	xsettings_shutdown();
	XDeleteProperty(dpy, root, atoms[NET_SUPPORTING_WM_CHECK]);
	XCloseDisplay(dpy);
	return 0;
}
