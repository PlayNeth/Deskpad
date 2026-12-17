/* Locking the computer when logind asks: `loginctl lock-session`, the power button or the lid set to "lock",
 * and (unless Power Options > Advanced or Display Properties > Screen Saver turns it off) before standing by or
 * hibernating, so the password's asked for when it wakes. deskpad-lock does the locking; a delay inhibitor keeps
 * the computer awake until its window covers the screen, so what was on it doesn't show when it wakes. Should
 * the computer have slept without warning (no inhibitor), it's locked on waking instead. */
#define _GNU_SOURCE
#include "notify.h"
#include "bus.h"
#include "config.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define LOGIN1 "org.freedesktop.login1"
#define MANAGER "org.freedesktop.login1.Manager"

static int inhibit_fd = -1;

static void lock_now(void)
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execlp("deskpad-lock", "deskpad-lock", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

static int lock_on_sleep(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int on = config_bool(c, "screensaver", "lock_on_sleep", 1);
	config_free(c);
	return on;
}

/* held while awake: logind waits for it to be let go (up to InhibitDelayMaxSec) before sleeping (held whatever
   the setting: it's read when the computer's about to sleep, so changing it needs nothing more) */
static void inhibit(void)
{
	sd_bus *b = bus_system();
	if (!b || inhibit_fd >= 0)
		return;
	sd_bus_message *r = NULL;
	int fd;
	if (sd_bus_call_method(b, LOGIN1, "/org/freedesktop/login1", MANAGER, "Inhibit", NULL, &r, "ssss", "sleep",
	                       "Deskpad", "Locking the computer first", "delay") >= 0 &&
	    sd_bus_message_read(r, "h", &fd) >= 0)
		inhibit_fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);   /* (the message's own goes with it) */
	sd_bus_message_unref(r);
}

static void release(void *arg)
{
	(void)arg;
	if (inhibit_fd >= 0)
		close(inhibit_fd);
	inhibit_fd = -1;
}

static int on_lock(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)m, (void)ud, (void)err;
	lock_now();
	return 0;
}

/* the lock's window up (it owns _DESKPAD_LOCK as it covers the screen) and saying it's locked (a screen saver
   without a password isn't) */
static int locked(void)
{
	Display *d = ui_display();
	Atom a = XInternAtom(d, "_DESKPAD_LOCK", False), type;
	Window w = XGetSelectionOwner(d, a);
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	int yes = w != None;
	yes = yes && XGetWindowProperty(d, w, a, 0, 1, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success;
	yes = yes && data && type == XA_CARDINAL && fmt == 32 && n == 1 && *(long *)data == 1;
	if (data)
		XFree(data);
	return yes;
}

/* the lock up: then the computer may sleep; 3 s at most */
static int waited;

static void wait_locked(void *arg)
{
	(void)arg;
	if (++waited >= 60)
		release(NULL);
	else if (locked())   /* (a moment more: its window drawn) */
		ui_timer(300, release, NULL);
	else
		ui_timer(50, wait_locked, NULL);
}

static int on_sleep(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	int going = 0;
	if (sd_bus_message_read(m, "b", &going) < 0)
		return 0;
	if (going && lock_on_sleep()) {
		lock_now();   /* (a screen saver running: it's told to ask for the password) */
		waited = 0;
		ui_timer_cancel(wait_locked, NULL);
		wait_locked(NULL);
	} else if (going)
		release(NULL);
	else {
		ui_timer_cancel(wait_locked, NULL);   /* (anything left from before it slept: done with) */
		ui_timer_cancel(release, NULL);
		release(NULL);
		if (lock_on_sleep() && !locked())   /* (it slept before the lock was up, or without asking) */
			lock_now();
		inhibit();   /* (awake again: held for the next time) */
	}
	return 0;
}

void session_start(void)
{
	sd_bus *b = bus_system();
	if (!b)
		return;
	sd_bus_message *r = NULL;
	const char *path = NULL;
	/* (our session: the one this process is in, else the one the session's environment names) */
	const char *id = getenv("XDG_SESSION_ID");
	if ((sd_bus_call_method(b, LOGIN1, "/org/freedesktop/login1", MANAGER, "GetSessionByPID", NULL, &r, "u",
	                        (uint32_t)getpid()) >= 0 ||
	     (id && sd_bus_call_method(b, LOGIN1, "/org/freedesktop/login1", MANAGER, "GetSession", NULL, &r, "s", id) >= 0)) &&
	    sd_bus_message_read(r, "o", &path) >= 0)
		sd_bus_match_signal(b, NULL, LOGIN1, path, "org.freedesktop.login1.Session", "Lock", on_lock, NULL);
	sd_bus_message_unref(r);
	sd_bus_match_signal(b, NULL, LOGIN1, "/org/freedesktop/login1", MANAGER, "PrepareForSleep", on_sleep, NULL);
	inhibit();
	bus_kick();
}
