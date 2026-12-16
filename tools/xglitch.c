/* xglitch: what tools/glitch.sh measures a program's window with. Not installed.
 *
 *   xglitch blank WINDOW SECONDS     the window read as fast as it can be for that long: how often it was all but
 *                                    one colour though it isn't when settled (a blink), and its client's pixmaps
 *                                    before and after (a leak)
 *   xglitch first SECONDS CMD...     the program started: how long until its window, and from then until the window
 *                                    shows what it goes on showing
 *   xglitch respond WINDOW N KEY...  each key pressed N times: how long until the window changed, and stopped
 *   xglitch ping WINDOW SECONDS      _NET_WM_PING every 40 ms: the longest the program took to answer
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XRes.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xdamage.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int quiet(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;
	return 0;
}
static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ---------- blank ---------- */

/* the share (per thousand) of the window's middle that's its commonest colour; -1 when it couldn't be read */
static int sameness(Display *d, Window w)
{
	XWindowAttributes a;
	Window c;
	int x, y;
	if (!XGetWindowAttributes(d, w, &a) || a.map_state != IsViewable)
		return -1;
	XTranslateCoordinates(d, w, a.root, 0, 0, &x, &y, &c);
	int W = a.width < 400 ? a.width : 400,
		H = a.height < 300 ? a.height : 300; /* (the top-left part: always there while it's resized) */
	if (x < 0 || y < 0 || W < 40 || H < 40)
		return -1;
	XImage *im = XGetImage(d, a.root, x, y, (unsigned)W, (unsigned)H, AllPlanes, ZPixmap);
	if (!im)
		return -1;
	unsigned long col[64];
	int cnt[64], n = 0, total = 0, best = 0;
	for (int py = 4; py < H; py += 9)
		for (int px = 4; px < W; px += 9) {
			unsigned long p = XGetPixel(im, px, py) & 0xffffff;
			int k;
			for (k = 0; k < n && col[k] != p; k++)
				;
			if (k == n) {
				if (n == 64)
					k = 63;
				else
					col[n] = p, cnt[n++] = 0;
			}
			cnt[k]++, total++;
		}
	for (int k = 0; k < n; k++)
		if (cnt[k] > best)
			best = cnt[k];
	XDestroyImage(im);
	return total ? best * 1000 / total : -1;
}
static long pixmaps(Display *d, Window w)
{
	int n = 0;
	XResType *t = NULL;
	long r = -1;
	Atom pm = XInternAtom(d, "PIXMAP", False);
	if (XResQueryClientResources(d, w, &n, &t) && t) {
		r = 0;
		for (int i = 0; i < n; i++)
			if (t[i].resource_type == pm)
				r = t[i].count;
		XFree(t);
	}
	return r;
}

static int cmd_blank(int argc, char **argv)
{
	(void)argc;
	Display *d = XOpenDisplay(NULL);
	XSetErrorHandler(quiet);
	Window w = (Window)strtoul(argv[1], NULL, 0);
	double secs = atof(argv[2]);
	int settled = sameness(d, w);
	long before = pixmaps(d, w);
	int reads = 0, blank = 0;
	double run = 0, longest = 0, since = 0, t0 = now(), t;
	while ((t = now()) - t0 < secs * 1e3) {
		int s = sameness(d, w);
		if (s < 0)
			continue;
		reads++;
		if (s >= 985 && settled < 940) {
			blank++;
			if (!since)
				since = t;
			run = t - since;
			if (run > longest)
				longest = run;
		} else
			since = 0;
	}
	printf("settled %d/1000 one colour; read %d times; blank %d times, longest %.0f ms; pixmaps %ld -> %ld\n", settled,
		   reads, blank, longest, before, pixmaps(d, w));
	return 0;
}

/* ---------- first ---------- */

static long prop(Display *d, Window w, const char *name)
{
	Atom t;
	int f;
	unsigned long n, left;
	unsigned char *p = NULL;
	long v = -1;
	if (XGetWindowProperty(d, w, XInternAtom(d, name, False), 0, 1, False, XA_CARDINAL, &t, &f, &n, &left, &p) ==
			Success &&
		p) {
		if (n)
			v = *(long *)p;
		XFree(p);
	}
	return v;
}
static Window find(Display *d, long pid)
{
	Atom t;
	int f;
	unsigned long n, left;
	unsigned char *p = NULL;
	Window found = None;
	if (XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "_NET_CLIENT_LIST", False), 0, 1024, False,
						   XA_WINDOW, &t, &f, &n, &left, &p) == Success &&
		p) {
		for (unsigned long i = 0; i < n && !found; i++)
			if (prop(d, ((Window *)p)[i], "_NET_WM_PID") == pid)
				found = ((Window *)p)[i];
		XFree(p);
	}
	return found;
}
/* a small picture of the window's top-left part: 16 x 12 cells, each the sum of a few of its pixels */
static int picture(Display *d, Window w, unsigned *out)
{
	XWindowAttributes a;
	Window c;
	int x, y;
	if (!XGetWindowAttributes(d, w, &a) || a.map_state != IsViewable)
		return 0;
	XTranslateCoordinates(d, w, a.root, 0, 0, &x, &y, &c);
	int W = a.width < 400 ? a.width : 400, H = a.height < 300 ? a.height : 300;
	if (x < 0 || y < 0 || W < 64 || H < 48)
		return 0;
	XImage *im = XGetImage(d, a.root, x, y, (unsigned)W, (unsigned)H, AllPlanes, ZPixmap);
	if (!im)
		return 0;
	for (int cy = 0; cy < 12; cy++)
		for (int cx = 0; cx < 16; cx++) {
			unsigned s = 0;
			for (int k = 0; k < 9; k++) {
				unsigned long p = XGetPixel(im, cx * W / 16 + (k % 3) * W / 64 + 1, cy * H / 12 + (k / 3) * H / 48 + 1);
				s += (p & 255) + (p >> 8 & 255) + (p >> 16 & 255);
			}
			out[cy * 16 + cx] = s;
		}
	XDestroyImage(im);
	return 1;
}

static int cmd_first(int argc, char **argv)
{
	(void)argc;
	double secs = atof(argv[1]), t0 = now(), mapped = 0;
	pid_t pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_WRONLY);
		if (null >= 0)
			dup2(null, 1), dup2(null, 2);
		execvp(argv[2], argv + 2);
		_exit(127);
	}
	Display *d = XOpenDisplay(NULL);
	XSetErrorHandler(quiet);
	Window w = None;
	while (!w && now() - t0 < 8000) {
		w = find(d, pid);
		if (!w)
			usleep(1000);
	}
	if (!w) {
		printf("no window\n");
		kill(pid, SIGTERM);
		return 1;
	}
	static unsigned pics[6000][192];
	static double at[6000];
	int n = 0;
	while (now() - t0 < secs * 1e3 && n < 6000) {
		if (picture(d, w, pics[n])) {
			if (!mapped)
				mapped = now();
			at[n++] = now();
		}
		usleep(400);
	}
	int first =
		n - 1; /* the first picture from which it's as it ends (a cell or two may go on changing: a clock, a cursor) */
	for (int i = n - 1; i >= 0; i--) {
		int differ = 0;
		for (int k = 0; k < 192; k++)
			if (pics[i][k] != pics[n - 1][k])
				differ++;
		if (differ > 6)
			break;
		first = i;
	}
	printf("window after %.0f ms; its picture %.0f ms later (%d pictures read)\n", mapped - t0,
		   n ? at[first] - mapped : -1, n);
	kill(pid, SIGTERM);
	return 0;
}

/* ---------- respond ---------- */

static int cmd_respond(int argc, char **argv)
{
	(void)argc;
	Display *d = XOpenDisplay(NULL);
	XSetErrorHandler(quiet);
	Window w = (Window)strtoul(argv[1], NULL, 0);
	int n = atoi(argv[2]), ev, er;
	XDamageQueryExtension(d, &ev, &er);
	Damage dm = XDamageCreate(d, w, XDamageReportRawRectangles);
	XSync(d, False);
	double worst_first = 0, worst_done = 0;
	int silent = 0, presses = 0;
	for (int a = 3; a < argc; a++) {
		KeyCode kc = XKeysymToKeycode(d, XStringToKeysym(argv[a]));
		for (int i = 0; i < n; i++) {
			while (XPending(d)) {
				XEvent e;
				XNextEvent(d, &e);
			} /* (what's left of the last one) */
			double t0 = now(), first = 0, last = 0;
			XTestFakeKeyEvent(d, kc, True, 0);
			XTestFakeKeyEvent(d, kc, False, 0);
			XFlush(d);
			for (;;) {
				double t = now();
				if ((first && t - last > 80) || (!first && t - t0 > 600) || t - t0 > 3000)
					break;
				struct pollfd p = {ConnectionNumber(d), POLLIN, 0};
				poll(&p, 1, 5);
				while (XPending(d)) {
					XEvent e;
					XNextEvent(d, &e);
					if (e.type == ev + XDamageNotify) {
						last = now();
						if (!first)
							first = last;
					}
				}
			}
			presses++;
			if (!first) {
				silent++;
				continue;
			}
			if (first - t0 > worst_first)
				worst_first = first - t0;
			if (last - t0 > worst_done)
				worst_done = last - t0;
		}
	}
	XDamageDestroy(d, dm);
	printf("%d presses (%d changed nothing): first change within %.0f ms, done within %.0f ms\n", presses, silent,
		   worst_first, worst_done);
	return 0;
}

/* ---------- ping ---------- */

static int cmd_ping(int argc, char **argv)
{
	(void)argc;
	Display *d = XOpenDisplay(NULL);
	XSetErrorHandler(quiet);
	Window w = (Window)strtoul(argv[1], NULL, 0), root = DefaultRootWindow(d);
	double secs = atof(argv[2]);
	Atom protocols = XInternAtom(d, "WM_PROTOCOLS", False), ping = XInternAtom(d, "_NET_WM_PING", False);
	XSelectInput(d, root, SubstructureNotifyMask);
	double t0 = now(), sent_at[4096] = {0}, worst = 0, last_sent = 0, pending_since = 0;
	int n = 0, answered = 0;
	while (now() - t0 < secs * 1e3) {
		double t = now();
		if (t - last_sent >= 40 && n < 4095) {
			XClientMessageEvent m = {.type = ClientMessage, .window = w, .message_type = protocols, .format = 32};
			m.data.l[0] = (long)ping, m.data.l[1] = ++n, m.data.l[2] = (long)w;
			XSendEvent(d, w, False, NoEventMask, (XEvent *)&m);
			XFlush(d);
			sent_at[n] = t, last_sent = t;
			if (!pending_since)
				pending_since = t;
		}
		while (XPending(d)) {
			XEvent e;
			XNextEvent(d, &e);
			if (e.type == ClientMessage && e.xclient.message_type == protocols && (Atom)e.xclient.data.l[0] == ping &&
				(Window)e.xclient.data.l[2] == w) {
				long k = e.xclient.data.l[1];
				if (k > 0 && k <= n) {
					double took = now() - sent_at[k];
					if (took > worst)
						worst = took;
					answered++;
					if (k == n)
						pending_since = 0;
					else
						pending_since = sent_at[k + 1];
				}
			}
		}
		struct pollfd p = {ConnectionNumber(d), POLLIN, 0};
		poll(&p, 1, 5);
	}
	if (pending_since && now() - pending_since > worst)
		worst = now() - pending_since;
	printf("%d pings, %d answered, slowest %.0f ms\n", n, answered, worst);
	return 0;
}

int main(int argc, char **argv)
{
	static const struct {
		const char *name;
		int (*run)(int, char **);
		int least;
	} cmds[] = {{"blank", cmd_blank, 4}, {"first", cmd_first, 4}, {"respond", cmd_respond, 5}, {"ping", cmd_ping, 4}};
	for (unsigned i = 0; argc > 1 && i < sizeof cmds / sizeof *cmds; i++)
		if (!strcmp(argv[1], cmds[i].name) && argc >= cmds[i].least)
			return cmds[i].run(argc - 1, argv + 1);
	fprintf(
		stderr,
		"usage: xglitch blank WINDOW SECONDS | first SECONDS CMD... | respond WINDOW N KEY... | ping WINDOW SECONDS\n");
	return 2;
}
