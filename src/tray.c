/* The system tray (freedesktop System Tray protocol, over XEmbed): apps' status icons, 16x16, in the
 * notification area beside the clock. Apps that speak only StatusNotifierItem (D-Bus) fall back to this
 * when no D-Bus tray is around, which is the case in a Deskpad session.
 * Deskpad's own icons keep their places, as Windows' did: from the clock outwards the volume, the network, the
 * battery, Bluetooth, updates and Keep Awake (whichever are there); other programs' icons come after them, in the order
 * they arrived.
 * The Action Center's sits apart, past the clock, as Windows 10's does. (Left to right, outwards is leftwards; in a
 * mirrored bar, rightwards, the whole area mirrored with the bar.)
 * Icons named in [tray] hidden (Taskbar and Start Menu > Customize...) are tucked behind an arrow at the area's start:
 * a click on it shows them in a little panel above, with Customize... at its foot (as Windows XP and 7 had it). */
#include "deskpad.h"
#include "util.h"

#include <X11/Xatom.h>
#include <stdio.h>
#include <string.h>

#define L_ICON 16
#define L_STEP 20             /* an icon and its spacing, as in Windows (logical, as the taskbar's drawn) */
#define ICON wm_px(L_ICON)    /* (the icons' own windows: the screen's pixels) */
#define STEP wm_px(L_STEP)
#define MAX_ICONS 64

#define SYSTEM_TRAY_REQUEST_DOCK 0
#define XEMBED_EMBEDDED_NOTIFY 0
#define XEMBED_MAPPED 1       /* in _XEMBED_INFO's flags: the icon wants to be shown */

typedef struct { Window w; int shown, rank, hidden; char name[64]; } Icon;

#define RANK_OTHER 100

/* where an icon goes: Deskpad's own by their WM_CLASS names (the nearer the clock, the lower), others before them */
static int rank_of(Window w, char *name, size_t n)
{
	static const char *const own[] = {"deskpad-actioncenter", "deskpad-volume", "deskpad-network", "deskpad-battery",
	                                  "deskpad-bluetooth", "deskpad-updates", "deskpad-awake"};
	XClassHint ch = {0};
	int rank = RANK_OTHER;
	name[0] = 0;
	if (XGetClassHint(dpy, w, &ch)) {
		for (int i = 0; i < (int)(sizeof own / sizeof *own); i++)
			if (ch.res_name && !strcmp(ch.res_name, own[i]))
				rank = i;
		snprintf(name, n, "%s", ch.res_name ? ch.res_name : ch.res_class ? ch.res_class : "");
		XFree(ch.res_name);
		XFree(ch.res_class);
	}
	return rank;
}

/* named in [tray] hidden (the Action Center's never is) */
static int hidden_name(const char *name, int rank)
{
	if (rank == 0 || !*name)
		return 0;
	size_t l = strlen(name);
	for (const char *p = settings.tray_hidden; (p = strstr(p, name)); p += l)
		if ((p == settings.tray_hidden || p[-1] == ',') && (p[l] == ',' || !p[l]))
			return 1;
	return 0;
}

#define ARROW_W 14            /* the arrow before the icons, when some are hidden */
#define CELL 24               /* an icon's place in the hidden ones' panel */

static Window tray;           /* a child of the taskbar; the icons are its children */
static Window arrow;          /* the arrow (a child of the taskbar too) */
static Window panel;          /* the hidden icons, shown: over the taskbar, its own window */
static Surface panel_buf;
static int panel_w, panel_h, link_y;
static long panel_left;       /* (when the pointer left it: it closes a while after) */
static Window tail;           /* the same, after the clock: the Action Center's icon (rank 0) */
static Atom selection;
static Icon icons[MAX_ICONS];
static int nicons;
static int placed_x = -1, placed_y = -1, placed_tx = -1, dirty = 1;   /* (the taskbar redraws often: move icons only on change) */

static int ours(Window parent)
{
	return parent && (parent == tray || parent == tail || parent == panel);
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
		n += icons[i].shown && !icons[i].hidden && (icons[i].rank == 0) == in_tail;
	return n * L_STEP;   /* (logical: the taskbar lays it out) */
}

static int nhidden(void)
{
	int n = 0;
	for (int i = 0; i < nicons; i++)
		n += icons[i].shown && icons[i].hidden;
	return n;
}

int tray_width(void)
{
	return shown_width(0) + (nhidden() ? ARROW_W : 0);
}

/* the icons there are, for Taskbar and Start Menu's Customize... (_DESKPAD_TRAY_ICONS on the root: a name a line) */
static void publish(void)
{
	char list[4096];
	size_t o = 0;
	list[0] = 0;
	for (int i = 0; i < nicons; i++)
		if (icons[i].rank != 0 && *icons[i].name && o + strlen(icons[i].name) + 2 < sizeof list)
			o += (size_t)snprintf(list + o, sizeof list - o, "%s\n", icons[i].name);
	XChangeProperty(dpy, root, XInternAtom(dpy, "_DESKPAD_TRAY_ICONS", False), atoms[UTF8_STRING], 8, PropModeReplace,
	                (unsigned char *)list, (int)o);
}

int tray_tail_width(void)
{
	return shown_width(1);
}

/* where a part of the notification area lies on the bar, x and w logical as the taskbar lays it out: right to left,
   as far from the right as it's laid out from the left (the icons are windows of their own, not drawn, so they're
   placed where the taskbar's flip puts their place) */
static int bar_x(int x, int w)
{
	return wm_rtl ? taskbar_mon()->w - wm_px(x + w) : wm_px(x);
}

/* one window's shown icons at (x, y) bar-relative, in the array's order (see dock): left to right, or right to left
   when the bar is mirrored */
static void place(Window parent, int in_tail, int x, int y)
{
	int w = shown_width(in_tail);
	if (!w) {
		XUnmapWindow(dpy, parent);
		return;
	}
	XMoveResizeWindow(dpy, parent, bar_x(x, w), wm_px(y), (unsigned)wm_px(w), (unsigned)ICON);
	int n = w / L_STEP;
	int k = 0;
	for (int i = 0; i < nicons; i++) {
		if (!icons[i].shown || (icons[i].rank == 0) != in_tail)
			continue;
		if (icons[i].hidden) {   /* (behind the arrow; in the panel while it's open) */
			if (!panel)
				XUnmapWindow(dpy, icons[i].w);
			continue;
		}
		XMoveResizeWindow(dpy, icons[i].w, (wm_rtl ? n - 1 - k : k) * STEP + (STEP - ICON) / 2, 0, (unsigned)ICON,
		                  (unsigned)ICON);
		XMapWindow(dpy, icons[i].w);
		k++;
	}
	XMapWindow(dpy, parent);
}

/* a bar down the side has no notification area (right to left, its windows would land on the bar's buttons) */
void tray_hide(void)
{
	XUnmapWindow(dpy, tray);
	XUnmapWindow(dpy, tail);
	if (arrow)
		XUnmapWindow(dpy, arrow);
	dirty = 1;   /* (placed again, all of it, when it's back) */
}

/* the icons from (x, y), the Action Center's from (tx, y); bar-relative */
void tray_place(int x, int y, int tx)
{
	if (!tray || (!dirty && x == placed_x && y == placed_y && tx == placed_tx))
		return;
	dirty = 0;
	placed_x = x, placed_y = y, placed_tx = tx;
	if (nhidden() && arrow) {
		XMoveResizeWindow(dpy, arrow, bar_x(x - 2, ARROW_W), wm_px(y - 1), (unsigned)wm_px(ARROW_W), (unsigned)wm_px(L_ICON + 2));
		XMapWindow(dpy, arrow);
		XClearArea(dpy, arrow, 0, 0, 0, 0, True);
		x += ARROW_W;
	} else if (arrow)
		XUnmapWindow(dpy, arrow);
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
	char name[64];
	int rank = rank_of(w, name, sizeof name);
	Window parent = rank == 0 ? tail : tray;
	XReparentWindow(dpy, w, parent, 0, 0);
	XResizeWindow(dpy, w, (unsigned)ICON, (unsigned)ICON);
	/* (left to right: the higher ranks first; among the same rank, the newest last) */
	int at = nicons;
	while (at > 0 && icons[at - 1].rank < rank)
		at--;
	memmove(icons + at + 1, icons + at, (size_t)(nicons - at) * sizeof *icons);
	icons[at] = (Icon){w, wants_shown(w), rank, hidden_name(name, rank), ""};
	snprintf(icons[at].name, sizeof icons[at].name, "%s", name);
	nicons++;
	publish();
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

static void panel_close(void);

static void undock(int i, int give_back)
{
	Window w = icons[i].w;
	if (panel)
		panel_close();
	memmove(icons + i, icons + i + 1, (size_t)(nicons - i - 1) * sizeof *icons);
	nicons--;
	publish();
	if (give_back) {   /* (still alive: back to the root, hidden, for the next tray) */
		XSelectInput(dpy, w, NoEventMask);
		XUnmapWindow(dpy, w);
		XReparentWindow(dpy, w, root, 0, 0);
		XRemoveFromSaveSet(dpy, w);
	}
	relayout();
}

/* ---- the hidden icons' panel ---- */

static void draw_arrow(void)
{
	XWindowAttributes wa;
	if (!arrow || !XGetWindowAttributes(dpy, arrow, &wa))
		return;
	draw_at(0, 0, wm_pct);   /* (logical: the text size's) */
	int w = wm_lg(wa.width), h = wm_lg(wa.height);
	fill(arrow, 0, 0, w, h, C_FACE);
	if (panel)
		bevel(arrow, 0, 0, w, h, BEVEL_PRESSED);
	int cx = w / 2 + (panel ? 1 : 0), cy = h / 2 - 1 + (panel ? 1 : 0);
	for (int k = 0; k < 4; k++)   /* (a small triangle pointing up) */
		line(arrow, cx - k, cy - 1 + k, cx + k, cy - 1 + k, C_TEXT);
	draw_at_end();
}

static void draw_panel(void)
{
	if (!panel)
		return;
	draw_at(0, 0, wm_pct);   /* (logical: the text size's) */
	surface_ensure(&panel_buf, panel_w, panel_h);
	panel_buf.mirror = wm_rtl;
	fill(panel_buf.pm, 0, 0, panel_w, panel_h, C_FACE);
	bevel(panel_buf.pm, 0, 0, panel_w, panel_h, BEVEL_WINDOW);
	line(panel_buf.pm, 6, link_y - 6, panel_w - 7, link_y - 6, C_SHADOW);
	line(panel_buf.pm, 6, link_y - 5, panel_w - 7, link_y - 5, C_HILIGHT);
	const char *t = _("Customize...");
	int base = link_y + font_ascent(font);
	font_draw(font, &panel_buf, 8, base, C_ACTIVE1, t, -1);
	fill(panel_buf.pm, 8, base + 2, font_width(font, t, -1), 1, C_ACTIVE1);
	draw_at_end();
	wm_present(&panel_buf, panel, wm_px(panel_w), wm_px(panel_h));
}

static void panel_close(void)
{
	if (!panel)
		return;
	for (int i = 0; i < nicons; i++)   /* (back where they belong, out of sight) */
		if (icons[i].hidden) {
			XUnmapWindow(dpy, icons[i].w);
			XReparentWindow(dpy, icons[i].w, tray, 0, 0);
		}
	XDestroyWindow(dpy, panel);
	panel = None;
	surface_free(&panel_buf);
	draw_arrow();
	dirty = 1;
	taskbar_draw();
}

static void panel_open(void)
{
	int n = nhidden();
	if (!n || panel)
		return;
	int cols = n < 4 ? n : 4, rows = (n + cols - 1) / cols, lw = font_width(font, _("Customize..."), -1) + 16;   /* (all logical) */
	panel_w = 6 + cols * CELL + 6;
	if (panel_w < lw)
		panel_w = lw;
	link_y = 6 + rows * CELL + 10;
	panel_h = link_y + font_height(font) + 8;
	Window child;
	int ax = 0, ay = 0;
	XTranslateCoordinates(dpy, arrow, root, 0, 0, &ax, &ay, &child);
	int pw = wm_px(panel_w), ph = wm_px(panel_h);   /* (its window: the screen's pixels) */
	int x = ax + wm_px(ARROW_W) / 2 - pw / 2, y = settings.tb_edge == EDGE_TOP ? ay + ICON + wm_px(8) : ay - ph - wm_px(6);
	const MonRect *m = taskbar_mon();
	if (x + pw > m->x + m->w)
		x = m->x + m->w - pw;
	if (x < m->x)
		x = m->x;
	XSetWindowAttributes a = {0};
	a.override_redirect = True;
	a.background_pixel = pixel(C_FACE);
	a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | SubstructureNotifyMask | SubstructureRedirectMask;
	panel = XCreateWindow(dpy, root, x, y, (unsigned)pw, (unsigned)ph, 0, CopyFromParent, InputOutput,
	                      CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
	int k = 0;
	for (int i = 0; i < nicons; i++)
		if (icons[i].shown && icons[i].hidden) {
			int lx = 6 + (k % cols) * CELL + (CELL - L_ICON) / 2;   /* (right to left, from the right, as it's drawn) */
			int cx = wm_rtl ? pw - wm_px(lx + L_ICON) : wm_px(lx), cy = wm_px(6 + (k / cols) * CELL + (CELL - L_ICON) / 2);
			XReparentWindow(dpy, icons[i].w, panel, cx, cy);
			XMapWindow(dpy, icons[i].w);
			k++;
		}
	XMapRaised(dpy, panel);
	panel_left = 0;
	draw_arrow();
	draw_panel();
}

int tray_tick(void)
{
	if (!panel)
		return -1;
	Window r, c;
	int rx, ry, wx, wy;
	unsigned mask;
	XWindowAttributes pa;
	int inside = 0;
	if (XQueryPointer(dpy, root, &r, &c, &rx, &ry, &wx, &wy, &mask) && XGetWindowAttributes(dpy, panel, &pa))
		inside = rx >= pa.x - 8 && rx < pa.x + pa.width + 8 && ry >= pa.y - 8 && ry < pa.y + pa.height + 30;
	if (inside)
		panel_left = 0;
	else if (!panel_left)
		panel_left = now_ms();
	else if (now_ms() - panel_left > 1500) {   /* (gone away from it: it goes) */
		panel_close();
		return -1;
	}
	return 200;
}

void tray_icons_changed(void)
{
	for (int i = 0; i < nicons; i++)
		client_icons_changed(icons[i].w);
}

void tray_reload(void)
{
	if (panel)
		panel_close();
	for (int i = 0; i < nicons; i++)
		icons[i].hidden = hidden_name(icons[i].name, icons[i].rank);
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
	XSetWindowAttributes aa = {0};
	aa.background_pixel = pixel(C_FACE);
	aa.event_mask = ExposureMask | ButtonPressMask;
	arrow = XCreateWindow(dpy, taskbar_window(), 0, 0, (unsigned)wm_px(ARROW_W), (unsigned)ICON, 0, CopyFromParent, InputOutput, CopyFromParent,
	                      CWBackPixel | CWEventMask, &aa);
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
	if (e->type == Expose && arrow && e->xexpose.window == arrow) {
		if (!e->xexpose.count)
			draw_arrow();
		return 1;
	}
	if (e->type == Expose && panel && e->xexpose.window == panel) {
		if (!e->xexpose.count)
			draw_panel();
		return 1;
	}
	if (e->type == ButtonPress && arrow && e->xbutton.window == arrow) {
		if (e->xbutton.button != Button1)
			return 1;
		if (panel)
			panel_close();
		else
			panel_open();
		return 1;
	}
	if ((e->type == ButtonPress || e->type == ButtonRelease) && panel && e->xbutton.window == panel) {
		if (e->type == ButtonRelease && e->xbutton.button == Button1 && e->xbutton.y >= wm_px(link_y - 4)) {   /* Customize... */
			panel_close();
			spawn("exec deskpad-control tray");
		}
		return 1;
	}
	switch (e->type) {
	case ClientMessage:
		if (e->xclient.window == tray && e->xclient.message_type == atoms[NET_SYSTEM_TRAY_OPCODE]) {
			if (e->xclient.data.l[1] == SYSTEM_TRAY_REQUEST_DOCK)
				dock((Window)e->xclient.data.l[2]);
			return 1;   /* (balloon messages: not shown yet) */
		}
		return 0;
	case DestroyNotify:
		if ((i = find(e->xdestroywindow.window)) >= 0) {   /* (or it went as it was being taken in: the root says so) */
			undock(i, 0);
			return 1;
		}
		return 0;
	case ReparentNotify:   /* taken out by its app (or another tray) */
		if (ours(e->xreparent.event) && e->xreparent.parent != e->xreparent.event && !ours(e->xreparent.parent) &&
		    (i = find(e->xreparent.window)) >= 0) {
			memmove(icons + i, icons + i + 1, (size_t)(nicons - i - 1) * sizeof *icons);
			nicons--;
			publish();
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
