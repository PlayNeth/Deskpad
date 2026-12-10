/* The system tray (freedesktop System Tray protocol, over XEmbed): apps' status icons, 16x16, in the
 * notification area beside the clock. Apps that speak only StatusNotifierItem (D-Bus) fall back to this
 * when no D-Bus tray is around, which is the case in a Deskpad session.
 * Deskpad's own icons keep their places, as Windows' did: from the clock leftwards the volume, the network, the
 * battery and Bluetooth (whichever are there); other programs' icons come to the left of them, in the order
 * they arrived. The Action Center's sits apart, after the clock, as Windows 10's does. */
#include "deskpad.h"

#include <X11/Xatom.h>
#include <stdio.h>
#include <string.h>

#define ICON 16
#define STEP 20               /* an icon and its spacing, as in Windows */
#define MAX_ICONS 64

#define SYSTEM_TRAY_REQUEST_DOCK 0
#define XEMBED_EMBEDDED_NOTIFY 0
#define XEMBED_MAPPED 1       /* in _XEMBED_INFO's flags: the icon wants to be shown */

typedef struct { Window w; int shown, rank; } Icon;

#define RANK_OTHER 100

/* where an icon goes: Deskpad's own by their WM_CLASS names (the nearer the clock, the lower), others before them */
static int rank_of(Window w)
{
	static const char *const own[] = {"deskpad-actioncenter", "deskpad-volume", "deskpad-network", "deskpad-battery",
	                                  "deskpad-bluetooth", "deskpad-updates"};
	XClassHint ch = {0};
	int rank = RANK_OTHER;
	if (XGetClassHint(dpy, w, &ch)) {
		for (int i = 0; i < (int)(sizeof own / sizeof *own); i++)
			if (ch.res_name && !strcmp(ch.res_name, own[i]))
				rank = i;
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	return rank;
}

static Window tray;           /* a child of the taskbar; the icons are its children */
static Window tail;           /* the same, after the clock: the Action Center's icon (rank 0) */
static Atom selection;
static Icon icons[MAX_ICONS];
static int nicons;
static int placed_x = -1, placed_y = -1, placed_tx = -1, dirty = 1;   /* (the taskbar redraws often: move icons only on change) */

static int ours(Window parent)
{
	return parent && (parent == tray || parent == tail);
}

static int find(Window w)
{
	for (int i = 0; i < nicons; i++)
		if (icons[i].w == w)
			return i;
	return -1;
}

/* _XEMBED_INFO {version, flags}: shown unless the icon says otherwise (no property: shown) */
static int wants_shown(Window w)
{
	Atom real;
	int fmt, shown = 1;
	unsigned long n, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, w, atoms[XEMBED_INFO], 0, 2, False, AnyPropertyType, &real, &fmt, &n, &after,
	                       &data) == Success && data && fmt == 32 && n >= 2)
		shown = (((long *)data)[1] & XEMBED_MAPPED) != 0;
	if (data)
		XFree(data);
	return shown;
}

static int shown_width(int in_tail)
{
	int n = 0;
	for (int i = 0; i < nicons; i++)
		n += icons[i].shown && (icons[i].rank == 0) == in_tail;
	return n * STEP;
}

int tray_width(void)
{
	return shown_width(0);
}

int tray_tail_width(void)
{
	return shown_width(1);
}

/* one window's shown icons, left to right, at (x, y) bar-relative (in the array's order: see dock) */
static void place(Window parent, int in_tail, int x, int y)
{
	int w = shown_width(in_tail);
	if (!w) {
		XUnmapWindow(dpy, parent);
		return;
	}
	XMoveResizeWindow(dpy, parent, x, y, (unsigned)w, ICON);
	int k = 0;
	for (int i = 0; i < nicons; i++) {
		if (!icons[i].shown || (icons[i].rank == 0) != in_tail)
			continue;
		XMoveResizeWindow(dpy, icons[i].w, k * STEP + (STEP - ICON) / 2, 0, ICON, ICON);
		XMapWindow(dpy, icons[i].w);
		k++;
	}
	XMapWindow(dpy, parent);
}

/* the icons from (x, y), the Action Center's from (tx, y); bar-relative */
void tray_place(int x, int y, int tx)
{
	if (!tray || (!dirty && x == placed_x && y == placed_y && tx == placed_tx))
		return;
	dirty = 0;
	placed_x = x, placed_y = y, placed_tx = tx;
	place(tray, 0, x, y);
	place(tail, 1, tx, y);
}

static void relayout(void)
{
	dirty = 1;
	taskbar_draw();   /* (the notification area's width changed: it calls tray_place) */
}

static void dock(Window w)
{
	if (find(w) >= 0 || nicons == MAX_ICONS)
		return;
	XWindowAttributes wa;
	if (!XGetWindowAttributes(dpy, w, &wa))
		return;   /* (gone already) */
	XSelectInput(dpy, w, PropertyChangeMask);
	XAddToSaveSet(dpy, w);   /* (if Deskpad dies, the icon goes back to the root instead of with it) */
	int rank = rank_of(w);
	Window parent = rank == 0 ? tail : tray;
	XReparentWindow(dpy, w, parent, 0, 0);
	XResizeWindow(dpy, w, ICON, ICON);
	/* (left to right: the higher ranks first; among the same rank, the newest last) */
	int at = nicons;
	while (at > 0 && icons[at - 1].rank < rank)
		at--;
	memmove(icons + at + 1, icons + at, (size_t)(nicons - at) * sizeof *icons);
	icons[at] = (Icon){w, wants_shown(w), rank};
	nicons++;
	/* XEmbed: tell it who embeds it */
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = w;
	e.xclient.message_type = atoms[XEMBED];
	e.xclient.format = 32;
	e.xclient.data.l[0] = CurrentTime;
	e.xclient.data.l[1] = XEMBED_EMBEDDED_NOTIFY;
	e.xclient.data.l[2] = 0;
	e.xclient.data.l[3] = (long)parent;
	e.xclient.data.l[4] = 0;   /* (protocol version) */
	XSendEvent(dpy, w, False, NoEventMask, &e);
	relayout();
}

static void undock(int i, int give_back)
{
	Window w = icons[i].w;
	memmove(icons + i, icons + i + 1, (size_t)(nicons - i - 1) * sizeof *icons);
	nicons--;
	if (give_back) {   /* (still alive: back to the root, hidden, for the next tray) */
		XSelectInput(dpy, w, NoEventMask);
		XUnmapWindow(dpy, w);
		XReparentWindow(dpy, w, root, 0, 0);
		XRemoveFromSaveSet(dpy, w);
	}
	relayout();
}

void tray_init(void)
{
	char name[40];
	snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", screen);
	selection = XInternAtom(dpy, name, False);
	if (XGetSelectionOwner(dpy, selection) != None) {
		fprintf(stderr, "deskpad: another system tray is running; tray icons go there\n");
		return;
	}
	XSetWindowAttributes a = {0};
	a.background_pixel = pixel(C_FACE);   /* (icons drawn "parent relative" show the taskbar's face through) */
	a.event_mask = SubstructureNotifyMask | SubstructureRedirectMask;
	tray = XCreateWindow(dpy, taskbar_window(), 0, 0, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
	                     CWBackPixel | CWEventMask, &a);
	tail = XCreateWindow(dpy, taskbar_window(), 0, 0, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
	                     CWBackPixel | CWEventMask, &a);
	long orientation = 0;   /* horizontal */
	XChangeProperty(dpy, tray, atoms[NET_SYSTEM_TRAY_ORIENTATION], XA_CARDINAL, 32, PropModeReplace,
	                (unsigned char *)&orientation, 1);
	long visual = (long)XVisualIDFromVisual(DefaultVisual(dpy, screen));
	XChangeProperty(dpy, tray, atoms[NET_SYSTEM_TRAY_VISUAL], XA_VISUALID, 32, PropModeReplace,
	                (unsigned char *)&visual, 1);
	XSetSelectionOwner(dpy, selection, tray, CurrentTime);
	if (XGetSelectionOwner(dpy, selection) != tray) {
		XDestroyWindow(dpy, tray);
		XDestroyWindow(dpy, tail);
		tray = tail = None;
		return;
	}
	XEvent e = {0};   /* (a manager selection: announce it, so waiting apps dock now) */
	e.xclient.type = ClientMessage;
	e.xclient.window = root;
	e.xclient.message_type = atoms[MANAGER];
	e.xclient.format = 32;
	e.xclient.data.l[0] = CurrentTime;
	e.xclient.data.l[1] = (long)selection;
	e.xclient.data.l[2] = (long)tray;
	XSendEvent(dpy, root, False, StructureNotifyMask, &e);
}

int tray_handle(XEvent *e)
{
	if (!tray)
		return 0;
	int i;
	switch (e->type) {
	case ClientMessage:
		if (e->xclient.window == tray && e->xclient.message_type == atoms[NET_SYSTEM_TRAY_OPCODE]) {
			if (e->xclient.data.l[1] == SYSTEM_TRAY_REQUEST_DOCK)
				dock((Window)e->xclient.data.l[2]);
			return 1;   /* (balloon messages: not shown yet) */
		}
		return 0;
	case DestroyNotify:
		if (ours(e->xdestroywindow.event) && (i = find(e->xdestroywindow.window)) >= 0) {
			undock(i, 0);
			return 1;
		}
		return 0;
	case ReparentNotify:   /* taken out by its app (or another tray) */
		if (ours(e->xreparent.event) && e->xreparent.parent != e->xreparent.event && (i = find(e->xreparent.window)) >= 0) {
			memmove(icons + i, icons + i + 1, (size_t)(nicons - i - 1) * sizeof *icons);
			nicons--;
			relayout();
			return 1;
		}
		return 0;
	case MapRequest:
		if (ours(e->xmaprequest.parent)) {
			if ((i = find(e->xmaprequest.window)) >= 0 && icons[i].shown)
				XMapWindow(dpy, e->xmaprequest.window);
			return 1;
		}
		return 0;
	case ConfigureRequest:   /* icons don't choose their size: tell them what they have */
		if (ours(e->xconfigurerequest.parent)) {
			Window w = e->xconfigurerequest.window;
			XWindowAttributes wa;
			if (XGetWindowAttributes(dpy, w, &wa)) {
				XConfigureEvent ce = {0};
				ce.type = ConfigureNotify;
				ce.event = ce.window = w;
				ce.x = wa.x, ce.y = wa.y, ce.width = ICON, ce.height = ICON;
				XSendEvent(dpy, w, False, StructureNotifyMask, (XEvent *)&ce);
			}
			return 1;
		}
		return 0;
	case PropertyNotify:
		if (e->xproperty.atom == atoms[XEMBED_INFO] && (i = find(e->xproperty.window)) >= 0) {
			int s = wants_shown(icons[i].w);
			if (s != icons[i].shown) {
				icons[i].shown = s;
				if (!s)
					XUnmapWindow(dpy, icons[i].w);
				relayout();
			}
			return 1;
		}
		return 0;
	case UnmapNotify:   /* (ours to show or hide: an icon hiding itself is handled through _XEMBED_INFO) */
		return ours(e->xunmap.event) && find(e->xunmap.window) >= 0;
	case SelectionClear:   /* another tray took over: hand the icons over */
		if (e->xselectionclear.selection == selection) {
			while (nicons)
				undock(nicons - 1, 1);
			XDestroyWindow(dpy, tray);
			XDestroyWindow(dpy, tail);
			tray = tail = None;
			return 1;
		}
		return 0;
	}
	return 0;
}

void tray_shutdown(void)
{
	while (nicons)
		undock(nicons - 1, 1);
	if (tray) {
		XDestroyWindow(dpy, tray);
		XDestroyWindow(dpy, tail);
		tray = tail = None;
	}
}
