/* shade Y HEIGHT SECONDS: the shadow at the right of a menu that's over movie.c's window, looked at over and over: each of
   its rows against the same row past it. Prints, of 1000 looks, how many had what's there now, darkened as it should
   be; how many no shadow; how many something else (what was there before, or darkened twice). With "turns" after them: how many
   times it came and went instead, a frame without it now and then left out */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d || argc < 4)
		return 1;
	int y = atoi(argv[1]), h = atoi(argv[2]), x = 0, good = 0, bare = 0, looks = 0, there = 0, same = 0, was = 0, came = 0, went = 0;
	XImage *im = XGetImage(d, DefaultRootWindow(d), 0, y, 840, (unsigned)h, AllPlanes, ZPixmap);
	for (int tries = 0; argc > 4 && im && tries < 400; tries++) {   /* (the menu's still to come: the first look that has its edge) */
		int found = 0;
		for (int c = 839; c > 150 && !found; c--) {
			int k = 0;
			while (k < h && (XGetPixel(im, c, k) & 0xffffff) == 0x404040)
				k++;
			found = k == h;
		}
		if (found)
			break;
		XDestroyImage(im);
		nanosleep(&(struct timespec){0, 5000000}, NULL);
		im = XGetImage(d, DefaultRootWindow(d), 0, y, 840, (unsigned)h, AllPlanes, ZPixmap);
	}
	for (int c = 839; im && c > 150 && !x; c--) {   /* (the menu's dark edge: the same all the way down) */
		int k = 0;
		while (k < h && (XGetPixel(im, c, k) & 0xffffff) == 0x404040)
			k++;
		x = k == h ? c + 1 : 0;
	}
	if (!x) {
		printf(argc > 4 ? "-1 -1\n" : "0 0 1000\n");
		return 0;
	}
	XDestroyImage(im);
	struct timespec a, b, rest = {0, 700000};
	clock_gettime(CLOCK_MONOTONIC, &a);
	do {
		im = XGetImage(d, DefaultRootWindow(d), x, y, 12, (unsigned)h, AllPlanes, ZPixmap);
		int g = 0, n = 0;
		for (int k = 0; im && k < h; k++) {
			unsigned long p = XGetPixel(im, 0, k), q = XGetPixel(im, 9, k);
			int as = 1;
			for (int s = 0; s < 24; s += 8)
				as &= abs((int)(p >> s & 255) - (int)((double)(q >> s & 255) * (1 - 0x5000 / 65535.0) + 0.5)) <= 3;
			g += as, n += !as && p == q;
		}
		if (im)
			XDestroyImage(im);
		looks++, good += g == h, bare += n == h;
		if (g == h || n == h) {   /* (so for ten looks: it's come, or gone) */
			same = (g == h) == was ? same + 1 : 1, was = g == h;
			if (same == 10 && was != there)
				there = was, was ? came++ : went++;
		}
		nanosleep(&rest, NULL);
		clock_gettime(CLOCK_MONOTONIC, &b);
	} while ((double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9 < atof(argv[3]));
	if (argc > 4) {
		printf("%d %d\n", came, went);
		return 0;
	}
	printf("%d %d %d\n", good * 1000 / looks, bare * 1000 / looks, (looks - good - bare) * 1000 / looks);
	return 0;
}
