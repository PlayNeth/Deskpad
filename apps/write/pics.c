/* The document's pictures, unpacked when they're first drawn. */
#define _GNU_SOURCE   /* (memfd_create) */
#include "../../common/image.h"
#include "lay.h"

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
