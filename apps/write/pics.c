/* The document's pictures, unpacked when they're first drawn. */
#include "../../common/image.h"
#include "../works/metafile.h"
#include "lay.h"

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
	return px ? image_png(px, p->w, p->h, n) : NULL;
}
