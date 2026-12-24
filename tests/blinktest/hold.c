/* Preloaded into the window manager and the desktop: they wait a moment after a window of theirs is destroyed, before
   they draw what was under it, so that what the X server left there by itself is seen for long enough to be looked at. */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <dlfcn.h>
#include <unistd.h>

int XDestroyWindow(Display *dpy, Window w)
{
	static int (*real)(Display *, Window);
	if (!real)
		real = (int (*)(Display *, Window))dlsym(RTLD_NEXT, "XDestroyWindow");
	int r = real(dpy, w);
	XSync(dpy, False);
	usleep(40000);
	return r;
}
