/* The applets' 32x32 pictures, in the spirit of Windows 2000's (but our own drawings). */
#include "cpl.h"

#include <X11/Xatom.h>
#include <math.h>
#include <stdlib.h>

static Display *d;
static GC gc;

static void col(RGB c) { XSetForeground(d, gc, pixel(c)); }
static void rect(Drawable w, int x, int y, int ww, int hh, RGB c) { col(c); XFillRectangle(d, w, gc, x, y, (unsigned)ww, (unsigned)hh); }
static void box(Drawable w, int x, int y, int ww, int hh, RGB c) { col(c); XDrawRectangle(d, w, gc, x, y, (unsigned)ww - 1, (unsigned)hh - 1); }
static void ln(Drawable w, int x1, int y1, int x2, int y2, RGB c) { col(c); XDrawLine(d, w, gc, x1, y1, x2, y2); }

/* ovals of our own, pixel by pixel (X's arcs leave odd pixels on small ones, and a filled one and its outline
   don't match): the pixels whose centres are inside, one span a row, the same on both sides */
static void span(int ww, int hh, int j, int *a, int *b)   /* (row j's, -1 past the oval: a > b) */
{
	double rx = ww / 2.0, ry = hh / 2.0, t = (j + 0.5 - ry) / ry;
	if (j < 0 || j >= hh || t * t > 1) {
		*a = 1, *b = 0;
		return;
	}
	double dx = rx * sqrt(1 - t * t);
	*a = (int)ceil(rx - dx - 0.5), *b = ww - 1 - *a;
	if (*a > *b)   /* (a sliver: its middle) */
		*a = *b = (ww - 1) / 2;
}

/* filled; rows from `from` on (0: all of it; hh / 2: its lower half...) to `to` (excluded) */
static void oval_rows(Drawable w, int x, int y, int ww, int hh, RGB c, int from, int to)
{
	col(c);
	for (int j = from; j < to && j < hh; j++) {
		int a, b;
		span(ww, hh, j, &a, &b);
		if (a <= b)
			XFillRectangle(d, w, gc, x + a, y + j, (unsigned)(b - a + 1), 1);
	}
}

static void disc(Drawable w, int x, int y, int ww, int hh, RGB c) { oval_rows(w, x, y, ww, hh, c, 0, hh); }

/* its edge: the pixels of the filled one with a neighbour outside it */
static void ring(Drawable w, int x, int y, int ww, int hh, RGB c)
{
	col(c);
	for (int j = 0; j < hh; j++) {
		int a, b, pa, pb, na, nb;
		span(ww, hh, j, &a, &b);
		span(ww, hh, j - 1, &pa, &pb);
		span(ww, hh, j + 1, &na, &nb);
		if (a > b)
			continue;
		int ia = pa > na ? pa : na, ib = pb < nb ? pb : nb;   /* (the part both neighbours cover) */
		if (pa > pb || na > nb || ia > ib) {
			XFillRectangle(d, w, gc, x + a, y + j, (unsigned)(b - a + 1), 1);
			continue;
		}
		ia = ia > a + 1 ? ia : a + 1, ib = ib < b - 1 ? ib : b - 1;
		XFillRectangle(d, w, gc, x + a, y + j, (unsigned)(ia - a), 1);
		XFillRectangle(d, w, gc, x + ib + 1, y + j, (unsigned)(b - ib), 1);
	}
}
static void poly(Drawable w, XPoint *p, int n, RGB c) { col(c); XFillPolygon(d, w, gc, p, n, Complex, CoordModeOrigin); }

static const RGB black = {0, 0, 0}, dark = {64, 64, 64}, gray = {128, 128, 128}, silver = {192, 192, 192},
                 light = {224, 224, 224}, white = {255, 255, 255}, navy = {10, 36, 106}, blue = {0, 90, 200},
                 sky = {120, 180, 240}, teal = {0, 128, 128}, green = {0, 150, 60}, lime = {120, 220, 80},
                 yellow = {255, 220, 60}, amber = {230, 160, 20}, red = {200, 30, 30}, skin = {245, 200, 160},
                 beige = {236, 228, 204}, brown = {150, 110, 40};

static void monitor(Drawable w, int x, int y, int sw, int sh, RGB screen)
{
	rect(w, x, y, sw, sh, beige);
	box(w, x, y, sw, sh, dark);
	ln(w, x + 1, y + 1, x + sw - 2, y + 1, white);
	ln(w, x + 1, y + 1, x + 1, y + sh - 2, white);
	rect(w, x + 3, y + 3, sw - 6, sh - 7, screen);
	box(w, x + 3, y + 3, sw - 6, sh - 7, gray);
}

void glyph_draw(int g, Drawable w, int x, int y)
{
	d = draw_display();
	gc = draw_gc();
	switch (g) {
	case G_DISPLAY:
		monitor(w, x + 2, y + 3, 28, 22, C_DESKTOP);
		rect(w, x + 8, y + 8, 12, 8, silver);   /* a little window on its desktop */
		rect(w, x + 8, y + 8, 12, 2, navy);
		rect(w, x + 13, y + 25, 6, 2, gray);
		rect(w, x + 8, y + 27, 16, 3, beige);
		box(w, x + 8, y + 27, 16, 3, dark);
		break;
	case G_SHUTDOWN:   /* a computer, and the power sign */
		monitor(w, x + 1, y + 3, 24, 19, teal);
		rect(w, x + 8, y + 22, 10, 3, beige);
		box(w, x + 8, y + 22, 10, 3, dark);
		rect(w, x + 3, y + 25, 20, 4, beige);
		box(w, x + 3, y + 25, 20, 4, dark);
		disc(w, x + 17, y + 14, 15, 15, red);
		ring(w, x + 17, y + 14, 15, 15, (RGB){120, 0, 0});
		col(white);
		XSetLineAttributes(d, gc, 2, LineSolid, CapRound, JoinRound);
		XDrawArc(d, w, gc, x + 20, y + 17, 9, 9, 120 * 64, 300 * 64);
		XDrawLine(d, w, gc, x + 24, y + 16, x + 24, y + 21);
		XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
		break;
	case G_LOGOFF: {   /* a key */
		disc(w, x + 3, y + 5, 14, 14, amber);
		ring(w, x + 3, y + 5, 14, 14, brown);
		disc(w, x + 7, y + 9, 6, 6, C_FACE);
		ring(w, x + 7, y + 9, 6, 6, brown);
		XPoint shaft[] = {{x + 15, y + 15}, {x + 28, y + 28}, {x + 26, y + 30}, {x + 13, y + 17}};
		poly(w, shaft, 4, amber);
		col(brown);
		XDrawLines(d, w, gc, shaft, 4, CoordModeOrigin);
		rect(w, x + 22, y + 24, 3, 5, amber);   /* the teeth */
		rect(w, x + 19, y + 21, 3, 4, amber);
		break;
	}
	case G_SYSTEM:
		monitor(w, x + 1, y + 5, 20, 16, teal);
		rect(w, x + 6, y + 21, 10, 3, beige);
		box(w, x + 6, y + 21, 10, 3, dark);
		rect(w, x + 22, y + 4, 9, 25, beige);   /* the tower */
		box(w, x + 22, y + 4, 9, 25, dark);
		ln(w, x + 24, y + 8, x + 29, y + 8, gray);
		ln(w, x + 24, y + 11, x + 29, y + 11, gray);
		rect(w, x + 24, y + 24, 2, 2, lime);
		break;
	case G_TASKBAR:
		rect(w, x + 1, y + 4, 30, 24, C_DESKTOP);
		box(w, x + 1, y + 4, 30, 24, dark);
		rect(w, x + 5, y + 7, 18, 12, silver);
		rect(w, x + 5, y + 7, 18, 3, navy);
		box(w, x + 5, y + 7, 18, 12, dark);
		rect(w, x + 2, y + 22, 28, 5, silver);   /* the taskbar, with Start and a button */
		ln(w, x + 2, y + 22, x + 29, y + 22, white);
		rect(w, x + 3, y + 23, 6, 3, lime);
		rect(w, x + 11, y + 23, 9, 3, light);
		box(w, x + 11, y + 23, 9, 3, gray);
		break;
	case G_MOUSE: {
		disc(w, x + 8, y + 6, 16, 24, light);
		ring(w, x + 8, y + 6, 16, 24, dark);
		ln(w, x + 9, y + 15, x + 22, y + 15, dark);
		ln(w, x + 16, y + 7, x + 16, y + 15, dark);
		rect(w, x + 10, y + 9, 5, 5, sky);   /* the left button, pressed */
		XPoint cord[] = {{x + 16, y + 6}, {x + 17, y + 3}, {x + 21, y + 1}, {x + 26, y + 1}};
		col(dark);
		XDrawLines(d, w, gc, cord, 4, CoordModeOrigin);
		break;
	}
	case G_KEYBOARD:
		rect(w, x + 1, y + 11, 30, 13, beige);
		box(w, x + 1, y + 11, 30, 13, dark);
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 8; c++)
				rect(w, x + 3 + c * 3 + (r & 1), y + 13 + r * 3, 2, 2, gray);
		rect(w, x + 8, y + 21, 14, 2, gray);   /* the space bar */
		break;
	case G_SOUNDS: {
		rect(w, x + 4, y + 11, 6, 10, dark);
		XPoint cone[] = {{x + 10, y + 11}, {x + 18, y + 4}, {x + 18, y + 28}, {x + 10, y + 21}};
		poly(w, cone, 4, gray);
		ln(w, x + 18, y + 4, x + 18, y + 28, dark);
		col(navy);
		XDrawArc(d, w, gc, x + 15, y + 9, 10, 14, -50 * 64, 100 * 64);   /* sound waves */
		XDrawArc(d, w, gc, x + 15, y + 5, 15, 22, -50 * 64, 100 * 64);
		break;
	}
	case G_POWER: {
		rect(w, x + 9, y + 6, 14, 22, white);   /* a battery, charging */
		box(w, x + 9, y + 6, 14, 22, dark);
		rect(w, x + 13, y + 3, 6, 3, dark);
		rect(w, x + 11, y + 16, 10, 10, lime);
		XPoint bolt[] = {{x + 18, y + 8}, {x + 12, y + 18}, {x + 16, y + 18}, {x + 14, y + 26}, {x + 21, y + 15},
		                 {x + 17, y + 15}};
		poly(w, bolt, 6, yellow);
		col(amber);
		XDrawLines(d, w, gc, bolt, 6, CoordModeOrigin);
		break;
	}
	case G_USERS:
		disc(w, x + 15, y + 4, 10, 10, skin);   /* two people: heads, and shoulders (top halves of ovals) */
		ring(w, x + 15, y + 4, 10, 10, brown);
		oval_rows(w, x + 12, y + 15, 16, 26, green, 0, 13);
		disc(w, x + 5, y + 8, 10, 10, skin);
		ring(w, x + 5, y + 8, 10, 10, brown);
		oval_rows(w, x + 2, y + 19, 16, 24, blue, 0, 12);
		break;
	case G_DATETIME:
		disc(w, x + 3, y + 3, 26, 26, white);
		ring(w, x + 4, y + 4, 24, 24, gray);   /* (the inner one first: the outer one's over it where they touch) */
		ring(w, x + 3, y + 3, 26, 26, dark);
		for (int k = 0; k < 12; k++) {   /* hour marks */
			static const int mx[12] = {0, 5, 9, 10, 9, 5, 0, -5, -9, -10, -9, -5};
			static const int my[12] = {-10, -9, -5, 0, 5, 9, 10, 9, 5, 0, -5, -9};
			rect(w, x + 16 + mx[k], y + 16 + my[k], 1, 1, dark);
		}
		ln(w, x + 16, y + 16, x + 16, y + 8, black);
		ln(w, x + 16, y + 16, x + 21, y + 19, black);
		ln(w, x + 16, y + 16, x + 10, y + 20, red);
		break;
	case G_REGIONAL: {
		disc(w, x + 3, y + 3, 26, 26, blue);   /* a globe */
		XPoint land1[] = {{x + 8, y + 8}, {x + 14, y + 6}, {x + 16, y + 11}, {x + 12, y + 15}, {x + 13, y + 21},
		                  {x + 9, y + 18}, {x + 6, y + 12}};
		XPoint land2[] = {{x + 19, y + 13}, {x + 25, y + 11}, {x + 27, y + 17}, {x + 22, y + 26}, {x + 19, y + 21}};
		poly(w, land1, 7, lime);
		poly(w, land2, 5, lime);
		ring(w, x + 10, y + 3, 13, 26, sky);   /* (a meridian and the equator) */
		ln(w, x + 3, y + 16, x + 28, y + 16, sky);
		ring(w, x + 3, y + 3, 26, 26, navy);
		break;
	}
	case G_CONTROLLER: {
		disc(w, x + 1, y + 10, 12, 16, dark);   /* a gamepad: grips, body, d-pad, buttons */
		disc(w, x + 19, y + 10, 12, 16, dark);
		rect(w, x + 6, y + 9, 20, 12, dark);
		rect(w, x + 5, y + 14, 6, 2, light);
		rect(w, x + 7, y + 12, 2, 6, light);
		disc(w, x + 22, y + 11, 3, 3, lime);
		disc(w, x + 25, y + 14, 3, 3, red);
		disc(w, x + 19, y + 14, 3, 3, sky);
		disc(w, x + 22, y + 17, 3, 3, yellow);
		rect(w, x + 13, y + 13, 2, 1, gray);
		rect(w, x + 17, y + 13, 2, 1, gray);
		break;
	}
	case G_GRAPHICS: {
		XPoint top[] = {{x + 16, y + 3}, {x + 29, y + 9}, {x + 16, y + 15}, {x + 3, y + 9}};
		XPoint left[] = {{x + 3, y + 9}, {x + 16, y + 15}, {x + 16, y + 29}, {x + 3, y + 23}};
		XPoint right[] = {{x + 16, y + 15}, {x + 29, y + 9}, {x + 29, y + 23}, {x + 16, y + 29}};
		poly(w, top, 4, sky);
		poly(w, left, 4, blue);
		poly(w, right, 4, navy);
		col(black);
		XDrawLines(d, w, gc, (XPoint[]){{x + 3, y + 9}, {x + 16, y + 3}, {x + 29, y + 9}, {x + 29, y + 23},
		                                {x + 16, y + 29}, {x + 3, y + 23}, {x + 3, y + 9}}, 7, CoordModeOrigin);
		ln(w, x + 3, y + 9, x + 16, y + 15, white);
		ln(w, x + 16, y + 15, x + 29, y + 9, white);
		ln(w, x + 16, y + 15, x + 16, y + 29, sky);
		break;
	}
	case G_FOLDER: {
		XPoint tab[] = {{x + 2, y + 8}, {x + 4, y + 5}, {x + 12, y + 5}, {x + 14, y + 8}};
		poly(w, tab, 4, amber);
		rect(w, x + 2, y + 8, 28, 20, yellow);
		box(w, x + 2, y + 8, 28, 20, brown);
		ln(w, x + 3, y + 10, x + 28, y + 10, white);
		rect(w, x + 8, y + 13, 16, 11, white);   /* a page in it */
		for (int k = 0; k < 3; k++)
			ln(w, x + 10, y + 15 + k * 3, x + 21, y + 15 + k * 3, gray);
		break;
	}
	case G_NETWORK:   /* two computers, cabled together */
		monitor(w, x + 1, y + 2, 16, 13, teal);
		monitor(w, x + 14, y + 13, 16, 13, teal);
		rect(w, x + 6, y + 15, 6, 2, gray);
		rect(w, x + 19, y + 26, 6, 2, gray);
		ln(w, x + 9, y + 17, x + 9, y + 21, dark);
		ln(w, x + 9, y + 21, x + 14, y + 21, dark);
		break;
	case G_BLUETOOTH: {   /* the rune, white on blue */
		disc(w, x + 6, y + 1, 20, 30, (RGB){0, 82, 204});
		const RGB wh = white;
		for (int k = 0; k < 2; k++) {   /* (two pixels wide) */
			ln(w, x + 15 + k, y + 6, x + 15 + k, y + 26, wh);
			ln(w, x + 15 + k, y + 6, x + 21 + k, y + 11, wh);
			ln(w, x + 21 + k, y + 11, x + 10 + k, y + 21, wh);
			ln(w, x + 15 + k, y + 26, x + 21 + k, y + 21, wh);
			ln(w, x + 21 + k, y + 21, x + 10 + k, y + 11, wh);
		}
		break;
	}
	case G_PRINTERS:   /* classic beige printer with top paper feed and output tray */
		rect(w, x + 8, y + 2, 16, 10, white);
		box(w, x + 8, y + 2, 16, 10, dark);
		ln(w, x + 11, y + 5, x + 20, y + 5, gray);
		ln(w, x + 11, y + 8, x + 19, y + 8, gray);
		rect(w, x + 2, y + 11, 28, 12, beige);
		box(w, x + 2, y + 11, 28, 12, dark);
		ln(w, x + 3, y + 12, x + 28, y + 12, white);
		rect(w, x + 23, y + 14, 4, 3, green);   /* power LED */
		rect(w, x + 6, y + 19, 20, 4, dark);
		rect(w, x + 8, y + 21, 16, 9, white);
		box(w, x + 8, y + 21, 16, 9, dark);
		ln(w, x + 11, y + 24, x + 21, y + 24, gray);
		ln(w, x + 11, y + 27, x + 18, y + 27, gray);
		break;
	case G_TASKS: {    /* Win2k calendar/folder with clock face */
		rect(w, x + 2, y + 4, 22, 22, white);
		rect(w, x + 2, y + 4, 22, 6, navy);
		box(w, x + 2, y + 4, 22, 22, dark);
		for (int k = 0; k < 3; k++)
			ln(w, x + 5, y + 13 + k * 4, x + 16, y + 13 + k * 4, silver);
		disc(w, x + 15, y + 14, 16, 16, yellow);
		disc(w, x + 17, y + 16, 12, 12, white);
		ring(w, x + 15, y + 14, 16, 16, brown);
		ln(w, x + 23, y + 22, x + 23, y + 18, black);
		ln(w, x + 23, y + 22, x + 26, y + 23, red);
		break;
	}
	}
}

static void draw_for_icon(Drawable d, int x, int y, int g)
{
	glyph_draw(g, d, x, y);
}

void glyph_set_window_icon(UiWindow *uw, int g)
{
	ui_window_icon(uw, draw_for_icon, g);
}
