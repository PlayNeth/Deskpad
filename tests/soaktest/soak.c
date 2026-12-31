/* What soaktest.py can't do by itself.
 *   soak res          what each program holds in the X server, a line each: PID RESOURCES BYTES-OF-PIXMAPS
 *   soak windows N    a window that comes and goes N times, as programs' do: named, with an icon, minimized, maximized, asking to be
 *                     looked at, named again, closed */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XRes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Display *d;
static Window root;

static int quiet(Display *dpy, XErrorEvent *e) { (void)dpy, (void)e; return 0; }

static int held(void)
{
	int n = 0, ev, er;
	XResClient *c = NULL;
	if (!XResQueryExtension(d, &ev, &er) || !XResQueryClients(d, &n, &c))
		return 1;
	for (int i = 0; i < n; i++) {
		XResClientIdSpec q = {c[i].resource_base, XRES_CLIENT_ID_PID_MASK};
		XResClientIdValue *id = NULL;
		XResType *t = NULL;
		long nid = 0, all = 0;
		int pid = -1, nt = 0;
		unsigned long bytes = 0;
		if (XResQueryClientIds(d, 1, &q, &nid, &id) == Success)
			for (long k = 0; k < nid; k++)
				if (XResGetClientIdType(&id[k]) == XRES_CLIENT_ID_PID)
					pid = (int)XResGetClientPid(&id[k]);
		if (nid)
			XResClientIdsDestroy(nid, id);
		if (XResQueryClientResources(d, c[i].resource_base, &nt, &t))
			for (int k = 0; k < nt; k++)
				all += (long)t[k].count;
		XResQueryClientPixmapBytes(d, c[i].resource_base, &bytes);
		XFree(t);
		printf("%d %ld %lu\n", pid, all, bytes);
	}
	XFree(c);
	return 0;
}

static void settle(int ms)   /* (what comes meanwhile let go) */
{
	struct pollfd p = {ConnectionNumber(d), POLLIN, 0};
	XEvent e;
	XSync(d, False);
	do
		while (XPending(d))
			XNextEvent(d, &e);
	while (poll(&p, 1, ms) > 0);
}

static void ask(Window w, const char *kind, long a, long b, long c)
{
	XClientMessageEvent m = {.type = ClientMessage, .window = w, .message_type = XInternAtom(d, kind, False), .format = 32, .data.l = {a, b, c, 1}};
	XSendEvent(d, root, False, SubstructureNotifyMask | SubstructureRedirectMask, (XEvent *)&m);
	settle(12);
}

static void window(int i)
{
	char name[64];
	Window w = XCreateSimpleWindow(d, root, 100 + i % 7 * 20, 80, 300, 200, 0, 0, 0xffffff);
	static unsigned long icon[2 + 32 * 32];
	icon[0] = icon[1] = 32;
	for (int k = 0; k < 32 * 32; k++)
		icon[2 + k] = 0xff000000u | (unsigned)(i % 5 * 4000 + k);
	snprintf(name, sizeof name, "Window %d", i % 10);
	XStoreName(d, w, name);
	XSetClassHint(d, w, &(XClassHint){"soak", "Soak"});
	XChangeProperty(d, w, XInternAtom(d, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)icon, 2 + 32 * 32);
	XSetWMProtocols(d, w, &(Atom){XInternAtom(d, "WM_DELETE_WINDOW", False)}, 1);
	XSelectInput(d, w, StructureNotifyMask | PropertyChangeMask);
	XMapWindow(d, w);
	settle(25);
	long state = (long)XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False), across = (long)XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
	ask(w, "_NET_WM_STATE", 2, state, across), ask(w, "_NET_WM_STATE", 2, state, across);
	XIconifyWindow(d, w, DefaultScreen(d)), settle(12);
	ask(w, "_NET_WM_STATE", 1, (long)XInternAtom(d, "_NET_WM_STATE_DEMANDS_ATTENTION", False), 0);
	ask(w, "_NET_ACTIVE_WINDOW", 1, 0, 0);
	XStoreName(d, w, "Another name"), settle(12);
	if (i & 1)   /* (withdrawn first, or gone as it is) */
		XWithdrawWindow(d, w, DefaultScreen(d)), settle(12);
	XDestroyWindow(d, w), settle(12);
}

int main(int argc, char **argv)
{
	if (argc < 2 || !(d = XOpenDisplay(NULL)))
		return 2;
	XSetErrorHandler(quiet);
	root = DefaultRootWindow(d);
	if (!strcmp(argv[1], "res"))
		return held();
	for (int i = 0; argc > 2 && i < atoi(argv[2]); i++)
		window(i);
	return 0;
}
