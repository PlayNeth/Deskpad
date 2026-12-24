/* look X Y WIDTH HEIGHT SECONDS: a part of the screen looked at over and over; prints how many of its pixels were the
   windows' gray (#d4d0c8) at the most, how many of them that was at the beginning, and at the end */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d || argc != 6)
		return 1;
	int w = atoi(argv[3]), h = atoi(argv[4]), first = -1, most = 0, n = 0;
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	do {
		XImage *im = XGetImage(d, DefaultRootWindow(d), atoi(argv[1]), atoi(argv[2]), (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
		if (!im)
			return 1;
		n = 0;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				n += (XGetPixel(im, x, y) & 0xffffff) == 0xd4d0c8;
		XDestroyImage(im);
		first = first < 0 ? n : first;
		most = n > most ? n : most;
		clock_gettime(CLOCK_MONOTONIC, &b);
	} while ((double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9 < atof(argv[5]));
	printf("%d %d %d\n", most, first, n);
	XCloseDisplay(d);
	return 0;
}
