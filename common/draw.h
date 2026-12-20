/* Drawing: the Windows 2000 look is built from flat fills, one-pixel lines and two-ring bevels. */
#ifndef DESKPAD_DRAW_H
#define DESKPAD_DRAW_H

#include <X11/Xlib.h>
#include <X11/extensions/Xrender.h>

typedef struct { unsigned char r, g, b; } RGB;

/* an off-screen buffer kept between redraws (no new pixmap every time), with its XRender
 * picture for text and gradients; it only grows, so resizing a window doesn't churn it */
typedef struct { Pixmap pm; Picture pic; int w, h; } Surface;

/* the classic palette (Windows Standard scheme; High Contrast Black when Accessibility Options says so) */
extern RGB C_FACE, C_HILIGHT, C_LIGHT, C_SHADOW, C_DKSHADOW, C_TEXT, C_WINDOW, C_DESKTOP,
    C_ACTIVE1, C_ACTIVE2, C_INACTIVE1, C_INACTIVE2, C_CAPTEXT, C_INCAPTEXT, C_GRAYTEXT, C_SELECT,
    C_SELTEXT;

enum Bevel {
	BEVEL_WINDOW,   /* window frames: light/white outside, dark/shadow inside */
	BEVEL_RAISED,   /* buttons */
	BEVEL_PRESSED,  /* buttons held down */
	BEVEL_SUNKEN,   /* fields, client edges */
	BEVEL_THIN_IN,  /* one ring: the tray, status panes */
	BEVEL_THIN_OUT,
};

void draw_init(Display *dpy, int screen);
int draw_high_contrast(void);
void draw_palette_reload(void);   /* (the setting changed: the palette as it says now; redraw everything) */   /* (the palette's High Contrast Black: pictures and fixed colours may want to follow) */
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
void draw_scratch_end(void);

#endif
