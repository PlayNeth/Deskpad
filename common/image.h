/* Pictures from files (PNG through libpng, JPEG through libjpeg; GIF, its first picture, and BMP), and drawn scaled onto an X drawable: the
 * desktop's wallpaper, and its preview in Display Properties.
 *
 * A wallpaper can come in more than one shape: beside "Name.jpg", "Name (4x3).jpg" (any "(WxH)", in any of the
 * picture types) laid out for screens of that shape. The settings name only the picture itself; each monitor gets
 * the one nearest its own shape, and lists of pictures leave the others out. (Deskpad's own pictures ship one shape,
 * laid out so that Fill's crop to any screen keeps what matters; this is for anyone who wants more.) */
#ifndef DESKPAD_IMAGE_H
#define DESKPAD_IMAGE_H

#include <X11/Xlib.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { int w, h; uint32_t *px; } Image;   /* 0xAARRGGBB, premultiplied */

extern const char *const image_exts[];   /* (what their names end in, for a file box; NULL at the end) */
/* 0 when it worked (the caller frees img->px); pictures past 16384 on a side aren't read */
int image_load(const char *path, Image *img);
void image_straight(Image *img);   /* (its colours as they are, not multiplied by how see-through they are) */
uint8_t *image_png(const uint32_t *px, int w, int h, size_t *n);   /* (straight-alpha pixels as a PNG in memory: free's; NULL when it couldn't be made) */
int image_read(const void *data, size_t n, Image *img);   /* (the same, for a file that's in memory) */
/* a picture shrunk to w x h (no bigger either way than it is), smoothly: its pixels, free's; NULL when there's no memory for it */
uint32_t *image_shrink(const Image *img, int w, int h);
/* a picture's size, from its header alone: 0 when it could be read */
int image_size(const char *path, int *w, int *h);

/* the shape of a picture nearest a w x h area's: path itself, or one of its others (written into out) */
const char *image_variant(const char *path, int w, int h, char *out, size_t n);
/* 1 when a file is another shape of a picture that's beside it ("Name (4x3).jpg" beside "Name.jpg") */
int image_is_variant(const char *path);

/* the folder of Deskpad's own wallpapers (share/deskpad/wallpapers; $DESKPAD_WALLPAPERDIR, to run it from its
   source), and its default one, Geometry: the desktop's picture when deskpad.conf [desktop] has no wallpaper
   (an empty one is no picture, as Display Properties' (None) saves it) */
const char *image_wallpaper_dir(void);
const char *image_default_wallpaper(void);

enum { FIT_FILL, FIT_FIT, FIT_CENTER, FIT_TILE, FIT_STRETCH };
extern const char *const image_fits[5];   /* (the settings' words: fill, fit, center, tile, stretch) */
/* drawn into (x, y, w, h) of a 24-bit drawable, as `fit` says (what's left: the drawable as it was) */
void image_draw(Display *dpy, Drawable d, const Image *img, int fit, int x, int y, int w, int h);
/* the desktop's picture as Deskpad hangs it on a screen sw x sh (and d: the screen's pixels): on each monitor, in the shape nearest that
   monitor's, as `fit` says; 0 when it could be drawn */
int image_draw_desktop(Display *dpy, Drawable d, const char *path, int fit, int sw, int sh);

#endif
