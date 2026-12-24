/* Preloaded into the session: the monitors are said to be larger than the screen they're on, as XLibre's Xvfb says of
   its own, whatever the server. What's put in the middle of one must still be in the middle of what's seen. */
#define _GNU_SOURCE
#include <X11/extensions/Xrandr.h>
#include <dlfcn.h>

XRRMonitorInfo *XRRGetMonitors(Display *dpy, Window w, Bool active, int *n)
{
	static XRRMonitorInfo *(*real)(Display *, Window, Bool, int *);
	if (!real)
		real = (XRRMonitorInfo * (*)(Display *, Window, Bool, int *))dlsym(RTLD_NEXT, "XRRGetMonitors");
	XRRMonitorInfo *m = real(dpy, w, active, n);
	for (int i = 0; m && i < *n; i++)
		m[i].width = 1280, m[i].height = 1024;
	return m;
}
