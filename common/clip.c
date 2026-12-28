/* The clipboard (ICCCM's CLIPBOARD selection), for text and pictures. What we own is answered for from our own
 * window; an answer bigger than CHUNK goes in pieces (INCR), each put on the asker's window once it has taken the
 * one before. */
#define _GNU_SOURCE
#include "clip.h"
#include "util.h"

#include <X11/Xatom.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHUNK (256 * 1024)
#define MAX_XFERS 8

static Display *dpy;
static Window me;
static Atom A_CLIPBOARD, A_TARGETS, A_UTF8, A_TEXT, A_PLAIN, A_PLAIN_UTF8, A_PNG, A_INCR, A_DATA, A_MANAGER,
    A_SAVE, A_TIMESTAMP, A_RTF, A_RTF2;

static unsigned char *data;   /* what we own */
static size_t data_len;
static int is_png;
static unsigned char *rich;   /* (the same text as RTF, when it has it) */
static size_t rich_len;
static unsigned char *whole;  /* (and as the program itself has it, for others of its own: clip_add_own) */
static size_t whole_len;
static Atom A_OWN;
static Time owned_at;

/* the pieces going out */
typedef struct { Window to; Atom prop, type; size_t off; int on; long at; int what; } Xfer;   /* (what: 0 the text or picture, 1 rich, 2 whole) */
static Xfer xfer[MAX_XFERS];

/* a paste being received */
static void (*paste_cb)(const char *s, size_t len);
static struct { int on, tried_string, png; unsigned char *buf; size_t len, cap; long at; } in;

static void atoms(void)
{
	A_CLIPBOARD = XInternAtom(dpy, "CLIPBOARD", False);
	A_TARGETS = XInternAtom(dpy, "TARGETS", False);
	A_UTF8 = XInternAtom(dpy, "UTF8_STRING", False);
	A_TEXT = XInternAtom(dpy, "TEXT", False);
	A_PLAIN = XInternAtom(dpy, "text/plain", False);
	A_PLAIN_UTF8 = XInternAtom(dpy, "text/plain;charset=utf-8", False);
	A_PNG = XInternAtom(dpy, "image/png", False);
	A_INCR = XInternAtom(dpy, "INCR", False);
	A_DATA = XInternAtom(dpy, "_DESKPAD_CLIP", False);
	A_MANAGER = XInternAtom(dpy, "CLIPBOARD_MANAGER", False);
	A_SAVE = XInternAtom(dpy, "SAVE_TARGETS", False);
	A_TIMESTAMP = XInternAtom(dpy, "TIMESTAMP", False);
	A_RTF = XInternAtom(dpy, "text/rtf", False);
	A_RTF2 = XInternAtom(dpy, "application/rtf", False);
}

static Window own_window(void)
{
	XSetWindowAttributes a = {.event_mask = PropertyChangeMask};
	return XCreateWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, CWEventMask,
	                     &a);
}

void clip_init(Display *d)
{
	if (dpy == d && me)
		return;   /* (once: the toolkit's text boxes start it too, the first time they copy or paste) */
	dpy = d;
	atoms();
	me = own_window();
}

/* (a timestamp from the server: an empty change to our own window's property, and the event it brings) */
static Time server_time(void)
{
	XChangeProperty(dpy, me, A_TIMESTAMP, XA_INTEGER, 32, PropModeAppend, NULL, 0);
	XEvent e;
	XWindowEvent(dpy, me, PropertyChangeMask, &e);
	return e.xproperty.time;
}

static void own(const void *p, size_t len, int png)
{
	unsigned char *copy = malloc(len + 1);   /* (a NUL after it: text is read as a string by some) */
	if (!copy)
		return;
	memcpy(copy, p, len);
	copy[len] = 0;
	for (int k = 0; k < MAX_XFERS; k++)   /* (what's still going out was the old content: its next piece ends it) */
		if (xfer[k].on)
			xfer[k].off = (size_t)-1;
	free(data), free(rich), free(whole);
	rich = whole = NULL, rich_len = whole_len = 0;
	data = copy, data_len = len, is_png = png;
	owned_at = server_time();
	XSetSelectionOwner(dpy, A_CLIPBOARD, me, owned_at);
	if (XGetSelectionOwner(dpy, A_CLIPBOARD) != me) {
		free(data);
		data = NULL, data_len = 0;
	}
	XFlush(dpy);
}

void clip_set_text(const char *s)
{
	own(s, strlen(s), 0);
}

void clip_set_png(const void *p, size_t len)
{
	own(p, len, 1);
}

void clip_set_rich(const char *s, const void *rtf, size_t len)
{
	own(s, strlen(s), 0);
	if (data && (rich = malloc(len + 1)))
		memcpy(rich, rtf, len), rich[len] = 0, rich_len = len;
}

void clip_add_own(const char *target, const void *p, size_t len)
{
	if (data && !whole && (whole = malloc(len + 1)))
		memcpy(whole, p, len), whole[len] = 0, whole_len = len, A_OWN = XInternAtom(dpy, target, False);
}

int clip_is_mine(void) { return data && dpy && XGetSelectionOwner(dpy, A_CLIPBOARD) == me; }

static int is_text_target(Atom t)
{
	return t == A_UTF8 || t == XA_STRING || t == A_TEXT || t == A_PLAIN || t == A_PLAIN_UTF8;
}

static void serve(XSelectionRequestEvent *r)
{
	XSelectionEvent ev = {.type = SelectionNotify, .display = r->display, .requestor = r->requestor,
	                      .selection = r->selection, .target = r->target, .property = None, .time = r->time};
	Atom prop = r->property ? r->property : r->target;   /* (an old client: the target names the property) */
	if (data && r->selection == A_CLIPBOARD) {
		if (r->target == A_TARGETS) {
			Atom t[12] = {A_TARGETS, A_TIMESTAMP};
			int n = 2;
			if (rich)
				t[n++] = A_RTF, t[n++] = A_RTF2;
			if (whole)
				t[n++] = A_OWN;
			if (is_png)
				t[n++] = A_PNG;
			else
				t[n++] = A_UTF8, t[n++] = XA_STRING, t[n++] = A_TEXT, t[n++] = A_PLAIN_UTF8, t[n++] = A_PLAIN;
			XChangeProperty(dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *)t, n);
			ev.property = prop;
		} else if (r->target == A_TIMESTAMP) {
			long t = (long)owned_at;
			XChangeProperty(dpy, r->requestor, prop, XA_INTEGER, 32, PropModeReplace, (unsigned char *)&t, 1);
			ev.property = prop;
		} else if ((whole && r->target == A_OWN) || (is_png ? r->target == A_PNG : is_text_target(r->target) || (rich && (r->target == A_RTF || r->target == A_RTF2)))) {
			int which = whole && r->target == A_OWN ? 2 : r->target == A_RTF || r->target == A_RTF2;
			const unsigned char *what = which == 2 ? whole : which ? rich : data;
			size_t what_len = which == 2 ? whole_len : which ? rich_len : data_len;
			Atom type = r->target == A_TEXT ? A_UTF8 : r->target;
			if (what_len <= CHUNK) {
				XChangeProperty(dpy, r->requestor, prop, type, 8, PropModeReplace, what, (int)what_len);
				ev.property = prop;
			} else {   /* (in pieces: the size first, then a piece each time the asker deletes the last) */
				int k = 0, oldest = 0;
				while (k < MAX_XFERS && xfer[k].on) {
					if (xfer[k].at < xfer[oldest].at)
						oldest = k;
					k++;
				}
				if (k == MAX_XFERS && now_ms() - xfer[oldest].at > 30000)
					k = oldest;   /* (an asker that stopped taking its pieces long ago: its place) */
				if (k < MAX_XFERS) {
					xfer[k] = (Xfer){r->requestor, prop, type, 0, 1, now_ms(), which};
					XSelectInput(dpy, r->requestor, PropertyChangeMask);
					long size = (long)what_len;
					XChangeProperty(dpy, r->requestor, prop, A_INCR, 32, PropModeReplace, (unsigned char *)&size, 1);
					ev.property = prop;
				}
			}
		}
	}
	XSendEvent(dpy, r->requestor, False, 0, (XEvent *)&ev);
}

static void xfer_next(XPropertyEvent *p)
{
	for (int k = 0; k < MAX_XFERS; k++) {
		if (!xfer[k].on || xfer[k].to != p->window || xfer[k].prop != p->atom)
			continue;
		const unsigned char *what = xfer[k].what == 2 ? whole : xfer[k].what ? rich : data;
		size_t len = xfer[k].what == 2 ? whole_len : xfer[k].what ? rich_len : data_len, n = what && xfer[k].off < len ? len - xfer[k].off : 0;
		if (n > CHUNK)
			n = CHUNK;
		XChangeProperty(dpy, p->window, p->atom, xfer[k].type, 8, PropModeReplace, n ? what + xfer[k].off : NULL,
		                (int)n);
		if (n)
			xfer[k].off += n;
		xfer[k].at = now_ms();
		if (!n) {   /* (the empty piece: the end) */
			xfer[k].on = 0;
			XSelectInput(dpy, p->window, NoEventMask);
		}
		return;
	}
}

/* ---------- pasting ---------- */

static void paste_done(const unsigned char *s, size_t len)
{
	void (*cb)(const char *, size_t) = paste_cb;
	paste_cb = NULL;
	in.on = 0;
	if (s && in.png == 0 && len >= 8 && (!memcmp(s, "\x89PNG\r\n\x1a\n", 8) || !memcmp(s, "\xff\xd8\xff", 3)))
		s = NULL, len = 0;   /* (xclip gives the picture it has whatever it's asked for: that isn't text) */
	if (cb)
		cb((const char *)s, len);
	free(in.buf);
	in.buf = NULL, in.len = in.cap = 0;
}

static int append(const unsigned char *p, size_t n)
{
	if (in.len + n + 1 > in.cap) {
		size_t cap = (in.len + n + 1) * 2;
		unsigned char *b = realloc(in.buf, cap);
		if (!b)
			return -1;
		in.buf = b, in.cap = cap;
	}
	memcpy(in.buf + in.len, p, n);
	in.len += n;
	in.buf[in.len] = 0;
	return 0;
}

/* our property's value (deleted as it's read: that asks for the next piece of an INCR) */
static unsigned char *take(Atom *type, size_t *len)
{
	Atom t;
	int fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	if (XGetWindowProperty(dpy, me, A_DATA, 0, 0x7fffffff, True, AnyPropertyType, &t, &fmt, &n, &after, &p) !=
	    Success) {
		*type = None;
		return NULL;
	}
	*type = t;
	*len = fmt == 8 ? n : fmt == 16 ? n * 2 : n * 4;
	return p;
}

static int paste(int png, void (*cb)(const char *s, size_t len))
{
	if (in.on && now_ms() - in.at > 5000)   /* (an answer that never came: given up) */
		paste_done(NULL, 0);
	if (in.on)
		return -1;
	Window o = XGetSelectionOwner(dpy, A_CLIPBOARD);
	if (o == None)
		return -1;
	if (o == me) {
		if (png == 3 ? !whole : png == 2 ? !rich : is_png != png || !data)
			return -1;
		if (png == 3) {
			cb((const char *)whole, whole_len);
			return 0;
		}
		if (png == 2) {
			cb((const char *)rich, rich_len);
			return 0;
		}
		cb((const char *)data, data_len);
		return 0;
	}
	paste_cb = cb;
	in.on = 1, in.tried_string = png != 0, in.png = png, in.at = now_ms();
	XConvertSelection(dpy, A_CLIPBOARD, png == 3 ? A_OWN : png == 2 ? A_RTF : png ? A_PNG : A_UTF8, A_DATA, me, CurrentTime);
	return 0;
}

int clip_paste_text(void (*cb)(const char *s, size_t len))
{
	return paste(0, cb);
}

int clip_paste_png(void (*cb)(const char *data, size_t len))
{
	return paste(1, cb);
}

int clip_paste_rtf(void (*cb)(const char *data, size_t len))
{
	return paste(2, cb);
}

int clip_paste_own(const char *target, void (*cb)(const char *data, size_t len))
{
	Atom a = XInternAtom(dpy, target, False);
	if (!whole || XGetSelectionOwner(dpy, A_CLIPBOARD) != me)   /* (what's asked for; what we give stays what it was) */
		A_OWN = a;
	return paste(3, cb);
}

static void got(XSelectionEvent *e)
{
	if (e->property == None) {   /* (no UTF-8: plain STRING, once; no PNG: nothing) */
		if (!in.tried_string) {
			in.tried_string = 1;
			XConvertSelection(dpy, A_CLIPBOARD, XA_STRING, A_DATA, me, CurrentTime);
		} else
			paste_done(NULL, 0);
		return;
	}
	Atom type;
	size_t len = 0;
	unsigned char *p = take(&type, &len);
	if (type == A_INCR) {   /* (pieces will come: each on our window, an empty one last) */
		in.on = 2;
		in.len = 0;
	} else
		paste_done(p, p ? len : 0);
	if (p)
		XFree(p);
}

int clip_event(XEvent *e)
{
	if (!dpy)
		return 0;
	switch (e->type) {
	case SelectionRequest:
		if (e->xselectionrequest.owner != me)
			return 0;
		serve(&e->xselectionrequest);
		return 1;
	case SelectionClear:
		if (e->xselectionclear.window != me)
			return 0;
		if (e->xselectionclear.selection == A_CLIPBOARD) {
			free(data), free(rich);
			data = rich = NULL, data_len = rich_len = 0;
		}
		return 1;
	case SelectionNotify:
		if (e->xselection.requestor != me || e->xselection.selection != A_CLIPBOARD)
			return 0;
		if (in.on == 1)
			got(&e->xselection);
		return 1;
	case PropertyNotify:
		if (e->xproperty.window == me) {
			if (in.on == 2 && e->xproperty.atom == A_DATA && e->xproperty.state == PropertyNewValue) {
				Atom type;
				size_t len = 0;
				unsigned char *p = take(&type, &len);
				if (!p || !len || append(p, len))
					paste_done(in.buf, in.len);
				if (p)
					XFree(p);
			}
			return 1;
		}
		if (e->xproperty.state == PropertyDelete) {
			for (int k = 0; k < MAX_XFERS; k++)
				if (xfer[k].on && xfer[k].to == e->xproperty.window) {
					xfer_next(&e->xproperty);
					return 1;
				}
		}
		return 0;
	case DestroyNotify:   /* (an asker gone in the middle) */
		for (int k = 0; k < MAX_XFERS; k++)
			if (xfer[k].on && xfer[k].to == e->xdestroywindow.window)
				xfer[k].on = 0;
		return 0;
	}
	return 0;
}

/* ---------- when the program closes ---------- */

static int keeper_error(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;
	return 0;
}

int clip_detach(int xfd)
{
	pid_t p = fork();
	if (p != 0) {
		if (p > 0)
			waitpid(p, NULL, 0);   /* (it leaves at once, its child carrying on) */
		return 0;
	}
	if (fork() != 0)
		_exit(0);   /* (the grandchild lives on, belonging to no one) */
	setsid();
	close(xfd);
	/* (it belongs to no terminal and no folder: nothing waits on its output, no disk is kept from unmounting) */
	int nul = open("/dev/null", O_RDWR);
	if (nul >= 0) {
		dup2(nul, 0), dup2(nul, 1), dup2(nul, 2);
		if (nul > 2)
			close(nul);
	}
	if (chdir("/") != 0)
		_exit(1);
	return 1;
}

void clip_keep(void)
{
	static int kept;   /* (once: the program's own call, then the toolkit's at exit) */
	if (kept || !data || !dpy || XGetSelectionOwner(dpy, A_CLIPBOARD) != me)
		return;
	kept = 1;
	if (XGetSelectionOwner(dpy, A_MANAGER) != None) {   /* (a clipboard manager: it takes a copy) */
		XConvertSelection(dpy, A_MANAGER, A_SAVE, None, me, CurrentTime);
		XFlush(dpy);
		for (long until = now_ms() + 3000; now_ms() < until;) {   /* (it asks for our targets meanwhile) */
			while (XPending(dpy)) {
				XEvent e;
				XNextEvent(dpy, &e);
				if (e.type == SelectionNotify && e.xselection.selection == A_MANAGER)
					return;   /* (saved, or refused: either way, done) */
				clip_event(&e);
			}
			struct timespec ts = {0, 20 * 1000000L};
			nanosleep(&ts, NULL);
		}
		return;
	}
	/* the keeper: its own connection and window; gone when another program takes the clipboard */
	if (!clip_detach(ConnectionNumber(dpy))) {
		/* (until it has it, what's asked for is asked of us: gone without an answer, who asked might wait for ever) */
		for (long until = now_ms() + 1000; data && now_ms() < until;) {
			while (data && XPending(dpy)) {
				XEvent e;
				XNextEvent(dpy, &e);
				clip_event(&e);
			}
			struct timespec ts = {0, 2 * 1000000L};
			nanosleep(&ts, NULL);
		}
		XSync(dpy, False);   /* (the last answer sent, too) */
		return;
	}
	dpy = XOpenDisplay(NULL);
	if (!dpy)
		_exit(1);
	XSetErrorHandler(keeper_error);   /* (an asker gone in the middle isn't the end of the clipboard) */
	atoms();
	me = own_window();
	memset(xfer, 0, sizeof xfer);
	owned_at = server_time();
	XSetSelectionOwner(dpy, A_CLIPBOARD, me, owned_at);
	if (XGetSelectionOwner(dpy, A_CLIPBOARD) != me)
		_exit(0);
	for (;;) {
		XEvent e;
		XNextEvent(dpy, &e);
		clip_event(&e);
		if (!data) {
			XSync(dpy, False);   /* (what it answered last isn't lost with it) */
			_exit(0);
		}
	}
}
