/* The explorer's own file icons, drawn at 16 or 32 pixels, for when the icon theme has none
 * (our drawings, in the spirit of Windows 2000's). */
#include "explorer.h"

static Display *d;
static GC gc;

static void col(RGB c) { XSetForeground(d, gc, pixel(c)); }
static void rect(Drawable w, int x, int y, int ww, int hh, RGB c) { col(c); XFillRectangle(d, w, gc, x, y, (unsigned)ww, (unsigned)hh); }
static void box(Drawable w, int x, int y, int ww, int hh, RGB c) { col(c); XDrawRectangle(d, w, gc, x, y, (unsigned)ww - 1, (unsigned)hh - 1); }
static void ln(Drawable w, int x1, int y1, int x2, int y2, RGB c) { col(c); XDrawLine(d, w, gc, x1, y1, x2, y2); }

static const RGB black = {0, 0, 0}, gray = {128, 128, 128}, white = {255, 255, 255}, navy = {10, 36, 106},
                 yellow = {255, 222, 99}, amber = {222, 170, 40}, brown = {150, 110, 40}, sky = {130, 190, 250},
                 green = {40, 160, 60}, purple = {120, 60, 160}, tan = {200, 160, 100};

/* a sheet with a folded corner; returns its inner left/top for what goes on it */
static void page(Drawable w, int x, int y, int s)
{
	int pw = s * 22 / 32, ph = s * 28 / 32, px = x + (s - pw) / 2, py = y + (s - ph) / 2, f = s / 5;
	rect(w, px, py, pw - f, ph, white);
	rect(w, px + pw - f, py + f, f, ph - f, white);
	col(gray);
	XDrawLines(d, w, gc, (XPoint[]){{px, py}, {px + pw - f, py}, {px + pw - 1, py + f}, {px + pw - 1, py + ph - 1},
	                               {px, py + ph - 1}, {px, py}}, 6, CoordModeOrigin);
	ln(w, px + pw - f, py, px + pw - f, py + f, gray);   /* the fold */
	ln(w, px + pw - f, py + f, px + pw - 1, py + f, gray);
}

void file_glyph(int kind, Drawable w, int x, int y, int s)
{
	d = draw_display();
	gc = draw_gc();
	int u = s >= 32 ? 2 : 1;   /* (lines a little thicker at the large size) */
	switch (kind) {
	case K_FOLDER: {
		int fy = y + s * 7 / 32, fh = s * 21 / 32, tw = s * 11 / 32;
		rect(w, x + s / 16, fy - s * 3 / 32, tw, s * 3 / 32 + 1, amber);
		rect(w, x + s / 16, fy, s - s / 8, fh, yellow);
		box(w, x + s / 16, fy, s - s / 8, fh, brown);
		ln(w, x + s / 16 + 1, fy + 1, x + s - s / 16 - 2, fy + 1, white);
		return;
	}
	case K_EXEC: {   /* a program: a little window */
		int wx = x + s / 16, wy = y + s * 5 / 32, ww = s - s / 8, wh = s * 22 / 32;
		rect(w, wx, wy, ww, wh, white);
		box(w, wx, wy, ww, wh, black);
		rect(w, wx + 1, wy + 1, ww - 2, s * 5 / 32, navy);
		return;
	}
	case K_ARCHIVE: {   /* a box, tied */
		int bx = x + s / 8, by = y + s / 4, bw = s - s / 4, bh = s * 18 / 32;
		rect(w, bx, by, bw, bh, tan);
		box(w, bx, by, bw, bh, brown);
		rect(w, bx + bw / 2 - u, by, 2 * u, bh, brown);
		rect(w, bx, by + bh / 3, bw, u, brown);
		return;
	}
	}
	page(w, x, y, s);
	int px = x + (s - s * 22 / 32) / 2 + s / 8, py = y + s / 3, pw = s * 22 / 32 - s / 4;
	switch (kind) {
	case K_TEXT:
	case K_DOCUMENT:   /* lines of writing (a document: a blue heading) */
		for (int k = 0; k < (s >= 32 ? 6 : 3); k++)
			rect(w, px, py + k * 3, k == 0 && kind == K_DOCUMENT ? pw / 2 : pw - (k % 3) * u * 2, 1,
			     k == 0 && kind == K_DOCUMENT ? navy : gray);
		break;
	case K_IMAGE:      /* a little landscape */
		rect(w, px, py, pw, pw * 3 / 4, sky);
		rect(w, px, py + pw / 2, pw, pw / 4, green);
		rect(w, px + pw * 2 / 3, py + u, 2 * u, 2 * u, yellow);
		break;
	case K_AUDIO: {    /* a note */
		int nx = px + pw / 2;
		rect(w, nx - 2 * u, py + pw * 2 / 3, 3 * u, 2 * u, purple);
		rect(w, nx, py, u, pw * 2 / 3 + u, purple);
		rect(w, nx, py, pw / 3, u, purple);
		break;
	}
	case K_VIDEO:      /* a strip of film */
		rect(w, px, py, pw, pw * 3 / 4, black);
		for (int k = 0; k < pw; k += 3 * u) {
			rect(w, px + k, py + u, u, u, white);
			rect(w, px + k, py + pw * 3 / 4 - 2 * u, u, u, white);
		}
		break;
	}
}
