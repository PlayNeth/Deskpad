/* Paint's advanced mode: the canvas and its tools. The picture is composited by common/comp.c into a copy on the X
 * server (only where it changed), and shown from there through XRender: at 100% and nearer, a pixel a block
 * (nearest), further out from halved copies, kept up to date the same way, so a fine pattern never turns to stripes.
 * Its zoom is in the screen's own pixels (100%: a picture's pixel a screen pixel, whatever the text size). The
 * selection's edge is drawn as marching ants; the brush's outline follows the pointer.
 *
 * The brushes paint as Photoshop's do: dabs along the stroke, each its flow, the stroke as a whole never past its
 * opacity (each pixel's coverage kept for the stroke, the layer worked out again from how it was before it). */
#define _GNU_SOURCE
#include "adv.h"
#include "i18n.h"

#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TS COMP_TILE
#define SB UI_SCROLL_W

AdvTools AT = {AT_BRUSH, 0x000000, 0xffffff, 13, 100, 100, 100, 0, 0, 32, 1, 0, 1, 0, 0};

static Widget *cw;
static Doc *D;
static UiBar vb, hb;
static void down(void) { D->sy = vb.first; }
static void across(void) { D->sx = hb.first; }
static int bar_held;
static void (*on_change)(void);
static int ant_phase;
static int drawing;   /* (Free Transform's picture made while the canvas is drawn: no drawing asked for by that) */
static int mouse_x = -1, mouse_y = -1;   /* (the pointer, in the canvas's screen pixels) */

/* the drag in progress */
static int drag, btn, sx0, sy0, sx1, sy1, mods, square;   /* (mods: the keys held when it began; square: a marquee that's to be one) */
static double ix0, iy0, ilast_x, ilast_y, dab_left;
static int *lasso, nlasso, classo;
/* a stroke: each tile's pixels as they were and its coverage so far */
static uint32_t **st_orig;
static uint8_t **st_cov;
static int st_n;
static uint32_t zero_tile[TS * TS];
/* a move: the layer and the selection as they were */
static uint32_t *mv_px;
static uint8_t *mv_sel;
static int mv_dx, mv_dy;

static Display *dpy(void) { return ui_display(); }

/* ---------- where things are ---------- */

static int cw_x(void) { return dpx(cw->x) + 2; }
static int cw_y(void) { return dpx(cw->y) + 2; }
static int cw_w(void) { return dpw(cw->x, cw->w) - 4 - SB; }
static int cw_h(void) { return dpw(cw->y, cw->h) - 4 - SB; }

/* a canvas point (screen pixels from its corner) to the picture's, and back */
static double to_img_x(int x) { return D->sx + x / D->zoom; }
static double to_img_y(int y) { return D->sy + y / D->zoom; }
static double to_scr_x(double x) { return (x - D->sx) * D->zoom; }
static double to_scr_y(double y) { return (y - D->sy) * D->zoom; }

/* (the picture kept in view: centred when it's smaller than the canvas) */
static void clamp_scroll(void)
{
	if (!D)
		return;
	double vw = cw_w() / D->zoom, vh = cw_h() / D->zoom, W = comp_width(D->ci), H = comp_height(D->ci);
	if (W <= vw)
		D->sx = -(vw - W) / 2;
	else
		D->sx = D->sx < 0 ? 0 : D->sx > W - vw ? W - vw : D->sx;
	if (H <= vh)
		D->sy = -(vh - H) / 2;
	else
		D->sy = D->sy < 0 ? 0 : D->sy > H - vh ? H - vh : D->sy;
}

/* ---------- the server's copy ---------- */

static XRenderPictFormat *argb(void) { return XRenderFindStandardFormat(dpy(), PictStandardARGB32); }

void view_free_doc(Doc *d)
{
	for (int k = 0; k < 8; k++) {
		if (d->pic[k])
			XRenderFreePicture(dpy(), d->pic[k]);
		if (d->pm[k])
			XFreePixmap(dpy(), d->pm[k]);
		d->pic[k] = 0, d->pm[k] = 0;
	}
	d->levels = 0;
}

static int level_size(Doc *d, int k, int *w, int *h)
{
	*w = comp_width(d->ci), *h = comp_height(d->ci);
	for (int i = 0; i < k; i++)
		*w = (*w + 1) / 2, *h = (*h + 1) / 2;
	return *w > 0 && *h > 0;
}

static void ensure_levels(Doc *d, int want)
{
	if (want > 7)
		want = 7;
	for (int k = 0; k <= want; k++) {
		if (d->pm[k])
			continue;
		int w, h;
		level_size(d, k, &w, &h);
		if (w > 32767 || h > 32767)
			return;
		d->pm[k] = XCreatePixmap(dpy(), DefaultRootWindow(dpy()), (unsigned)w, (unsigned)h, 32);
		XRenderPictureAttributes pa = {.repeat = RepeatPad};   /* (the edge clamped: the filter at a small zoom mustn't blend in the outside) */
		d->pic[k] = XRenderCreatePicture(dpy(), d->pm[k], argb(), CPRepeat, &pa);
		if (k > d->levels)
			d->levels = k;
		/* (new: all of it out of date) */
		d->dirty = 1, d->dirty_x0 = 0, d->dirty_y0 = 0, d->dirty_x1 = comp_width(d->ci), d->dirty_y1 = comp_height(d->ci);
	}
}

void view_damage(Doc *d, int x, int y, int w, int h)
{
	if (!d || w <= 0 || h <= 0)
		return;
	comp_damage(d->ci, x, y, w, h);
	if (!d->dirty)
		d->dirty_x0 = x, d->dirty_y0 = y, d->dirty_x1 = x + w, d->dirty_y1 = y + h;
	else {
		d->dirty_x0 = x < d->dirty_x0 ? x : d->dirty_x0, d->dirty_y0 = y < d->dirty_y0 ? y : d->dirty_y0;
		d->dirty_x1 = x + w > d->dirty_x1 ? x + w : d->dirty_x1, d->dirty_y1 = y + h > d->dirty_y1 ? y + h : d->dirty_y1;
	}
	d->dirty = 1;
	if (cw && d == D && !drawing)
		ui_damage(cw);
}

/* what changed sent to the server's copy, and the halved ones made again there */
static void upload(Doc *d)
{
	if (!d->dirty || !d->pm[0])
		return;
	int W = comp_width(d->ci), H = comp_height(d->ci);
	int x0 = d->dirty_x0 < 0 ? 0 : d->dirty_x0, y0 = d->dirty_y0 < 0 ? 0 : d->dirty_y0;
	int x1 = d->dirty_x1 > W ? W : d->dirty_x1, y1 = d->dirty_y1 > H ? H : d->dirty_y1;
	d->dirty = 0;
	if (x1 <= x0 || y1 <= y0)
		return;
	int w = x1 - x0, rows = 1 << 20 >> 2;   /* (a megabyte or so at a time) */
	rows = rows / w > 0 ? rows / w : 1;
	uint32_t *buf = malloc(sizeof *buf * (size_t)w * (size_t)(rows < y1 - y0 ? rows : y1 - y0));
	if (!buf)
		return;
	GC gc = XCreateGC(dpy(), d->pm[0], 0, NULL);
	for (int y = y0; y < y1; y += rows) {
		int h = y + rows <= y1 ? rows : y1 - y;
		comp_render(d->ci, x0, y, w, h, buf, w);
		XImage *im = XCreateImage(dpy(), NULL, 32, ZPixmap, 0, (char *)buf, (unsigned)w, (unsigned)h, 32, w * 4);
		if (im) {
			XPutImage(dpy(), d->pm[0], gc, im, 0, 0, x0, y, (unsigned)w, (unsigned)h);
			im->data = NULL;
			XDestroyImage(im);
		}
	}
	XFreeGC(dpy(), gc);
	free(buf);
	/* (each halved copy from the one before: its part over what changed, a pixel more each way) */
	for (int k = 1; k <= d->levels && d->pm[k]; k++) {
		x0 = x0 / 2 - 1, y0 = y0 / 2 - 1, x1 = (x1 + 1) / 2 + 1, y1 = (y1 + 1) / 2 + 1;
		int lw, lh;
		level_size(d, k, &lw, &lh);
		x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > lw ? lw : x1, y1 = y1 > lh ? lh : y1;
		XTransform t = {{{XDoubleToFixed(2), 0, 0}, {0, XDoubleToFixed(2), 0}, {0, 0, XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy(), d->pic[k - 1], &t);
		XRenderSetPictureFilter(dpy(), d->pic[k - 1], FilterBilinear, NULL, 0);
		XRenderComposite(dpy(), PictOpSrc, d->pic[k - 1], None, d->pic[k], x0, y0, 0, 0, x0, y0, (unsigned)(x1 - x0),
		                 (unsigned)(y1 - y0));
		XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy(), d->pic[k - 1], &id);
	}
}

/* ---------- drawing ---------- */

static GC ant_gc[2];
static int ticking;

/* the ants a step on: drawn again, which asks for the next (with nothing selected, or out of sight, there's none) */
static void tick(void *arg)
{
	(void)arg;
	ticking = 0;
	ant_phase = (ant_phase + 1) % 8;
	if (D && D->sel && !cw->hidden)
		ui_damage(cw);
}

static void ants(Surface *s, int ox, int oy, int vw, int vh)
{
	if (!D->sel)
		return;
	if (!ticking)
		ticking = 1, ui_timer(220, tick, NULL);
	int W = comp_width(D->ci), H = comp_height(D->ci);
	if (!ant_gc[0]) {
		for (int i = 0; i < 2; i++) {
			XGCValues v = {.foreground = i ? WhitePixel(dpy(), DefaultScreen(dpy())) : BlackPixel(dpy(), DefaultScreen(dpy()))};
			ant_gc[i] = XCreateGC(dpy(), s->pm, GCForeground, &v);
		}
	}
	XPoint *pts[2];
	int n[2] = {0, 0}, cap = 8192;
	pts[0] = malloc(sizeof **pts * (size_t)cap), pts[1] = malloc(sizeof **pts * (size_t)cap);
	if (!pts[0] || !pts[1]) {
		free(pts[0]);
		free(pts[1]);
		return;
	}
	/* (a screen pixel is on the edge where its picture pixel is in and the one right or below isn't, or the other way) */
	int sx0 = (int)floor(to_scr_x(D->sel_x)) - 2, sy0 = (int)floor(to_scr_y(D->sel_y)) - 2;
	int sx1 = (int)ceil(to_scr_x(D->sel_x + D->sel_w)) + 2, sy1 = (int)ceil(to_scr_y(D->sel_y + D->sel_h)) + 2;
	sx0 = sx0 < 0 ? 0 : sx0, sy0 = sy0 < 0 ? 0 : sy0, sx1 = sx1 > vw ? vw : sx1, sy1 = sy1 > vh ? vh : sy1;
	for (int y = sy0; y < sy1; y++) {
		int iy = (int)floor(to_img_y(y)), iy2 = (int)floor(to_img_y(y + 1));
		for (int x = sx0; x < sx1; x++) {
			int ix = (int)floor(to_img_x(x)), ix2 = (int)floor(to_img_x(x + 1));
			int in = ix >= 0 && iy >= 0 && ix < W && iy < H && D->sel[(size_t)iy * (size_t)W + (size_t)ix] > 127;
			int r = ix2 >= 0 && iy >= 0 && ix2 < W && iy < H && D->sel[(size_t)iy * (size_t)W + (size_t)ix2] > 127;
			int b = ix >= 0 && iy2 >= 0 && ix < W && iy2 < H && D->sel[(size_t)iy2 * (size_t)W + (size_t)ix] > 127;
			if (in == r && in == b)
				continue;
			int c = ((x + y + ant_phase) >> 2) & 1;
			if (n[c] == cap) {
				XDrawPoints(dpy(), s->pm, ant_gc[c], pts[c], n[c], CoordModeOrigin);
				n[c] = 0;
			}
			pts[c][n[c]++] = (XPoint){(short)(ox + x), (short)(oy + y)};
		}
	}
	for (int c = 0; c < 2; c++) {
		if (n[c])
			XDrawPoints(dpy(), s->pm, ant_gc[c], pts[c], n[c], CoordModeOrigin);
		free(pts[c]);
	}
}

static void overlay_rect(Surface *s, int ox, int oy, double x0, double y0, double x1, double y1, int ellipse)
{
	int a = (int)to_scr_x(x0 < x1 ? x0 : x1), b = (int)to_scr_y(y0 < y1 ? y0 : y1);
	int w = (int)fabs(to_scr_x(x1) - to_scr_x(x0)), h = (int)fabs(to_scr_y(y1) - to_scr_y(y0));
	XGCValues v = {.foreground = BlackPixel(dpy(), DefaultScreen(dpy())), .line_style = LineOnOffDash, .dashes = 4};
	GC gc = XCreateGC(dpy(), s->pm, GCForeground | GCLineStyle | GCDashList, &v);
	XSetClipRectangles(dpy(), gc, 0, 0, &(XRectangle){(short)ox, (short)oy, (unsigned short)cw_w(), (unsigned short)cw_h()}, 1, Unsorted);
	XSetDashes(dpy(), gc, ant_phase % 8, (char[]){4, 4}, 2);
	if (ellipse)
		XDrawArc(dpy(), s->pm, gc, ox + a, oy + b, (unsigned)w, (unsigned)h, 0, 360 * 64);
	else
		XDrawRectangle(dpy(), s->pm, gc, ox + a, oy + b, (unsigned)w, (unsigned)h);
	XFreeGC(dpy(), gc);
}

/* where the drag has come to, in the picture: a square's or a circle's corner when it's to be one */
static void drag_end(double *x, double *y)
{
	*x = to_img_x(sx1), *y = to_img_y(sy1);
	if (square) {
		double s = round(fmax(fabs(*x - ix0), fabs(*y - iy0)));
		*x = ix0 + copysign(s, *x - ix0), *y = iy0 + copysign(s, *y - iy0);
	}
}

/* Free Transform's box: a line seen on anything, black dashes on white, and its handles */
static void draw_xform(Surface *s, int ox, int oy)
{
	XPoint c[5];
	for (int i = 0; i < 5; i++) {
		double x, y;
		xform_point(i % 4, &x, &y);
		x = fmin(fmax(to_scr_x(x), -8000), 8000), y = fmin(fmax(to_scr_y(y), -8000), 8000);
		c[i] = (XPoint){(short)(ox + x), (short)(oy + y)};
	}
	XGCValues v = {.foreground = WhitePixel(dpy(), DefaultScreen(dpy()))};
	GC gc = XCreateGC(dpy(), s->pm, GCForeground, &v);
	XSetClipRectangles(dpy(), gc, 0, 0, &(XRectangle){(short)ox, (short)oy, (unsigned short)cw_w(), (unsigned short)cw_h()}, 1, Unsorted);
	XDrawLines(dpy(), s->pm, gc, c, 5, CoordModeOrigin);
	XSetForeground(dpy(), gc, BlackPixel(dpy(), DefaultScreen(dpy())));
	XSetLineAttributes(dpy(), gc, 0, LineOnOffDash, CapButt, JoinMiter);
	XSetDashes(dpy(), gc, 0, (char[]){4, 4}, 2);
	XDrawLines(dpy(), s->pm, gc, c, 5, CoordModeOrigin);
	XSetLineAttributes(dpy(), gc, 0, LineSolid, CapButt, JoinMiter);
	int r = dpx(3);
	for (int i = 0; i < 9; i++) {
		double fx, fy;
		xform_point(i, &fx, &fy);
		fx = to_scr_x(fx), fy = to_scr_y(fy);
		if (fx < -r || fy < -r || fx > cw_w() + r || fy > cw_h() + r)
			continue;
		int x = ox + (int)fx, y = oy + (int)fy;
		XSetForeground(dpy(), gc, WhitePixel(dpy(), DefaultScreen(dpy())));
		if (i < 8)
			XFillRectangle(dpy(), s->pm, gc, x - r, y - r, (unsigned)(2 * r), (unsigned)(2 * r));
		else   /* (the centre: a cross) */
			XFillRectangle(dpy(), s->pm, gc, x - r - 1, y - 1, (unsigned)(2 * r + 3), 3), XFillRectangle(dpy(), s->pm, gc, x - 1, y - r - 1, 3, (unsigned)(2 * r + 3));
		XSetForeground(dpy(), gc, BlackPixel(dpy(), DefaultScreen(dpy())));
		if (i < 8)
			XDrawRectangle(dpy(), s->pm, gc, x - r, y - r, (unsigned)(2 * r), (unsigned)(2 * r));
		else
			XDrawLine(dpy(), s->pm, gc, x - r, y, x + r, y), XDrawLine(dpy(), s->pm, gc, x, y - r, x, y + r);
	}
	XFreeGC(dpy(), gc);
}

static void draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, (RGB){128, 128, 128});
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!D)
		return;
	clamp_scroll();
	int ox = cw_x(), oy = cw_y(), vw = cw_w(), vh = cw_h();
	int W = comp_width(D->ci), H = comp_height(D->ci);
	/* (the level to show from: the smallest that's still at least the zoom's size) */
	int k = 0;
	while (k < 7 && D->zoom * (1 << (k + 1)) <= 1.0001)
		k++;
	drawing = 1;
	xform_show();
	drawing = 0;
	ensure_levels(D, k);
	upload(D);
	if (!D->pm[k])
		k = 0;
	/* the picture's area on the screen: a checkerboard under it, for the transparent parts */
	double px0 = to_scr_x(0), py0 = to_scr_y(0), px1 = to_scr_x(W), py1 = to_scr_y(H);
	int ax = (int)floor(px0 < 0 ? 0 : px0), ay = (int)floor(py0 < 0 ? 0 : py0);
	int bx = (int)ceil(px1 > vw ? vw : px1), by = (int)ceil(py1 > vh ? vh : py1);
	draw_clip(s, ox, oy, vw, vh);   /* (nested in the redraw's own clip, and put back after: the panels drawn later need it) */
	if (bx > ax && by > ay) {
		XRenderColor light = {0xffff, 0xffff, 0xffff, 0xffff}, dark = {0xcccc, 0xcccc, 0xcccc, 0xffff};
		XRenderFillRectangle(dpy(), PictOpSrc, s->pic, &light, ox + ax, oy + ay, (unsigned)(bx - ax), (unsigned)(by - ay));
		XRectangle *cells = NULL;
		int nc = 0, cc = 0;
		for (int y = ay - (ay - (int)floor(py0)) % 16; y < by; y += 8)
			for (int x = ax - (ax - (int)floor(px0)) % 16 + ((((y - (int)floor(py0)) / 8) & 1) ? 8 : 0); x < bx; x += 16) {
				if (nc == cc) {
					cc = cc ? cc * 2 : 1024;
					XRectangle *nr = realloc(cells, sizeof *nr * (size_t)cc);
					if (!nr)
						break;
					cells = nr;
				}
				int x0 = x < ax ? ax : x, y0 = y < ay ? ay : y, x1 = x + 8 > bx ? bx : x + 8, y1 = y + 8 > by ? by : y + 8;
				if (x1 > x0 && y1 > y0)
					cells[nc++] = (XRectangle){(short)(ox + x0), (short)(oy + y0), (unsigned short)(x1 - x0), (unsigned short)(y1 - y0)};
			}
		if (nc)
			XRenderFillRectangles(dpy(), PictOpSrc, s->pic, &dark, cells, nc);
		free(cells);
		/* the picture, scaled from its level */
		double sc = D->zoom * (1 << k);   /* (the level's pixels to the screen's) */
		XTransform t = {{{XDoubleToFixed(1 / sc), 0, XDoubleToFixed(D->sx / (1 << k))},
		                 {0, XDoubleToFixed(1 / sc), XDoubleToFixed(D->sy / (1 << k))},
		                 {0, 0, XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy(), D->pic[k], &t);
		XRenderSetPictureFilter(dpy(), D->pic[k], D->zoom >= 1 ? FilterNearest : FilterBilinear, NULL, 0);
		XRenderComposite(dpy(), PictOpOver, D->pic[k], None, s->pic, ax, ay, 0, 0, ox + ax, oy + ay, (unsigned)(bx - ax),
		                 (unsigned)(by - ay));
		XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(dpy(), D->pic[k], &id);
	}
	/* what's being drawn, over it */
	int turning = xform_active(D);
	if (turning)   /* (its own box, not what's selected nor a brush) */
		draw_xform(s, ox, oy);
	else
		ants(s, ox, oy, vw, vh);
	if (drag && (AT.tool == AT_MARQUEE || AT.tool == AT_ELLIPSE || AT.tool == AT_CROP))
		{
		double x1, y1;
		drag_end(&x1, &y1);
		overlay_rect(s, ox, oy, ix0, iy0, x1, y1, AT.tool == AT_ELLIPSE);
	}
	if (drag && AT.tool == AT_LASSO && nlasso > 1) {
		XPoint *p = malloc(sizeof *p * (size_t)nlasso);
		for (int i = 0; p && i < nlasso; i++)
			p[i] = (XPoint){(short)(ox + to_scr_x(lasso[2 * i])), (short)(oy + to_scr_y(lasso[2 * i + 1]))};
		if (p)
			XDrawLines(dpy(), s->pm, draw_gc(), p, nlasso, CoordModeOrigin);
		free(p);
	}
	if (drag && AT.tool == AT_GRADIENT) {
		XSetForeground(dpy(), draw_gc(), BlackPixel(dpy(), DefaultScreen(dpy())));
		XDrawLine(dpy(), s->pm, draw_gc(), ox + sx0, oy + sy0, ox + sx1, oy + sy1);
	}
	if (!turning && (AT.tool == AT_BRUSH || AT.tool == AT_PENCIL || AT.tool == AT_ERASER) && mouse_x >= 0) {   /* (the brush's outline) */
		int r = (int)(AT.size * D->zoom / 2);
		XSetFunction(dpy(), draw_gc(), GXinvert);
		XDrawArc(dpy(), s->pm, draw_gc(), ox + mouse_x - r, oy + mouse_y - r, (unsigned)(2 * r), (unsigned)(2 * r), 0, 360 * 64);
		XSetFunction(dpy(), draw_gc(), GXcopy);
	}
	draw_unclip(s);
	/* the bars */
	vb.owner = hb.owner = w, vb.moved = down, hb.moved = across;
	vb.total = H, vb.vis = (int)(vh / D->zoom), vb.first = (int)(D->sy > 0 ? D->sy : 0), vb.line = 16;
	hb.total = W, hb.vis = (int)(vw / D->zoom), hb.first = (int)(D->sx > 0 ? D->sx : 0), hb.line = 16;
	ui_scrollbar(s->pm, w->x + w->w - 2 - SB, w->y + 2, w->h - 4 - SB, vb.first, vb.vis > H ? H : vb.vis, H);
	ui_hscrollbar(s->pm, w->x + 2, w->y + w->h - 2 - SB, w->w - 4 - SB, hb.first, hb.vis > W ? W : hb.vis, W);
	fill(s->pm, w->x + w->w - 2 - SB, w->y + w->h - 2 - SB, SB, SB, C_FACE);
}


/* ---------- painting ---------- */

static void stroke_free(void)
{
	int n = st_n;
	for (int i = 0; i < n; i++) {
		if (st_orig && st_orig[i] != zero_tile)
			free(st_orig[i]);
		if (st_cov)
			free(st_cov[i]);
	}
	free(st_orig);
	free(st_cov);
	st_orig = NULL, st_cov = NULL, st_n = 0;
}

static int stroke_start(void)
{
	st_n = comp_tiles_x(D->ci) * comp_tiles_y(D->ci);
	st_orig = calloc((size_t)st_n, sizeof *st_orig);
	st_cov = calloc((size_t)st_n, sizeof *st_cov);
	if (!st_orig || !st_cov) {
		stroke_free();
		return -1;
	}
	return 0;
}

/* a dab of the brush at (x, y) in the picture */
static void dab(double x, double y)
{
	CompLayer *l = comp_layer(D->ci, D->active);
	if (!l || l->kind != CL_PIXELS)
		return;
	int W = comp_width(D->ci), H = comp_height(D->ci), ntx = comp_tiles_x(D->ci);
	double r = AT.size / 2.0, hard = AT.tool == AT_PENCIL ? 1 : AT.hardness / 100.0;
	int x0 = (int)floor(x - r), y0 = (int)floor(y - r), x1 = (int)ceil(x + r), y1 = (int)ceil(y + r);
	x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > W ? W : x1, y1 = y1 > H ? H : y1;
	if (x1 <= x0 || y1 <= y0)
		return;
	int opacity = AT.opacity * 255 / 100, flow = AT.flow * 255 / 100;
	uint32_t c = AT.fg & 0xffffff;
	for (int ty = y0 / TS; ty <= (y1 - 1) / TS; ty++)
		for (int tx = x0 / TS; tx <= (x1 - 1) / TS; tx++) {
			int t = ty * ntx + tx;
			if (!st_orig[t]) {   /* (the tile as it was before the stroke, and kept for the history) */
				hist_tile(D, l, tx, ty);
				uint32_t *cur = comp_tile(D->ci, l, tx, ty, 0);
				if (cur) {
					if (!(st_orig[t] = malloc(TS * TS * 4)))
						continue;
					memcpy(st_orig[t], cur, TS * TS * 4);
				} else
					st_orig[t] = zero_tile;
				if (!(st_cov[t] = calloc(TS * TS, 1)))
					continue;
			}
			uint32_t *px = comp_tile(D->ci, l, tx, ty, AT.tool != AT_ERASER);
			if (!px)
				continue;
			for (int yy = (ty * TS > y0 ? ty * TS : y0); yy < (ty + 1) * TS && yy < y1; yy++)
				for (int xx = (tx * TS > x0 ? tx * TS : x0); xx < (tx + 1) * TS && xx < x1; xx++) {
					double dx = xx + 0.5 - x, dy = yy + 0.5 - y, dd = sqrt(dx * dx + dy * dy);
					double a;
					if (AT.tool == AT_PENCIL)
						a = dd <= r ? 1 : 0;
					else if (dd >= r + 0.5)
						a = 0;
					else if (dd <= r * hard)
						a = dd > r - 0.5 && hard >= 1 ? r + 0.5 - dd : 1;   /* (a hard edge, smoothed over a pixel) */
					else {
						double u = (dd - r * hard) / (r - r * hard + 1e-9);
						u = u > 1 ? 1 : u;
						a = 1 - u * u * (3 - 2 * u);   /* (smoothstep to the edge) */
					}
					int ai = (int)(a * flow) * sel_at(D, xx, yy) / 255;
					if (ai <= 0)
						continue;
					int k = (yy % TS) * TS + xx % TS;
					uint8_t *cov = &st_cov[t][k];
					int nc = *cov + (opacity - *cov) * ai / 255;   /* (towards the stroke's opacity, never past it) */
					if (nc <= *cov)
						continue;
					*cov = (uint8_t)nc;
					uint32_t o = st_orig[t][k];
					if (AT.tool == AT_ERASER) {   /* (what was there, less the coverage) */
						uint32_t keep = 255 - (uint32_t)nc, out = 0;
						for (int sh = 0; sh < 32; sh += 8)
							out |= (((o >> sh & 255) * keep + 127) / 255) << sh;
						px[k] = out;
					} else if (l->lock_alpha) {   /* (only where it had colour: its alpha kept) */
						uint32_t oa = o >> 24;
						if (!oa)
							continue;
						uint32_t pc = comp_blend_px(o, (oa << 24) | ((c >> 16 & 255) * oa / 255) << 16 | ((c >> 8 & 255) * oa / 255) << 8 | (c & 255) * oa / 255,
						                            CB_NORMAL, nc);
						px[k] = (oa << 24) | (pc & 0xffffff);
					} else
						px[k] = comp_blend_px(o, 0xff000000u | c, CB_NORMAL, nc);
				}
		}
	view_damage(D, x0, y0, x1 - x0, y1 - y0);
}

/* the stroke from the last dab to (x, y): dabs a quarter of the brush apart */
static void stroke_to(double x, double y)
{
	double dx = x - ilast_x, dy = y - ilast_y, len = sqrt(dx * dx + dy * dy);
	double step = AT.size * 0.25;
	if (step < 1)
		step = 1;
	double t = dab_left;
	while (t <= len) {
		dab(ilast_x + dx * (len > 0 ? t / len : 0), ilast_y + dy * (len > 0 ? t / len : 0));
		t += step;
	}
	dab_left = t - len;
	ilast_x = x, ilast_y = y;
}

/* ---------- the other tools ---------- */

static void pick_color(int x, int y, int to_bg)
{
	uint32_t p = 0;
	if (x < 0 || y < 0 || x >= comp_width(D->ci) || y >= comp_height(D->ci))
		return;
	comp_render(D->ci, x, y, 1, 1, &p, 1);
	uint32_t a = p >> 24;
	if (!a)
		return;
	uint32_t c = 0;
	for (int sh = 0; sh < 24; sh += 8) {
		uint32_t v = ((p >> sh & 255) * 255 + a / 2) / a;
		c |= (v > 255 ? 255 : v) << sh;
	}
	if (to_bg)
		AT.bg = c;
	else
		AT.fg = c;
	adv_colors_changed();
}

/* the paint bucket: the pixels like the one clicked, touching it, in the foreground colour (in the selection) */
static void bucket(int x, int y)
{
	CompLayer *l = comp_layer(D->ci, D->active);
	int W = comp_width(D->ci), H = comp_height(D->ci);
	if (!l || l->kind != CL_PIXELS || x < 0 || y < 0 || x >= W || y >= H)
		return;
	uint8_t *keep = D->sel;   /* (the wand's work, borrowed: its result as a mask, the selection put back) */
	int sx = D->sel_x, sy = D->sel_y, sw = D->sel_w, sh = D->sel_h;
	D->sel = NULL;
	sel_wand(D, x, y, AT.tolerance, AT.contiguous, AT.sample_all, 0);
	uint8_t *m = D->sel;
	D->sel = keep, D->sel_x = sx, D->sel_y = sy, D->sel_w = sw, D->sel_h = sh;
	if (!m)
		return;
	hist_begin(D, _("Paint Bucket"));
	int ntx = comp_tiles_x(D->ci), opacity = AT.opacity * 255 / 100;
	for (int ty = 0; ty < comp_tiles_y(D->ci); ty++)
		for (int tx = 0; tx < ntx; tx++) {
			int any = 0;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H && !any; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++)
					if (m[(size_t)yy * (size_t)W + (size_t)xx] && sel_at(D, xx, yy)) {
						any = 1;
						break;
					}
			if (!any)
				continue;
			hist_tile(D, l, tx, ty);
			uint32_t *px = comp_tile(D->ci, l, tx, ty, 1);
			if (!px)
				continue;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++) {
					int a = m[(size_t)yy * (size_t)W + (size_t)xx] * sel_at(D, xx, yy) / 255 * opacity / 255;
					if (a)
						px[(yy % TS) * TS + xx % TS] = comp_blend_px(px[(yy % TS) * TS + xx % TS], 0xff000000u | AT.fg, CB_NORMAL, a);
				}
		}
	free(m);
	hist_end(D);
	view_damage(D, 0, 0, W, H);
}

/* the gradient: foreground to background along the line dragged, linear or radial, over the layer (in the selection) */
static void fill_gradient(double x0, double y0, double x1, double y1)
{
	CompLayer *l = comp_layer(D->ci, D->active);
	int W = comp_width(D->ci), H = comp_height(D->ci);
	if (!l || l->kind != CL_PIXELS)
		return;
	double dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	if (len2 < 1)
		return;
	hist_begin(D, _("Gradient"));
	int opacity = AT.opacity * 255 / 100, ntx = comp_tiles_x(D->ci);
	for (int ty = D->sel_y / TS; ty <= (D->sel_y + D->sel_h - 1) / TS && ty < comp_tiles_y(D->ci); ty++)
		for (int tx = D->sel_x / TS; tx <= (D->sel_x + D->sel_w - 1) / TS && tx < ntx; tx++) {
			hist_tile(D, l, tx, ty);
			uint32_t *px = comp_tile(D->ci, l, tx, ty, 1);
			if (!px)
				continue;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++) {
					int a = sel_at(D, xx, yy) * opacity / 255;
					if (!a)
						continue;
					double t = AT.grad_kind ? sqrt(((xx + 0.5 - x0) * (xx + 0.5 - x0) + (yy + 0.5 - y0) * (yy + 0.5 - y0)) / len2)
					                        : ((xx + 0.5 - x0) * dx + (yy + 0.5 - y0) * dy) / len2;
					t = t < 0 ? 0 : t > 1 ? 1 : t;
					uint32_t c = 0;
					for (int sh = 0; sh < 24; sh += 8)
						c |= (uint32_t)lround((AT.fg >> sh & 255) * (1 - t) + (AT.bg >> sh & 255) * t) << sh;
					int k = (yy % TS) * TS + xx % TS;
					px[k] = comp_blend_px(px[k], 0xff000000u | c, CB_NORMAL, a);
				}
		}
	comp_trim(D->ci, l);
	hist_end(D);
	view_damage(D, 0, 0, W, H);
}

/* the move tool: the layer (or what's selected of it) where it was, shifted by (dx, dy) */
static void move_to(int dx, int dy)
{
	CompLayer *l = comp_layer(D->ci, D->active);
	int W = comp_width(D->ci), H = comp_height(D->ci), ntx = comp_tiles_x(D->ci);
	if (!l || !mv_px)
		return;
	for (int ty = 0; ty < comp_tiles_y(D->ci); ty++)
		for (int tx = 0; tx < ntx; tx++) {
			hist_tile(D, l, tx, ty);
			uint32_t *px = comp_tile(D->ci, l, tx, ty, 0);
			int need = 0;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H && !need; yy++)   /* (anything to put here?) */
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++) {
					int sx = xx - dx, sy = yy - dy;
					uint32_t moved = sx >= 0 && sy >= 0 && sx < W && sy < H ? mv_px[(size_t)sy * (size_t)W + (size_t)sx] : 0;
					uint32_t still = mv_px[(size_t)yy * (size_t)W + (size_t)xx];
					if (moved || (mv_sel && still)) {
						need = 1;
						break;
					}
				}
			if (!need && !px)
				continue;
			if (!px && !(px = comp_tile(D->ci, l, tx, ty, 1)))
				continue;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++) {
					int sx = xx - dx, sy = yy - dy, in = sx >= 0 && sy >= 0 && sx < W && sy < H;
					uint32_t v;
					if (!mv_sel)
						v = in ? mv_px[(size_t)sy * (size_t)W + (size_t)sx] : 0;
					else {   /* (what wasn't selected stays; what was moves over it) */
						size_t here = (size_t)yy * (size_t)W + (size_t)xx;
						uint32_t base = mv_px[here], m = mv_sel[here];
						uint32_t keep = 255 - m, b = 0;
						for (int sh = 0; sh < 32; sh += 8)
							b |= (((base >> sh & 255) * keep + 127) / 255) << sh;
						v = b;
						if (in) {
							size_t from = (size_t)sy * (size_t)W + (size_t)sx;
							uint32_t s = mv_px[from], sm = mv_sel[from], sc = 0;
							for (int sh = 0; sh < 32; sh += 8)
								sc |= (((s >> sh & 255) * sm + 127) / 255) << sh;
							v = comp_blend_px(b, sc, CB_NORMAL, 255);
						}
					}
					px[(yy % TS) * TS + xx % TS] = v;
				}
		}
	if (mv_sel && D->sel) {   /* (the selection moves with it) */
		memset(D->sel, 0, (size_t)W * (size_t)H);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				int sx = x - dx, sy = y - dy;
				if (sx >= 0 && sy >= 0 && sx < W && sy < H)
					D->sel[(size_t)y * (size_t)W + (size_t)x] = mv_sel[(size_t)sy * (size_t)W + (size_t)sx];
			}
		sel_bounds(D);
	}
	mv_dx = dx, mv_dy = dy;
	view_damage(D, 0, 0, W, H);
}

static void crop_to(int x, int y, int w, int h)
{
	if (w < 1 || h < 1)
		return;
	CompImage *n = comp_reframe(D->ci, x, y, w, h);
	if (!n)
		return;
	view_free_doc(D);
	hist_begin(D, _("Crop"));
	hist_whole(D, n);
	hist_end(D);
	D->sx = 0, D->sy = 0;
	view_damage(D, 0, 0, w, h);
}

/* ---------- the pointer ---------- */

static int sel_mode_of(unsigned state)
{
	int shift = state & ShiftMask, alt = state & Mod1Mask;
	return shift && alt ? 3 : shift ? 1 : alt ? 2 : AT.sel_mode;
}

static void press_wheel(Widget *w, const XButtonEvent *b, int x, int y)
{
	if (b->state & (ControlMask | Mod1Mask))
		view_zoom(D->zoom * (b->button == Button4 ? 1.25 : 0.8), x, y);
	else if (b->state & ShiftMask)
		D->sx += (b->button == Button4 ? -48 : 48) / D->zoom;
	else
		D->sy += (b->button == Button4 ? -48 : 48) / D->zoom;
	ui_damage(w);
}

static int press_bar(Widget *w, const XButtonEvent *b)   /* (1: on one of the bars, and taken) */
{
	if (b->x >= w->x + w->w - 2 - SB && b->button == Button1) {
		bar_held = 1;
		ui_bar_press(&vb, b->y - w->y - 2, w->h - 4 - SB);
		return 1;
	}
	if (b->y >= w->y + w->h - 2 - SB && b->button == Button1) {
		bar_held = 2;
		ui_bar_press(&hb, b->x - w->x - 2, w->w - 4 - SB);
		return 1;
	}
	return 0;
}

/* the move tool pressed: the layer and the selection kept as they are, to be shifted from there */
static void move_start(CompLayer *l)
{
	if (!l || l->kind != CL_PIXELS) {
		drag = 0;
		return;
	}
	int W = comp_width(D->ci), H = comp_height(D->ci);
	mv_px = malloc(sizeof *mv_px * (size_t)W * (size_t)H);
	mv_sel = D->sel ? malloc((size_t)W * (size_t)H) : NULL;
	if (!mv_px || (D->sel && !mv_sel)) {
		free(mv_px);
		free(mv_sel);
		mv_px = NULL, mv_sel = NULL, drag = 0;
		return;
	}
	for (int yy = 0; yy < H; yy++)
		for (int xx = 0; xx < W; xx++)
			mv_px[(size_t)yy * (size_t)W + (size_t)xx] = comp_get(D->ci, l, xx, yy);
	if (mv_sel)
		memcpy(mv_sel, D->sel, (size_t)W * (size_t)H);
	hist_begin(D, _("Move"));
	if (mv_sel)
		hist_selection(D);
	mv_dx = mv_dy = 0;
}

/* the tool in hand pressed at (x, y); drag cleared where nothing's to be dragged */
static void press_tool(const XButtonEvent *b, int x, int y)
{
	int tool = btn == Button2 ? AT_HAND : AT.tool;
	CompLayer *l = comp_layer(D->ci, D->active);
	switch (tool) {
	case AT_BRUSH: case AT_PENCIL: case AT_ERASER:
		if (!l || l->kind != CL_PIXELS || !l->visible || stroke_start()) {
			drag = 0;
			break;
		}
		hist_begin(D, tool == AT_ERASER ? _("Eraser") : tool == AT_PENCIL ? _("Pencil") : _("Brush Tool"));
		ilast_x = ix0, ilast_y = iy0, dab_left = 0;
		dab(ix0, iy0);
		dab_left = AT.size * 0.25;
		break;
	case AT_LASSO:
		nlasso = 0;
		break;
	case AT_MOVE:
		for (int i = comp_count(D->ci) - 1; AT.auto_select && i >= 0; i--) {   /* (the uppermost layer with something there) */
			CompLayer *t = comp_layer(D->ci, i);
			if (t->visible && t->kind == CL_PIXELS && ix0 >= 0 && iy0 >= 0 && ix0 < comp_width(D->ci) && iy0 < comp_height(D->ci) &&
			    comp_get(D->ci, t, (int)ix0, (int)iy0) >> 24) {
				D->active = i, l = t;
				break;
			}
		}
		move_start(l);
		break;
	case AT_WAND:
		hist_begin(D, _("Magic Wand"));
		hist_selection(D);
		sel_wand(D, (int)ix0, (int)iy0, AT.tolerance, AT.contiguous, AT.sample_all, sel_mode_of(b->state));
		hist_end(D);
		drag = 0;
		break;
	case AT_PICK:
		pick_color((int)ix0, (int)iy0, b->state & Mod1Mask);
		drag = 1;
		break;
	case AT_BUCKET:
		bucket((int)ix0, (int)iy0);
		drag = 0;
		break;
	case AT_ZOOM:
		view_zoom(D->zoom * ((b->state & Mod1Mask) ? 0.5 : 2), x, y);
		drag = 0;
		break;
	}
}

static void press(Widget *w, const XButtonEvent *b)
{
	int x = dpx(b->x) - cw_x(), y = dpx(b->y) - cw_y();
	if (drag || xform_dragging())   /* (another button during a drag: the drag's buffers were sized for it alone) */
		return;
	if (b->button == Button4 || b->button == Button5) {
		press_wheel(w, b, x, y);
		return;
	}
	if (press_bar(w, b))
		return;
	if (b->button != Button1 && b->button != Button2)
		return;
	if (b->button == Button1 && xform_active(D)) {
		xform_press(to_img_x(x), to_img_y(y), D->zoom, b->state);
		return;
	}
	drag = 1, btn = b->button, mods = (int)b->state, square = 0;
	sx0 = sx1 = x, sy0 = sy1 = y;
	ix0 = to_img_x(x), iy0 = to_img_y(y);
	press_tool(b, x, y);
	if (on_change)
		on_change();
	ui_damage(w);
}

static void motion_bar(Widget *w, XEvent *e)
{
	if (bar_held == 1)
		ui_bar_motion(&vb, e->xmotion.y - w->y - 2);
	else
		ui_bar_motion(&hb, e->xmotion.x - w->x - 2);
}

static void lasso_add(double ix, double iy)
{
	if (nlasso == classo) {
		int more = classo ? classo * 2 : 256;
		int *nl = realloc(lasso, sizeof *nl * 2 * (size_t)more);
		if (!nl)
			return;
		lasso = nl, classo = more;
	}
	lasso[2 * nlasso] = (int)lround(ix), lasso[2 * nlasso + 1] = (int)lround(iy);
	nlasso++;
}

static void move_done(void)
{
	free(mv_px);
	free(mv_sel);
	mv_px = NULL, mv_sel = NULL;
	comp_trim(D->ci, comp_layer(D->ci, D->active));
	hist_end(D);
}

/* (several one after another are one move, made again from where the first began: one step to undo, and what goes off
   the picture's edge comes back with it) */
void view_nudge(int dx, int dy)
{
	static Doc *was;
	static unsigned step;
	static int sum_x, sum_y;
	if (!D || drag)
		return;
	if (D == was && D->steps == step && D->at == D->nhist && D->at > 0 && hist_undo(D))
		sum_x += dx, sum_y += dy;
	else
		sum_x = dx, sum_y = dy;
	CompLayer *l = comp_layer(D->ci, D->active);
	was = NULL;
	move_start(l);
	if (!mv_px)
		return;
	move_to(sum_x, sum_y);
	move_done();
	was = D, step = D->steps;
}

static void motion_tool(int x, int y)
{
	int tool = btn == Button2 ? AT_HAND : AT.tool;
	double ix = to_img_x(x), iy = to_img_y(y);
	switch (tool) {
	case AT_BRUSH: case AT_PENCIL: case AT_ERASER:
		if (mods & ShiftMask)   /* (a straight line from where it began) */
			ix = (fabs(ix - ix0) > fabs(iy - iy0)) ? ix : ix0, iy = (fabs(ix - ix0) > fabs(iy - iy0)) ? iy0 : iy;
		stroke_to(ix, iy);
		break;
	case AT_HAND:
		D->sx = ix0 - x / D->zoom, D->sy = iy0 - y / D->zoom;
		break;
	case AT_LASSO:
		lasso_add(ix, iy);
		break;
	case AT_MOVE:
		if ((int)lround(ix - ix0) != mv_dx || (int)lround(iy - iy0) != mv_dy)
			move_to((int)lround(ix - ix0), (int)lround(iy - iy0));
		break;
	case AT_PICK:
		pick_color((int)ix, (int)iy, mods & Mod1Mask);
		if (on_change)
			on_change();
		break;
	}
}

static void motion(Widget *w, XEvent *e)
{
	int x = dpx(e->xmotion.x) - cw_x(), y = dpx(e->xmotion.y) - cw_y();
	if (bar_held) {
		motion_bar(w, e);
		return;
	}
	int moved = x != mouse_x || y != mouse_y;
	mouse_x = x, mouse_y = y;
	if (xform_dragging()) {
		xform_motion(to_img_x(x), to_img_y(y), e->xmotion.state);
		if (on_change)
			on_change();
		return;
	}
	if (!drag) {
		if (moved && (AT.tool == AT_BRUSH || AT.tool == AT_PENCIL || AT.tool == AT_ERASER))
			ui_damage(w);
		if (on_change)
			on_change();   /* (the status bar: where the pointer is) */
		return;
	}
	sx1 = x, sy1 = y;
	/* (Shift: a square, a circle; held already when it began, with something selected, it's to add to that) */
	square = (AT.tool == AT_MARQUEE || AT.tool == AT_ELLIPSE) && e->xmotion.state & ShiftMask && !(mods & ShiftMask && D->sel);
	motion_tool(x, y);
	ui_damage(w);
}

static void release_marquee(int ellipse, int click, double ix1, double iy1)
{
	hist_begin(D, click ? _("Deselect") : ellipse ? _("Elliptical Marquee") : _("Rectangular Marquee"));
	hist_selection(D);
	if (click && sel_mode_of((unsigned)mods) == 0)
		sel_none(D);
	else if (!click) {
		int a = (int)lround(fmin(ix0, ix1)), b = (int)lround(fmin(iy0, iy1));
		int c = (int)lround(fmax(ix0, ix1)), dd = (int)lround(fmax(iy0, iy1));
		sel_rect(D, a, b, c - a, dd - b, ellipse, sel_mode_of((unsigned)mods));
	}
	hist_end(D);
}

static void release_lasso(void)
{
	hist_begin(D, _("Lasso"));
	hist_selection(D);
	if (nlasso >= 3)
		sel_poly(D, lasso, nlasso, sel_mode_of((unsigned)mods));
	else if (sel_mode_of((unsigned)mods) == 0)
		sel_none(D);
	hist_end(D);
	nlasso = 0;
}

static void release_crop(double ix1, double iy1)
{
	int a = (int)lround(fmax(0, fmin(ix0, ix1))), b = (int)lround(fmax(0, fmin(iy0, iy1)));
	int c = (int)lround(fmin(comp_width(D->ci), fmax(ix0, ix1))), dd = (int)lround(fmin(comp_height(D->ci), fmax(iy0, iy1)));
	crop_to(a, b, c - a, dd - b);
}

static void release_tool(void)
{
	int tool = btn == Button2 ? AT_HAND : AT.tool;
	double ix1, iy1;
	drag_end(&ix1, &iy1);
	int click = abs(sx1 - sx0) < 3 && abs(sy1 - sy0) < 3;
	switch (tool) {
	case AT_BRUSH: case AT_PENCIL: case AT_ERASER:
		if (D->ci && comp_layer(D->ci, D->active))
			comp_trim(D->ci, comp_layer(D->ci, D->active));
		stroke_free();
		hist_end(D);
		break;
	case AT_MARQUEE: case AT_ELLIPSE:
		release_marquee(tool == AT_ELLIPSE, click, ix1, iy1);
		break;
	case AT_LASSO:
		release_lasso();
		break;
	case AT_MOVE:
		move_done();
		break;
	case AT_GRADIENT:
		if (!click)
			fill_gradient(ix0, iy0, ix1, iy1);
		break;
	case AT_CROP:
		if (!click)
			release_crop(ix1, iy1);
		break;
	}
}

static void release(Widget *w)
{
	if (bar_held) {
		ui_bar_release(bar_held == 1 ? &vb : &hb);
		bar_held = 0;
		return;
	}
	if (xform_dragging()) {
		xform_release();
		ui_damage(w);
		return;
	}
	if (!drag)
		return;
	drag = 0;
	release_tool();
	if (on_change)
		on_change();
	ui_damage(w);
}

static int event(Widget *w, XEvent *e)
{
	if (!D)
		return 1;
	switch (e->type) {
	case ButtonPress: press(w, &e->xbutton); break;
	case MotionNotify: motion(w, e); break;
	case ButtonRelease: release(w); break;
	}
	return 1;
}

/* ---------- the rest ---------- */

int view_dragging(void) { return drag || xform_dragging(); }

void view_status(char *out, size_t n)
{
	if (!D || mouse_x < 0) {
		*out = 0;
		return;
	}
	int x = (int)floor(to_img_x(mouse_x)), y = (int)floor(to_img_y(mouse_y));
	snprintf(out, n, "X: %d  Y: %d", x, y);
}

void view_zoom(double z, int cx, int cy)
{
	if (!D)
		return;
	z = z < 0.01 ? 0.01 : z > 32 ? 32 : z;
	/* (to the nearest of the zooms people expect, close to the one asked for) */
	static const double stops[] = {0.0125, 0.02, 0.03, 0.04, 0.05, 0.0625, 0.0833, 0.125, 0.1667, 0.25, 0.3333, 0.5, 0.6667, 1,
	                               2, 3, 4, 5, 6, 7, 8, 12, 16, 32};
	for (size_t i = 0; i < sizeof stops / sizeof *stops; i++)
		if (fabs(z - stops[i]) / stops[i] < 0.12)
			z = stops[i];
	if (cx < 0)
		cx = cw_w() / 2, cy = cw_h() / 2;
	double ix = to_img_x(cx), iy = to_img_y(cy);
	D->zoom = z;
	D->sx = ix - cx / z, D->sy = iy - cy / z;
	clamp_scroll();
	ui_damage(cw);
	if (on_change)
		on_change();
}

void view_middle(double *x, double *y)
{
	double x1 = to_img_x(cw_w()), y1 = to_img_y(cw_h()), w = comp_width(D->ci), h = comp_height(D->ci);
	*x = (fmax(D->sx, 0) + fmin(x1, w)) / 2, *y = (fmax(D->sy, 0) + fmin(y1, h)) / 2;
}

void view_fit(void)
{
	if (!D)
		return;
	double z = fmin((double)cw_w() / comp_width(D->ci), (double)cw_h() / comp_height(D->ci));
	D->zoom = z > 1 ? 1 : z;
	clamp_scroll();
	ui_damage(cw);
	if (on_change)
		on_change();
}

void view_show(Doc *d)
{
	ui_bar_release(&vb), ui_bar_release(&hb), bar_held = 0;   /* (they were the other picture's) */
	D = d;
	if (d) {
		d->dirty = 1, d->dirty_x0 = 0, d->dirty_y0 = 0, d->dirty_x1 = comp_width(d->ci), d->dirty_y1 = comp_height(d->ci);
		comp_damage_all(d->ci);
	}
	if (cw)
		ui_damage(cw);
}

void view_tool_changed(void)
{
	if (cw)
		ui_damage(cw);
}

void view_on_change(void (*cb)(void)) { on_change = cb; }

void view_layout(int x, int y, int w, int h)
{
	cw->x = x, cw->y = y, cw->w = w, cw->h = h;
	clamp_scroll();
}

Widget *view_new(UiWindow *uw)
{
	cw = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	cw->mid_drag = 1;   /* (panning) */
	cw->draw = draw;
	cw->event = event;
	cw->keep_ltr = 1;   /* (the picture as it is, in a window laid out right to left) */
	return cw;
}
