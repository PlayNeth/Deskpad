/* xstress: the stress test's driver (tools/stress.sh runs it, inside Xephyr, against a sanitized Deskpad).
 * xstress [--seed N] [--seconds N] [--rate N] [--log FILE] [--no-input] [--no-windows]
 * xstress --wait-wm SECONDS   (only waits for a window manager to be running: 0 when one is, 1 when none came)
 * xstress --list-clients      (only lists the WM's windows, _NET_CLIENT_LIST: id, pid, class and title a line)
 *
 * Two kinds of trouble, mixed at random:
 *  - input through XTest: the pointer flung about, clicks, double clicks, drags (moving and sizing frames, rubber
 *    bands), the wheel, typing, and the shortcuts (Alt+Tab, the Windows key, Alt+F4...)
 *  - windows that misbehave, its own and those of short-lived clients it forks: odd sizes and positions, garbage
 *    properties (titles that aren't UTF-8, icons whose size lies, hints with min above max, transients of
 *    themselves or of nothing), EWMH requests at random, configure storms, mapping and destroying before the WM
 *    has looked, clients that vanish without a goodbye, pings answered late or never, a selection that answers
 *    with junk.
 * Every action is logged with the time, so a run can be followed back from a sanitizer's report; the same seed
 * gives the same actions (Deskpad's timing differs between runs, so the outcome may not repeat exactly).
 * Exits 0 when the time's up, 3 when its connection was lost (Xephyr crashed or was closed), 4 when the WM stopped
 * answering. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static Display *dpy;
static Window root;
static int scr_w, scr_h;
static FILE *logf;
static double t0;
static unsigned long long rng;
static unsigned long errors;   /* (X errors seen: expected, windows vanish under our feet) */

/* ---- odds and ends ---- */

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static uint32_t rnd(void)   /* (xorshift64*: the same sequence for the same seed, everywhere) */
{
	rng ^= rng >> 12;
	rng ^= rng << 25;
	rng ^= rng >> 27;
	return (uint32_t)((rng * 2685821657736338717ULL) >> 32);
}

static int pick(int n)   /* 0..n-1 */
{
	return n > 0 ? (int)(rnd() % (uint32_t)n) : 0;
}

static int chance(int percent)
{
	return pick(100) < percent;
}

static void say(const char *fmt, ...)
{
	if (!logf)
		return;
	va_list ap;
	va_start(ap, fmt);
	fprintf(logf, "%9.3f ", now() - t0);
	vfprintf(logf, fmt, ap);
	fputc('\n', logf);
	va_end(ap);
}

static void nap_ms(int ms)
{
	struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
	while (nanosleep(&ts, &ts) && errno == EINTR) {
	}
}

static int on_error(Display *d, XErrorEvent *e)
{
	(void)d;
	(void)e;
	errors++;
	return 0;
}

static int on_io_error(Display *d)
{
	(void)d;
	say("lost the connection to the X server (process %d)", (int)getpid());
	if (logf)
		fflush(logf);
	_exit(3);
}

static Atom A(const char *name)
{
	return XInternAtom(dpy, name, False);
}

static void screen_size(void)
{
	XWindowAttributes wa;
	if (XGetWindowAttributes(dpy, root, &wa)) {
		scr_w = wa.width;
		scr_h = wa.height;
	}
}

/* a string for a title: plain, long, empty, right-to-left, combining marks, emoji, control characters, or bytes
 * that aren't UTF-8 at all */
static int junk_text(char *out, int max)
{
	static const char *const bits[] = {
	    "Untitled", "Notepad", " - ", "Document", "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d",   /* (Hebrew: RTL) */
	    "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7", "e\xcc\x81\xcc\x81\xcc\x81", "\xf0\x9f\x98\x80",
	    "\xe6\x96\x87\xe5\xad\x97", "\t", "\n", "%s%n%x", "\xe2\x80\xae", "    ", "A",
	};
	int n = 0, kind = pick(10);
	if (kind == 0)
		return 0;   /* (empty) */
	if (kind == 1) {   /* (bytes that aren't UTF-8) */
		int len = 1 + pick(max - 1 < 64 ? max - 1 : 64);
		for (; n < len; n++)
			out[n] = (char)(0x80 | rnd());
		return n;
	}
	int parts = kind == 2 ? 2000 : 1 + pick(6);   /* (kind 2: very long) */
	for (int i = 0; i < parts; i++) {
		const char *b = bits[pick((int)(sizeof bits / sizeof *bits))];
		int l = (int)strlen(b);
		if (n + l >= max)
			break;
		memcpy(out + n, b, (size_t)l);
		n += l;
	}
	return n;
}

/* ---- input, through XTest ---- */

static void motion(int x, int y)
{
	XTestFakeMotionEvent(dpy, -1, x, y, 0);
}

static void button(int b, int down)
{
	XTestFakeButtonEvent(dpy, (unsigned)b, down, 0);
}

static void key(KeySym ks, int down)
{
	KeyCode kc = XKeysymToKeycode(dpy, ks);
	if (kc)
		XTestFakeKeyEvent(dpy, kc, down, 0);
}

static void tap(KeySym ks)
{
	key(ks, True);
	key(ks, False);
}

static void combo(KeySym mod, KeySym ks)
{
	key(mod, True);
	tap(ks);
	key(mod, False);
}

static void release_all(void)   /* (nothing left held down: between runs, and when quitting) */
{
	static const KeySym mods[] = {XK_Shift_L, XK_Control_L, XK_Alt_L, XK_Super_L, XK_Shift_R, XK_Control_R};
	for (size_t i = 0; i < sizeof mods / sizeof *mods; i++)
		key(mods[i], False);
	for (int b = 1; b <= 3; b++)
		button(b, False);
	XFlush(dpy);
}

static int rx(void)
{
	return chance(10) ? (chance(50) ? 0 : scr_w - 1) : pick(scr_w);   /* (the edges and corners more often) */
}

static int ry(void)
{
	return chance(10) ? (chance(50) ? 0 : scr_h - 1) : pick(scr_h);
}

static void act_input(void)
{
	int x = rx(), y = ry();
	switch (pick(14)) {
	case 0:
	case 1:
		say("move %d,%d", x, y);
		motion(x, y);
		break;
	case 2:
	case 3: {
		int b = chance(80) ? 1 : chance(50) ? 2 : 3;
		say("click %d at %d,%d", b, x, y);
		motion(x, y);
		button(b, True);
		button(b, False);
		break;
	}
	case 4:
		say("double click at %d,%d", x, y);
		motion(x, y);
		for (int i = 0; i < 2; i++) {
			button(1, True);
			button(1, False);
		}
		break;
	case 5:
	case 6: {   /* (drags: title bars move, edges size, the desktop makes a rubber band) */
		int x2 = rx(), y2 = ry(), steps = 2 + pick(12);
		say("drag %d,%d -> %d,%d in %d", x, y, x2, y2, steps);
		motion(x, y);
		button(1, True);
		for (int i = 1; i <= steps; i++) {
			motion(x + (x2 - x) * i / steps, y + (y2 - y) * i / steps);
			XFlush(dpy);
			nap_ms(pick(15));
		}
		button(1, False);
		break;
	}
	case 7: {
		int b = 4 + pick(4), n = 1 + pick(8);
		say("wheel %d x%d at %d,%d", b, n, x, y);
		motion(x, y);
		for (int i = 0; i < n; i++) {
			button(b, True);
			button(b, False);
		}
		break;
	}
	case 8: {   /* (typing: into whatever has the focus) */
		static const KeySym keys[] = {XK_a, XK_e, XK_s, XK_1, XK_space, XK_BackSpace, XK_Return, XK_Tab,
		                              XK_Left, XK_Right, XK_Up, XK_Down, XK_Home, XK_End, XK_Page_Down,
		                              XK_Delete, XK_period, XK_slash, XK_F2, XK_F5};
		int n = 1 + pick(12);
		say("type %d keys", n);
		for (int i = 0; i < n; i++)
			tap(keys[pick((int)(sizeof keys / sizeof *keys))]);
		break;
	}
	case 9:
		say("escape");
		tap(XK_Escape);
		break;
	case 10: {
		int n = 1 + pick(5);
		say("alt+tab x%d", n);
		key(XK_Alt_L, True);
		for (int i = 0; i < n; i++) {
			tap(XK_Tab);
			XFlush(dpy);
			nap_ms(pick(60));
		}
		key(XK_Alt_L, False);
		break;
	}
	case 11:
		if (chance(50)) {
			say("windows key");
			tap(XK_Super_L);
		} else {
			static const KeySym with[] = {XK_d, XK_r, XK_e, XK_Up, XK_Down, XK_Left, XK_Right, XK_m};
			KeySym k = with[pick((int)(sizeof with / sizeof *with))];
			say("windows+%s", XKeysymToString(k));
			combo(XK_Super_L, k);
		}
		break;
	case 12:
		if (chance(30)) {
			say("alt+f4");
			combo(XK_Alt_L, XK_F4);
		} else {
			say("alt+space");
			combo(XK_Alt_L, XK_space);
		}
		break;
	default:
		say("menu key / shift+f10");
		combo(XK_Shift_L, XK_F10);
		break;
	}
	XFlush(dpy);
}

/* ---- misbehaving windows ---- */

#define MAXWIN 24
typedef struct {
	Window w;
	int ignores_ping;     /* (a "hung" program: never answers _NET_WM_PING) */
	int ignores_close;    /* (doesn't go when asked: WM_DELETE_WINDOW ignored) */
} Win;
static Win wins[MAXWIN];
static int nwins;

static Window some_window(void)   /* one of ours, another client's, the root, or nothing at all */
{
	switch (pick(6)) {
	case 0:
		return root;
	case 1:
		return (Window)(0x1000000u + rnd() % 0xffffffu);   /* (most likely nobody's) */
	case 2:
		return None;
	default:
		return nwins ? wins[pick(nwins)].w : root;
	}
}

static void set_title(Display *d, Window w)
{
	char t[8192];
	int n = junk_text(t, (int)sizeof t);
	XChangeProperty(d, w, A("_NET_WM_NAME"), A("UTF8_STRING"), 8, PropModeReplace, (unsigned char *)t, n);
	if (chance(50))
		XChangeProperty(d, w, XA_WM_NAME, chance(50) ? XA_STRING : A("COMPOUND_TEXT"), 8, PropModeReplace,
		                (unsigned char *)t, n);
}

/* an icon that may lie about its size: the data shorter than width x height, zero or huge dimensions, several
 * sizes one after another */
static void set_icon(Display *d, Window w)
{
	int count = 2 + pick(600);
	unsigned long *v = calloc((size_t)count, sizeof *v);
	if (!v)
		return;
	int at = 0;
	while (at + 2 <= count) {
		unsigned long iw, ih;
		switch (pick(5)) {
		case 0: iw = ih = 0; break;
		case 1: iw = 0x7fffffffUL; ih = 2; break;           /* (overflows a width x height in int) */
		case 2: iw = ih = 64; break;                        /* (likely more than the data that follows) */
		default: iw = 1 + pick(16); ih = 1 + pick(16); break;
		}
		v[at++] = iw;
		v[at++] = ih;
		int fill = pick(count - at + 1);
		for (int i = 0; i < fill; i++)
			v[at++] = (unsigned long)rnd() | (chance(50) ? 0xff000000UL : 0);
	}
	XChangeProperty(d, w, A("_NET_WM_ICON"), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)v, at);
	free(v);
}

static void set_size_hints(Display *d, Window w)
{
	XSizeHints *h = XAllocSizeHints();
	if (!h)
		return;
	h->flags = (long)(rnd() & (PMinSize | PMaxSize | PResizeInc | PAspect | PBaseSize | PWinGravity | USPosition |
	                           PPosition | USSize | PSize));
	h->min_width = pick(3) ? pick(800) : -pick(100);
	h->min_height = pick(3) ? pick(600) : 32767;
	h->max_width = pick(800);   /* (often below the minimum) */
	h->max_height = pick(600);
	h->width_inc = pick(4) - 1;   /* (-1, 0: nonsense increments) */
	h->height_inc = pick(40) - 1;
	h->min_aspect.x = pick(3);
	h->min_aspect.y = pick(3);
	h->max_aspect.x = pick(3);
	h->max_aspect.y = pick(3);
	h->base_width = pick(2) ? pick(100) : 40000;
	h->base_height = pick(100);
	h->win_gravity = pick(12);
	XSetWMNormalHints(d, w, h);
	XFree(h);
}

static void set_misc(Display *d, Window w)
{
	if (chance(40)) {
		XWMHints *wh = XAllocWMHints();
		if (wh) {
			wh->flags = (long)(rnd() & (InputHint | StateHint | IconPixmapHint | WindowGroupHint | XUrgencyHint |
			                            IconMaskHint));
			wh->input = chance(80);
			wh->initial_state = chance(70) ? NormalState : chance(50) ? IconicState : 5;
			wh->icon_pixmap = (Pixmap)rnd();   /* (no such pixmap: the WM must survive BadPixmap) */
			wh->icon_mask = (Pixmap)rnd();
			wh->window_group = some_window();
			XSetWMHints(d, w, wh);
			XFree(wh);
		}
	}
	if (chance(30)) {
		Window t = some_window();
		if (chance(10))
			t = w;   /* (its own transient) */
		XSetTransientForHint(d, w, t);
	}
	if (chance(50)) {
		static const char *const types[] = {"_NET_WM_WINDOW_TYPE_NORMAL", "_NET_WM_WINDOW_TYPE_DIALOG",
		                                    "_NET_WM_WINDOW_TYPE_UTILITY", "_NET_WM_WINDOW_TYPE_SPLASH",
		                                    "_NET_WM_WINDOW_TYPE_DOCK", "_NET_WM_WINDOW_TYPE_DESKTOP",
		                                    "_NET_WM_WINDOW_TYPE_NOTIFICATION", "_NET_WM_WINDOW_TYPE_TOOLBAR",
		                                    "_NET_WM_WINDOW_TYPE_MENU", "_DESKPAD_NO_SUCH_TYPE"};
		Atom a[3];
		int n = 1 + pick(3);
		for (int i = 0; i < n; i++)
			a[i] = A(types[pick((int)(sizeof types / sizeof *types))]);
		XChangeProperty(d, w, A("_NET_WM_WINDOW_TYPE"), XA_ATOM, 32, PropModeReplace, (unsigned char *)a, n);
	}
	if (chance(30)) {
		static const char *const states[] = {"_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_VERT",
		                                     "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_ABOVE",
		                                     "_NET_WM_STATE_HIDDEN", "_NET_WM_STATE_DEMANDS_ATTENTION",
		                                     "_NET_WM_STATE_SKIP_TASKBAR", "_NET_WM_STATE_MODAL"};
		Atom a[4];
		int n = pick(5);
		for (int i = 0; i < n; i++)
			a[i] = A(states[pick((int)(sizeof states / sizeof *states))]);
		XChangeProperty(d, w, A("_NET_WM_STATE"), XA_ATOM, 32, PropModeReplace, (unsigned char *)a, n);
	}
	if (chance(25)) {   /* (Motif's hints: sometimes the wrong format or too short) */
		unsigned long m[5];
		for (int i = 0; i < 5; i++)
			m[i] = rnd() & 0x3f;
		XChangeProperty(d, w, A("_MOTIF_WM_HINTS"), A("_MOTIF_WM_HINTS"), chance(80) ? 32 : 8, PropModeReplace,
		                (unsigned char *)m, chance(80) ? 5 : pick(5));
	}
	if (chance(15)) {   /* (struts: sometimes eating the whole screen) */
		unsigned long s[12] = {0};
		for (int i = 0; i < 12; i++)
			s[i] = chance(70) ? (unsigned long)pick(60) : (unsigned long)pick(4000);
		XChangeProperty(d, w, A(chance(50) ? "_NET_WM_STRUT_PARTIAL" : "_NET_WM_STRUT"), XA_CARDINAL, 32,
		                PropModeReplace, (unsigned char *)s, chance(50) ? 12 : 4);
	}
	if (chance(40)) {
		char cls[64];
		int n = snprintf(cls, sizeof cls, "stress%c%s", 0, chance(80) ? "XStress" : "");
		XChangeProperty(d, w, XA_WM_CLASS, XA_STRING, 8, PropModeReplace, (unsigned char *)cls,
		                chance(90) ? n + 1 : 3);   /* (sometimes cut short, without its NULs) */
	}
	if (chance(30)) {
		unsigned long pid = chance(50) ? (unsigned long)getpid() : rnd();
		XChangeProperty(d, w, A("_NET_WM_PID"), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
	}
}

static Window make_window(Display *d, int *ignores_ping, int *ignores_close)
{
	XSetWindowAttributes sa = {0};
	sa.background_pixel = rnd() & 0xffffff;
	sa.event_mask = StructureNotifyMask | PropertyChangeMask | KeyPressMask | ButtonPressMask;
	sa.override_redirect = chance(8);   /* (a menu or tooltip of its own) */
	int w = chance(10) ? 1 : chance(5) ? 4000 + pick(30000) : 20 + pick(700);
	int h = chance(10) ? 1 : chance(5) ? 4000 + pick(30000) : 20 + pick(500);
	int x = chance(10) ? -pick(5000) : pick(scr_w + 200) - 100;
	int y = chance(10) ? 30000 : pick(scr_h + 200) - 100;
	Window win = XCreateWindow(d, DefaultRootWindow(d), x, y, (unsigned)w, (unsigned)h, 0, CopyFromParent,
	                           InputOutput, CopyFromParent, CWBackPixel | CWEventMask | CWOverrideRedirect, &sa);
	set_title(d, win);
	if (chance(50))
		set_icon(d, win);
	if (chance(60))
		set_size_hints(d, win);
	set_misc(d, win);
	Atom protos[2] = {A("WM_DELETE_WINDOW"), A("_NET_WM_PING")};
	if (chance(85))
		XSetWMProtocols(d, win, protos, chance(60) ? 2 : 1);
	if (ignores_ping)
		*ignores_ping = chance(20);
	if (ignores_close)
		*ignores_close = chance(15);
	return win;
}

static void forget(int i)
{
	wins[i] = wins[--nwins];
}

static void root_message(Window w, const char *type, long a0, long a1, long a2, long a3, long a4)
{
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = w;
	e.xclient.message_type = A(type);
	e.xclient.format = 32;
	e.xclient.data.l[0] = a0;
	e.xclient.data.l[1] = a1;
	e.xclient.data.l[2] = a2;
	e.xclient.data.l[3] = a3;
	e.xclient.data.l[4] = a4;
	XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &e);
}

static void act_window(void)
{
	int i = nwins ? pick(nwins) : -1;
	Window w = i >= 0 ? wins[i].w : None;
	int what = pick(18);
	if (i < 0 || (what < 3 && nwins < MAXWIN))
		what = 0;
	switch (what) {
	case 0:
	case 1:
	case 2: {
		if (nwins >= MAXWIN)
			break;
		Win n = {0};
		n.w = make_window(dpy, &n.ignores_ping, &n.ignores_close);
		wins[nwins++] = n;
		say("window 0x%lx new", n.w);
		if (chance(90))
			XMapWindow(dpy, n.w);
		if (chance(5)) {   /* (gone before the WM has had a look) */
			say("window 0x%lx destroyed at once", n.w);
			XDestroyWindow(dpy, n.w);
			forget(nwins - 1);
		}
		break;
	}
	case 3:
		say("window 0x%lx destroyed", w);
		XDestroyWindow(dpy, w);
		forget(i);
		break;
	case 4:
		say("window 0x%lx %s", w, chance(50) ? "unmapped" : "withdrawn");
		if (chance(50))
			XUnmapWindow(dpy, w);
		else
			XWithdrawWindow(dpy, w, DefaultScreen(dpy));
		break;
	case 5:
		say("window 0x%lx mapped", w);
		XMapRaised(dpy, w);
		break;
	case 6: {   /* (a configure storm) */
		int n = 1 + pick(40);
		say("window 0x%lx configure x%d", w, n);
		for (int k = 0; k < n; k++)
			XMoveResizeWindow(dpy, w, pick(scr_w * 2) - scr_w / 2, pick(scr_h * 2) - scr_h / 2,
			                  1 + (chance(10) ? 32000 : pick(900)), 1 + pick(700));
		break;
	}
	case 7:
	case 8:
		say("window 0x%lx title", w);
		set_title(dpy, w);
		break;
	case 9:
		say("window 0x%lx icon", w);
		set_icon(dpy, w);
		break;
	case 10:
		say("window 0x%lx hints", w);
		set_size_hints(dpy, w);
		set_misc(dpy, w);
		break;
	case 11: {   /* (_NET_WM_STATE requests: add, remove, toggle; one or two at a time) */
		static const char *const states[] = {"_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_VERT",
		                                     "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_ABOVE",
		                                     "_NET_WM_STATE_HIDDEN", "_NET_WM_STATE_DEMANDS_ATTENTION"};
		int op = pick(3);
		const char *s1 = states[pick(6)], *s2 = chance(50) ? states[pick(6)] : NULL;
		say("window 0x%lx state %d %s %s", w, op, s1, s2 ? s2 : "");
		root_message(w, "_NET_WM_STATE", op, (long)A(s1), s2 ? (long)A(s2) : 0, 1, 0);
		break;
	}
	case 12:
		say("window 0x%lx activate", w);
		root_message(w, "_NET_ACTIVE_WINDOW", 1 + pick(2), CurrentTime, 0, 0, 0);
		break;
	case 13:
		if (chance(50)) {
			say("window 0x%lx close request", w);
			root_message(w, "_NET_CLOSE_WINDOW", CurrentTime, 1, 0, 0, 0);
		} else {
			say("window 0x%lx iconify", w);
			XIconifyWindow(dpy, w, DefaultScreen(dpy));
		}
		break;
	case 14: {   /* (_NET_WM_MOVERESIZE: an interactive move or size the WM must end on its own) */
		int dir = pick(12);
		say("window 0x%lx moveresize %d", w, dir);
		root_message(w, "_NET_WM_MOVERESIZE", pick(scr_w), pick(scr_h), dir, 1, 1);
		break;
	}
	case 15:
		say("window 0x%lx moveresize-window", w);
		root_message(w, "_NET_MOVERESIZE_WINDOW", (long)(pick(16) | (rnd() & 0xf00)), pick(scr_w) - 50,
		             pick(scr_h) - 50, pick(900), pick(700));
		break;
	case 16: {   /* (taken back from the WM: reparented to the root, or into another of ours) */
		Window to = chance(50) ? root : wins[pick(nwins)].w;
		if (to == w)
			to = root;
		say("window 0x%lx reparent to 0x%lx", w, to);
		XReparentWindow(dpy, w, to, pick(200), pick(200));
		break;
	}
	default:
		say("window 0x%lx raise/lower", w);
		if (chance(50))
			XRaiseWindow(dpy, w);
		else
			XLowerWindow(dpy, w);
		break;
	}
	XFlush(dpy);
}

/* a client of its own (forked): a few windows, then gone without closing anything, as a crashing program goes */
#define MAXKIDS 4
static pid_t kids[MAXKIDS];

static void reap(void)
{
	for (int i = 0; i < MAXKIDS; i++)
		if (kids[i] > 0 && waitpid(kids[i], NULL, WNOHANG) == kids[i])
			kids[i] = 0;
}

static void act_vanishing_client(void)
{
	int slot = -1;
	for (int i = 0; i < MAXKIDS; i++)
		if (kids[i] <= 0)
			slot = i;
	if (slot < 0)
		return;
	unsigned long long seed = rnd() | ((unsigned long long)rnd() << 32);
	int life = 50 + pick(3000);
	pid_t pid = fork();
	if (pid < 0)
		return;
	if (pid == 0) {
		rng = seed ? seed : 1;
		Display *d = XOpenDisplay(NULL);
		if (!d)
			_exit(0);
		dpy = d;   /* (the helpers' atoms asked on this connection: never on the parent's, which we share a socket of) */
		root = DefaultRootWindow(d);
		logf = NULL;
		XSetErrorHandler(on_error);
		int n = 1 + pick(5);
		for (int i = 0; i < n; i++) {
			Window w = make_window(d, NULL, NULL);
			XMapWindow(d, w);
			if (chance(30))
				set_title(d, w);
		}
		XFlush(d);
		nap_ms(life);
		_exit(0);   /* (no XCloseDisplay: the connection just drops) */
	}
	kids[slot] = pid;
	say("client %d: windows for %d ms, then gone", (int)pid, life);
}

/* the clipboard and PRIMARY owned now and then, and answered with junk, refused, or not at all */
static Window sel_win;

static void act_selection(void)
{
	Atom sel = chance(50) ? A("CLIPBOARD") : XA_PRIMARY;
	say("own %s", sel == XA_PRIMARY ? "PRIMARY" : "CLIPBOARD");
	XSetSelectionOwner(dpy, sel, sel_win, CurrentTime);
}

static void answer_selection(XSelectionRequestEvent *r)
{
	int how = pick(3);
	say("selection request (target %lu): %s", r->target, how == 0 ? "junk" : how == 1 ? "refused" : "ignored");
	if (how == 2)
		return;   /* (the requestor must give up on its own) */
	XEvent e = {0};
	e.xselection.type = SelectionNotify;
	e.xselection.requestor = r->requestor;
	e.xselection.selection = r->selection;
	e.xselection.target = r->target;
	e.xselection.time = r->time;
	e.xselection.property = None;
	if (how == 0 && r->property != None) {
		unsigned char junk[512];
		int n = pick((int)sizeof junk);
		for (int i = 0; i < n; i++)
			junk[i] = (unsigned char)rnd();
		static const int formats[] = {8, 16, 32};
		int f = formats[pick(3)];
		XChangeProperty(dpy, r->requestor, r->property, chance(50) ? r->target : (Atom)(1 + pick(400)), f,
		                PropModeReplace, junk, n / (f / 8));
		e.xselection.property = r->property;
	}
	XSendEvent(dpy, r->requestor, False, 0, &e);
}

/* the screen's size changed, when the server lets it (Xephyr started with -resizeable, or a list of sizes) */
static void act_randr(void)
{
	int nsizes = 0;
	XRRScreenSize *sizes = XRRSizes(dpy, DefaultScreen(dpy), &nsizes);
	if (nsizes < 2)
		return;
	XRRScreenConfiguration *sc = XRRGetScreenInfo(dpy, root);
	if (!sc)
		return;
	int s = pick(nsizes);
	say("screen size %dx%d", sizes[s].width, sizes[s].height);
	XRRSetScreenConfig(dpy, sc, root, s, RR_Rotate_0, CurrentTime);
	XRRFreeScreenConfigInfo(sc);
	screen_size();
}

/* our own windows' messages: pings answered (or not, as a hung program), closing obeyed (or not) */
static void handle_events(void)
{
	while (XPending(dpy)) {
		XEvent e;
		XNextEvent(dpy, &e);
		if (e.type == SelectionRequest) {
			answer_selection(&e.xselectionrequest);
		} else if (e.type == ClientMessage && e.xclient.message_type == A("WM_PROTOCOLS")) {
			Atom p = (Atom)e.xclient.data.l[0];
			int i;
			for (i = 0; i < nwins && wins[i].w != e.xclient.window; i++) {
			}
			if (i == nwins)
				continue;
			if (p == A("_NET_WM_PING") && !wins[i].ignores_ping) {
				e.xclient.window = root;
				XSendEvent(dpy, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &e);
			} else if (p == A("WM_DELETE_WINDOW") && !wins[i].ignores_close) {
				say("window 0x%lx closes when asked", wins[i].w);
				XDestroyWindow(dpy, wins[i].w);
				forget(i);
			}
		} else if (e.type == DestroyNotify) {
			for (int i = 0; i < nwins; i++)
				if (wins[i].w == e.xdestroywindow.window)
					forget(i);
		}
	}
}

/* is the WM still there, and answering? A window of ours mapped, and its being framed (reparented) waited for */
static int wm_alive(void)
{
	Window w = XCreateSimpleWindow(dpy, root, 10, 10, 100, 80, 0, 0, 0xc0c0c0);
	XSelectInput(dpy, w, StructureNotifyMask);
	XStoreName(dpy, w, "xstress: are you there?");
	XMapWindow(dpy, w);
	XSync(dpy, False);
	double until = now() + 10;   /* (sanitized builds are slow: a generous wait) */
	int framed = 0;
	while (!framed && now() < until) {
		XEvent e;
		while (XCheckTypedWindowEvent(dpy, w, ReparentNotify, &e))
			if (e.xreparent.parent != root)
				framed = 1;
		if (!framed)
			nap_ms(20);
	}
	XDestroyWindow(dpy, w);
	XSync(dpy, False);
	return framed;
}

/* the windows' part, in a process of its own (see main): its own connection, its own seed */
static int run_windows(unsigned long long seed, double until, double rate)
{
	rng = seed ? seed : 1;
	Display *d = XOpenDisplay(NULL);
	if (!d)
		return 3;
	dpy = d;   /* (never the parent's connection, whose socket we share since the fork) */
	root = DefaultRootWindow(d);
	XSetErrorHandler(on_error);
	XSetIOErrorHandler(on_io_error);
	sel_win = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
	long step = 0;
	while (now() < until) {
		int r = pick(100);
		if (r < 90)
			act_window();
		else if (r < 95)
			act_vanishing_client();
		else if (r < 98)
			act_selection();
		else
			act_randr();
		handle_events();
		reap();
		if (++step % 50 == 0)
			XSync(dpy, False);
		nap_ms((int)(1000 / rate));
	}
	for (int i = 0; i < nwins; i++)
		XDestroyWindow(dpy, wins[i].w);
	XSync(dpy, False);
	for (int i = 0; i < MAXKIDS; i++)
		if (kids[i] > 0)
			waitpid(kids[i], NULL, 0);
	say("windows' client done: %ld steps, %lu X errors (expected)", step, errors);
	XCloseDisplay(dpy);
	return 0;
}

/* a window manager running: _NET_SUPPORTING_WM_CHECK on the root, naming a window that's there */
static int wm_running(void)
{
	Atom type;
	int format;
	unsigned long n, after;
	unsigned char *data = NULL;
	Window check = None;
	if (XGetWindowProperty(dpy, root, A("_NET_SUPPORTING_WM_CHECK"), 0, 1, False, XA_WINDOW, &type, &format, &n,
	                       &after, &data) == Success && data && n == 1 && format == 32)
		check = (Window)*(unsigned long *)data;
	if (data)
		XFree(data);
	XWindowAttributes wa;
	return check != None && XGetWindowAttributes(dpy, check, &wa);
}

static void list_clients(void)
{
	Atom type;
	int format;
	unsigned long n = 0, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, root, A("_NET_CLIENT_LIST"), 0, 4096, False, XA_WINDOW, &type, &format, &n,
	                       &after, &data) != Success || !data || format != 32)
		n = 0;
	for (unsigned long i = 0; i < n; i++) {
		Window w = (Window)((unsigned long *)data)[i];
		XClassHint ch = {0};
		char *name = NULL;
		unsigned long pid = 0;
		unsigned char *p = NULL;
		unsigned long pn, pa;
		if (XGetWindowProperty(dpy, w, A("_NET_WM_PID"), 0, 1, False, XA_CARDINAL, &type, &format, &pn, &pa,
		                       &p) == Success && p && pn == 1 && format == 32)
			pid = *(unsigned long *)p;
		if (p)
			XFree(p);
		XGetClassHint(dpy, w, &ch);
		XFetchName(dpy, w, &name);
		printf("0x%lx pid %lu %s \"%s\"\n", w, pid, ch.res_class ? ch.res_class : "?", name ? name : "");
		if (ch.res_name)
			XFree(ch.res_name);
		if (ch.res_class)
			XFree(ch.res_class);
		if (name)
			XFree(name);
	}
	if (data)
		XFree(data);
}

int main(int argc, char **argv)
{
	unsigned long long seed = (unsigned long long)time(NULL);
	double seconds = 300, rate = 40;
	const char *logpath = NULL;
	int input = 1, windows = 1;
	double wait_wm = -1;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--wait-wm") && i + 1 < argc)
			wait_wm = atof(argv[++i]);
		else if (!strcmp(argv[i], "--list-clients"))
			wait_wm = -2;
		else if (!strcmp(argv[i], "--seed") && i + 1 < argc)
			seed = strtoull(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
			seconds = atof(argv[++i]);
		else if (!strcmp(argv[i], "--rate") && i + 1 < argc)
			rate = atof(argv[++i]);
		else if (!strcmp(argv[i], "--log") && i + 1 < argc)
			logpath = argv[++i];
		else if (!strcmp(argv[i], "--no-input"))
			input = 0;
		else if (!strcmp(argv[i], "--no-windows"))
			windows = 0;
		else {
			fprintf(stderr, "usage: xstress [--seed N] [--seconds N] [--rate N] [--log FILE] [--no-input] "
			                "[--no-windows] | --wait-wm SECONDS | --list-clients\n");
			return 2;
		}
	}
	if (rate <= 0)
		rate = 1;
	rng = seed ? seed : 1;
	if (!(dpy = XOpenDisplay(NULL))) {
		fprintf(stderr, "xstress: can't open the display\n");
		return 1;
	}
	XSetErrorHandler(on_error);
	root = DefaultRootWindow(dpy);
	if (wait_wm == -2) {
		list_clients();
		return 0;
	}
	if (wait_wm >= 0) {
		double until = now() + wait_wm;
		while (!wm_running()) {
			if (now() >= until)
				return 1;
			nap_ms(100);
		}
		return 0;
	}
	int ev, er, maj, min;
	if (input && !XTestQueryExtension(dpy, &ev, &er, &maj, &min)) {
		fprintf(stderr, "xstress: the X server has no XTest\n");
		return 1;
	}
	logf = logpath ? fopen(logpath, "w") : stdout;
	if (logf)
		setvbuf(logf, NULL, _IOLBF, 0);   /* (each line out at once: the log must hold up to a crash) */
	signal(SIGPIPE, SIG_IGN);
	XSetIOErrorHandler(on_io_error);
	screen_size();
	t0 = now();
	say("seed %llu, %.0f s, %.0f actions/s", seed, seconds, rate);

	/* the windows are another process's, with a connection of its own: closing a window that has no
	   WM_DELETE_WINDOW, or one that ignores it, the WM kills its client (XKillClient), as it should; then that
	   process is started again, and the input goes on */
	double until = t0 + seconds;
	double in_rate = windows ? rate * 0.55 : rate, win_rate = input ? rate * 0.45 : rate;
	pid_t puppets = 0;
	int generation = 0;
	double last_spawn = 0;
	double next_check = now() + 15;
	long step = 0;
	while (now() < until) {
		if (windows && puppets <= 0 && now() - last_spawn >= 1) {   /* (at most once a second, should it keep dying) */
			last_spawn = now();
			unsigned long long ps = seed * 1000003ULL + (unsigned long long)++generation;
			if ((puppets = fork()) == 0)
				_exit(run_windows(ps, until, win_rate));
			if (generation > 1)
				say("windows' client started again (generation %d)", generation);
		}
		if (puppets > 0) {
			int st;
			if (waitpid(puppets, &st, WNOHANG) == puppets) {
				if (WIFEXITED(st) && WEXITSTATUS(st) == 3)
					say("windows' client killed (XKillClient: the WM closing a window that won't close)");
				else if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
					say("windows' client ended, status %d", st);
				puppets = 0;
			}
		}
		if (input)
			act_input();
		if (++step % 50 == 0) {
			XSync(dpy, False);   /* (keeps the server's queue short, and a dead server noticed) */
			release_all();
		}
		if (now() >= next_check) {
			release_all();
			if (!wm_alive()) {
				say("the window manager didn't frame a window in 10 s");
				fprintf(stderr, "xstress: the window manager stopped answering\n");
				if (puppets > 0)
					kill(puppets, SIGKILL);
				return 4;
			}
			next_check = now() + 15;
		}
		nap_ms(input ? (int)(1000 / in_rate) : 100);
	}
	release_all();
	if (puppets > 0)
		waitpid(puppets, NULL, 0);
	XSync(dpy, False);
	say("done: %ld input steps, %lu X errors (expected)", step, errors);
	XCloseDisplay(dpy);
	return 0;
}
