/* Pictures from files (PNG through libpng, JPEG through libjpeg), and drawn scaled onto an X drawable: the
 * desktop's wallpaper, and its preview in Display Properties. */
#ifndef DESKPAD_IMAGE_H
#define DESKPAD_IMAGE_H

#include <X11/Xlib.h>
#include <stdint.h>

typedef struct { int w, h; uint32_t *px; } Image;   /* 0xAARRGGBB, premultiplied */

/* 0 when it worked (the caller frees img->px); pictures past 16384 on a side aren't read */
int image_load(const char *path, Image *img);

enum { FIT_FILL, FIT_FIT, FIT_CENTER, FIT_TILE, FIT_STRETCH };
extern const char *const image_fits[5];   /* (the settings' words: fill, fit, center, tile, stretch) */
/* drawn into (x, y, w, h) of a 24-bit drawable, as `fit` says (what's left: the drawable as it was) */
void image_draw(Display *dpy, Drawable d, const Image *img, int fit, int x, int y, int w, int h);

#endif
