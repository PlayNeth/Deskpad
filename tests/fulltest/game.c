/* game: a game's windows, as fulltest.py tells it, a line at a time (each answered with "ok" once the server's had it):
 *   big X Y W H         a window made there (asking for that place)
 *   small               another, a few pixels wide, that takes the keyboard (what a game under Wine may have beside its picture's)
 *   ask X Y W H         the first asks to be there ("-" for what it leaves out)
 *   full 0|1, above 0|1, limits W H (only that size; 0 0: any)
 *   front               the small one asks to be the active one
 *   pinned              one more, always on top */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Display *d;
static Window win, small_;

static void state(const char *what, int on)
{
	XEvent e = {.xclient = {.type = ClientMessage, .window = win, .message_type = XInternAtom(d, "_NET_WM_STATE", False), .format = 32}};
	e.xclient.data.l[0] = on, e.xclient.data.l[1] = (long)XInternAtom(d, what, False);
	XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
}

int main(void)
{
	char l[200], a[4][20];
	if (!(d = XOpenDisplay(NULL)))
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	while (fgets(l, sizeof l, stdin)) {
		int x, y, w, h;
		if (sscanf(l, "big %d %d %d %d", &x, &y, &w, &h) == 4) {
			win = XCreateSimpleWindow(d, DefaultRootWindow(d), x, y, (unsigned)w, (unsigned)h, 0, 0, 0x3060a0);
			XSizeHints s = {.flags = USPosition | USSize, .x = x, .y = y, .width = w, .height = h};
			XSetWMNormalHints(d, win, &s);
			XStoreName(d, win, "game");
			XMapWindow(d, win);
		} else if (!strncmp(l, "small", 5)) {
			small_ = XCreateSimpleWindow(d, DefaultRootWindow(d), 300, 300, 20, 20, 0, 0, 0xffffff);
			XStoreName(d, small_, "small");
			XMapWindow(d, small_);
		} else if (sscanf(l, "ask %19s %19s %19s %19s", a[0], a[1], a[2], a[3]) == 4) {
			unsigned m = 0;
			for (int i = 0; i < 4; i++)
				m |= strcmp(a[i], "-") ? 1u << i : 0;   /* (CWX, CWY, CWWidth, CWHeight: in that order) */
			XWindowChanges c = {.x = atoi(a[0]), .y = atoi(a[1]), .width = atoi(a[2]), .height = atoi(a[3])};
			XConfigureWindow(d, win, m, &c);
		} else if (sscanf(l, "full %d", &x) == 1)
			state("_NET_WM_STATE_FULLSCREEN", x);
		else if (sscanf(l, "above %d", &x) == 1)
			state("_NET_WM_STATE_ABOVE", x);
		else if (sscanf(l, "limits %d %d", &w, &h) == 2) {
			XSizeHints s = {.flags = w ? PMinSize | PMaxSize : 0, .min_width = w, .min_height = h, .max_width = w, .max_height = h};
			XSetWMNormalHints(d, win, &s);
		} else if (!strncmp(l, "pinned", 6)) {
			Window p = XCreateSimpleWindow(d, DefaultRootWindow(d), 500, 300, 60, 60, 0, 0, 0xffff00);
			Atom above = XInternAtom(d, "_NET_WM_STATE_ABOVE", False);
			XChangeProperty(d, p, XInternAtom(d, "_NET_WM_STATE", False), 4 /* XA_ATOM */, 32, PropModeReplace, (unsigned char *)&above, 1);
			XStoreName(d, p, "pinned");
			XMapWindow(d, p);
			XSync(d, False);
			Window was = win;   /* (and asked again once it's there) */
			win = p, state("_NET_WM_STATE_ABOVE", 1), win = was;
		} else if (!strncmp(l, "front", 5)) {
			XEvent e = {.xclient = {.type = ClientMessage, .window = small_, .message_type = XInternAtom(d, "_NET_ACTIVE_WINDOW", False), .format = 32}};
			e.xclient.data.l[0] = 2;
			XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
		}
		XSync(d, True);
		puts("ok");
	}
	return 0;
}
