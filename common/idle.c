/* The time left alone (idle.h). */
#include "idle.h"

#include <X11/extensions/dpms.h>
#include <X11/extensions/sync.h>
#include <string.h>

long idle_ms(Display *d)
{
	static XSyncCounter counter;
	static int have = -1;
	if (have < 0) {
		int ev, err, maj, min;
		have = XSyncQueryExtension(d, &ev, &err) && XSyncInitialize(d, &maj, &min);
		if (have) {
			int n = 0;
			XSyncSystemCounter *list = XSyncListSystemCounters(d, &n);
			have = 0;
			for (int i = 0; list && i < n; i++)
				if (!strcmp(list[i].name, "IDLETIME")) {
					counter = list[i].counter;
					have = 1;
				}
			if (list)
				XSyncFreeSystemCounterList(list);
		}
	}
	XSyncValue v;
	if (!have || !XSyncQueryCounter(d, counter, &v))
		return 0;
	return (long)XSyncValueLow32(v) | (long)XSyncValueHigh32(v) << 32;
}

void idle_reset(Display *d)
{
	static int have_dpms = -1;
	int ev, err;
	CARD16 level;
	BOOL on;
	XResetScreenSaver(d);
	if (have_dpms < 0)
		have_dpms = DPMSQueryExtension(d, &ev, &err) && DPMSCapable(d);
	if (have_dpms && DPMSInfo(d, &level, &on) && on && level != DPMSModeOn)
		DPMSForceLevel(d, DPMSModeOn);   /* (a real key does it by itself) */
	XFlush(d);
}

void idle_wake(Display *d)
{
	idle_reset(d);
	Window w = XGetSelectionOwner(d, XInternAtom(d, "_DESKPAD_LOCK", False));
	if (w == None)
		return;
	XClientMessageEvent m = {.type = ClientMessage, .window = w, .format = 32};
	m.message_type = XInternAtom(d, "_DESKPAD_LOCK_WAKE", False);
	XSendEvent(d, w, False, NoEventMask, (XEvent *)&m);
	XFlush(d);
}
