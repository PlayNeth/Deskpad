/* Drawing: the Windows 2000 look is built from flat fills, one-pixel lines and two-ring bevels. */
#ifndef DESKPAD_DRAW_H
#define DESKPAD_DRAW_H

#include <X11/Xlib.h>
#include <X11/extensions/Xrender.h>

typedef struct { unsigned char r, g, b; } RGB;
static inline RGB rgb(unsigned c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }   /* (0xrrggbb) */

/* an off-screen buffer kept between redraws (no new pixmap every time), with its XRender
 * picture for text and gradients; it only grows, so resizing a window doesn't churn it */
typedef struct { Pixmap pm; Picture pic; int w, h; int mirror; } Surface;
/* mirror: the drawing is flipped left to right on its way to the screen (a window laid out right to left, as Arabic
   Windows has them): text (font_draw) and icons (icons_draw) drawn into it are drawn flipped where they go, so that
   flip puts them back the right way round, and everything else (where things are, which side a box is on) comes
   out mirrored; other pictures are kept the right way round with draw_upright or draw_composite_upright. Set by
   whoever owns the surface. */

/* src (w x h from its 0, 0) laid over d at dx, dy (screen pixels), flipped left to right; _part: from sx, sy of it */
void draw_flipped(const Surface *d, Picture src, int dx, int dy, int w, int h);
void draw_flipped_part(const Surface *d, Picture src, int sx, int sy, int dx, int dy, int w, int h);
/* what's behind everything (w x h, screen pixels, drawn as it's to be seen): laid in first, flipped in a mirrored surface, so
   it's the right way round on the screen */
void draw_under(const Surface *s, Pixmap pm, int w, int h);
/* a picture of one's own to draw into first (ARGB, cleared to transparent, at least w x h, screen pixels): good until
   the next call */
Picture draw_scratch(int w, int h);
/* a picture (a photo, a preview) in a mirrored surface, the right way round: draw_upright_begin with its place (its
   own units), the picture drawn there as usual, then draw_upright with the same place, which flips it where it is
   (both nothing, unmirrored) */
void draw_upright_begin(Surface *s, int x, int y, int w, int h);
void draw_upright(Surface *s, int x, int y, int w, int h);
/* src over s at x, y, w x h (its own units), through mask (None: none), as dcomposite does, but kept the right way round in
   a mirrored surface, as icons_draw keeps an icon (a translucent icon, an icon's shape tinted) */
void draw_composite_upright(Surface *s, Picture src, Picture mask, int x, int y, int w, int h);

/* the classic palette (Windows Standard scheme; High Contrast Black when Accessibility Options says so) */
extern RGB C_FACE, C_HILIGHT, C_LIGHT, C_SHADOW, C_DKSHADOW, C_TEXT, C_WINDOW, C_DESKTOP,
    C_ACTIVE1, C_ACTIVE2, C_INACTIVE1, C_INACTIVE2, C_CAPTEXT, C_INCAPTEXT, C_GRAYTEXT, C_SELECT,
    C_SELTEXT, C_INFO;   /* (C_INFO: behind a tooltip's text, or a balloon's) */

enum Bevel {
	BEVEL_WINDOW,   /* window frames: light/white outside, dark/shadow inside */
	BEVEL_RAISED,   /* buttons */
	BEVEL_PRESSED,  /* buttons held down */
	BEVEL_SUNKEN,   /* fields, client edges */
	BEVEL_THIN_IN,  /* one ring: the tray, status panes */
	BEVEL_THIN_OUT,
};

/* Scale: Accessibility Options' text size, for Deskpad's own programs (ui_init sets it; 100: none). Everything a
 * program does is in its own, logical, pixels (a widget at 10, 20, 75 x 23, Tahoma at 11 pixels...); the drawing
 * here, the fonts, icons and pictures, and the toolkit's windows and events turn them into the screen's at the
 * edge with X. dpx: a logical coordinate to the screen's (rounded down, so neighbours tile without a gap); dlg:
 * back. A program drawing with Xlib itself goes through the d* calls below, which scale the same. */
extern int draw_pct;
static inline int dpx(int v)
{
	return draw_pct == 100 ? v : (int)(v >= 0 ? (long)v * draw_pct / 100 : -((-(long)v * draw_pct + 99) / 100));
}
static inline int dlx(int p)   /* (the logical pixel whose screen pixels, dpx(v) to dpx(v + 1), hold p) */
{
	return draw_pct == 100 ? p : (int)(p >= 0 ? ((long)p * 100 + 99) / draw_pct : -1 - ((-(long)p - 1) * 100) / draw_pct);
}
static inline int dlw(int w)   /* (a size in the screen's pixels, logical: rounded up, so its last pixel is drawn) */
{
	return draw_pct == 100 || w <= 0 ? w : (int)(((long)w * 100 + draw_pct - 1) / draw_pct);
}
static inline int dpw(int x, int w)   /* (a length at x: its far edge scaled, less its near one) */
{
	return dpx(x + w) - dpx(x);
}
/* where logical 0, 0 falls in the drawable, in the screen's pixels (the window manager draws its pictures, scaled,
   at a place it works out in the screen's pixels: draw_at); dpX, dpY: a logical place to the screen's with it */
extern int draw_ox, draw_oy;
static inline int dpX(int x)
{
	return draw_ox + dpx(x);
}
static inline int dpY(int y)
{
	return draw_oy + dpx(y);
}
void draw_at(int ox, int oy, int pct);   /* (from here, logical pixels at that scale, from there) */
void draw_at_end(void);                  /* (back to how it was before draw_at: they nest) */
void draw_set_scale(int pct);
int draw_scale_setting(void);   /* (the text size set, 100-200: what ui_init gives draw_set_scale) */
void draw_event(XEvent *e);     /* an event's coordinates, the screen's, to logical ones (the toolkit's loop) */
/* Xlib's drawing, in logical pixels (the GC's colour; its line width, set as usual with XSetLineAttributes, logical
   too: 0 or 1 is one logical pixel) */
void dline(Drawable d, GC gc, int x1, int y1, int x2, int y2);
void drect(Drawable d, GC gc, int x, int y, int w, int h);         /* (as XDrawRectangle: w + 1 wide) */
void dfillrect(Drawable d, GC gc, int x, int y, int w, int h);
void dpoint(Drawable d, GC gc, int x, int y);
void dpoly(Drawable d, GC gc, const XPoint *pt, int n, int filled);   /* (XFillPolygon or XDrawLines) */
void darc(Drawable d, GC gc, int x, int y, int w, int h, int a1, int a2, int filled);   /* (filled: w x h exactly, evenly) */
void dfillrender(Picture p, int op, const XRenderColor *c, int x, int y, int w, int h);   /* (XRenderFillRectangle) */
void dcopy(Drawable src, Drawable dst, GC gc, int sx, int sy, int w, int h, int dx, int dy);
void dcomposite(int op, Picture src, Picture mask, Picture dst, int sx, int sy, int mx, int my, int dx, int dy, int w,
                int h);

void draw_init(Display *dpy, int screen);
void draw_palette_reload(void);   /* (the setting changed: the palette as it says now; redraw everything) */
Display *draw_display(void);
void surface_ensure(Surface *s, int w, int h);
void surface_free(Surface *s);
Picture solid_picture(RGB c);        /* a solid color source, cached */
unsigned long pixel(RGB c);
GC draw_gc(void);
void fill(Drawable d, int x, int y, int w, int h, RGB c);
void line(Drawable d, int x1, int y1, int x2, int y2, RGB c);
void bevel(Drawable d, int x, int y, int w, int h, enum Bevel b);
/* left-to-right (horizontal) or top-to-bottom gradient, one XRender request */
void gradient(Surface *s, int x, int y, int w, int h, RGB a, RGB b, int vertical);
/* the 50% white/face checkerboard of a pressed toggle (active taskbar button) */
void dither(Drawable d, int x, int y, int w, int h);
void draw_clip(Surface *s, int x, int y, int w, int h);   /* (lines, fills, text and pictures alike) */
void draw_unclip(Surface *s);
void draw_scratch_begin(void);   /* (a scratch pixmap of one's own: unclipped, until draw_scratch_end) */
/* the clip set aside: drawing into s (or another surface, given to both) reaches everywhere, until draw_clip_resume
   (s: where the clip goes back) */
void draw_clip_suspend(Surface *s);
void draw_clip_resume(Surface *s);
void draw_scratch_end(void);

#endif
