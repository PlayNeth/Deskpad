/* What's typed in Deskpad's own boxes, the Start menu's search and Run: dead keys and Compose (~ and a: ã), and an input
 * method (fcitx, ibus: Chinese, Japanese, Korean...). An input method is another program, asked about every key, and Xlib
 * waits for its answer as long as it takes. Here that would hold up every window on the screen, should it hang. So it's asked
 * by a thread, on a connection of its own to the X server: a key goes in at one end (typing_key), and what it came to is
 * read at the other (typing_read) and handed to the box. When nothing comes back for a while the keys are taken as they
 * are from then on, till it's caught up.
 * And which input method there is, told to every program started from here (input_method_environment). */
#define _GNU_SOURCE
#include "deskpad.h"
#include "autostart.h"
#include "config.h"
#include "input.h"
#include "inputmethod.h"
#include "sys.h"
#include "util.h"

#include <X11/Xlocale.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PATIENCE_MS 1000      /* (how long a key's answer may take) */
#define WAITING 64            /* (keys asked about and not answered yet) */

enum { ASK_FOCUS, ASK_KEY, ASK_SPOT };
typedef struct { int kind, seq, turn, x, y; Window win; XKeyEvent key; } Ask;
typedef struct { int seq, turn; Typed typed; } Answer;   /* (seq 0: it came by itself, what a choice in the input method's list types) */

/* ---------- the thread's ---------- */

static int asks[2] = {-1, -1}, answers[2] = {-1, -1};

typedef struct {
	Display *d;
	XIM im;
	XIC ic;
	int served, turn;   /* (served: im is an input method's, not Xlib's own) */
} Thread;

static void server_gone(XIM im, XPointer t, XPointer call)
{
	(void)im, (void)call;
	((Thread *)t)->im = NULL, ((Thread *)t)->ic = NULL;   /* (Xlib has let go of them) */
}

/* is the input method the user has running? */
static int server_there(Display *d)
{
	const char *mods = getenv("XMODIFIERS"), *name = mods ? strstr(mods, "@im=") : NULL;
	char atom[80];
	if (!name || !name[4] || !strncmp(name + 4, "none", 4))
		return 0;
	snprintf(atom, sizeof atom, "@server=%.*s", (int)strcspn(name + 4, "@"), name + 4);
	return XGetSelectionOwner(d, XInternAtom(d, atom, False)) != None;
}

static void focus(Thread *t, const Ask *a)
{
	if (t->ic) {
		XUnsetICFocus(t->ic);
		XDestroyIC(t->ic);
	}
	t->ic = NULL, t->turn = a->turn;
	if (!a->win) {
		XSync(t->d, False);
		return;
	}
	int there = server_there(t->d);
	if (t->im && there != t->served) {   /* (it's come, or gone, since) */
		XCloseIM(t->im);
		t->im = NULL;
	}
	if (!t->im) {
		XSetLocaleModifiers(there ? "" : "@im=none");
		t->im = XOpenIM(t->d, NULL, NULL, NULL);
		t->served = there && t->im;
		XIMCallback gone = {(XPointer)t, server_gone};
		if (t->im)
			XSetIMValues(t->im, XNDestroyCallback, &gone, NULL);
	}
	if (t->im)
		t->ic = im_context(t->im, a->win);
	if (t->ic) {
		XSetICFocus(t->ic);
		im_spot(t->ic, a->x, a->y);
	}
}

static void answer(Thread *t, int seq, XKeyEvent *e)   /* (e NULL: the input method has kept the key) */
{
	Answer a = {.seq = seq, .turn = t->turn};
	if (e) {
		Status st = XLookupNone;
		a.typed.state = e->state;
		a.typed.base = e->keycode ? XLookupKeysym(e, 0) : NoSymbol;
		if (t->ic)
			a.typed.n = Xutf8LookupString(t->ic, e, a.typed.text, sizeof a.typed.text - 1, &a.typed.sym, &st);
		if (st == XLookupKeySym || st == XLookupNone || st == XBufferOverflow)
			a.typed.n = 0;
		if (st == XLookupChars)
			a.typed.sym = NoSymbol;
		if (st == XLookupNone || st == XBufferOverflow)   /* (or no context at all) */
			a.typed.sym = a.typed.base;
		a.typed.text[a.typed.n] = 0;
		a.typed.is = 1;
	}
	while (write(answers[1], &a, sizeof a) < 0 && errno == EINTR)
		;
}

static void *listen_to(void *display)
{
	Thread t = {.d = display};
	Ask a;
	struct pollfd p[2] = {{asks[0], POLLIN, 0}, {ConnectionNumber(t.d), POLLIN, 0}};
	for (;;) {
		while (XPending(t.d)) {
			XEvent e;
			XNextEvent(t.d, &e);
			if (e.type == MappingNotify)
				XRefreshKeyboardMapping(&e.xmapping);
			else if (!XFilterEvent(&e, None) && e.type == KeyPress && t.ic)   /* (what's been put together, or a key it gives back) */
				answer(&t, 0, &e.xkey);
		}
		p[0].revents = p[1].revents = 0;
		if (poll(p, 2, -1) < 0 && errno != EINTR)
			return NULL;
		if (!(p[0].revents & POLLIN) || read(asks[0], &a, sizeof a) != sizeof a)
			continue;
		if (a.kind == ASK_FOCUS)
			focus(&t, &a);
		else if (a.kind == ASK_SPOT) {
			if (t.ic)
				im_spot(t.ic, a.x, a.y);
		} else {
			XEvent e = {.xkey = a.key};
			e.xkey.display = t.d;
			int kept = XFilterEvent(&e, None);
			if (e.type == KeyPress)
				answer(&t, a.seq, kept ? NULL : &e.xkey);
		}
	}
}

/* ---------- Deskpad's ---------- */

static struct { int seq; long at; XKeyEvent key; } wait_for[WAITING];
static int nwait, seqs, turn, dead, started, spot_x, spot_y;
static Window box;
static void (*to)(const Typed *);

static int ask(const Ask *a)
{
	return write(asks[1], a, sizeof *a) == sizeof *a ? 0 : -1;
}

static int start(void)
{
	pthread_t t;
	Display *d;
	if (started)
		return started > 0;
	started = -1;
	/* (the connection's opened here, not by the thread: Xlib keeps a lock while it opens one, and should this hold the server
	   just then (a menu's shadow drawn: effects.c) each would wait for the other for ever, and so would the whole screen.
	   What's asked can't hold up either: a full pipe is one that isn't being read) */
	if (pipe2(asks, O_CLOEXEC) != 0 || pipe2(answers, O_CLOEXEC) != 0 || fcntl(asks[1], F_SETFL, O_NONBLOCK) != 0 || fcntl(answers[0], F_SETFL, O_NONBLOCK) != 0 ||
	    !(d = XOpenDisplay(DisplayString(dpy))))
		return 0;   /* (no answers: the keys are taken as they are) */
	if (pthread_create(&t, NULL, listen_to, d) != 0) {
		XCloseDisplay(d);
		return 0;
	}
	pthread_detach(t);
	started = 1;
	return 1;
}

/* a key as it is: no accents put together, no input method */
static void plain(XKeyEvent *e)
{
	Typed t = {.is = 1, .state = e->state, .base = XLookupKeysym(e, 0)};
	char latin[16];
	int n = XLookupString(e, latin, sizeof latin, &t.sym, NULL);
	for (int i = 0; i < n; i++)
		t.n += utf8_put((unsigned char)latin[i], t.text + t.n);
	t.text[t.n] = 0;
	to(&t);
}

static void give_up(void)   /* (it's not answering: what it was asked is taken as it is, and what comes) */
{
	int n = nwait, was = turn;
	dead = 1;
	for (int i = 0; i < n && box && turn == was; i++)
		plain(&wait_for[i].key);
	nwait = 0;
}

void typing_key(XKeyEvent *e, Window win, int x, int y, void (*typed)(const Typed *))
{
	Ask a = {.kind = ASK_FOCUS, .win = win, .x = x, .y = y};
	to = typed;
	if (win != box) {
		box = win, a.turn = ++turn, nwait = 0;
		spot_x = x, spot_y = y;
		if (!start() || ask(&a) != 0)
			dead = 1;
	}
	if (dead) {
		if (e->type == KeyPress)
			plain(e);
		return;
	}
	a.turn = turn;
	if (x != spot_x || y != spot_y) {
		a.kind = ASK_SPOT;
		spot_x = x, spot_y = y;
		ask(&a);
	}
	a.kind = ASK_KEY, a.key = *e;
	a.seq = e->type == KeyPress ? ++seqs : 0;
	if (e->type != KeyPress)
		ask(&a);
	else if (nwait == WAITING || ask(&a) != 0) {
		seqs--;   /* (never asked: no answer to come) */
		give_up();
		if (box)
			plain(e);
	} else {
		wait_for[nwait].seq = a.seq, wait_for[nwait].at = now_ms();
		wait_for[nwait++].key = *e;
	}
}

void typing_end(Window win)
{
	if (!box || win != box)
		return;
	Ask a = {.kind = ASK_FOCUS, .turn = ++turn};
	box = None, nwait = 0;
	if (started > 0)
		ask(&a);
}

int typing_fd(void) { return answers[0]; }

void typing_read(void)
{
	Answer a;
	while (read(answers[0], &a, sizeof a) == sizeof a) {
		if (dead) {   /* (it's caught up, with the last it was asked: it may be asked again) */
			if (a.seq != seqs)
				continue;
			dead = 0;
			Ask again = {.kind = ASK_FOCUS, .turn = ++turn, .win = box, .x = spot_x, .y = spot_y};
			if (ask(&again) != 0)
				dead = 1;
			continue;
		}
		if (a.turn != turn || !box)
			continue;
		if (a.seq)   /* (they come in the order they were asked) */
			while (nwait && wait_for[0].seq <= a.seq)
				memmove(wait_for, wait_for + 1, (size_t)--nwait * sizeof *wait_for);
		if (a.typed.is)
			to(&a.typed);
	}
}

int typing_tick(void)
{
	if (!nwait)
		return -1;
	long left = PATIENCE_MS - (now_ms() - wait_for[0].at);
	if (left > 0)
		return (int)left;
	give_up();
	return -1;
}

/* ---------- which input method, for every program ---------- */

/* GTK 3's way to it: its own module (a package of its own, which may not be there), or as Deskpad's programs do it */
static const char *gtk_way(const char *im)
{
	static const char *const dirs[] = {"/usr/lib/gtk-3.0/3.0.0/immodules", "/usr/lib64/gtk-3.0/3.0.0/immodules", "/usr/lib/*/gtk-3.0/3.0.0/immodules"};
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		char p[128];
		glob_t g;
		snprintf(p, sizeof p, "%s/im-%s*.so", dirs[i], im);
		int there = glob(p, GLOB_NOSORT, NULL, &g) == 0;
		globfree(&g);
		if (there)
			return im;
	}
	return "xim";
}

static int chosen(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int im = im_choice(c);
	config_free(c);
	return im;
}

static int told = IM_AUTO;   /* the one every program was told of; IM_AUTO: none was, or it's the user's own doing */

/* (once a session: started again, Deskpad has it from before, DESKPAD_INPUT_METHOD saying so: "own", the user's own) */
void input_method_environment(void)
{
	const char *mods = getenv("XMODIFIERS"), *gtk = getenv("GTK_IM_MODULE"), *qt = getenv("QT_IM_MODULE"), *said = NULL;
	int im = chosen();
	if (getenv("DESKPAD_INPUT_METHOD"))
		return;
	setenv("DESKPAD_INPUT_METHOD", "found", 1);
	if (im == IM_NONE) {   /* (GTK 3 would take a module that's there by itself; this one has the accents) */
		setenv("XMODIFIERS", "@im=none", 1);
		setenv("GTK_IM_MODULE", "gtk-im-context-simple", 1);
		unsetenv("QT_IM_MODULE");
		return;
	}
	if (im == IM_AUTO) {
		if ((mods && *mods) || (gtk && !strcmp(gtk, "none"))) {   /* (set by the user, as they want it) */
			setenv("DESKPAD_INPUT_METHOD", "own", 1);
			return;
		}
		said = gtk && *gtk ? gtk : qt && *qt ? qt : NULL;   /* (said for the others, not for X's own way) */
		im = !said ? im_find() : !strncmp(said, "fcitx", 5) ? IM_FCITX : !strcmp(said, "ibus") ? IM_IBUS : IM_NONE;
	} else if (!im_installed(im))
		im = IM_NONE;
	if (im == IM_NONE)
		return;
	char m[32];
	snprintf(m, sizeof m, "@im=%s", im_id(im));
	setenv("XMODIFIERS", m, 1);
	told = im;
	if (said)
		return;
	setenv("GTK_IM_MODULE", gtk_way(im_id(im)), 1);
	setenv("QT_IM_MODULE", im_id(im), 1);
}

/* the programs that start with the session: of the input methods, only the one chosen, or the one Automatic came to (two would
 * be in each other's way) */
static int only;

static int unwanted(const Autostart *a)
{
	int im = im_of_command(a->exec);
	return only != IM_AUTO && im != IM_NONE && im != only;
}

void session_programs(void (*start)(const char *cmd))
{
	int im = chosen();
	only = im == IM_AUTO ? told : im;
	autostart_run(start, unwanted);
	if ((im == IM_FCITX || im == IM_IBUS) && im_installed(im) && !im_starts(im))
		start(im == IM_IBUS ? "exec ibus-daemon -dx" : config_in_path("fcitx5") ? "exec fcitx5 -d" : "exec fcitx -d");
}
