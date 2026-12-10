/* The bell: when a program rings it (a terminal's bell, a wrong key in a text box), Deskpad plays the Default
 * Beep sound instead of the X server's buzz, as Windows did. With no sound for it ("none"), the X server's own
 * beep is left on. */
#include "deskpad.h"

#include <X11/XKBlib.h>
#include <time.h>

static int xkb_event = -1;   /* (the XKB extension's event number; -1: none) */
static int quieted;          /* (the server's own beep turned off by us) */

void bell_apply(void)
{
	if (xkb_event < 0) {
		int op, err, maj = XkbMajorVersion, min = XkbMinorVersion;
		if (!XkbQueryExtension(dpy, &op, &xkb_event, &err, &maj, &min)) {
			xkb_event = -2;
			return;
		}
		XkbSelectEvents(dpy, XkbUseCoreKbd, XkbBellNotifyMask, XkbBellNotifyMask);
	}
	if (xkb_event < 0)
		return;
	char v[512], file[1024];
	sound_event_value("beep", v, sizeof v);
	int ours = sound_find(v, file, sizeof file);
	if (ours != quieted) {
		/* (the bell still rings, as an event to us: only the server stops making its noise) */
		XkbChangeEnabledControls(dpy, XkbUseCoreKbd, XkbAudibleBellMask, ours ? 0 : XkbAudibleBellMask);
		quieted = ours;
	}
}

void bell_restore(void)
{
	if (quieted)
		XkbChangeEnabledControls(dpy, XkbUseCoreKbd, XkbAudibleBellMask, XkbAudibleBellMask);
	quieted = 0;
}

int bell_handle(XEvent *e)
{
	if (xkb_event < 0 || e->type != xkb_event || ((XkbEvent *)e)->any.xkb_type != XkbBellNotify)
		return 0;
	static long last;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
	if (quieted && now - last > 150) {   /* (a burst of bells: one sound) */
		last = now;
		sound_event("beep");
	}
	return 1;
}
