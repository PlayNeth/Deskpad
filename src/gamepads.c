/* Game controllers, for the desktop itself: one that's connected gets its light bar and player lights (Control Panel >
 * Game Controllers) a moment later, once the kernel has made its LEDs. */
#include "deskpad.h"
#include "pads.h"
#include "util.h"

#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

static long long pads_due;   /* (ms on the monotonic clock; 0: nothing pending) */
static int pads_fd = -1;

void gamepads_start(void)
{
	pads_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (pads_fd >= 0 && inotify_add_watch(pads_fd, "/dev/input", IN_CREATE) < 0) {
		close(pads_fd);
		pads_fd = -1;
	}
	pads_apply_saved();
}

int gamepads_fd(void)
{
	return pads_fd;
}

void gamepads_read(void)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t r;
	int js = 0;
	while ((r = read(pads_fd, buf, sizeof buf)) > 0)
		for (char *p = buf; p < buf + r;) {
			struct inotify_event *ev = (struct inotify_event *)p;
			js |= ev->len && !strncmp(ev->name, "js", 2);
			p += sizeof *ev + ev->len;
		}
	if (js)
		pads_due = now_ms() + 1000;
}

int gamepads_tick(void)
{
	if (!pads_due)
		return -1;
	long long left = pads_due - now_ms();
	if (left > 0)
		return (int)left;
	pads_due = 0;
	pads_apply_saved();
	return -1;
}
