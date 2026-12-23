/* Where windows go: the monitors (RandR), the outline that shows where a dragged window will snap, and each
 * program's last place, remembered (~/.config/deskpad/places.conf: [places] KEY = x y w h maximized). */
#include "deskpad.h"

#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- the monitors ---------- */

#define MAX_MONS 16
typedef struct { int x, y, w, h; } Mon;
static Mon mons[MAX_MONS];
static int nmons;

void monitors_update(void)
{
	int n = 0;
	XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
	nmons = 0;
	for (int i = 0; m && i < n && nmons < MAX_MONS; i++) {
		/* (only what's on the screen of it: a server can say a monitor is larger than its screen, as XLibre's Xvfb
		   does, and a maximized window would be as large) */
		int x0 = m[i].x > 0 ? m[i].x : 0, y0 = m[i].y > 0 ? m[i].y : 0;
		int x1 = m[i].x + m[i].width < sw ? m[i].x + m[i].width : sw, y1 = m[i].y + m[i].height < sh ? m[i].y + m[i].height : sh;
		if (x1 > x0 && y1 > y0) {
			mons[nmons].x = x0, mons[nmons].y = y0, mons[nmons].w = x1 - x0, mons[nmons].h = y1 - y0;
			nmons++;
		}
	}
	if (m)
		XRRFreeMonitors(m);
	if (!nmons)   /* (no RandR monitors: the screen is one) */
		mons[0].x = mons[0].y = 0, mons[0].w = sw, mons[0].h = sh, nmons = 1;
	/* (left to right, then top to bottom: the order Super+Shift+arrows goes in) */
	for (int i = 1; i < nmons; i++)
		for (int k = i; k > 0 && (mons[k].x < mons[k - 1].x || (mons[k].x == mons[k - 1].x && mons[k].y < mons[k - 1].y));
		     k--) {
			Mon t = mons[k];
			mons[k] = mons[k - 1], mons[k - 1] = t;
		}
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

/* its part of the work area (the taskbar's strip off it) */
void monitor_area(int m, int *x, int *y, int *w, int *h)
{
	int ax, ay, aw, ah, mx, my, mw, mh;
	workarea(&ax, &ay, &aw, &ah);
	monitor_rect(m, &mx, &my, &mw, &mh);
	int x0 = mx > ax ? mx : ax, y0 = my > ay ? my : ay;
	int x1 = mx + mw < ax + aw ? mx + mw : ax + aw, y1 = my + mh < ay + ah ? my + mh : ay + ah;
	if (x1 <= x0 || y1 <= y0)   /* (a monitor outside the work area: all of it) */
		x0 = mx, y0 = my, x1 = mx + mw, y1 = my + mh;
	*x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
}

/* ---------- the snap outline ---------- */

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
		if (strchr("=[]# \t;", *p))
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
	int fixed = c->maxw && c->maxw == c->minw && c->maxh == c->minh;
	if (!fixed) {   /* (a window of one size keeps it) */
		client_constrain(c, &w, &h);
		c->w = w, c->h = h;
	}
	c->x = x, c->y = y;
	*maximize = max == 1 && !fixed;
	return 1;
}
