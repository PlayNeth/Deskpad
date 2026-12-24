/* A picture scaled, turned, skewed, mirrored or seen at a slant: put through a matrix onto another (Paint's Free Transform).
 * Smaller, it's averaged down first, so nothing in it's missed; then each pixel is looked up where it came from, between its
 * neighbours (more than once where it's still smaller there than elsewhere: the far end of one in perspective).
 * Its edges are smooth where they're slanted, and sharp where they fall on whole pixels; a picture moved by whole pixels,
 * turned by a quarter or mirrored comes out exactly as it was. Pixels are premultiplied 0xAARRGGBB. */
#ifndef DESKPAD_WARP_H
#define DESKPAD_WARP_H

#include <stdint.h>

/* m: where a point (x, y) of the picture goes: ((m[0]x + m[2]y + m[4]) / d, (m[1]x + m[3]y + m[5]) / d), with d = m[6]x + m[7]y + m[8]:
   0, 0 and 1 for the last three when it's not in perspective. Only what has d above 0 can be seen: the rest is behind you */
int warp_point(const double m[9], double x, double y, double *ox, double *oy);   /* (0: it's behind, *ox and *oy not set) */
int warp_invert(const double m[9], double out[9]);                  /* (0: it can't be: it's flat) */
void warp_times(const double a[9], const double b[9], double out[9]);   /* (b first, then a; out may be either) */
/* from a box w x h to four corners (round it, from its 0, 0). 0: there's none (they aren't round a shape that bulges everywhere) */
int warp_corners(double w, double h, const double x[4], const double y[4], double m[9]);
static inline int warp_slanted(const double m[9]) { return m[6] != 0 || m[7] != 0; }   /* (in perspective) */
/* the whole pixels it touches there (all there are, when some of it's behind you) */
void warp_bounds(const double m[9], int sw, int sh, int *x0, int *y0, int *x1, int *y1);
/* the part w x h at (x0, y0) of where it goes, into out (stride in pixels; see-through where it isn't). best: sharper, and
   slower (for the result, not for each step of a drag). 0, or -1 when there's no memory */
int warp_draw(const uint32_t *src, int sw, int sh, const double m[9], int x0, int y0, int w, int h, uint32_t *out, int stride, int best);

#endif
