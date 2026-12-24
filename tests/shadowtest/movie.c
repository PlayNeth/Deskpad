/* movie FPS [CHANGES]: a window at (150, 120), 700 x 500, of coloured bands that go down, drawn aside and copied at once,
   as a video is; so many times, then left as it is */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	static const unsigned long band[6] = {0xe0e0e0, 0xe04040, 0x40c040, 0x4060e0, 0xe0c040, 0xffffff};
	Display *d = XOpenDisplay(NULL);
	if (!d || argc < 2)
		return 1;
	long most = argc > 2 ? atol(argv[2]) : -1;
	XSizeHints h = {.flags = USPosition | USSize};
	Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 150, 120, 700, 500, 0, 0, 0xffffff);
	XSetWindowBackgroundPixmap(d, w, None);
	XSetNormalHints(d, w, &h);
	XStoreName(d, w, "movie");
	XSelectInput(d, w, ExposureMask);
	XMapWindow(d, w);
	Pixmap p = XCreatePixmap(d, w, 700, 500, (unsigned)DefaultDepth(d, DefaultScreen(d)));
	GC g = XCreateGC(d, p, 0, NULL);
	XSetGraphicsExposures(d, g, False);
	for (long n = 0, done = 0;; done++) {
		if (most < 0 || done < most) {
			for (long i = -1; i < 18; i++) {
				XSetForeground(d, g, band[(i + 600000 - n / 30) % 6]);
				XFillRectangle(d, p, g, 0, (int)(i * 30 + n % 30), 700, 30);
			}
			n += 3;
			XCopyArea(d, p, w, g, 0, 0, 700, 500, 0, 0);
		}
		XSync(d, False);
		usleep((useconds_t)(1e6 / atof(argv[1])));
		while (XPending(d)) {   /* (what's been over it drawn again, as programs do) */
			XEvent e;
			XNextEvent(d, &e);
			if (e.type == Expose)
				XCopyArea(d, p, w, g, e.xexpose.x, e.xexpose.y, (unsigned)e.xexpose.width, (unsigned)e.xexpose.height, e.xexpose.x, e.xexpose.y);
		}
	}
}
