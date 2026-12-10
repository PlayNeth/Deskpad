/* Pictures in memory, and drawing on them: the drawing tools of Paint and of the screenshot's editor. A picture
 * is 32-bit pixels, 0xAARRGGBB, opaque. A shape is first worked out as a cover, how much of each pixel it covers
 * (smooth edges, or Paint's hard ones), then painted on the picture in a colour (SSE2: four pixels at a time). */
#ifndef DESKPAD_RASTER_H
#define DESKPAD_RASTER_H
#include <stdint.h>
#include <X11/Xlib.h>
#include "image.h"   /* (Image: the wallpaper's own kind of picture; here always opaque, w * h pixels, row after row) */

int img_alloc(Image *im, int w, int h);   /* 0 on success; filled white */
void img_free(Image *im);
int img_copy(Image *dst, const Image *src);
/* a part of it as a new picture (x, y, w, h clipped to it) */
int img_crop(Image *dst, const Image *src, int x, int y, int w, int h);
void img_fill_rect(Image *im, int x, int y, int w, int h, uint32_t c);
/* src's pixels onto im at (x, y); key: a colour left out (Paint's transparent selection), or -1 */
void img_blit(Image *im, const Image *src, int x, int y, long key);

/* how much of each pixel a shape covers (0..255), over the box it may reach */
typedef struct {
	int x, y, w, h;
	uint8_t *a;
} Cover;

int cover_init(Cover *m, int x, int y, int w, int h);   /* (the box clipped to 0..cw x 0..ch by the caller) */
void cover_free(Cover *m);
/* shapes, each added to what the cover has (the most of either). aa: smooth edges; otherwise each pixel is in or out.
   width: the stroke's; 0 for a filled shape */
void cover_line(Cover *m, float x0, float y0, float x1, float y1, float width, int aa);
void cover_rect(Cover *m, float x0, float y0, float x1, float y1, float width, int aa);
void cover_round_rect(Cover *m, float x0, float y0, float x1, float y1, float radius, float width, int aa);
void cover_ellipse(Cover *m, float x0, float y0, float x1, float y1, float width, int aa);
void cover_polygon(Cover *m, const float *xy, int n, int aa);   /* filled (even-odd) */
/* a one-pixel line, as Paint's pencil (no ends doubled) */
void cover_pixel_line(Cover *m, int x0, int y0, int x1, int y1);

enum { PAINT_NORMAL, PAINT_HIGHLIGHT };   /* highlight: the colour multiplied in, as a marker pen */
/* the cover in colour c on the picture; alpha 0..255 scales it */
void img_paint(Image *im, const Cover *m, uint32_t c, int alpha, int mode);

/* a box made of blocks of `block` pixels, each the average of its own */
void img_pixelate(Image *im, int x, int y, int w, int h, int block);
/* the area of like colour around (x, y) (within tol per channel) made c: Paint's Fill With Color */
void img_flood(Image *im, int x, int y, uint32_t c, int tol, int box[4]);   /* (box: x, y, w, h of what changed) */

/* a part of the picture kept, to be put back (undo) */
typedef struct {
	int x, y, w, h;
	uint32_t *px;
} Patch;

int patch_save(Patch *p, const Image *im, int x, int y, int w, int h);
void patch_swap(Patch *p, Image *im);   /* the picture's part and the kept one change places (undo, then redo) */
void patch_free(Patch *p);

/* text in a font (fontconfig's pattern, its size in pixels) drawn on the picture: smooth, or not */
struct BFont;
void img_text(Image *im, Display *d, struct BFont *f, int x, int baseline, const char *s, uint32_t c, int aa);

/* the picture shown: put in an X pixmap of the screen's depth (the part x, y, w, h of it) */
void img_upload(const Image *im, Display *d, Drawable dst, GC gc, int x, int y, int w, int h);
/* the screen (or a part of it) as a picture */
int img_grab(Image *im, Display *d, Drawable src, int x, int y, int w, int h);
#endif
