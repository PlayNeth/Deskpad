/* Where windows go: the monitors (RandR), the outline that shows where a dragged window will snap, and each
 * program's last place, remembered (~/.config/deskpad/places.conf: [places] KEY = x y w h maximized). */
#include "deskpad.h"
#include "monitors.h"

#include <X11/extensions/shape.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- the monitors ---------- */

#define MAX_MONS 16
static MonRect mons[MAX_MONS];
static int nmons, main_mon;   /* (main_mon: the one the taskbar is on) */

static int same_place(const MonRect *a, const MonRect *b)
{
	return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h;
}

/* as they are now; 1 when that isn't as they were */
int monitors_update(void)
{
	MonRect was[MAX_MONS], main_is;
	int nwas = nmons, main_was = main_mon, at = 0;
	memcpy(was, mons, sizeof was);
	memset(mons, 0, sizeof mons);
	nmons = mon_read(dpy, sw, sh, mons, MAX_MONS);
	for (int i = nmons - 1; i >= 0; i--)   /* (none said to be the main one: the first the server lists) */
		if (mons[i].primary)
			at = i;
	main_is = mons[at];
	for (int i = 0; i < nmons; i++)   /* (mirrored, two that show the same are one) */
		for (int k = i + 1; k < nmons; k++)
			if (same_place(&mons[i], &mons[k]))
				mons[k--] = mons[--nmons];
	/* (left to right, then top to bottom: the order Super+Shift+arrows goes in) */
	for (int i = 1; i < nmons; i++)
		for (int k = i; k > 0 && (mons[k].x < mons[k - 1].x || (mons[k].x == mons[k - 1].x && mons[k].y < mons[k - 1].y));
		     k--) {
			MonRect t = mons[k];
			mons[k] = mons[k - 1], mons[k - 1] = t;
		}
	for (main_mon = nmons - 1; main_mon > 0 && !same_place(&mons[main_mon], &main_is); main_mon--)
		;
	return nmons != nwas || main_mon != main_was || memcmp(was, mons, sizeof was) != 0;
}

/* the monitor the taskbar is on: the main one, as Display Settings has it */
const MonRect *taskbar_mon(void)
{
	return &mons[main_mon];
}

int taskbar_mon_index(void)
{
	return main_mon;
}

int monitor_count(void)
{
	return nmons;
}

/* the monitor a point is on, else the nearest */
int monitor_at(int x, int y)
{
	int best = 0;
	long bd = -1;
	for (int i = 0; i < nmons; i++) {
		int dx = x < mons[i].x ? mons[i].x - x : x >= mons[i].x + mons[i].w ? x - (mons[i].x + mons[i].w - 1) : 0;
		int dy = y < mons[i].y ? mons[i].y - y : y >= mons[i].y + mons[i].h ? y - (mons[i].y + mons[i].h - 1) : 0;
		long d = (long)dx * dx + (long)dy * dy;
		if (bd < 0 || d < bd)
			bd = d, best = i;
	}
	return best;
}

int monitor_of(const Client *c)   /* (its middle's) */
{
	return monitor_at(c->x + c->w / 2, c->y + c->h / 2);
}

void monitor_rect(int m, int *x, int *y, int *w, int *h)
{
	if (m < 0 || m >= nmons)
		m = 0;
	*x = mons[m].x, *y = mons[m].y, *w = mons[m].w, *h = mons[m].h;
}

/* what's free of it for windows: the strip of the taskbar that's on it left out, when that's kept on top of them */
void monitor_area(int m, int *x, int *y, int *w, int *h)
{
	if (m < 0 || m >= nmons)
		m = 0;
	monitor_rect(m, x, y, w, h);
	int edge = settings.tb_edge;
	if (!settings.always_on_top)
		return;
	if (m != main_mon) {   /* (the other monitors' have the top or the bottom, and don't hide) */
		if (!settings.multi_monitor)
			return;
		edge = edge == EDGE_TOP ? EDGE_TOP : EDGE_BOTTOM;
	} else if (settings.auto_hide)
		return;
	if (edge == EDGE_LEFT || edge == EDGE_RIGHT) {
		*w -= TASKBAR_SIDE_W;
		if (edge == EDGE_LEFT)
			*x += TASKBAR_SIDE_W;
	} else {
		*h -= TASKBAR_H;
		if (edge == EDGE_TOP)
			*y += TASKBAR_H;
	}
}

/* what's free around a place on the screen: all there is of the monitors it's on (of the nearest, on none) */
void area_around(int x, int y, int w, int h, int *ax, int *ay, int *aw, int *ah)
{
	monitor_area(monitor_at(x + w / 2, y + h / 2), ax, ay, aw, ah);
	int x0 = *ax, y0 = *ay, x1 = x0 + *aw, y1 = y0 + *ah;
	for (int i = 0; i < nmons; i++)
		if (x < mons[i].x + mons[i].w && x + w > mons[i].x && y < mons[i].y + mons[i].h && y + h > mons[i].y) {
			int mx, my, mw, mh;
			monitor_area(i, &mx, &my, &mw, &mh);
			x0 = mx < x0 ? mx : x0, y0 = my < y0 ? my : y0;
			x1 = mx + mw > x1 ? mx + mw : x1, y1 = my + mh > y1 ? my + mh : y1;
		}
	*ax = x0, *ay = y0, *aw = x1 - x0, *ah = y1 - y0;
}

/* ---------- the snap outline ---------- */

void snap_rect(int side, int m, int *x, int *y, int *w, int *h)
{
	monitor_area(m, x, y, w, h);
	int hw = *w / 2, hh = *h / 2;
	int top = side == SNAP_TL || side == SNAP_TR, bottom = side == SNAP_BL || side == SNAP_BR;
	if (side == SNAP_LEFT || side == SNAP_TL || side == SNAP_BL)
		*w = hw;
	else if (side == SNAP_RIGHT || side == SNAP_TR || side == SNAP_BR)
		*x += hw, *w -= hw;
	if (top)
		*h = hh;
	else if (bottom)
		*y += hh, *h -= hh;
}

static Window outline;

/* an outline (the frame the window would have) where a dragged window will go; w = 0: none */
void snap_outline(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) {
		if (outline)
			XUnmapWindow(dpy, outline);
		return;
	}
	if (!outline) {
		XSetWindowAttributes a = {.override_redirect = True, .background_pixel = pixel(C_SELECT),
		                          .save_under = True};
		outline = XCreateWindow(dpy, root, x, y, (unsigned)w, (unsigned)h, 0, CopyFromParent, InputOutput,
		                        CopyFromParent, CWOverrideRedirect | CWBackPixel | CWSaveUnder, &a);
	}
	XMoveResizeWindow(dpy, outline, x, y, (unsigned)w, (unsigned)h);
	/* (a ring 4 pixels thick: what's under it shows through the middle) */
	XRectangle ring[4] = {{0, 0, (unsigned short)w, 4}, {0, (short)(h - 4), (unsigned short)w, 4},
	                      {0, 0, 4, (unsigned short)h}, {(short)(w - 4), 0, 4, (unsigned short)h}};
	XShapeCombineRectangles(dpy, outline, ShapeBounding, 0, 0, ring, 4, ShapeSet, Unsorted);
	XMapRaised(dpy, outline);
}

/* ---------- each program's last place ---------- */

static void places_path(char *out, size_t n)
{
	config_path(out, n, "places.conf");
}

/* the key a program's place is kept under: its WM_CLASS, class and name (Deskpad's own programs share a class),
   nothing in it the file's format reads. Dialogs and other windows for a window: none. */
void place_key_init(Client *c)
{
	free(c->place_key);
	c->place_key = NULL;
	XClassHint ch = {0};
	if (c->dialog || c->transient_for || !XGetClassHint(dpy, c->win, &ch))
		return;
	char key[300];
	snprintf(key, sizeof key, "%.140s.%.140s", ch.res_class ? ch.res_class : "", ch.res_name ? ch.res_name : "");
	XFree(ch.res_name);
	XFree(ch.res_class);
	for (char *p = key; *p; p++)
		if (strchr("=[]# \t\r\n;", *p))
			*p = '_';
	if (strcmp(key, "."))
		c->place_key = strdup(key);
}

/* a main window closing: where it was (its normal place, when maximized or snapped), and whether maximized */
void place_save(const Client *c)
{
	char path[1024], v[64];
	if (!settings.remember_places || !c->place_key)
		return;
	int out = c->maximized || c->snapped || c->fullscreen;
	snprintf(v, sizeof v, "%d %d %d %d %d", out ? c->sx : c->x, out ? c->sy : c->y, out ? c->sw : c->w,
	         out ? c->sh : c->h, c->maximized);
	places_path(path, sizeof path);
	Config *cf = config_load(path);
	config_set(cf, "places", c->place_key, v);
	config_save(cf, path);
	config_free(cf);
}

/* a new main window: where its program's last one was, when no other of its windows is open (a second one
   cascades as before) and it didn't ask for a place of its own (USPosition: -geometry). 1: put there */
int place_restore(Client *c, int user_placed, int *maximize)
{
	char path[1024];
	*maximize = 0;
	if (!settings.remember_places || user_placed || !c->place_key)
		return 0;
	for (const Client *o = clients; o; o = o->next)
		if (o != c && o->place_key && !strcmp(o->place_key, c->place_key))
			return 0;
	places_path(path, sizeof path);
	Config *cf = config_load(path);
	int x, y, w, h, max = 0, n = sscanf(config_get(cf, "places", c->place_key, ""), "%d %d %d %d %d", &x, &y, &w, &h, &max);
	config_free(cf);
	if (n < 4 || w < 1 || h < 1)
		return 0;
	int fixed = client_fixed_size(c);
	if (!fixed) {   /* (a window of one size keeps it) */
		client_constrain(c, &w, &h);
		c->w = w, c->h = h;
	}
	c->x = x, c->y = y;
	*maximize = max == 1 && !fixed;
	return 1;
}
