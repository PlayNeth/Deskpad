/* Pictures from files: see image.h. */
#include "image.h"
#include "draw.h"

#include <X11/extensions/Xrandr.h>
#include <X11/extensions/Xrender.h>
#include <dirent.h>
#include <stdio.h>   /* (before jpeglib.h, which needs FILE) */
#include <jpeglib.h>
#include <png.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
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
	p.flags |= PNG_IMAGE_FLAG_16BIT_sRGB;   /* (one of 16 bits that doesn't say: as any other, not linear, which showed it washed out) */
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

int image_size(const char *path, int *w, int *h)
{
	FILE *f = fopen(path, "rb");
	unsigned char magic[4] = {0};
	if (!f)
		return -1;
	size_t n = fread(magic, 1, 4, f);
	if (n == 4 && magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G') {
		fclose(f);
		png_image p;
		memset(&p, 0, sizeof p);
		p.version = PNG_IMAGE_VERSION;
		if (!png_image_begin_read_from_file(&p, path))
			return -1;
		*w = (int)p.width, *h = (int)p.height;
		png_image_free(&p);
		return *w > 0 && *h > 0 ? 0 : -1;
	}
	if (n < 3 || magic[0] != 0xff || magic[1] != 0xd8 || magic[2] != 0xff) {
		fclose(f);
		return -1;
	}
	rewind(f);
	struct jpeg_decompress_struct c;
	struct jerr err;
	c.err = jpeg_std_error(&err.mgr);
	err.mgr.error_exit = jpeg_fail;
	if (setjmp(err.jump)) {
		jpeg_destroy_decompress(&c);
		fclose(f);
		return -1;
	}
	jpeg_create_decompress(&c);
	jpeg_stdio_src(&c, f);
	jpeg_read_header(&c, TRUE);
	*w = (int)c.image_width, *h = (int)c.image_height;
	jpeg_destroy_decompress(&c);
	fclose(f);
	return *w > 0 && *h > 0 ? 0 : -1;
}

/* ---- a picture's other shapes ---- */

static const char *const pic_types[] = {".png", ".jpg", ".jpeg", NULL};

/* "Name (4x3).jpg": the length of "Name", and the shape (4, 3); 0 when it isn't such a name */
static size_t variant_of(const char *name, int *vw, int *vh)
{
	const char *dot = strrchr(name, '.');
	int type = 0;
	for (int i = 0; dot && pic_types[i]; i++)
		type |= !strcasecmp(dot, pic_types[i]);
	if (!type || dot - name < 7 || dot[-1] != ')')
		return 0;
	const char *p = dot - 1;
	while (p > name && *p != '(')
		p--;
	if (p < name + 2 || *p != '(' || p[-1] != ' ')
		return 0;
	int a = 0, b = 0, i = 1;
	for (; p[i] >= '0' && p[i] <= '9' && a < 100000; i++)
		a = a * 10 + (p[i] - '0');
	if (p[i] != 'x' && p[i] != 'X')
		return 0;
	for (i++; p[i] >= '0' && p[i] <= '9' && b < 100000; i++)
		b = b * 10 + (p[i] - '0');
	if (p + i != dot - 1 || a < 1 || b < 1)
		return 0;
	*vw = a, *vh = b;
	return (size_t)(p - 1 - name);
}

/* how far apart two shapes are (1: the same; it grows either way, so 4:3 and 16:9 are as far from 1.55:1) */
static double mismatch(double a, double b)
{
	return a > b ? a / b : b / a;
}

const char *image_variant(const char *path, int w, int h, char *out, size_t n)
{
	int iw, ih;
	if (w < 1 || h < 1 || !out || n < 1 || image_size(path, &iw, &ih) != 0)
		return path;
	const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path, *dot = strrchr(name, '.');
	size_t stem = dot ? (size_t)(dot - name) : strlen(name);
	char dir[1024];
	if (!slash)
		snprintf(dir, sizeof dir, ".");
	else if (slash == path)
		snprintf(dir, sizeof dir, "/");
	else
		snprintf(dir, sizeof dir, "%.*s", (int)(slash - path), path);
	double want = (double)w / h, best = mismatch((double)iw / ih, want);
	const char *pick = path;
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		int vw = 0, vh = 0;
		size_t is = variant_of(de->d_name, &vw, &vh);
		if (!is || is != stem || strncmp(de->d_name, name, stem))
			continue;
		double m = mismatch((double)vw / vh, want);
		char cand[2048];
		int len = snprintf(cand, sizeof cand, "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name);
		if (m < best - 1e-9 && len > 0 && (size_t)len < n && (size_t)len < sizeof cand) {
			memcpy(out, cand, (size_t)len + 1);
			best = m, pick = out;
		}
	}
	if (d)
		closedir(d);
	return pick;
}

int image_is_variant(const char *path)
{
	const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
	int vw, vh;
	size_t stem = variant_of(name, &vw, &vh);
	for (int i = 0; stem && pic_types[i]; i++) {
		char p[2048];
		snprintf(p, sizeof p, "%.*s%s", (int)((size_t)(name - path) + stem), path, pic_types[i]);
		if (access(p, F_OK) == 0)
			return 1;
	}
	return 0;
}

const char *image_wallpaper_dir(void)
{
	const char *e = getenv("DESKPAD_WALLPAPERDIR");
	return e && *e ? e : DESKPAD_DATADIR "/wallpapers";
}

const char *image_default_wallpaper(void)
{
	static char p[1100];
	snprintf(p, sizeof p, "%.1000s/Geometry.jpg", image_wallpaper_dir());
	return p;
}

/* a picture shrunk to w x h (no bigger either way than it is), each pixel the average of all it covers: XRender's
   bilinear filter reads only the four pixels nearest each one, so a picture shrunk far loses its thin lines and
   its edges go jagged. One way, then the other; NULL when there's no memory for it */
static uint32_t *shrink(const Image *img, int w, int h)
{
	/* (a row at a time: the source rows an output row covers, each shrunk across into `row` and added into `acc`;
	   only two rows' worth of memory, however big the picture) */
	float *row = malloc((size_t)w * 4 * sizeof *row), *acc = malloc((size_t)w * 4 * sizeof *acc);
	uint32_t *out = malloc((size_t)w * (size_t)h * 4);
	if (!row || !acc || !out) {
		free(row), free(acc), free(out);
		return NULL;
	}
	double kx = (double)img->w / w, ky = (double)img->h / h;
	for (int y = 0; y < h; y++) {
		double y0 = y * ky, y1 = y0 + ky;
		int j0 = (int)y0, j1 = (int)y1;
		if (j1 < y1)
			j1++;
		if (j1 > img->h)
			j1 = img->h;
		memset(acc, 0, (size_t)w * 4 * sizeof *acc);
		for (int j = j0; j < j1; j++) {
			const uint32_t *src = img->px + (size_t)j * img->w;
			for (int x = 0; x < w; x++) {
				double x0 = x * kx, x1 = x0 + kx;
				int i0 = (int)x0, i1 = (int)x1;
				if (i1 < x1)
					i1++;
				if (i1 > img->w)
					i1 = img->w;
				float c[4] = {0, 0, 0, 0};
				for (int i = i0; i < i1; i++) {   /* (each source pixel by how much of it this one covers) */
					float wt = (float)((i + 1 < x1 ? i + 1 : x1) - (i > x0 ? i : x0));
					uint32_t p = src[i];
					c[0] += wt * (float)(p >> 24), c[1] += wt * (float)(p >> 16 & 255);
					c[2] += wt * (float)(p >> 8 & 255), c[3] += wt * (float)(p & 255);
				}
				for (int k = 0; k < 4; k++)
					row[x * 4 + k] = c[k] / (float)kx;
			}
			float wt = (float)((j + 1 < y1 ? j + 1 : y1) - (j > y0 ? j : y0)) / (float)ky;
			for (int i = 0; i < w * 4; i++)
				acc[i] += wt * row[i];
		}
		uint32_t *o = out + (size_t)y * w;
		for (int x = 0; x < w; x++) {
			uint32_t c[4];
			for (int k = 0; k < 4; k++) {
				float v = acc[x * 4 + k] + 0.5f;
				c[k] = v >= 255 ? 255 : v <= 0 ? 0 : (uint32_t)v;
			}
			o[x] = c[0] << 24 | c[1] << 16 | c[2] << 8 | c[3];
		}
	}
	free(row), free(acc);
	return out;
}

static void draw_phys(Display *dpy, Drawable d, const Image *img, int fit, int x, int y, int w, int h);

void image_draw(Display *dpy, Drawable d, const Image *img, int fit, int x, int y, int w, int h)
{
	if (!img->px || w < 1 || h < 1)
		return;
	/* (the place, in the screen's pixels; the picture's own pixels stay its own: centred or tiled, as is) */
	draw_phys(dpy, d, img, fit, dpX(x), dpY(y), dpw(x, w), dpw(y, h));
}

static void draw_phys(Display *dpy, Drawable d, const Image *img, int fit, int x, int y, int w, int h)
{
	if (w < 1 || h < 1)
		return;
	if (fit == FIT_FILL || fit == FIT_FIT || fit == FIT_STRETCH) {
		/* shrunk well first (then drawn as it is), when it's to be smaller both ways */
		double sx = (double)w / img->w, sy = (double)h / img->h;
		if (fit != FIT_STRETCH)
			sx = sy = fit == FIT_FILL ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
		int dw = (int)(img->w * sx + 0.5), dh = (int)(img->h * sy + 0.5);
		if (dw >= 1 && dh >= 1 && dw <= img->w && dh <= img->h && (dw < img->w || dh < img->h)) {
			Image small = {dw, dh, shrink(img, dw, dh)};
			if (small.px) {
				draw_phys(dpy, d, &small, FIT_CENTER, x, y, w, h);
				free(small.px);
				return;
			}
		}
	}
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

int image_draw_desktop(Display *dpy, Drawable d, const char *path, int fit, int sw, int sh)
{
	int nmon = 0, drawn = 0;
	XRRMonitorInfo *mons = XRRGetMonitors(dpy, DefaultRootWindow(dpy), True, &nmon);
	XRRMonitorInfo whole = {.x = 0, .y = 0, .width = sw, .height = sh};
	XRRMonitorInfo *m = mons && nmon > 0 ? mons : &whole;
	int nm = mons && nmon > 0 ? nmon : 1;
	Image img = {0, 0, NULL};
	char loaded[2048] = "", buf[2048];
	for (int i = 0; i < nm; i++) {
		/* (only what's on the screen of it: a server can say a monitor is larger than its screen, XLibre's Xvfb does,
		   and the picture would be sized for all of it and cut off) */
		int x0 = m[i].x > 0 ? m[i].x : 0, y0 = m[i].y > 0 ? m[i].y : 0;
		int x1 = m[i].x + m[i].width < sw ? m[i].x + m[i].width : sw, y1 = m[i].y + m[i].height < sh ? m[i].y + m[i].height : sh;
		if (x1 <= x0 || y1 <= y0)
			continue;
		m[i].x = x0, m[i].y = y0, m[i].width = x1 - x0, m[i].height = y1 - y0;
		const char *p = image_variant(path, m[i].width, m[i].height, buf, sizeof buf);
		if (strcmp(p, loaded)) {   /* (not the shape the monitor before had) */
			free(img.px);
			if (image_load(p, &img) != 0) {
				loaded[0] = 0;
				continue;
			}
			snprintf(loaded, sizeof loaded, "%s", p);
		}
		draw_phys(dpy, d, &img, fit, m[i].x, m[i].y, m[i].width, m[i].height);   /* (the screen's pixels, as d is) */
		drawn = 1;
	}
	free(img.px);
	if (mons)
		XRRFreeMonitors(mons);
	return drawn ? 0 : -1;
}
