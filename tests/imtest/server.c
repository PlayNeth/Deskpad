/* server NAME: an input method of a few lines, by X's own protocol for them (XIM), so what typing does with one can be
 * tried where there's none: "k" begins a word, which is kept to itself, its letters shown nowhere; the space after it types it:
 * a Chinese character for "kan", a Japanese one for the rest, two hundred of them for "kkk" (Backspace, or Escape, ends it). What it's told is printed, a line each: "open", "focus IC", "spot IC X Y",
 * "typed WORD". Ends when it's killed. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLIENTS 32
enum { INPUT_STYLE = 1, CLIENT_WINDOW, FOCUS_WINDOW, FILTER_EVENTS, PREEDIT, STATUS, SPOT, SEPARATOR };   /* (the attributes' numbers, ours to give) */

static Display *d;
static Window own;
static Atom xconnect, protocol;
static struct { Window them, us; } client[CLIENTS];
static int nclients, nics;
static char word[32];

/* ---------- a message put together, and sent ---------- */

static unsigned char out[4096];
static int len;

static void put(const void *p, int n) { memcpy(out + len, p, (size_t)n); len += n; }
static void put16(int v) { uint16_t x = (uint16_t)v; put(&x, 2); }
static void put32(long v) { uint32_t x = (uint32_t)v; put(&x, 4); }
static void pad(void) { while (len % 4) out[len++] = 0; }
static void begin(int op) { memset(out, 0, sizeof out); out[0] = (unsigned char)op; len = 4; }

static void name(int id, int type, const char *s)   /* (an attribute there is) */
{
	put16(id), put16(type), put16((int)strlen(s)), put(s, (int)strlen(s));
	pad();
}

static void send_to(int c)
{
	pad();
	uint16_t units = (uint16_t)((len - 4) / 4);
	memcpy(out + 2, &units, 2);
	XClientMessageEvent m = {.type = ClientMessage, .window = client[c].them, .message_type = protocol, .format = 8};
	if (len <= 20)
		memcpy(m.data.b, out, (size_t)len);
	else {
		static int turn;
		char prop[16];
		snprintf(prop, sizeof prop, "_IMTEST%d", turn++ % 20);
		m.format = 32;
		m.data.l[0] = len, m.data.l[1] = (long)XInternAtom(d, prop, False);
		XChangeProperty(d, client[c].them, (Atom)m.data.l[1], XA_STRING, 8, PropModeAppend, out, len);
	}
	XSendEvent(d, client[c].them, False, NoEventMask, (XEvent *)&m);
}

/* ---------- what's asked ---------- */

static int get16(const unsigned char *p) { uint16_t v; memcpy(&v, p, 2); return v; }

static void attributes(int ic, const unsigned char *p, int n)   /* (the spot, looked for in them, and in the lists inside) */
{
	for (int i = 0; i + 4 <= n;) {
		int id = get16(p + i), l = get16(p + i + 2);
		if (i + 4 + l > n)
			return;
		if (id == PREEDIT)
			attributes(ic, p + i + 4, l);
		else if (id == SPOT && l >= 4)
			printf("spot %d %d %d\n", ic, (int16_t)get16(p + i + 4), (int16_t)get16(p + i + 6));
		i += 4 + (l + 3) / 4 * 4;
	}
}

static void commit(int c, int im, int ic, const char *utf8)
{
	char text[1024];
	int n = snprintf(text, sizeof text, "\033%%G%s\033%%@", utf8);   /* (UTF-8, in compound text) */
	begin(63);
	put16(im), put16(ic), put16(2), put16(n), put(text, n);
	send_to(c);
	printf("typed %s\n", utf8);
}

static void key(int c, const unsigned char *p)
{
	int im = get16(p), ic = get16(p + 2);
	XKeyEvent e = {.display = d, .type = p[8] & 0x7f, .keycode = p[9], .state = (unsigned)get16(p + 8 + 28)};
	char s[8] = "";
	KeySym sym = NoSymbol;
	XLookupString(&e, s, sizeof s - 1, &sym, NULL);
	int kept = 0, down = e.type == KeyPress;
	size_t n = strlen(word);
	if (down && !(e.state & (ControlMask | Mod1Mask | Mod4Mask))) {
		if (n && sym == XK_space) {
			char many[3 * 200 + 1] = "";
			for (int i = 0; i < 200; i++)
				memcpy(many + 3 * i, "\u304b", 4);
			commit(c, im, ic, !strcmp(word, "kan") ? "\u6f22" : !strcmp(word, "kkk") ? many : "\u304b");
			word[0] = 0, kept = 1;
		} else if (n && (sym == XK_BackSpace || sym == XK_Escape))
			word[0] = 0, kept = 1;
		else if ((n || sym == XK_k) && sym >= XK_a && sym <= XK_z && n + 1 < sizeof word)
			word[n] = s[0], word[n + 1] = 0, kept = 1;
	}
	if (!kept) {   /* (given back) */
		unsigned char raw[40];
		memcpy(raw, p, sizeof raw);
		begin(60);
		put(raw, sizeof raw);
		send_to(c);
	}
	begin(62);
	put16(im), put16(ic);
	send_to(c);
}

static void message(int c, const unsigned char *m, int n)
{
	const unsigned char *p = m + 4;
	int im = n >= 6 ? get16(p) : 0, ic = n >= 8 ? get16(p + 2) : 0;
	switch (m[0]) {
	case 1:
		begin(2), put16(1), put16(0);
		break;
	case 3:
		begin(4);
		break;
	case 30: {
		printf("open\n");
		begin(31);
		put16(1);
		int at = len;
		put16(0), name(0, 10, "queryInputStyle");
		uint16_t l = (uint16_t)(len - at - 2);
		memcpy(out + at, &l, 2);
		at = len;
		put16(0), put16(0);
		name(INPUT_STYLE, 3, "inputStyle"), name(CLIENT_WINDOW, 5, "clientWindow"), name(FOCUS_WINDOW, 5, "focusWindow");
		name(FILTER_EVENTS, 3, "filterEvents"), name(PREEDIT, 0x7fff, "preeditAttributes"), name(STATUS, 0x7fff, "statusAttributes");
		name(SPOT, 12, "spotLocation"), name(SEPARATOR, 0, "separatorofNestedList");
		l = (uint16_t)(len - at - 4);
		memcpy(out + at, &l, 2);
		break;
	}
	case 32:
		begin(33), put16(im), put16(0);
		break;
	case 38: {   /* (its encodings: compound text, wherever it is among them) */
		int l = get16(p + 2), k = 0, found = -1;
		for (int i = 0; i < l && 4 + 4 + i < n; i += 1 + p[4 + i], k++)
			if (p[4 + i] == 13 && !memcmp(p + 5 + i, "COMPOUND_TEXT", 13))
				found = k;
		begin(39), put16(im), put16(0), put16(found), put16(0);
		break;
	}
	case 40:
		begin(41), put16(im), put16(0);
		break;
	case 44:
		begin(45), put16(im), put16(4 + 8), put16(0), put16(8), put16(1), put16(0), put32(XIMPreeditNothing | XIMStatusNothing);
		break;
	case 50:
		ic = ++nics;
		attributes(ic, p + 4, get16(p + 2));
		begin(51), put16(im), put16(ic);
		send_to(c);
		begin(37), put16(im), put16(ic), put32(KeyPressMask | KeyReleaseMask), put32(0);   /* (its keys, all sent here) */
		break;
	case 52:
		begin(53), put16(im), put16(ic);
		break;
	case 54:
		attributes(ic, p + 8, get16(p + 4));
		begin(55), put16(im), put16(ic);
		break;
	case 56:
		begin(57), put16(im), put16(ic), put16(8), put16(0), put16(FILTER_EVENTS), put16(4), put32(KeyPressMask | KeyReleaseMask);
		break;
	case 58:
		word[0] = 0;
		printf("focus %d\n", ic);
		return;
	case 60:
		key(c, p);
		return;
	case 64:
		begin(65), put16(im), put16(ic), put16(0), put16(0);
		break;
	default:
		return;
	}
	send_to(c);
}

static void client_message(XClientMessageEvent *e)
{
	if (e->message_type == xconnect) {
		if (nclients == CLIENTS)   /* (the oldest's place) */
			memmove(client, client + 1, sizeof *client * --nclients);
		int c = nclients++;
		client[c].them = (Window)e->data.l[0];
		client[c].us = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
		XClientMessageEvent m = {.type = ClientMessage, .window = client[c].them, .message_type = xconnect, .format = 32};
		m.data.l[0] = (long)client[c].us, m.data.l[3] = 20;
		XSendEvent(d, client[c].them, False, NoEventMask, (XEvent *)&m);
		return;
	}
	int c = 0;
	while (c < nclients && client[c].us != e->window)
		c++;
	if (c == nclients || e->message_type != protocol)
		return;
	if (e->format == 8) {
		message(c, (unsigned char *)e->data.b, 20);
		return;
	}
	Atom type;
	int fmt;
	unsigned long n, more;
	unsigned char *p = NULL;
	if (XGetWindowProperty(d, e->window, (Atom)e->data.l[1], 0, 65536, True, AnyPropertyType, &type, &fmt, &n, &more, &p) == Success && p && n >= 4)
		message(c, p, (int)n);
	if (p)
		XFree(p);
}

static int ignored(Display *dd, XErrorEvent *e) { (void)dd, (void)e; return 0; }   /* (a client that's gone) */

int main(int argc, char **argv)
{
	char sel[64];
	if (argc < 2 || !(d = XOpenDisplay(NULL)))
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	XSetErrorHandler(ignored);
	snprintf(sel, sizeof sel, "@server=%s", argv[1]);
	Atom server = XInternAtom(d, sel, False), servers = XInternAtom(d, "XIM_SERVERS", False);
	Atom locales = XInternAtom(d, "LOCALES", False), transport = XInternAtom(d, "TRANSPORT", False);
	xconnect = XInternAtom(d, "_XIM_XCONNECT", False), protocol = XInternAtom(d, "_XIM_PROTOCOL", False);
	Window root = DefaultRootWindow(d);
	own = XCreateSimpleWindow(d, root, 0, 0, 1, 1, 0, 0, 0);
	XSetSelectionOwner(d, server, own, CurrentTime);
	XChangeProperty(d, root, servers, XA_ATOM, 32, PropModeReplace, (unsigned char *)&server, 1);
	printf("ready\n");
	for (;;) {
		XEvent e;
		XNextEvent(d, &e);
		if (e.type == ClientMessage)
			client_message(&e.xclient);
		else if (e.type == SelectionRequest) {
			XSelectionRequestEvent *r = &e.xselectionrequest;
			const char *s = r->target == locales ? "@locale=C,en,pt,ar,ja,zh" : r->target == transport ? "@transport=X/" : NULL;
			if (s)
				XChangeProperty(d, r->requestor, r->property, r->target, 8, PropModeReplace, (const unsigned char *)s, (int)strlen(s));
			XSelectionEvent n = {.type = SelectionNotify, .requestor = r->requestor, .selection = r->selection, .target = r->target,
			                     .property = s ? r->property : None, .time = r->time};
			XSendEvent(d, r->requestor, False, NoEventMask, (XEvent *)&n);
		} else if (e.type == SelectionClear)
			return 0;
	}
}
