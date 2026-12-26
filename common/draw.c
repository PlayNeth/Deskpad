#include "draw.h"
#include "config.h"

#include <math.h>
#include <stdlib.h>

RGB C_FACE = {212, 208, 200}, C_HILIGHT = {255, 255, 255}, C_LIGHT = {212, 208, 200},
          C_SHADOW = {128, 128, 128}, C_DKSHADOW = {64, 64, 64}, C_TEXT = {0, 0, 0},
          C_WINDOW = {255, 255, 255}, C_DESKTOP = {58, 110, 165}, C_ACTIVE1 = {10, 36, 106},
          C_ACTIVE2 = {166, 202, 240}, C_INACTIVE1 = {128, 128, 128}, C_INACTIVE2 = {192, 192, 192},
          C_CAPTEXT = {255, 255, 255}, C_INCAPTEXT = {212, 208, 200}, C_GRAYTEXT = {128, 128, 128},
          C_SELECT = {10, 36, 106}, C_SELTEXT = {255, 255, 255}, C_INFO = {255, 255, 225};

int draw_pct = 100, draw_ox, draw_oy;
#define PLAIN (draw_pct == 100 && !draw_ox && !draw_oy)   /* (nothing to change: Xlib's calls as they are) */
static Display *dpy;
static GC gc, tile_gc;
static Pixmap dither_tile;
static XRenderPictFormat *format;
static Visual *vis;
static int rshift, gshift, bshift, rbits, gbits, bbits;

static void mask_info(unsigned long mask, int *shift, int *bits)
{
	*shift = 0;
	*bits = 0;
	if (!mask)
		return;
	while (!(mask & 1)) {
		mask >>= 1;
		(*shift)++;
	}
	while (mask & 1) {
		mask >>= 1;
		(*bits)++;
	}
}

/* Accessibility Options > Display > High Contrast: Windows 2000's High Contrast Black, white on black, purple
   for what's chosen and the active title bar, green for an inactive one */
static void high_contrast(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int on = config_bool(c, "accessibility", "high_contrast", 0);
	config_free(c);
	static const RGB classic[18] = {{212, 208, 200}, {255, 255, 255}, {212, 208, 200}, {128, 128, 128}, {64, 64, 64},
	                                {0, 0, 0}, {255, 255, 255}, {58, 110, 165}, {10, 36, 106}, {166, 202, 240},
	                                {128, 128, 128}, {192, 192, 192}, {255, 255, 255}, {212, 208, 200},
	                                {128, 128, 128}, {10, 36, 106}, {255, 255, 255}, {255, 255, 225}};
	RGB *const all[18] = {&C_FACE, &C_HILIGHT, &C_LIGHT, &C_SHADOW, &C_DKSHADOW, &C_TEXT, &C_WINDOW, &C_DESKTOP,
	                      &C_ACTIVE1, &C_ACTIVE2, &C_INACTIVE1, &C_INACTIVE2, &C_CAPTEXT, &C_INCAPTEXT, &C_GRAYTEXT,
	                      &C_SELECT, &C_SELTEXT, &C_INFO};
	for (int i = 0; i < 18; i++)   /* (the classic palette first: turned off again, it comes back) */
		*all[i] = classic[i];
	if (!on)
		return;
	C_FACE = C_LIGHT = C_WINDOW = C_DESKTOP = C_INFO = (RGB){0, 0, 0};
	C_HILIGHT = C_TEXT = C_CAPTEXT = C_SELTEXT = (RGB){255, 255, 255};
	C_SHADOW = (RGB){128, 128, 128}, C_DKSHADOW = (RGB){255, 255, 255};
	C_ACTIVE1 = C_ACTIVE2 = C_SELECT = (RGB){128, 0, 128};
	C_INACTIVE1 = C_INACTIVE2 = (RGB){0, 128, 0};
	C_INCAPTEXT = (RGB){255, 255, 255}, C_GRAYTEXT = (RGB){0, 255, 0};
}

/* the pressed-toggle checkerboard: white where x+y is even, face color otherwise */
static void dither_make(void)
{
	XSetForeground(dpy, gc, pixel(C_FACE));
	XFillRectangle(dpy, dither_tile, gc, 0, 0, 2, 2);
	XSetForeground(dpy, gc, pixel(C_HILIGHT));
	XDrawPoint(dpy, dither_tile, gc, 0, 0);
	XDrawPoint(dpy, dither_tile, gc, 1, 1);
}

void draw_palette_reload(void)
{
	high_contrast();
	dither_make();
	XSetTile(dpy, tile_gc, dither_tile);   /* (given again: a server may have kept it as it was) */
}

void draw_init(Display *d, int screen)
{
	high_contrast();
	dpy = d;
	vis = DefaultVisual(dpy, screen);
	XGCValues quiet = {.graphics_exposures = False};   /* (else every copy is answered with an event, which wakes the program) */
	gc = XCreateGC(dpy, RootWindow(dpy, screen), GCGraphicsExposures, &quiet);
	mask_info(vis->red_mask, &rshift, &rbits);
	mask_info(vis->green_mask, &gshift, &gbits);
	mask_info(vis->blue_mask, &bshift, &bbits);
	format = XRenderFindVisualFormat(dpy, vis);
	dither_tile = XCreatePixmap(dpy, RootWindow(dpy, screen), 2, 2, (unsigned)DefaultDepth(dpy, screen));
	dither_make();
	XGCValues v = {.fill_style = FillTiled, .tile = dither_tile};
	tile_gc = XCreateGC(dpy, RootWindow(dpy, screen), GCFillStyle | GCTile, &v);
}

/* ---------- the scale ---------- */

void draw_set_scale(int pct)
{
	draw_pct = pct < 100 ? 100 : pct > 200 ? 200 : pct;
}

int draw_scale_setting(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int pct = config_int(c, "accessibility", "text_size", 100);
	config_free(c);
	return pct < 100 ? 100 : pct > 200 ? 200 : (pct + 12) / 25 * 25;
}

typedef struct { int ox, oy, pct; } At;
static At at_stack[8];   /* (they nest: a drawing that draws another part) */
static int at_depth;

void draw_at(int ox, int oy, int pct)
{
	if (at_depth < 8)
		at_stack[at_depth] = (At){draw_ox, draw_oy, draw_pct};
	at_depth++;
	draw_ox = ox, draw_oy = oy, draw_pct = pct < 100 ? 100 : pct > 200 ? 200 : pct;
}

void draw_at_end(void)
{
	if (at_depth > 0 && --at_depth < 8)
		draw_ox = at_stack[at_depth].ox, draw_oy = at_stack[at_depth].oy, draw_pct = at_stack[at_depth].pct;
	else
		draw_ox = draw_oy = 0, draw_pct = 100;
}

void draw_event(XEvent *e)
{
	if (draw_pct == 100)
		return;
	switch (e->type) {
	case ButtonPress: case ButtonRelease:
		e->xbutton.x = dlx(e->xbutton.x), e->xbutton.y = dlx(e->xbutton.y);
		e->xbutton.x_root = dlx(e->xbutton.x_root), e->xbutton.y_root = dlx(e->xbutton.y_root);
		break;
	case MotionNotify:
		e->xmotion.x = dlx(e->xmotion.x), e->xmotion.y = dlx(e->xmotion.y);
		e->xmotion.x_root = dlx(e->xmotion.x_root), e->xmotion.y_root = dlx(e->xmotion.y_root);
		break;
	case EnterNotify: case LeaveNotify:
		e->xcrossing.x = dlx(e->xcrossing.x), e->xcrossing.y = dlx(e->xcrossing.y);
		e->xcrossing.x_root = dlx(e->xcrossing.x_root), e->xcrossing.y_root = dlx(e->xcrossing.y_root);
		break;
	case KeyPress: case KeyRelease:
		e->xkey.x = dlx(e->xkey.x), e->xkey.y = dlx(e->xkey.y);
		e->xkey.x_root = dlx(e->xkey.x_root), e->xkey.y_root = dlx(e->xkey.y_root);
		break;
	case Expose: {   /* (rounded out: every logical pixel any of it is in) */
		int x0 = dlx(e->xexpose.x), y0 = dlx(e->xexpose.y);
		int x1 = dlx(e->xexpose.x + e->xexpose.width - 1), y1 = dlx(e->xexpose.y + e->xexpose.height - 1);
		e->xexpose.x = x0, e->xexpose.y = y0, e->xexpose.width = x1 - x0 + 1, e->xexpose.height = y1 - y0 + 1;
		break;
	}
	case ConfigureNotify:
		e->xconfigure.x = dlx(e->xconfigure.x), e->xconfigure.y = dlx(e->xconfigure.y);
		e->xconfigure.width = dlw(e->xconfigure.width), e->xconfigure.height = dlw(e->xconfigure.height);
		break;
	}
}

/* ---------- Xlib's drawing, scaled ---------- */

static int thickness(void)   /* (a logical pixel's line: as many of the screen's as fit, at least one) */
{
	return draw_pct / 100;
}

/* a line's width as set on the GC (logical; 0 or 1: one logical pixel), made the screen's for what's drawn next;
   the GC's own put back by unwiden */
static XGCValues widened;
static int widen(GC g)
{
	XGetGCValues(dpy, g, GCLineWidth | GCLineStyle | GCCapStyle | GCJoinStyle, &widened);
	int w = widened.line_width <= 1 ? thickness() : dpx(widened.line_width);
	XSetLineAttributes(dpy, g, (unsigned)(w > 1 ? w : 0), widened.line_style,
	                   widened.cap_style == CapNotLast ? CapButt : widened.cap_style, widened.join_style);
	return widened.line_width <= 1 && widened.line_style == LineSolid;   /* (a plain one-pixel line) */
}

static void unwiden(GC g)
{
	XSetLineAttributes(dpy, g, (unsigned)widened.line_width, widened.line_style, widened.cap_style, widened.join_style);
}

void dline(Drawable d, GC g, int x1, int y1, int x2, int y2)
{
	if (PLAIN) {
		XDrawLine(dpy, d, g, x1, y1, x2, y2);
		return;
	}
	XGCValues v;
	XGetGCValues(dpy, g, GCLineWidth | GCLineStyle, &v);
	if ((y1 == y2 || x1 == x2) && v.line_width <= 1 && v.line_style == LineSolid) {
		/* (straight and plain: the logical pixels it covers, filled, so neighbours meet without a gap) */
		int xa = x1 < x2 ? x1 : x2, xb = x1 < x2 ? x2 : x1, ya = y1 < y2 ? y1 : y2, yb = y1 < y2 ? y2 : y1;
		XFillRectangle(dpy, d, g, dpX(xa), dpY(ya), (unsigned)dpw(xa, xb - xa + 1), (unsigned)dpw(ya, yb - ya + 1));
		return;
	}
	int o = (dpx(1) - 1) / 2;   /* (through the middle of the pixels) */
	widen(g);
	XDrawLine(dpy, d, g, dpX(x1) + o, dpY(y1) + o, dpX(x2) + o, dpY(y2) + o);
	unwiden(g);
}

void drect(Drawable d, GC g, int x, int y, int w, int h)
{
	if (PLAIN || w < 0 || h < 0) {
		XDrawRectangle(dpy, d, g, x, y, (unsigned)w, (unsigned)h);
		return;
	}
	dline(d, g, x, y, x + w, y);
	dline(d, g, x, y + h, x + w, y + h);
	dline(d, g, x, y, x, y + h);
	dline(d, g, x + w, y, x + w, y + h);
}

void dfillrect(Drawable d, GC g, int x, int y, int w, int h)
{
	if (w > 0 && h > 0)
		XFillRectangle(dpy, d, g, dpX(x), dpY(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
}

void dpoint(Drawable d, GC g, int x, int y)
{
	if (PLAIN)
		XDrawPoint(dpy, d, g, x, y);
	else
		XFillRectangle(dpy, d, g, dpX(x), dpY(y), (unsigned)dpw(x, 1), (unsigned)dpw(y, 1));
}

void dpoly(Drawable d, GC g, const XPoint *pt, int n, int filled)
{
	XPoint buf[64], *p = n <= 64 ? buf : malloc((size_t)n * sizeof *p);
	if (!p)
		return;
	int o = filled || PLAIN ? 0 : (dpx(1) - 1) / 2;
	for (int i = 0; i < n; i++)
		p[i] = (XPoint){(short)(dpX(pt[i].x) + o), (short)(dpY(pt[i].y) + o)};
	if (filled)
		XFillPolygon(dpy, d, g, p, n, Nonconvex, CoordModeOrigin);
	else if (PLAIN)
		XDrawLines(dpy, d, g, p, n, CoordModeOrigin);
	else {
		widen(g);
		XDrawLines(dpy, d, g, p, n, CoordModeOrigin);
		unwiden(g);
	}
	if (p != buf)
		free(p);
}

/* ovals of our own, row by row: X's leave a pixel poking out at the top and the left of a filled one, and of one with
   a thick line (the ones here are the same on both sides, and above and below). In the screen's pixels: w x h
   filled, or a band lw thick inside its edge; a1, a2 as X's */
#define OVAL_MAX 1024   /* (bigger: X's, where a pixel doesn't show) */

static int oval_start(int w, int h, int j)   /* (row j's first pixel whose centre's inside; w: none) */
{
	if (w <= 0 || j < 0 || j >= h)
		return w > 0 ? w : 0;
	long long dy = 2 * j + 1 - h, ww = (long long)w * w, room = ww * ((long long)h * h - dy * dy), hh = (long long)h * h;
	int i = 0;
	while (2 * i + 1 < w && (long long)(w - 2 * i - 1) * (w - 2 * i - 1) * hh > room)
		i++;
	return i;
}

static void oval(Drawable d, GC g, int x, int y, int w, int h, int lw, int a1, int a2)
{
	static XRectangle r[256];
	int n = 0, all = abs(a2) >= 360 * 64, iw = lw ? w - 2 * lw : 0, ih = lw ? h - 2 * lw : 0;
	int from = ((a2 < 0 ? a1 + a2 : a1) % 23040 + 23040) % 23040, len = abs(a2);
	for (int j = 0; j < h; j++) {
		int a = oval_start(w, h, j), in = iw > 0 && j >= lw && j < lw + ih ? lw + oval_start(iw, ih, j - lw) : w;
		for (int side = 0; side < 2; side++) {   /* (the band's left part, then its right; without a hole, one run) */
			int hole = in * 2 < w, i0 = hole && side ? w - in : a, i1 = hole && !side ? in : w - a;
			if (!hole && side)
				break;
			for (int i = i0; i < i1;) {
				int run = i1 - i;
				if (!all) {   /* (only its slice: pixel by pixel) */
					double t = atan2((h - 2 * j - 1.0) / h, (2 * i + 1.0 - w) / w) * 180 / M_PI * 64 - from;
					t = fmod(t + 2 * 23040, 23040);
					run = 1;
					if (t > len + 0.01 && t < 23040 - 0.01) {
						i++;
						continue;
					}
				}
				if (n == 256)
					XFillRectangles(dpy, d, g, r, n), n = 0;
				r[n++] = (XRectangle){(short)(x + i), (short)(y + j), (unsigned short)run, 1};
				i += run;
			}
		}
	}
	if (n)
		XFillRectangles(dpy, d, g, r, n);
}

void darc(Drawable d, GC g, int x, int y, int w, int h, int a1, int a2, int filled)
{
	if (w <= 0 || h <= 0)
		return;
	XGCValues v = {0};
	int lw = 0, px = dpX(x), py = dpY(y), pw = dpw(x, w), ph = dpw(y, h);
	if (!filled) {
		XGetGCValues(dpy, g, GCLineWidth | GCLineStyle, &v);
		lw = v.line_width <= 1 ? thickness() : dpx(v.line_width);
	}
	if ((filled || (lw > 1 && v.line_style == LineSolid)) && pw <= OVAL_MAX && ph <= OVAL_MAX) {
		int e = (lw - 1) / 2;   /* (a line's: as far out of its path as in, the odd pixel inside) */
		if (filled)
			oval(d, g, px, py, pw, ph, 0, a1, a2);
		else
			oval(d, g, px - e, py - e, pw + 1 + 2 * e, ph + 1 + 2 * e, lw, a1, a2);
		return;
	}
	if (PLAIN)
		(filled ? XFillArc : XDrawArc)(dpy, d, g, x, y, (unsigned)w, (unsigned)h, a1, a2);
	else if (filled)
		XFillArc(dpy, d, g, dpX(x), dpY(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h), a1, a2);
	else {
		int o = (dpx(1) - 1) / 2;
		widen(g);
		XDrawArc(dpy, d, g, dpX(x) + o, dpY(y) + o, (unsigned)dpw(x, w), (unsigned)dpw(y, h), a1, a2);
		unwiden(g);
	}
}


void draw_flipped_part(const Surface *d, Picture src, int sx, int sy, int dx, int dy, int w, int h)
{
	if (w <= 0 || h <= 0 || !src)
		return;
	/* (each pixel across, i, from sx + w - 1 - i: the transform's sample at i + 0.5 is -(i + 0.5) + sx + w) */
	XTransform t = {{{XDoubleToFixed(-1), 0, XDoubleToFixed(sx + w)}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(dpy, src, &t);
	XRenderComposite(dpy, PictOpOver, src, None, d->pic, 0, sy, 0, 0, dx, dy, (unsigned)w, (unsigned)h);
	XRenderSetPictureTransform(dpy, src, &id);
}

void draw_flipped(const Surface *d, Picture src, int dx, int dy, int w, int h)
{
	draw_flipped_part(d, src, 0, 0, dx, dy, w, h);
}

void draw_under(const Surface *s, Pixmap pm, int w, int h)
{
	if (!s->mirror) {
		XCopyArea(dpy, pm, s->pm, draw_gc(), 0, 0, (unsigned)w, (unsigned)h, 0, 0);
		return;
	}
	Picture pic = XRenderCreatePicture(dpy, pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy))), 0, NULL);
	draw_flipped(s, pic, 0, 0, w, h);
	XRenderFreePicture(dpy, pic);
}

static Surface upright_keep, upright_tmp;   /* (what was under the picture; the picture as it was drawn) */
static GC upright_gc;   /* (unclipped) */

static void upright_copy(Drawable from, Drawable to, int fx, int fy, int w, int h, int tx, int ty)
{
	if (!upright_gc)
		upright_gc = XCreateGC(dpy, from, 0, NULL);
	XCopyArea(dpy, from, to, upright_gc, fx, fy, (unsigned)w, (unsigned)h, tx, ty);
}

/* (a picture's place may be only partly inside the clip (a list scrolled, a strip of a redraw): it's drawn whole
   with only its own place for a clip, what was there kept and put back after, then the picture laid on flipped,
   clipped as anything else) */
void draw_upright_begin(Surface *s, int x, int y, int w, int h)
{
	if (!s->mirror)
		return;
	surface_ensure(&upright_keep, w > 0 ? w : 1, h > 0 ? h : 1);
	if (w > 0 && h > 0)
		upright_copy(s->pm, upright_keep.pm, dpX(x), dpY(y), dpw(x, w), dpw(y, h), 0, 0);
	draw_clip_suspend(s);
	draw_clip(s, x, y, w, h);
}

void draw_upright(Surface *s, int x, int y, int w, int h)
{
	if (!s->mirror)
		return;
	draw_unclip(s);
	draw_clip_resume(s);
	if (w <= 0 || h <= 0)
		return;
	int px = dpX(x), py = dpY(y), pw = dpw(x, w), ph = dpw(y, h);
	surface_ensure(&upright_tmp, w, h);
	upright_copy(s->pm, upright_tmp.pm, px, py, pw, ph, 0, 0);
	upright_copy(upright_keep.pm, s->pm, 0, 0, pw, ph, px, py);
	draw_flipped(s, upright_tmp.pic, px, py, pw, ph);
}

void draw_composite_upright(Surface *s, Picture src, Picture mask, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	if (!s->mirror) {
		dcomposite(PictOpOver, src, mask, s->pic, 0, 0, 0, 0, x, y, w, h);
		return;
	}
	int pw = dpw(x, w), ph = dpw(y, h);   /* (put together the right way round first, then laid on flipped) */
	Picture t = draw_scratch(pw, ph);
	if (!t)
		return;
	XRenderComposite(dpy, PictOpOver, src, mask, t, 0, 0, 0, 0, 0, 0, (unsigned)pw, (unsigned)ph);
	draw_flipped(s, t, dpX(x), dpY(y), pw, ph);
}

Picture draw_scratch(int w, int h)
{
	static Pixmap pm;
	static Picture pic;
	static int sw, sh;
	if (w <= 0 || h <= 0)
		return None;
	if (!pm || w > sw || h > sh) {   /* (grown, never shrunk) */
		if (pic)
			XRenderFreePicture(dpy, pic);
		if (pm)
			XFreePixmap(dpy, pm);
		sw = w > sw ? w : sw, sh = h > sh ? h : sh;
		pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)sw, (unsigned)sh, 32);
		pic = XRenderCreatePicture(dpy, pm, XRenderFindStandardFormat(dpy, PictStandardARGB32), 0, NULL);
	}
	XRenderColor clear = {0, 0, 0, 0};
	XRenderFillRectangle(dpy, PictOpSrc, pic, &clear, 0, 0, (unsigned)w, (unsigned)h);
	return pic;
}

void dcopy(Drawable src, Drawable dst, GC g, int sx, int sy, int w, int h, int dx, int dy)
{
	if (w > 0 && h > 0)
		XCopyArea(dpy, src, dst, g, dpx(sx), dpx(sy), (unsigned)dpw(sx, w), (unsigned)dpw(sy, h), dpX(dx), dpY(dy));
}

void dcomposite(int op, Picture src, Picture mask, Picture dst, int sx, int sy, int mx, int my, int dx, int dy, int w,
                int h)
{
	if (w > 0 && h > 0)
		XRenderComposite(dpy, op, src, mask, dst, dpx(sx), dpx(sy), dpx(mx), dpx(my), dpX(dx), dpY(dy),
		                 (unsigned)dpw(dx, w), (unsigned)dpw(dy, h));
}

void dfillrender(Picture p, int op, const XRenderColor *c, int x, int y, int w, int h)
{
	if (w > 0 && h > 0)
		XRenderFillRectangle(dpy, op, p, c, dpX(x), dpY(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
}

/* ---------- surfaces and the primitives ---------- */

void surface_ensure(Surface *s, int w, int h)
{
	w = dpx(w), h = dpx(h);   /* (the pixmap's in the screen's pixels) */
	/* (the X server makes no pixmap wider or taller than 32767, nor of 0: a frame round a window that big
	 * would otherwise be left with no picture, and every redraw an error; what lies past that is never seen) */
	w = w < 1 ? 1 : w > 32767 ? 32767 : w;
	h = h < 1 ? 1 : h > 32767 ? 32767 : h;
	if (s->pm && w <= s->w && h <= s->h)
		return;
	if (w < s->w)
		w = s->w;
	if (h < s->h)
		h = s->h;
	surface_free(s);
	s->pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)w, (unsigned)h, (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
	s->pic = XRenderCreatePicture(dpy, s->pm, format, 0, NULL);
	s->w = w;
	s->h = h;
}

void surface_free(Surface *s)
{
	if (s->pic)
		XRenderFreePicture(dpy, s->pic);
	if (s->pm)
		XFreePixmap(dpy, s->pm);
	s->pic = 0;
	s->pm = 0;
	s->w = s->h = 0;
}

/* the palette is small: a handful of solid sources covers every text color */
Picture solid_picture(RGB c)
{
	struct Solid { RGB c; Picture p; };
	static struct Solid cache[32];
	static int n;
	for (int i = 0; i < n; i++)
		if (cache[i].c.r == c.r && cache[i].c.g == c.g && cache[i].c.b == c.b)
			return cache[i].p;
	XRenderColor col = {(unsigned short)(c.r * 257), (unsigned short)(c.g * 257), (unsigned short)(c.b * 257), 0xffff};
	Picture p = XRenderCreateSolidFill(dpy, &col);
	if (n < 32)
		cache[n++] = (struct Solid){c, p};
	else {   /* (more colors than that: round-robin the oldest out) */
		static int next;
		XRenderFreePicture(dpy, cache[next].p);
		cache[next] = (struct Solid){c, p};
		next = (next + 1) % 32;
	}
	return p;
}

Display *draw_display(void)
{
	return dpy;
}

GC draw_gc(void)
{
	return gc;
}

/* TrueColor only: the pixel value comes straight from the visual's masks */
static unsigned long channel(unsigned char v, int shift, int bits)
{
	/* 8-bit value to the channel's width: fewer bits (16-bit color) or more (30-bit, 10 per channel) */
	unsigned long x = bits <= 8 ? (unsigned long)v >> (8 - bits)
	                            : ((unsigned long)v << (bits - 8)) | ((unsigned long)v >> (16 - bits));
	return x << shift;
}

unsigned long pixel(RGB c)
{
	return channel(c.r, rshift, rbits) | channel(c.g, gshift, gbits) | channel(c.b, bshift, bbits);
}

void fill(Drawable d, int x, int y, int w, int h, RGB c)
{
	if (w <= 0 || h <= 0)
		return;
	XSetForeground(dpy, gc, pixel(c));
	XFillRectangle(dpy, d, gc, dpX(x), dpY(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
}

void line(Drawable d, int x1, int y1, int x2, int y2, RGB c)
{
	XSetForeground(dpy, gc, pixel(c));
	dline(d, gc, x1, y1, x2, y2);
}

/* one ring: top and left in `tl`, bottom and right in `br` */
static void ring(Drawable d, int x, int y, int w, int h, RGB tl, RGB br)
{
	if (w < 2 || h < 2)
		return;
	line(d, x, y, x + w - 2, y, tl);
	line(d, x, y, x, y + h - 2, tl);
	line(d, x, y + h - 1, x + w - 1, y + h - 1, br);
	line(d, x + w - 1, y, x + w - 1, y + h - 1, br);
}

void bevel(Drawable d, int x, int y, int w, int h, enum Bevel b)
{
	switch (b) {
	case BEVEL_WINDOW:
		ring(d, x, y, w, h, C_LIGHT, C_DKSHADOW);
		ring(d, x + 1, y + 1, w - 2, h - 2, C_HILIGHT, C_SHADOW);
		break;
	case BEVEL_RAISED:
		ring(d, x, y, w, h, C_HILIGHT, C_DKSHADOW);
		ring(d, x + 1, y + 1, w - 2, h - 2, C_LIGHT, C_SHADOW);
		break;
	case BEVEL_PRESSED:
		ring(d, x, y, w, h, C_DKSHADOW, C_HILIGHT);
		ring(d, x + 1, y + 1, w - 2, h - 2, C_SHADOW, C_LIGHT);
		break;
	case BEVEL_SUNKEN:
		ring(d, x, y, w, h, C_SHADOW, C_HILIGHT);
		ring(d, x + 1, y + 1, w - 2, h - 2, C_DKSHADOW, C_LIGHT);
		break;
	case BEVEL_THIN_IN:
		ring(d, x, y, w, h, C_SHADOW, C_HILIGHT);
		break;
	case BEVEL_THIN_OUT:
		ring(d, x, y, w, h, C_HILIGHT, C_SHADOW);
		break;
	}
}

void gradient(Surface *s, int x, int y, int w, int h, RGB a, RGB b, int vertical)
{
	if (w <= 0 || h <= 0)
		return;
	/* the ends sit on the first and last pixel centres: those get exactly a and b */
	int n = vertical ? h : w;
	XLinearGradient lg = {{XDoubleToFixed(0.5), XDoubleToFixed(0.5)}, {XDoubleToFixed(0.5), XDoubleToFixed(0.5)}};
	if (vertical)
		lg.p2.y = XDoubleToFixed(n > 1 ? n - 0.5 : 1.5);
	else
		lg.p2.x = XDoubleToFixed(n > 1 ? n - 0.5 : 1.5);
	XFixed stops[2] = {0, XDoubleToFixed(1)};
	XRenderColor cols[2] = {{(unsigned short)(a.r * 257), (unsigned short)(a.g * 257), (unsigned short)(a.b * 257), 0xffff},
	                        {(unsigned short)(b.r * 257), (unsigned short)(b.g * 257), (unsigned short)(b.b * 257), 0xffff}};
	Picture g = XRenderCreateLinearGradient(dpy, &lg, stops, cols, 2);
	/* past the ends: the end colors (without this, the last column can round to transparent black) */
	XRenderPictureAttributes pa = {.repeat = RepeatPad};
	XRenderChangePicture(dpy, g, CPRepeat, &pa);
	XTransform t = {{{XDoubleToFixed(100.0 / draw_pct), 0, 0}, {0, XDoubleToFixed(100.0 / draw_pct), 0},
	                 {0, 0, XDoubleToFixed(1)}}};   /* (the gradient's in logical pixels: stretched to the screen's) */
	if (draw_pct != 100)
		XRenderSetPictureTransform(dpy, g, &t);
	XRenderComposite(dpy, PictOpSrc, g, None, s->pic, 0, 0, 0, 0, dpX(x), dpY(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
	XRenderFreePicture(dpy, g);
}

/* everything drawn from here on stays inside (x, y, w, h) of `s`, until draw_unclip */
/* clips nest: a widget clipping itself inside a clipped redraw gets the overlap, and its unclip puts the
 * redraw's back */
#define CLIP_DEPTH 8
static XRectangle clip_stack[CLIP_DEPTH], clip_r;
static char clip_was[CLIP_DEPTH];
static int clip_depth, clipped;

static XRectangle phys_clip(void)
{
	return (XRectangle){(short)dpX(clip_r.x), (short)dpY(clip_r.y), (unsigned short)dpw(clip_r.x, clip_r.width),
	                    (unsigned short)dpw(clip_r.y, clip_r.height)};
}

static void set_clip(Surface *s)
{
	if (clipped) {
		XRectangle r = phys_clip();
		XSetClipRectangles(dpy, gc, 0, 0, &r, 1, Unsorted);
		XSetClipRectangles(dpy, tile_gc, 0, 0, &r, 1, Unsorted);
		XRenderSetPictureClipRectangles(dpy, s->pic, 0, 0, &r, 1);
	} else {
		XSetClipMask(dpy, gc, None);
		XSetClipMask(dpy, tile_gc, None);
		XRenderPictureAttributes pa = {.clip_mask = None};
		XRenderChangePicture(dpy, s->pic, CPClipMask, &pa);
	}
}

void draw_clip(Surface *s, int x, int y, int w, int h)
{
	int x1 = x + w, y1 = y + h;
	if (clipped) {   /* (inside another: the overlap) */
		if (x < clip_r.x) x = clip_r.x;
		if (y < clip_r.y) y = clip_r.y;
		if (x1 > clip_r.x + clip_r.width) x1 = clip_r.x + clip_r.width;
		if (y1 > clip_r.y + clip_r.height) y1 = clip_r.y + clip_r.height;
	}
	if (clip_depth < CLIP_DEPTH) {
		clip_stack[clip_depth] = clip_r;
		clip_was[clip_depth] = (char)clipped;
	}
	clip_depth++;
	clip_r = (XRectangle){(short)x, (short)y, (unsigned short)(x1 > x ? x1 - x : 0), (unsigned short)(y1 > y ? y1 - y : 0)};
	clipped = 1;   /* (kept logical; set in the screen's pixels) */
	set_clip(s);
}

void draw_unclip(Surface *s)
{
	if (clip_depth > 0)
		clip_depth--;
	if (clip_depth >= CLIP_DEPTH)   /* (deeper than the stack keeps: that level's clip stays) */
		return;
	clip_r = clip_stack[clip_depth];
	clipped = clip_was[clip_depth];
	set_clip(s);
}

/* the clip set aside (a few deep), for drawing that must reach all of its area: what's then put back */
#define SUSPEND_DEPTH 4
static XRectangle suspended_r[SUSPEND_DEPTH];
static char suspended_was[SUSPEND_DEPTH];
static int nsuspended;

void draw_clip_suspend(Surface *s)
{
	if (nsuspended < SUSPEND_DEPTH)
		suspended_r[nsuspended] = clip_r, suspended_was[nsuspended] = (char)clipped;
	nsuspended++;
	clipped = 0;
	set_clip(s);
}

void draw_clip_resume(Surface *s)
{
	if (nsuspended > 0 && --nsuspended < SUSPEND_DEPTH)
		clip_r = suspended_r[nsuspended], clipped = suspended_was[nsuspended];
	set_clip(s);
}

/* drawing into a scratch pixmap of one's own, in the middle of a clipped redraw: the shared GCs' clip
 * (in the window's coordinates) mustn't apply there */
void draw_scratch_begin(void)
{
	if (clipped) {
		XSetClipMask(dpy, gc, None);
		XSetClipMask(dpy, tile_gc, None);
	}
}

void draw_scratch_end(void)
{
	if (clipped) {
		XRectangle r = phys_clip();
		XSetClipRectangles(dpy, gc, 0, 0, &r, 1, Unsorted);
		XSetClipRectangles(dpy, tile_gc, 0, 0, &r, 1, Unsorted);
	}
}

void dither(Drawable d, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	XSetTSOrigin(dpy, tile_gc, dpX(x), dpY(y));   /* (the checkerboard stays one screen pixel fine) */
	XFillRectangle(dpy, d, tile_gc, dpX(x), dpY(y), (unsigned)dpw(x, w), (unsigned)dpw(y, h));
}
