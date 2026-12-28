/* One of a program at a time: see one.h. The one running owns a selection with a small window never seen; others append what
 * they have to a property of that window. */
#include "one.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Window ipc, place;
static Atom a_sent, a_place;
static void (*got_cb)(const char *data, size_t n);
static void (*gone_cb)(void);

/* (the server held while it's decided: two started at once don't both become the one) */
int one_send(const char *name, const char *prop, const char *data, size_t n, void (*got)(const char *data, size_t n))
{
	Display *d = ui_display();
	Atom me = XInternAtom(d, name, False);
	a_sent = XInternAtom(d, prop, False);
	XGrabServer(d);
	Window owner = XGetSelectionOwner(d, me);
	if (owner != None)
		XChangeProperty(d, owner, a_sent, XA_STRING, 8, PropModeAppend, (const unsigned char *)data, (int)n);
	else if (got) {
		XSetWindowAttributes a = {.event_mask = PropertyChangeMask};
		ipc = XCreateWindow(d, DefaultRootWindow(d), -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, CWEventMask, &a);
		XSetSelectionOwner(d, me, ipc, CurrentTime);
		got_cb = got;
	}
	XUngrabServer(d);
	XSync(d, False);
	return owner != None;
}

void one_instead(const char *name, void (*gone)(void))
{
	Display *d = ui_display();
	a_place = XInternAtom(d, name, False);
	gone_cb = gone;
	if (!place)
		place = XCreateWindow(d, DefaultRootWindow(d), -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, 0, NULL);
	XSetSelectionOwner(d, a_place, place, CurrentTime);
	XFlush(d);
}

int one_event(XEvent *e)
{
	if (place && e->type == SelectionClear && e->xselectionclear.window == place && e->xselectionclear.selection == a_place) {
		gone_cb();
		return 1;
	}
	if (!ipc || e->type != PropertyNotify || e->xproperty.window != ipc || e->xproperty.atom != a_sent ||
	    e->xproperty.state != PropertyNewValue)
		return 0;
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	if (XGetWindowProperty(ui_display(), ipc, a_sent, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &after, &p) ==
	        Success && p) {   /* (none: read already, with what was sent before it) */
		got_cb((const char *)p, n);
		XFree(p);
	}
	return 1;
}

char *one_paths(int argc, char **argv, size_t *n)
{
	char *buf = calloc(1, 1);
	*n = 0;
	for (int i = 1; buf && i < argc; i++) {
		char real[PATH_MAX], cwd[PATH_MAX];
		const char *p = argv[i];
		if (!strcmp(p, "--"))
			continue;
		if (realpath(p, real))
			p = real;
		else if (p[0] != '/' && !strstr(p, "://") && getcwd(cwd, sizeof cwd))   /* (made absolute here, where it was meant) */
			snprintf(real, sizeof real, "%.2000s/%.2000s", cwd, p), p = real;
		size_t l = strlen(p) + 1;
		char *more = realloc(buf, *n + l);
		if (!more)
			break;
		buf = more;
		memcpy(buf + *n, p, l);
		*n += l;
	}
	return buf;
}
