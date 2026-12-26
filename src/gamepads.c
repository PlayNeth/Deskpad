/* Game controllers, for the desktop itself. One that's connected gets its light bar and player lights (Control Panel >
 * Game Controllers) a moment later, once the kernel has made its LEDs. And one that's played with is somebody there, as a
 * key or the mouse is, which the X server doesn't hear of: the screen saver, the monitor's turning off and standing by
 * wait, or end.
 *   A button counts (the d-pad's too), and a stick or trigger moved well away from where it last counted: not one that
 * rests off its centre, drifts or trembles. After one that counts the controller isn't listened to for some seconds, so
 * that a game being played wakes Deskpad once in REST_PLAYED; one that lies still never does.
 *   Every /dev/input/js* there is: deskpad-pads' own too, and the real one behind it when it isn't hidden (when it is,
 * there's no permission to open it: it's tried again once that changes). All of them are in one epoll: the loop watches
 * that. */
#include "deskpad.h"
#include "idle.h"
#include "pads.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/joystick.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <unistd.h>

#define REST_PLAYED 10000   /* ms (well under the shortest wait there is, a minute) */
#define REST_NOISE 1000     /* (after moves too small to count: a stick that trembles would wake us at each; twice as long each
                               time there's more of the same, up to the other) */
#define MOVED 8000          /* (of 32767 from the centre to the end) */
#define AXES 64

typedef struct {
	int fd;
	char name[16];          /* js0 */
	long long rest;         /* not listened to till then (0: it is) */
	int noise;              /* (times in a row it's only trembled) */
	short at[AXES], counted[AXES];
	unsigned char down[256];
} Stick;

static Stick sticks[PADS_MAX];
static int nsticks;
static const char *dir = "/dev/input";
static long long pads_due, open_due;   /* (ms on the monotonic clock; 0: nothing pending) */
static int notes_fd = -1, ep = -1;

/* what a controller has sent since: 1 when some of it counts (first: how it is as it's opened, which doesn't), 0 when none
   does, -1 when there was nothing, -2 when it's gone */
static int stick_read(Stick *s, int first)
{
	struct js_event ev[64];
	ssize_t r;
	int any = 0, played = 0;
	while ((r = read(s->fd, ev, sizeof ev)) > 0) {
		any = 1;
		for (size_t i = 0; i < (size_t)r / sizeof *ev; i++) {
			int n = ev[i].number, v = ev[i].value;
			/* (it says how everything is again when too much was missed: marked JS_EVENT_INIT, and compared like the rest) */
			if ((ev[i].type & ~JS_EVENT_INIT) == JS_EVENT_BUTTON) {
				played |= v && !s->down[n];
				s->down[n] = v != 0;
			} else if ((ev[i].type & ~JS_EVENT_INIT) == JS_EVENT_AXIS && n < AXES) {
				s->at[n] = (short)v;
				played |= abs(v - s->counted[n]) >= MOVED;
			}
		}
	}
	if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR))
		return -2;
	if (played || first)
		memcpy(s->counted, s->at, sizeof s->counted);
	return !any ? -1 : played && !first;
}

static void stick_close(Stick *s)
{
	close(s->fd);   /* (out of the epoll with it) */
	*s = sticks[--nsticks];
}

static void stick_listen(Stick *s, int on)
{
	struct epoll_event e = {.events = EPOLLIN, .data.fd = s->fd};
	epoll_ctl(ep, on ? EPOLL_CTL_ADD : EPOLL_CTL_DEL, s->fd, &e);
}

/* something came from it, or its rest is over */
static void stick_heard(Stick *s)
{
	int was = s->rest == 0, r = stick_read(s, 0);
	if (r == -2) {
		stick_close(s);
		return;
	}
	if (r > 0)
		idle_wake(dpy);
	int noise = REST_NOISE << s->noise;
	s->rest = r < 0 ? 0 : now_ms() + (r || noise > REST_PLAYED ? REST_PLAYED : noise);
	s->noise = r ? 0 : s->noise < 4 ? s->noise + 1 : 4;   /* (played with, or still: from the start again) */
	if (was != (s->rest == 0))
		stick_listen(s, s->rest == 0);
}

static Stick *stick_named(const char *name)
{
	for (int i = 0; i < nsticks; i++)
		if (!strcmp(sticks[i].name, name))
			return &sticks[i];
	return NULL;
}

/* the ones there are and aren't open yet (one that can't be: left till its permissions change) */
static void sticks_open(void)
{
	DIR *d = ep >= 0 ? opendir(dir) : NULL;
	for (struct dirent *e; d && nsticks < PADS_MAX && (e = readdir(d));) {
		if (strncmp(e->d_name, "js", 2) || strlen(e->d_name) >= sizeof sticks->name || stick_named(e->d_name))
			continue;
		Stick *s = &sticks[nsticks];
		*s = (Stick){.fd = openat(dirfd(d), e->d_name, O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
		if (s->fd < 0)
			continue;
		snprintf(s->name, sizeof s->name, "%s", e->d_name);
		nsticks++;
		if (stick_read(s, 1) == -2)
			stick_close(s);
		else
			stick_listen(s, 1);
	}
	if (d)
		closedir(d);
}

void gamepads_start(void)
{
	if (getenv("DESKPAD_TEST_PADS"))   /* (tests/awaketest: a folder of pipes) */
		dir = getenv("DESKPAD_TEST_PADS");
	ep = epoll_create1(EPOLL_CLOEXEC);
	notes_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ep >= 0 && notes_fd >= 0 && inotify_add_watch(notes_fd, dir, IN_CREATE | IN_DELETE | IN_ATTRIB) >= 0) {
		struct epoll_event e = {.events = EPOLLIN, .data.fd = notes_fd};
		epoll_ctl(ep, EPOLL_CTL_ADD, notes_fd, &e);
	}
	pads_apply_saved();
	sticks_open();
}

int gamepads_fd(void)
{
	return ep;
}

/* controllers come, gone, or with other permissions */
static void notes_read(void)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t r;
	while ((r = read(notes_fd, buf, sizeof buf)) > 0)
		for (char *p = buf; p < buf + r;) {
			struct inotify_event *ev = (struct inotify_event *)p;
			p += sizeof *ev + ev->len;
			if (!ev->len || strncmp(ev->name, "js", 2))
				continue;
			Stick *s = stick_named(ev->name);
			if (ev->mask & IN_DELETE) {
				if (s)
					stick_close(s);
				continue;
			}
			if (ev->mask & IN_CREATE)
				pads_due = now_ms() + 1000;
			if (!s)   /* (a moment later: udev gives the user the use of it after it's made) */
				open_due = now_ms() + 1000;
		}
}

void gamepads_read(void)
{
	struct epoll_event e[PADS_MAX + 1];
	int n = epoll_wait(ep, e, PADS_MAX + 1, 0);
	for (int i = 0; i < n; i++)
		for (int k = 0; e[i].data.fd != notes_fd && k < nsticks; k++)
			if (sticks[k].fd == e[i].data.fd) {
				stick_heard(&sticks[k]);
				break;
			}
	notes_read();   /* (last: it may close one and open another with the same number) */
}

int gamepads_tick(void)
{
	long long now = now_ms(), next = 0;
	if (pads_due && pads_due <= now) {
		pads_due = 0;
		pads_apply_saved();
	}
	if (open_due && open_due <= now) {
		open_due = 0;
		sticks_open();
	}
	for (int i = nsticks - 1; i >= 0; i--)   /* (backwards: one that's gone has the last put in its place) */
		if (sticks[i].rest && sticks[i].rest <= now)
			stick_heard(&sticks[i]);
	const long long due[2] = {pads_due, open_due};
	for (int i = 0; i < 2 + nsticks; i++) {
		long long t = i < 2 ? due[i] : sticks[i - 2].rest;
		if (t && (!next || t < next))
			next = t;
	}
	return !next ? -1 : next <= now ? 0 : (int)(next - now);
}
