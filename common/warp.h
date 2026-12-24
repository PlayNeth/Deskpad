/* A picture scaled, turned, skewed or mirrored: put through a matrix onto another (Paint's Free Transform). Smaller, it's
 * averaged down first, so nothing in it's missed; then each pixel is looked up where it came from, between its neighbours.
 * Its edges are smooth where they're slanted, and sharp where they fall on whole pixels; a picture moved by whole pixels,
 * turned by a quarter or mirrored comes out exactly as it was. Pixels are premultiplied 0xAARRGGBB. */
#ifndef DESKPAD_WARP_H
#define DESKPAD_WARP_H

#include <stdint.h>

/* m: where a point (x, y) of the picture goes: m[0]x + m[2]y + m[4], m[1]x + m[3]y + m[5] */
void warp_point(const double m[6], double x, double y, double *ox, double *oy);
int warp_invert(const double m[6], double out[6]);                  /* (0: it can't be: it's flat) */
/* the whole pixels it touches there */
void warp_bounds(const double m[6], int sw, int sh, int *x0, int *y0, int *x1, int *y1);
/* the part w x h at (x0, y0) of where it goes, into out (stride in pixels; see-through where it isn't). best: sharper, and
   slower (for the result, not for each step of a drag). 0, or -1 when there's no memory */
int warp_draw(const uint32_t *src, int sw, int sh, const double m[6], int x0, int y0, int w, int h, uint32_t *out, int stride, int best);

#endif
