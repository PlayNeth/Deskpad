/* The monitors (monitors.h). */
#include "monitors.h"

#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>

#define MOST 16

int mon_read(Display *dpy, int sw, int sh, MonRect *m, int max)
{
	Window root = DefaultRootWindow(dpy), r;
	int said = 0, n = 0, x, y;
	unsigned w, h, border, depth;
	if (sw < 1 || sh < 1) {   /* (DisplayWidth and DisplayHeight stay as they were when the program began) */
		sw = DisplayWidth(dpy, DefaultScreen(dpy)), sh = DisplayHeight(dpy, DefaultScreen(dpy));
		if (XGetGeometry(dpy, root, &r, &x, &y, &w, &h, &border, &depth))
			sw = (int)w, sh = (int)h;
	}
	XRRMonitorInfo *mi = XRRGetMonitors(dpy, root, True, &said);
	for (int i = 0; mi && i < said && n < max; i++) {
		int x0 = mi[i].x > 0 ? mi[i].x : 0, y0 = mi[i].y > 0 ? mi[i].y : 0;
		int x1 = mi[i].x + mi[i].width < sw ? mi[i].x + mi[i].width : sw;
		int y1 = mi[i].y + mi[i].height < sh ? mi[i].y + mi[i].height : sh;
		if (x1 > x0 && y1 > y0)
			m[n++] = (MonRect){x0, y0, x1 - x0, y1 - y0, mi[i].primary};
	}
	if (mi)
		XRRFreeMonitors(mi);
	if (!n)
		m[n++] = (MonRect){0, 0, sw, sh, 1};
	return n;
}

MonRect mon_main(Display *dpy, int sw, int sh)
{
	MonRect m[MOST];
	int n = mon_read(dpy, sw, sh, m, MOST), at = 0;
	for (int i = 0; i < n; i++)
		if (m[i].primary)
			at = i;
	return m[at];
}

static int off(int v, int from, int len)   /* (how far outside: 0, inside) */
{
	return v < from ? from - v : v >= from + len ? v - (from + len) + 1 : 0;
}

MonRect mon_at(Display *dpy, int x, int y)
{
	MonRect m[MOST];
	int n = mon_read(dpy, 0, 0, m, MOST), at = 0;
	for (int i = 1; i < n; i++)
		if (off(x, m[i].x, m[i].w) + off(y, m[i].y, m[i].h) < off(x, m[at].x, m[at].w) + off(y, m[at].y, m[at].h))
			at = i;
	return m[at];
}

MonRect mon_pointer(Display *dpy)
{
	int x = 0, y = 0, wx, wy;
	unsigned mask;
	Window r, c;
	XQueryPointer(dpy, DefaultRootWindow(dpy), &r, &c, &x, &y, &wx, &wy, &mask);
	return mon_at(dpy, x, y);
}

MonRect mon_free(Display *dpy, int x, int y)
{
	MonRect m = mon_at(dpy, x, y), best = m;
	Atom type, areas = XInternAtom(dpy, "_GTK_WORKAREAS_D0", True);   /* (every desktop's are the same) */
	int fmt;
	unsigned long n = 0, after;
	unsigned char *data = NULL;
	if (areas && XGetWindowProperty(dpy, DefaultRootWindow(dpy), areas, 0, 4 * MOST, False, XA_CARDINAL, &type, &fmt, &n,
	                                &after, &data) == Success && data && fmt == 32)
		for (long *v = (long *)data; n >= 4; n -= 4, v += 4)
			if (v[0] >= m.x && v[1] >= m.y && v[0] + v[2] <= m.x + m.w && v[1] + v[3] <= m.y + m.h && v[2] > 0 && v[3] > 0) {
				best.x = (int)v[0], best.y = (int)v[1], best.w = (int)v[2], best.h = (int)v[3];
				break;
			}
	if (data)
		XFree(data);
	return best;
}
