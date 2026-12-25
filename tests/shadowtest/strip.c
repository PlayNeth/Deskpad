/* strip SECONDS: waits for a menu to come up, and watches the pixels beside it and below it: how many times its shadow has
   changed from half a second after it came (it's fading in till then), how dark it is at the end (0 to 255, right and below),
   and how many looks that was. "none" when no menu came.
   strip caret X Y W H: that part of the screen for two seconds: how many times it changed, and the size of what did */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static long us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000L + t.tv_nsec / 1000;
}
static int gone(Display *d, XErrorEvent *e) { (void)d, (void)e; return 0; }
static XImage *part(Display *d, int x, int y, int w, int h) { return XGetImage(d, DefaultRootWindow(d), x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap); }
static int green(XImage *i, int x, int y) { return (int)(XGetPixel(i, x, y) >> 8 & 255); }

static int caret(Display *d, int x, int y, int w, int h)
{
	XImage *was = part(d, x, y, w, h);
	int n = 0, x0 = w, y0 = h, x1 = 0, y1 = 0;
	for (long t = us(); was && us() - t < 2000000; usleep(15000)) {
		XImage *now = part(d, x, y, w, h);
		int diff = 0;
		for (int j = 0; now && j < h; j++)
			for (int i = 0; i < w; i++)
				if (XGetPixel(now, i, j) != XGetPixel(was, i, j))
					diff = 1, x0 = i < x0 ? i : x0, y0 = j < y0 ? j : y0, x1 = i >= x1 ? i + 1 : x1, y1 = j >= y1 ? j + 1 : y1;
		n += diff;
		XDestroyImage(was), was = now;
	}
	printf("%d %d %d\n", n, n ? x1 - x0 : 0, n ? y1 - y0 : 0);
	return 0;
}

int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d || argc < 2)
		return 1;
	XSetErrorHandler(gone);
	if (!strcmp(argv[1], "caret") && argc > 5)
		return caret(d, atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), atoi(argv[5]));
	Window root = DefaultRootWindow(d), r, p, *k, menu = None;
	XWindowAttributes a;
	unsigned n;
	for (long t = us(); !menu && us() - t < 8000000; usleep(300))
		if (XQueryTree(d, root, &r, &p, &k, &n)) {
			for (int i = (int)n - 1; i >= 0 && i > (int)n - 4 && !menu; i--)
				if (XGetWindowAttributes(d, k[i], &a) && a.override_redirect && a.map_state == IsViewable && a.class == InputOutput && a.width > 60 && a.height > 60 && a.width < 600 && a.height < 600)
					menu = k[i];
			if (k)
				XFree(k);
		}
	if (!menu) {
		printf("none\n");
		return 0;
	}
	int h = a.height - 10, w = a.width - 10, changes = 0, looks = 0, dark[2] = {0, 0};
	unsigned long was[2] = {0, 0};
	usleep(500000);
	for (long t = us(); us() - t < atof(argv[1]) * 1e6; looks++) {
		XImage *i = part(d, a.x + a.width, a.y + 5, 7, h), *b = part(d, a.x + 5, a.y + a.height, w, 7);
		unsigned long s[2] = {0, 0};
		long k0 = 0, k1 = 0;
		if (!i || !b)
			break;
		for (int y = 0; y < h; y++)
			s[0] = s[0] * 31 + (XGetPixel(i, 0, y) & 0xffffff), k0 += green(i, 6, y) - green(i, 0, y);
		for (int x = 0; x < w; x++)
			s[1] = s[1] * 31 + (XGetPixel(b, x, 0) & 0xffffff), k1 += green(b, x, 6) - green(b, x, 0);
		changes += looks && (s[0] != was[0] || s[1] != was[1]);
		was[0] = s[0], was[1] = s[1], dark[0] = (int)(k0 / h), dark[1] = (int)(k1 / w);
		XDestroyImage(i), XDestroyImage(b);
	}
	printf("%d %d %d %d\n", changes, dark[0], dark[1], looks);
	return 0;
}
