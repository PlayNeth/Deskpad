#include "draw.h"
#include "config.h"

RGB C_FACE = {212, 208, 200}, C_HILIGHT = {255, 255, 255}, C_LIGHT = {212, 208, 200},
          C_SHADOW = {128, 128, 128}, C_DKSHADOW = {64, 64, 64}, C_TEXT = {0, 0, 0},
          C_WINDOW = {255, 255, 255}, C_DESKTOP = {58, 110, 165}, C_ACTIVE1 = {10, 36, 106},
          C_ACTIVE2 = {166, 202, 240}, C_INACTIVE1 = {128, 128, 128}, C_INACTIVE2 = {192, 192, 192},
          C_CAPTEXT = {255, 255, 255}, C_INCAPTEXT = {212, 208, 200}, C_GRAYTEXT = {128, 128, 128},
          C_SELECT = {10, 36, 106}, C_SELTEXT = {255, 255, 255};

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
	static const RGB classic[17] = {{212, 208, 200}, {255, 255, 255}, {212, 208, 200}, {128, 128, 128}, {64, 64, 64},
	                                {0, 0, 0}, {255, 255, 255}, {58, 110, 165}, {10, 36, 106}, {166, 202, 240},
	                                {128, 128, 128}, {192, 192, 192}, {255, 255, 255}, {212, 208, 200},
	                                {128, 128, 128}, {10, 36, 106}, {255, 255, 255}};
	RGB *const all[17] = {&C_FACE, &C_HILIGHT, &C_LIGHT, &C_SHADOW, &C_DKSHADOW, &C_TEXT, &C_WINDOW, &C_DESKTOP,
	                      &C_ACTIVE1, &C_ACTIVE2, &C_INACTIVE1, &C_INACTIVE2, &C_CAPTEXT, &C_INCAPTEXT, &C_GRAYTEXT,
	                      &C_SELECT, &C_SELTEXT};
	for (int i = 0; i < 17; i++)   /* (the classic palette first: turned off again, it comes back) */
		*all[i] = classic[i];
	if (!on)
		return;
	C_FACE = C_LIGHT = C_WINDOW = C_DESKTOP = (RGB){0, 0, 0};
	C_HILIGHT = C_TEXT = C_CAPTEXT = C_SELTEXT = (RGB){255, 255, 255};
	C_SHADOW = (RGB){128, 128, 128}, C_DKSHADOW = (RGB){255, 255, 255};
	C_ACTIVE1 = C_ACTIVE2 = C_SELECT = (RGB){128, 0, 128};
	C_INACTIVE1 = C_INACTIVE2 = (RGB){0, 128, 0};
	C_INCAPTEXT = (RGB){255, 255, 255}, C_GRAYTEXT = (RGB){0, 255, 0};
}

void draw_palette_reload(void)
{
	high_contrast();
}

int draw_high_contrast(void)
{
	return C_FACE.r == 0 && C_FACE.g == 0 && C_FACE.b == 0;
}

void draw_init(Display *d, int screen)
{
	high_contrast();
	dpy = d;
	vis = DefaultVisual(dpy, screen);
	gc = XCreateGC(dpy, RootWindow(dpy, screen), 0, NULL);
	mask_info(vis->red_mask, &rshift, &rbits);
	mask_info(vis->green_mask, &gshift, &gbits);
	mask_info(vis->blue_mask, &bshift, &bbits);
	format = XRenderFindVisualFormat(dpy, vis);
	/* the pressed-toggle checkerboard: white where x+y is even, face color otherwise */
	dither_tile = XCreatePixmap(dpy, RootWindow(dpy, screen), 2, 2, (unsigned)DefaultDepth(dpy, screen));
	XSetForeground(dpy, gc, pixel(C_FACE));
	XFillRectangle(dpy, dither_tile, gc, 0, 0, 2, 2);
	XSetForeground(dpy, gc, pixel(C_HILIGHT));
	XDrawPoint(dpy, dither_tile, gc, 0, 0);
	XDrawPoint(dpy, dither_tile, gc, 1, 1);
	XGCValues v = {.fill_style = FillTiled, .tile = dither_tile};
	tile_gc = XCreateGC(dpy, RootWindow(dpy, screen), GCFillStyle | GCTile, &v);
}

void surface_ensure(Surface *s, int w, int h)
{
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
	XFillRectangle(dpy, d, gc, x, y, (unsigned)w, (unsigned)h);
}

void line(Drawable d, int x1, int y1, int x2, int y2, RGB c)
{
	XSetForeground(dpy, gc, pixel(c));
	XDrawLine(dpy, d, gc, x1, y1, x2, y2);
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
	XRenderComposite(dpy, PictOpSrc, g, None, s->pic, 0, 0, 0, 0, x, y, (unsigned)w, (unsigned)h);
	XRenderFreePicture(dpy, g);
}

/* everything drawn from here on stays inside (x, y, w, h) of `s`, until draw_unclip */
/* clips nest: a widget clipping itself inside a clipped redraw gets the overlap, and its unclip puts the
 * redraw's back */
#define CLIP_DEPTH 8
static XRectangle clip_stack[CLIP_DEPTH], clip_r;
static char clip_was[CLIP_DEPTH];
static int clip_depth, clipped;

static void set_clip(Surface *s)
{
	if (clipped) {
		XSetClipRectangles(dpy, gc, 0, 0, &clip_r, 1, Unsorted);
		XSetClipRectangles(dpy, tile_gc, 0, 0, &clip_r, 1, Unsorted);
		XRenderSetPictureClipRectangles(dpy, s->pic, 0, 0, &clip_r, 1);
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
	clipped = 1;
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
		XSetClipRectangles(dpy, gc, 0, 0, &clip_r, 1, Unsorted);
		XSetClipRectangles(dpy, tile_gc, 0, 0, &clip_r, 1, Unsorted);
	}
}

void dither(Drawable d, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	XSetTSOrigin(dpy, tile_gc, x, y);
	XFillRectangle(dpy, d, tile_gc, x, y, (unsigned)w, (unsigned)h);
}
