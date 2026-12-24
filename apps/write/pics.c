/* The document's pictures, unpacked when they're first drawn. */
#include "../../common/image.h"
#include "../works/metafile.h"
#include "lay.h"

#include <png.h>
#include <stdlib.h>
#include <string.h>

const uint32_t *pic_pixels(Pic *p)
{
	Image im;
	if (p->px || p->w < 1)   /* (w: 0 once it couldn't be) */
		return p->px;
	if ((metafile_kind(p->data, p->n) ? metafile_read(p->data, p->n, &im) : image_read(p->data, p->n, &im)) != 0) {
		p->w = 0;
		return NULL;
	}
	image_straight(&im);
	p->w = im.w, p->h = im.h;
	return p->px = im.px;
}

/* the picture as a PNG, for a kind of file that can't have it as it is: free's; NULL when it couldn't be */
uint8_t *pic_png(Pic *p, size_t *n)
{
	const uint32_t *px = pic_pixels(p);
	size_t many = (size_t)p->w * (size_t)(px ? p->h : 0);
	uint8_t *raw = px ? malloc(many * 4) : NULL, *out = NULL;
	png_image im = {.version = PNG_IMAGE_VERSION, .width = (png_uint_32)p->w, .height = (png_uint_32)p->h, .format = PNG_FORMAT_RGBA};
	png_alloc_size_t size = 0;
	for (size_t i = 0; raw && i < many; i++)
		raw[4 * i] = px[i] >> 16 & 255, raw[4 * i + 1] = px[i] >> 8 & 255, raw[4 * i + 2] = px[i] & 255, raw[4 * i + 3] = px[i] >> 24;
	if (raw && png_image_write_to_memory(&im, NULL, &size, 0, raw, 0, NULL) && (out = malloc(size)) &&
	    !png_image_write_to_memory(&im, out, &size, 0, raw, 0, NULL))
		free(out), out = NULL;
	png_image_free(&im);
	free(raw);
	*n = size;
	return out;
}
