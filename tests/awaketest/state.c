/* state: the computer as the X server and Deskpad have it, on one line: ms left alone, then 1 or 0 for: Keep Awake's selection
   held (the screen on), the other one (the computer up), deskpad-lock there */
#include <X11/Xlib.h>
#include <X11/extensions/sync.h>
#include <stdio.h>
#include <string.h>

static int owned(Display *d, const char *name) { return XGetSelectionOwner(d, XInternAtom(d, name, False)) != None; }

int main(void)
{
	Display *d = XOpenDisplay(NULL);
	int a, b, n = 0;
	if (!d)
		return 1;
	XSyncValue v;
	XSyncIntToValue(&v, 0);
	XSyncQueryExtension(d, &a, &b), XSyncInitialize(d, &a, &b);
	XSyncSystemCounter *l = XSyncListSystemCounters(d, &n);
	for (int i = 0; i < n; i++)
		if (!strcmp(l[i].name, "IDLETIME"))
			XSyncQueryCounter(d, l[i].counter, &v);
	printf("%u %d %d %d\n", XSyncValueLow32(v), owned(d, "_DESKPAD_KEEP_AWAKE"), owned(d, "_DESKPAD_KEEP_RUNNING"), owned(d, "_DESKPAD_LOCK"));
	return 0;
}
