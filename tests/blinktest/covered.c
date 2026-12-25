/* covered WINDOW SECONDS: how many times something came over any of the window meanwhile, printed */
#include <X11/Xlib.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d || argc < 3)
		return 1;
	XSelectInput(d, (Window)strtoul(argv[1], NULL, 0), VisibilityChangeMask);
	XSync(d, False);
	double end = now() + atof(argv[2]);
	int n = 0;
	while (now() < end) {
		while (XPending(d)) {
			XEvent e;
			XNextEvent(d, &e);
			n += e.type == VisibilityNotify && e.xvisibility.state != VisibilityUnobscured;
		}
		struct pollfd p = {ConnectionNumber(d), POLLIN, 0};
		poll(&p, 1, 50);
	}
	printf("%d\n", n);
	return 0;
}
