/* Programs that ask for the screen to stay on (a video playing, a call, slides), or for the computer to stay up:
 *   org.freedesktop.ScreenSaver on the session bus, which browsers and players call: Inhibit, UnInhibit, and the rest of
 *   it that's asked for (is the screen saver up, how long nobody's been there, somebody is, lock), with its signal when
 *   the lock screen or the screen saver comes and goes, which password managers lock themselves by;
 *   org.deskpad.KeepAwake, the same for our portal (daemons/portal), which has requests for the computer alone too;
 *   logind's idle inhibitors (systemd-inhibit --what=idle), from the system bus.
 * Keep Awake's way does the holding back (keepawake.c, src/power.c), without its cup by the clock: the Action Center says
 * who it is. A request lasts till it's taken back or whoever made it leaves the bus. They're kept in
 * $XDG_RUNTIME_DIR/deskpad-held, for this program started again: whoever asked doesn't ask twice. */
#define _GNU_SOURCE
#include "notify.h"
#include "bus.h"
#include "config.h"
#include "idle.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xfixes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SAVER "org.freedesktop.ScreenSaver"
#define OURS "org.deskpad.KeepAwake"
#define LOGIN1 "org.freedesktop.login1"
#define LOGIN1_PATH "/org/freedesktop/login1"
#define MANAGER "org.freedesktop.login1.Manager"
#define MOST 1000   /* requests at a time: a program that asks over and over and never takes any back */

typedef struct Hold {
	struct Hold *next;
	uint32_t cookie;
	int screen;          /* (0: the computer kept up, the screen as it likes) */
	char by[72];         /* whose: its name on the bus (":1.42") */
	char who[64];        /* as it calls itself */
	sd_bus_slot *left;   /* (heard when it leaves) */
} Hold;

static Hold *holds;
static int nholds;
static uint32_t last_cookie;
static char login_who[256];   /* logind's: who, "" none */

/* something asked of the session bus itself (about: whom); the answer to unref, NULL when there's none */
static sd_bus_message *bus_itself(const char *method, const char *about)
{
	sd_bus_message *r = NULL;
	if (bus_session())
		sd_bus_call_method(bus_session(), "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", method,
		                   NULL, &r, about ? "s" : "", about);
	return r;
}

/* ---- who they are ---- */

/* a program's name out of what it calls itself: "/usr/lib/firefox/firefox", "org.mozilla.firefox", "VLC media player" */
static void name_of(const char *app, char *out, size_t n)
{
	char t[256];
	setf(t, sizeof t, "%s", *app == '/' ? strrchr(app, '/') + 1 : app);
	size_t l = strlen(t);
	if (l > 8 && !strcmp(t + l - 8, ".desktop"))
		t[l - 8] = 0;
	char *dot = strchr(t, ' ') ? NULL : strrchr(t, '.');
	const char *name = dot && dot[1] && strchr(t, '.') != dot ? dot + 1 : t;
	text_whole(out, n, name, strlen(name));
	for (char *p = out; *p; p++)
		if ((unsigned char)*p < 0x20 || *p == 0x7f)
			*p = ' ';
}

static void also(char *out, size_t n, const char *who)   /* (each once, whatever it has asked for) */
{
	size_t l = strlen(out), w = strlen(who);
	for (const char *p = out; w && (p = strstr(p, who)); p += w)
		if ((p == out || p[-1] == ' ') && (!p[w] || p[w] == ','))
			return;
	if (l + w + 3 < n)
		snprintf(out + l, n - l, "%s%s", l ? ", " : "", who);
}

void holds_names(char *out, size_t n)
{
	*out = 0;
	for (const Hold *h = holds; h; h = h->next)
		also(out, n, h->who);
	if (*login_who)
		also(out, n, login_who);
}

/* ---- held back, and kept for this program's next start ---- */

/* (which bus and which screen the file's requests are for: names on a bus start again with each) */
static int kept_file(char *path, size_t n, char *of, size_t on)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *id = NULL;
	sd_bus_message *r = dir && *dir == '/' ? bus_itself("GetId", NULL) : NULL;
	int ok = r && sd_bus_message_read(r, "s", &id) > 0;
	if (ok) {
		snprintf(path, n, "%s/deskpad-held", dir);
		setf(of, on, "%s %s\n", id, DisplayString(ui_display()));
	}
	sd_bus_message_unref(r);
	return ok;
}

static void keep(void)
{
	char path[PATH_MAX], of[256];
	if (!kept_file(path, sizeof path, of, sizeof of))
		return;
	if (!holds) {
		unlink(path);
		return;
	}
	char *t = NULL;
	size_t n = 0;
	FILE *f = open_memstream(&t, &n);
	if (!f)
		return;
	fputs(of, f);
	for (const Hold *h = holds; h; h = h->next)
		fprintf(f, "%u %d %s %s\n", h->cookie, h->screen, h->by, h->who);
	if (fclose(f) == 0)
		save_text(path, t, n);
	free(t);
}

static void changed(void)
{
	static int up;
	int screen = *login_who != 0, any = 0;
	for (const Hold *h = holds; h; h = h->next)
		screen |= h->screen, any |= !h->screen;
	keepawake_held(screen);
	if (any != up) {
		Display *d = ui_display();
		up = any;
		XSetSelectionOwner(d, XInternAtom(d, "_DESKPAD_KEEP_RUNNING", False), up ? notify_owner()->xwin : None, CurrentTime);
		XFlush(d);
	}
	center_awake_changed();
}

/* ---- the requests ---- */

static void hold_drop(Hold *h)
{
	for (Hold **p = &holds; *p; p = &(*p)->next)
		if (*p == h) {
			*p = h->next;
			sd_bus_slot_unref(h->left);
			free(h);
			nholds--;
			break;
		}
	keep();
	changed();
}

static void by_left(int here, void *ud)
{
	if (!here)
		hold_drop(ud);
}

static int on_the_bus(const char *name)
{
	sd_bus_message *r = bus_itself("NameHasOwner", name);
	int yes = 0;
	if (r)
		sd_bus_message_read(r, "b", &yes);
	sd_bus_message_unref(r);
	return yes;
}

/* one more; 0 when whoever asked has gone already (its leaving was before it was listened for) */
static int hold_add(uint32_t cookie, int screen, const char *by, const char *who)
{
	Hold *h = calloc(1, sizeof *h);
	if (!h)
		return 0;
	h->cookie = cookie, h->screen = screen;
	snprintf(h->by, sizeof h->by, "%s", by);
	snprintf(h->who, sizeof h->who, "%s", who);
	h->left = bus_on_owner_of(bus_session(), by, by_left, h);
	if (!h->left || !on_the_bus(by)) {
		sd_bus_slot_unref(h->left);
		free(h);
		return 0;
	}
	Hold **p = &holds;
	while (*p)
		p = &(*p)->next;
	*p = h;
	nholds++;
	return 1;
}

static int hold_asked(sd_bus_message *m, sd_bus_error *err, const char *app, const char *why, int screen)
{
	const char *by = sd_bus_message_get_sender(m);
	if (!by || strlen(by) >= sizeof holds->by || nholds >= MOST)
		return sd_bus_error_set(err, SD_BUS_ERROR_LIMITS_EXCEEDED, "Too many requests");
	char who[sizeof holds->who];
	name_of(*app ? app : why, who, sizeof who);
	if (!*who) {   /* (it doesn't say: its program's name) */
		sd_bus_message *r = bus_itself("GetConnectionUnixProcessID", by);
		uint32_t pid;
		char path[40];
		if (r && sd_bus_message_read(r, "u", &pid) > 0) {
			snprintf(path, sizeof path, "/proc/%u/comm", pid);
			first_line(path, who, sizeof who);
		}
		sd_bus_message_unref(r);
	}
	if (!*who)
		snprintf(who, sizeof who, "%s", by);
	if (!++last_cookie)
		last_cookie = 1;   /* (0 is no request) */
	if (hold_add(last_cookie, screen, by, who)) {
		keep();
		changed();
	}
	return sd_bus_reply_method_return(m, "u", last_cookie);
}

static int do_inhibit(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud;
	const char *app, *why;
	int r = sd_bus_message_read(m, "ss", &app, &why);
	return r < 0 ? r : hold_asked(m, err, app, "", 1);
}

static int do_hold(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud;
	const char *app, *why;
	int screen, r = sd_bus_message_read(m, "ssb", &app, &why, &screen);
	return r < 0 ? r : hold_asked(m, err, app, why, screen);
}

static int do_uninhibit(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	uint32_t cookie;
	int r = sd_bus_message_read(m, "u", &cookie);
	if (r < 0)
		return r;
	for (Hold *h = holds; h; h = h->next)
		if (h->cookie == cookie) {
			hold_drop(h);
			break;
		}
	return sd_bus_reply_method_return(m, "");
}

/* ---- the rest of org.freedesktop.ScreenSaver ---- */

/* is deskpad-lock up (locked, or a screen saver: it owns _DESKPAD_LOCK)? Those who listen are told when that's changed: what
   they were told last is kept on the root window, for this program started again (it may have come or gone meanwhile) */
static int lock_look(void)
{
	Display *d = ui_display();
	Window root = DefaultRootWindow(d);
	Atom told = XInternAtom(d, "_DESKPAD_LOCK_TOLD", False), type;
	int up = XGetSelectionOwner(d, XInternAtom(d, "_DESKPAD_LOCK", False)) != None, fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	long was = 0, now = up;
	if (XGetWindowProperty(d, root, told, 0, 1, False, XA_CARDINAL, &type, &fmt, &n, &after, &p) == Success && p && fmt == 32 && n)
		was = *(long *)p;
	if (p)
		XFree(p);
	if (was != now && bus_session()) {
		XChangeProperty(d, root, told, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&now, 1);
		XFlush(d);
		sd_bus_emit_signal(bus_session(), "/org/freedesktop/ScreenSaver", SAVER, "ActiveChanged", "b", up);
		sd_bus_emit_signal(bus_session(), "/ScreenSaver", SAVER, "ActiveChanged", "b", up);
		bus_kick();
	}
	return up;
}

static int fixes_event = -1;

static void lock_watch(void)
{
	Display *d = ui_display();
	int ev, err;
	if (XFixesQueryExtension(d, &ev, &err)) {
		fixes_event = ev + XFixesSelectionNotify;
		XFixesSelectSelectionInput(d, DefaultRootWindow(d), XInternAtom(d, "_DESKPAD_LOCK", False),
		                           XFixesSetSelectionOwnerNotifyMask | XFixesSelectionWindowDestroyNotifyMask |
		                           XFixesSelectionClientCloseNotifyMask);
	}
	lock_look();
}

int holds_event(const XEvent *e)
{
	if (fixes_event < 0 || e->type != fixes_event ||
	    ((const XFixesSelectionNotifyEvent *)e)->selection != XInternAtom(ui_display(), "_DESKPAD_LOCK", False))
		return 0;
	lock_look();
	return 1;
}

static int do_active(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	return sd_bus_reply_method_return(m, "b", lock_look());
}

static int do_idle_time(sd_bus_message *m, void *ud, sd_bus_error *err)   /* (in seconds) */
{
	(void)ud, (void)err;
	return sd_bus_reply_method_return(m, "u", (uint32_t)(idle_ms(ui_display()) / 1000));
}

static int do_somebody(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	if (session_locked())   /* (some say it every half a minute: the password isn't asked for, nor a dark monitor lit, by that) */
		XResetScreenSaver(ui_display());
	else
		idle_wake(ui_display());
	return sd_bus_reply_method_return(m, "");
}

static int do_lock(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	session_lock();
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable saver_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Inhibit", "ss", "u", do_inhibit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("UnInhibit", "u", "", do_uninhibit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetActive", "", "b", do_active, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetSessionIdleTime", "", "u", do_idle_time, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SimulateUserActivity", "", "", do_somebody, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Lock", "", "", do_lock, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("ActiveChanged", "b", 0),
    SD_BUS_VTABLE_END
};

static const sd_bus_vtable ours_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Hold", "ssb", "u", do_hold, SD_BUS_VTABLE_UNPRIVILEGED),   /* (who, why, the screen too) */
    SD_BUS_METHOD("Release", "u", "", do_uninhibit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

/* ---- logind's ---- */

/* one of a list like "sleep:idle" */
static int listed(const char *list, const char *what)
{
	size_t n = strlen(what);
	for (; *list; list += strcspn(list, ":"), list += *list == ':')
		if (!strncmp(list, what, n) && (!list[n] || list[n] == ':'))
			return 1;
	return 0;
}

static int login_told(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *what, *who, *why, *mode;
	uint32_t uid, pid;
	char now[sizeof login_who] = "", t[64];
	if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_enter_container(m, 'a', "(ssssuu)") >= 0)
		while (sd_bus_message_read(m, "(ssssuu)", &what, &who, &why, &mode, &uid, &pid) > 0)
			if (!strncmp(mode, "block", 5) && listed(what, "idle")) {
				name_of(who, t, sizeof t);
				also(now, sizeof now, *t ? t : "logind");
			}
	if (strcmp(now, login_who)) {
		snprintf(login_who, sizeof login_who, "%s", now);
		changed();
	}
	return 0;
}

static void login_ask(void *arg)
{
	(void)arg;
	if (bus_system() && sd_bus_call_method_async(bus_system(), NULL, LOGIN1, LOGIN1_PATH, MANAGER, "ListInhibitors", login_told, NULL, "") >= 0)
		bus_kick();
}

static void login_owner(int here, void *arg)   /* (logind started again: it has them still) */
{
	if (here)
		login_ask(arg);
}

/* ---- */

static void kept_again(void)
{
	char path[PATH_MAX], of[256], line[256], by[72], who[64];
	FILE *f = kept_file(path, sizeof path, of, sizeof of) ? fopen(path, "re") : NULL;
	if (!f)
		return;
	uint32_t cookie;
	int screen, at;
	if (fgets(line, sizeof line, f) && !strcmp(line, of))
		while (nholds < MOST && fgets(line, sizeof line, f)) {
			line[strcspn(line, "\n")] = 0;
			if (sscanf(line, "%u %d %71s %n", &cookie, &screen, by, &at) != 3 || strlen(line + at) >= sizeof who)
				continue;
			snprintf(who, sizeof who, "%s", line + at);
			if (hold_add(cookie, screen != 0, by, who) && cookie > last_cookie)
				last_cookie = cookie;   /* (the next ones go on from the highest) */
		}
	fclose(f);
	keep();
	if (holds)
		changed();
}

static int bus_gone(sd_bus_message *m, void *ud, sd_bus_error *err)   /* (and all who asked with it) */
{
	(void)m, (void)ud, (void)err;
	while (holds)
		hold_drop(holds);
	return 0;
}

void holds_start(void)
{
	sd_bus *b = bus_session();
	last_cookie = (uint32_t)now_ms() & 0xffffff;   /* (not one that a program was given by who was here before) */
	if (b) {
		kept_again();
		sd_bus_match_signal(b, NULL, NULL, "/org/freedesktop/DBus/Local", "org.freedesktop.DBus.Local", "Disconnected", bus_gone, NULL);
		sd_bus_add_object_vtable(b, NULL, "/org/freedesktop/ScreenSaver", SAVER, saver_vt, NULL);
		sd_bus_add_object_vtable(b, NULL, "/ScreenSaver", SAVER, saver_vt, NULL);
		sd_bus_add_object_vtable(b, NULL, "/org/deskpad/KeepAwake", OURS, ours_vt, NULL);
		/* (in line behind another that has the name already) */
		sd_bus_request_name(b, SAVER, SD_BUS_NAME_QUEUE);
		sd_bus_request_name(b, OURS, SD_BUS_NAME_QUEUE);
		lock_watch();   /* (with the name ours already: who listens to it hears only its owner) */
	}
	bus_on_changed(LOGIN1, LOGIN1_PATH, MANAGER, login_ask, NULL);
	bus_on_owner(LOGIN1, login_owner, NULL);
	login_ask(NULL);
	bus_kick();
}
