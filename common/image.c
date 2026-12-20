/* Pictures from files: see image.h. */
#include "image.h"
#include "draw.h"

#include <X11/extensions/Xrender.h>
#include <stdio.h>   /* (before jpeglib.h, which needs FILE) */
#include <jpeglib.h>
#include <png.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

const char *const image_fits[5] = {"fill", "fit", "center", "tile", "stretch"};

#define MAX_SIDE 16384

/* straight alpha to premultiplied: each colour times its alpha, divided by 255 (rounded down). With SSE2, four
   pixels at a time (opaque runs, most of a wallpaper, skipped whole): x / 255 rounded down is (x + 1 + (x >> 8))
   >> 8 for every product of two bytes, so the result is the same to the bit. */
static void premultiply(Image *img)
{
	size_t n = (size_t)img->w * (size_t)img->h, i = 0;
#ifdef __SSE2__
	const __m128i opaque = _mm_set1_epi32((int)0xff000000u), zero = _mm_setzero_si128(), one = _mm_set1_epi16(1);
	const __m128i alpha_lane = _mm_set_epi16(-1, 0, 0, 0, -1, 0, 0, 0), keep = _mm_set1_epi16(255);
	for (; i + 4 <= n; i += 4) {
		__m128i p = _mm_loadu_si128((const __m128i *)(img->px + i));
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(p, opaque), opaque)) == 0xffff)
			continue;   /* (all four opaque) */
		__m128i lo = _mm_unpacklo_epi8(p, zero), hi = _mm_unpackhi_epi8(p, zero);   /* (B G R A, 16 bits each) */
		__m128i alo = _mm_shufflehi_epi16(_mm_shufflelo_epi16(lo, 0xff), 0xff);
		__m128i ahi = _mm_shufflehi_epi16(_mm_shufflelo_epi16(hi, 0xff), 0xff);
		alo = _mm_or_si128(_mm_andnot_si128(alpha_lane, alo), _mm_and_si128(alpha_lane, keep));   /* (alpha x 255) */
		ahi = _mm_or_si128(_mm_andnot_si128(alpha_lane, ahi), _mm_and_si128(alpha_lane, keep));
		lo = _mm_mullo_epi16(lo, alo);
		hi = _mm_mullo_epi16(hi, ahi);
		lo = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(lo, one), _mm_srli_epi16(lo, 8)), 8);
		hi = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(hi, one), _mm_srli_epi16(hi, 8)), 8);
		_mm_storeu_si128((__m128i *)(img->px + i), _mm_packus_epi16(lo, hi));
	}
#endif
	for (; i < n; i++) {
		uint32_t p = img->px[i], a = p >> 24;
		if (a == 255)
			continue;
		uint32_t r = (p >> 16 & 255) * a / 255, g = (p >> 8 & 255) * a / 255, b = (p & 255) * a / 255;
		img->px[i] = a << 24 | r << 16 | g << 8 | b;
	}
}

static int load_png(const char *path, Image *img)
{
	png_image p;
	memset(&p, 0, sizeof p);
	p.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_file(&p, path))
		return -1;
	if (p.width < 1 || p.height < 1 || p.width > MAX_SIDE || p.height > MAX_SIDE) {
		png_image_free(&p);
		return -1;
	}
	p.format = PNG_FORMAT_BGRA;   /* (0xAARRGGBB as little-endian words) */
	img->px = malloc(PNG_IMAGE_SIZE(p));
	if (!img->px) {
		png_image_free(&p);
		return -1;
	}
	if (!png_image_finish_read(&p, NULL, img->px, 0, NULL)) {
		free(img->px);
		img->px = NULL;
		return -1;
	}
	img->w = (int)p.width, img->h = (int)p.height;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	for (size_t i = 0; i < (size_t)img->w * img->h; i++)
		img->px[i] = __builtin_bswap32(img->px[i]);
#endif
	premultiply(img);
	return 0;
}

struct jerr { struct jpeg_error_mgr mgr; jmp_buf jump; };

static void jpeg_fail(j_common_ptr c)
{
	longjmp(((struct jerr *)c->err)->jump, 1);
}

static int load_jpeg(const char *path, Image *img)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	struct jpeg_decompress_struct c;
	struct jerr err;
	unsigned char *volatile row = NULL;
	c.err = jpeg_std_error(&err.mgr);
	err.mgr.error_exit = jpeg_fail;
	if (setjmp(err.jump)) {
		jpeg_destroy_decompress(&c);
		fclose(f);
		free(row);
		free(img->px);
		img->px = NULL;
		return -1;
	}
	jpeg_create_decompress(&c);
	jpeg_stdio_src(&c, f);
	jpeg_read_header(&c, TRUE);
	/* libjpeg-turbo writes the pixels in the words' own order itself (with its own SIMD); plain libjpeg gives
	   RGB, turned into them here */
#if defined(JCS_EXTENSIONS) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	c.out_color_space = JCS_EXT_BGRA;
	const int direct = 4;
#elif defined(JCS_EXTENSIONS)
	c.out_color_space = JCS_EXT_ARGB;
	const int direct = 4;
#else
	c.out_color_space = JCS_RGB;
	const int direct = 0;
#endif
	jpeg_start_decompress(&c);
	if (c.output_width < 1 || c.output_height < 1 || c.output_width > MAX_SIDE || c.output_height > MAX_SIDE ||
	    c.output_components != (direct ? direct : 3))
		longjmp(err.jump, 1);
	img->w = (int)c.output_width, img->h = (int)c.output_height;
	img->px = malloc((size_t)img->w * (size_t)img->h * 4);
	row = direct ? NULL : malloc((size_t)img->w * 3);
	if (!img->px || (!direct && !row))
		longjmp(err.jump, 1);
	while (c.output_scanline < c.output_height) {
		int y = (int)c.output_scanline;
		JSAMPROW r = direct ? (JSAMPROW)(img->px + (size_t)y * img->w) : row;
		jpeg_read_scanlines(&c, &r, 1);
		for (int x = 0; !direct && x < img->w; x++)
			img->px[(size_t)y * img->w + x] = 0xff000000u | (uint32_t)row[3 * x] << 16 | (uint32_t)row[3 * x + 1] << 8 | row[3 * x + 2];
	}
	jpeg_finish_decompress(&c);
	jpeg_destroy_decompress(&c);
	free(row);
	fclose(f);
	return 0;
}

int image_load(const char *path, Image *img)
{
	memset(img, 0, sizeof *img);
	FILE *f = fopen(path, "rb");
	unsigned char magic[4] = {0};
	if (!f)
		return -1;
	size_t n = fread(magic, 1, 4, f);
	fclose(f);
	if (n == 4 && magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G')
		return load_png(path, img);
	if (n >= 3 && magic[0] == 0xff && magic[1] == 0xd8 && magic[2] == 0xff)
		return load_jpeg(path, img);
	return -1;
}

void image_draw(Display *dpy, Drawable d, const Image *img, int fit, int x, int y, int w, int h)
{
	if (!img->px || w < 1 || h < 1)
		return;
	w = dpw(x, w), h = dpw(y, h), x = dpX(x), y = dpY(y);   /* (the place, in the screen's pixels; the picture's
	                                                           own pixels stay its own: centred or tiled, as is) */
	XRenderPictFormat *argb = XRenderFindStandardFormat(dpy, PictStandardARGB32),
	                  *dfmt = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy)));
	if (!argb || !dfmt)
		return;
	/* the picture into a pixmap of its own (32 bits), then composited, scaled by XRender */
	Pixmap src = XCreatePixmap(dpy, d, (unsigned)img->w, (unsigned)img->h, 32);
	XImage *xi = XCreateImage(dpy, NULL, 32, ZPixmap, 0, (char *)img->px, (unsigned)img->w,
	                          (unsigned)img->h, 32, img->w * 4);
	if (!xi) {
		XFreePixmap(dpy, src);
		return;
	}
	xi->byte_order = LSBFirst;   /* (the words as this machine has them) */
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	xi->byte_order = MSBFirst;
#endif
	GC gc = XCreateGC(dpy, src, 0, NULL);
	XPutImage(dpy, src, gc, xi, 0, 0, 0, 0, (unsigned)img->w, (unsigned)img->h);
	xi->data = NULL;   /* (the caller's) */
	XDestroyImage(xi);
	XFreeGC(dpy, gc);
	Picture sp = XRenderCreatePicture(dpy, src, argb, 0, NULL), dp = XRenderCreatePicture(dpy, d, dfmt, 0, NULL);
	double sx = (double)w / img->w, sy = (double)h / img->h;
	int dw = w, dh = h, ox = 0, oy = 0;
	switch (fit) {
	case FIT_FILL:   /* (the whole area, the picture's edges cut) */
		sx = sy = sx > sy ? sx : sy;
		break;
	case FIT_FIT:    /* (the whole picture, bars beside it) */
		sx = sy = sx < sy ? sx : sy;
		break;
	case FIT_CENTER:
	case FIT_TILE:
		sx = sy = 1;
		break;
	}
	if (fit != FIT_TILE) {
		dw = (int)(img->w * sx + 0.5), dh = (int)(img->h * sy + 0.5);
		ox = (w - dw) / 2, oy = (h - dh) / 2;
	}
	if (fit == FIT_TILE) {
		XRenderPictureAttributes pa = {.repeat = RepeatNormal};
		XRenderChangePicture(dpy, sp, CPRepeat, &pa);
		XRenderComposite(dpy, PictOpOver, sp, None, dp, 0, 0, 0, 0, x, y, (unsigned)w, (unsigned)h);
	} else {
		if (sx != 1 || sy != 1) {
			XTransform t = {{{XDoubleToFixed(1 / sx), 0, 0}, {0, XDoubleToFixed(1 / sy), 0}, {0, 0, XDoubleToFixed(1)}}};
			XRenderSetPictureTransform(dpy, sp, &t);
			XRenderSetPictureFilter(dpy, sp, FilterBilinear, NULL, 0);
		}
		/* (only the part inside the area) */
		int cx = ox < 0 ? -ox : 0, cy = oy < 0 ? -oy : 0;
		int cw = (ox < 0 ? w : dw), ch = (oy < 0 ? h : dh);
		XRenderComposite(dpy, PictOpOver, sp, None, dp, cx, cy, 0, 0, x + (ox > 0 ? ox : 0), y + (oy > 0 ? oy : 0),
		                 (unsigned)(cw < w ? cw : w), (unsigned)(ch < h ? ch : h));
	}
	XRenderFreePicture(dpy, sp);
	XRenderFreePicture(dpy, dp);
	XFreePixmap(dpy, src);
}
