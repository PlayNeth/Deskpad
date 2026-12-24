/* The document's pictures, unpacked when they're first drawn. */
#define _GNU_SOURCE   /* (memfd_create) */
#include "../../common/image.h"
#include "lay.h"

#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

const uint32_t *pic_pixels(Pic *p)
{
	char at[64];
	Image im;
	if (p->px || p->w < 1)   /* (w: 0 once it couldn't be) */
		return p->px;
	int fd = memfd_create("picture", MFD_CLOEXEC);   /* (the reader takes a file) */
	if (fd < 0)
		return NULL;
	snprintf(at, sizeof at, "/proc/self/fd/%d", fd);
	if (write(fd, p->data, p->n) != (ssize_t)p->n || image_load(at, &im) != 0) {
		close(fd);
		p->w = 0;
		return NULL;
	}
	close(fd);
	for (size_t i = 0; i < (size_t)im.w * (size_t)im.h; i++) {   /* (premultiplied: back to straight) */
		uint32_t c = im.px[i], a = c >> 24;
		if (a && a < 255) {
			uint32_t r = (c >> 16 & 255) * 255 / a, g = (c >> 8 & 255) * 255 / a, b = (c & 255) * 255 / a;
			im.px[i] = a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
		}
	}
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
