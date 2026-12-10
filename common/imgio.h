/* Pictures read from files and written to them, through FFmpeg. */
#ifndef DESKPAD_IMGIO_H
#define DESKPAD_IMGIO_H
#include "raster.h"
#include <stddef.h>

/* 0 on success; otherwise err says why (translated) */
int imgio_load(const char *path, Image *out, char *err, size_t errn);
int imgio_load_mem(const void *data, size_t len, Image *out, char *err, size_t errn);   /* (a file's bytes) */
/* written as its extension says (png, jpg, bmp, gif, tif, webp); quality 1..100 for JPEG and WebP */
int imgio_save(const char *path, const Image *im, int quality, char *err, size_t errn);
int imgio_kind(const char *path);   /* (an extension that can be written: >= 0) */
/* a picture stretched to w x h through swscale (smooth: bicubic; else each pixel repeated) */
int imgio_scale(Image *dst, const Image *src, int w, int h, int smooth);
/* the picture as a PNG in memory (for the clipboard); free() it */
int imgio_png(const Image *im, unsigned char **data, size_t *len);
#endif
