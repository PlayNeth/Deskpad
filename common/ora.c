/* OpenRaster files (ora.h): a zip holding "mimetype" (the first entry, stored, saying "image/openraster"),
 * stack.xml (the layers, the top one first), data/layerN.png (each layer's pixels, cropped to the tiles it has
 * drawn in, placed by x and y), Thumbnails/thumbnail.png (at most 256 pixels a side) and mergedimage.png (the
 * picture flattened). The zip is written and read here with zlib, the PNGs with libpng: nothing else is needed.
 *
 * What OpenRaster has no word for goes in attributes of our own, prefixed "deskpad:" (the namespace is declared on
 * <image>; other programs skip attributes they don't know), so every program still sees the pixel layers as they
 * are and the flattened picture as it looks:
 *   - blend modes the spec hasn't: composite-op="deskpad:linear-burn" and the like (read back; ops we don't know
 *     read as Normal);
 *   - a mask: deskpad:mask-default (0..255, what the mask is where nothing was painted: its presence says there is
 *     a mask), deskpad:mask-enabled, and the painted part as a grey PNG of its own, data/maskN.png, cropped to its
 *     tiles and placed by deskpad:mask-x and deskpad:mask-y (no PNG when nothing was painted on it);
 *   - an adjustment layer: deskpad:kind="adjust" and its tables in deskpad:lut, 1536 hex digits (red's 256, then
 *     green's, then blue's); its src is a transparent pixel, so elsewhere it's an empty layer;
 *   - a clipping mask: deskpad:clip="true"; fill (if not all): deskpad:fill; locked transparency:
 *     deskpad:lock-alpha="true".
 * Groups (nested stacks) from other programs are flattened into the one list, their visibility and opacity passed
 * on to their layers. The file is untrusted: every offset and size is checked before it's used, and sizes past
 * reason (a side over 32768 pixels, over 1 GB unpacked) are refused. */
#define _GNU_SOURCE
#include "ora.h"
#include "i18n.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <png.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#define TS COMP_TILE
#define TP (TS * TS)
#define MAX_SIDE 32768
#define MAX_BYTES ((uint64_t)1 << 30)    /* (the file, everything unpacked from it, and each PNG's pixels) */
#define MAX_PIXELS ((uint64_t)4 << 30)  /* (all the layers' PNGs' pixels together, in bytes: a billion pixels, as psd.c) */
#define MAX_LAYERS 4096
#define MAX_DEPTH 64
#define THUMB 256
#define NS_URI "urn:x-deskpad:openraster:1"

/* composite-op for each CompBlend: the spec's where it has one, ours where it hasn't */
static const char *const blend_ops[CB_COUNT] = {
    [CB_NORMAL] = "svg:src-over", [CB_DISSOLVE] = "deskpad:dissolve", [CB_DARKEN] = "svg:darken",
    [CB_MULTIPLY] = "svg:multiply", [CB_COLOR_BURN] = "svg:color-burn", [CB_LINEAR_BURN] = "deskpad:linear-burn",
    [CB_DARKER_COLOR] = "deskpad:darker-color", [CB_LIGHTEN] = "svg:lighten", [CB_SCREEN] = "svg:screen",
    [CB_COLOR_DODGE] = "svg:color-dodge", [CB_LINEAR_DODGE] = "deskpad:linear-dodge",
    [CB_LIGHTER_COLOR] = "deskpad:lighter-color", [CB_OVERLAY] = "svg:overlay", [CB_SOFT_LIGHT] = "svg:soft-light",
    [CB_HARD_LIGHT] = "svg:hard-light", [CB_VIVID_LIGHT] = "deskpad:vivid-light",
    [CB_LINEAR_LIGHT] = "deskpad:linear-light", [CB_PIN_LIGHT] = "deskpad:pin-light", [CB_HARD_MIX] = "deskpad:hard-mix",
    [CB_DIFFERENCE] = "svg:difference", [CB_EXCLUSION] = "deskpad:exclusion", [CB_SUBTRACT] = "deskpad:subtract",
    [CB_DIVIDE] = "deskpad:divide", [CB_HUE] = "svg:hue", [CB_SATURATION] = "svg:saturation", [CB_COLOR] = "svg:color",
    [CB_LUMINOSITY] = "svg:luminosity"};

static CompBlend blend_from_op(const char *op)
{
	for (int i = 0; i < CB_COUNT; i++)
		if (blend_ops[i] && !strcmp(op, blend_ops[i]))
			return (CompBlend)i;
	if (!strcmp(op, "svg:plus"))   /* (other programs' nearest to ours: Krita's and MyPaint's Addition) */
		return CB_LINEAR_DODGE;
	if (!strcmp(op, "svg:exclusion"))
		return CB_EXCLUSION;
	return CB_NORMAL;
}

static void set_err(char *err, size_t errn, const char *msg)
{
	if (err && errn)
		snprintf(err, errn, "%s", msg);
}

static inline uint32_t premultiply(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255)
		return p;
	if (!a)
		return 0;
	uint32_t r = ((p >> 16 & 255) * a + 127) / 255, g = ((p >> 8 & 255) * a + 127) / 255, b = ((p & 255) * a + 127) / 255;
	return a << 24 | r << 16 | g << 8 | b;
}

static inline uint32_t unpremultiply(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255 || !a)
		return a ? p : 0;
	uint32_t r = ((p >> 16 & 255) * 255 + a / 2) / a, g = ((p >> 8 & 255) * 255 + a / 2) / a, b = ((p & 255) * 255 + a / 2) / a;
	return a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

/* ======================================== writing ======================================== */

/* ---------- the zip ---------- */

typedef struct {
	char *name;
	uint32_t crc;
	uint64_t csize, usize, offset;
	int method;   /* (0: stored; 8: deflated) */
} ZEntry;

typedef struct {
	FILE *f;
	uint64_t pos;   /* (where the next byte goes) */
	ZEntry *e;
	int n, cap;
	int failed;     /* (a write went wrong: errno says why) */
	int toobig;     /* (past what a plain zip can hold: 4 GB, 65535 entries) */
	z_stream zs;
	unsigned dtime, ddate;
} Zip;

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24);
}

static void zip_raw(Zip *z, const void *p, size_t n)
{
	if (z->failed || !n)
		return;
	if (fwrite(p, 1, n, z->f) != n) {
		z->failed = 1;
		if (!errno)
			errno = EIO;
	}
	z->pos += n;
}

static int zip_begin(Zip *z, const char *name, int method)
{
	if (z->n == z->cap) {
		int cap = z->cap ? z->cap * 2 : 16;
		ZEntry *ne = realloc(z->e, sizeof *ne * (size_t)cap);
		if (!ne)
			return -1;
		z->e = ne, z->cap = cap;
	}
	ZEntry *e = &z->e[z->n];
	memset(e, 0, sizeof *e);
	if (!(e->name = strdup(name)))
		return -1;
	z->n++;
	e->method = method;
	e->offset = z->pos;
	if (method == 8) {
		memset(&z->zs, 0, sizeof z->zs);
		if (deflateInit2(&z->zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
			return -1;
	}
	/* (sizes and CRC are put in when the entry ends) */
	unsigned char h[30] = {0};
	size_t nl = strlen(name);
	put32(h, 0x04034b50);
	put16(h + 4, 20);
	put16(h + 8, (unsigned)method);
	put16(h + 10, z->dtime);
	put16(h + 12, z->ddate);
	put16(h + 26, (unsigned)nl);
	zip_raw(z, h, sizeof h);
	zip_raw(z, name, nl);
	return 0;
}

static void zip_deflate(Zip *z, int flush)
{
	unsigned char out[65536];
	ZEntry *e = &z->e[z->n - 1];
	int r;
	do {
		z->zs.next_out = out, z->zs.avail_out = sizeof out;
		r = deflate(&z->zs, flush);
		size_t got = sizeof out - z->zs.avail_out;
		zip_raw(z, out, got);
		e->csize += got;
	} while (r == Z_OK && (z->zs.avail_out == 0 || (flush == Z_FINISH && r != Z_STREAM_END)));
}

static void zip_write(Zip *z, const void *data, size_t n)
{
	ZEntry *e = &z->e[z->n - 1];
	const unsigned char *p = data;
	while (n && !z->failed) {
		uInt k = n > (1u << 30) ? 1u << 30 : (uInt)n;
		e->crc = (uint32_t)crc32(e->crc, p, k);
		e->usize += k;
		if (e->method == 8) {
			z->zs.next_in = (Bytef *)p, z->zs.avail_in = k;
			zip_deflate(z, Z_NO_FLUSH);
		} else {
			zip_raw(z, p, k);
			e->csize += k;
		}
		p += k, n -= k;
	}
}

static void zip_end(Zip *z)
{
	ZEntry *e = &z->e[z->n - 1];
	if (e->method == 8) {
		z->zs.next_in = NULL, z->zs.avail_in = 0;
		zip_deflate(z, Z_FINISH);
		deflateEnd(&z->zs);
	}
	if (e->csize > 0xffffffffu || e->usize > 0xffffffffu || z->pos > 0xffffffffu) {
		z->toobig = 1;
		return;
	}
	if (z->failed)
		return;
	unsigned char h[12];
	put32(h, e->crc);
	put32(h + 4, (uint32_t)e->csize);
	put32(h + 8, (uint32_t)e->usize);
	if (fflush(z->f) || fseeko(z->f, (off_t)(e->offset + 14), SEEK_SET) || fwrite(h, 1, sizeof h, z->f) != sizeof h ||
	    fseeko(z->f, (off_t)z->pos, SEEK_SET))
		z->failed = 1;
}

/* the central directory and its end: the zip finished */
static void zip_finish(Zip *z)
{
	if (z->n > 65535) {
		z->toobig = 1;
		return;
	}
	uint64_t start = z->pos;
	for (int i = 0; i < z->n; i++) {
		const ZEntry *e = &z->e[i];
		unsigned char h[46] = {0};
		size_t nl = strlen(e->name);
		put32(h, 0x02014b50);
		put16(h + 4, 3 << 8 | 20);   /* (made on Unix: unzip then gives the files rw-r--r--) */
		put16(h + 6, 20);
		put16(h + 10, (unsigned)e->method);
		put16(h + 12, z->dtime);
		put16(h + 14, z->ddate);
		put32(h + 16, e->crc);
		put32(h + 20, (uint32_t)e->csize);
		put32(h + 24, (uint32_t)e->usize);
		put16(h + 28, (unsigned)nl);
		put32(h + 38, (uint32_t)0100644 << 16);
		put32(h + 42, (uint32_t)e->offset);
		zip_raw(z, h, sizeof h);
		zip_raw(z, e->name, nl);
	}
	uint64_t size = z->pos - start;
	if (z->pos > 0xffffffffu) {
		z->toobig = 1;
		return;
	}
	unsigned char h[22] = {0};
	put32(h, 0x06054b50);
	put16(h + 8, (unsigned)z->n);
	put16(h + 10, (unsigned)z->n);
	put32(h + 12, (uint32_t)size);
	put32(h + 16, (uint32_t)start);
	zip_raw(z, h, sizeof h);
}

/* ---------- PNGs, a row at a time, straight into the zip ---------- */

typedef void (*RowFn)(void *ctx, int y, unsigned char *row);

static void png_out(png_structp p, png_bytep d, size_t n) { zip_write(png_get_io_ptr(p), d, n); }
static void png_flush_none(png_structp p) { (void)p; }
static void png_fail(png_structp p, png_const_charp msg) { png_longjmp(p, 1); }
static void png_warn(png_structp p, png_const_charp msg) {}

static int write_png(Zip *z, int w, int h, int gray, RowFn fn, void *ctx)
{
	unsigned char *row = malloc((size_t)w * (gray ? 1 : 4));
	if (!row)
		return -1;
	png_structp p = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, png_fail, png_warn);
	png_infop info = p ? png_create_info_struct(p) : NULL;
	volatile int ok = 0;
	if (info && !setjmp(png_jmpbuf(p))) {
		png_set_write_fn(p, z, png_out, png_flush_none);
		png_set_IHDR(p, info, (png_uint_32)w, (png_uint_32)h, 8, gray ? PNG_COLOR_TYPE_GRAY : PNG_COLOR_TYPE_RGB_ALPHA,
		             PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
		png_write_info(p, info);
		for (int y = 0; y < h && !z->failed; y++) {
			fn(ctx, y, row);
			png_write_row(p, row);
		}
		png_write_end(p, info);
		ok = 1;
	}
	png_destroy_write_struct(&p, &info);
	free(row);
	return ok ? 0 : -1;
}

static void put_rgba(unsigned char *o, uint32_t plain)
{
	o[0] = (unsigned char)(plain >> 16), o[1] = (unsigned char)(plain >> 8), o[2] = (unsigned char)plain;
	o[3] = (unsigned char)(plain >> 24);
}

typedef struct {
	CompImage *ci;
	CompLayer *l;
	int x, y, w;
} Crop;

static void layer_row(void *c, int y, unsigned char *row)
{
	const Crop *k = c;
	for (int x = 0; x < k->w; x++)
		put_rgba(row + 4 * x, unpremultiply(comp_get(k->ci, k->l, k->x + x, k->y + y)));
}

static void mask_row(void *c, int y, unsigned char *row)
{
	const Crop *k = c;
	int sy = k->y + y;
	for (int x = 0; x < k->w; x++) {
		int sx = k->x + x;
		const uint8_t *t = comp_mask_tile(k->ci, k->l, sx / TS, sy / TS, 0);
		row[x] = t ? t[(sy % TS) * TS + sx % TS] : k->l->mask_default;
	}
}

/* the flattened picture, worked out a band of tiles at a time; the thumbnail's sums gathered on the way */
typedef struct {
	CompImage *ci;
	int w, h, band_y;   /* (band_y < 0: none worked out yet) */
	uint32_t *band;
	int tw, th;
	uint64_t *acc;      /* (tw * th of premultiplied a, r, g, b and a count) */
} Merge;

static void merged_row(void *c, int y, unsigned char *row)
{
	Merge *m = c;
	if (m->band_y < 0 || y < m->band_y || y >= m->band_y + TS) {
		m->band_y = y - y % TS;
		comp_render(m->ci, 0, m->band_y, m->w, m->h - m->band_y < TS ? m->h - m->band_y : TS, m->band, m->w);
	}
	const uint32_t *s = m->band + (size_t)(y - m->band_y) * (size_t)m->w;
	uint64_t *a = m->acc + (size_t)((uint64_t)y * (uint64_t)m->th / (uint64_t)m->h) * (size_t)m->tw * 5;
	for (int x = 0; x < m->w; x++) {
		uint32_t p = s[x];
		put_rgba(row + 4 * x, unpremultiply(p));
		uint64_t *t = a + (size_t)((uint64_t)x * (uint64_t)m->tw / (uint64_t)m->w) * 5;
		t[0] += p >> 24, t[1] += p >> 16 & 255, t[2] += p >> 8 & 255, t[3] += p & 255, t[4]++;
	}
}

static void thumb_row(void *c, int y, unsigned char *row)
{
	const Merge *m = c;
	const uint64_t *a = m->acc + (size_t)y * (size_t)m->tw * 5;
	for (int x = 0; x < m->tw; x++, a += 5) {
		uint64_t n = a[4] ? a[4] : 1;
		uint32_t p = 0;
		for (int i = 0; i < 4; i++)
			p |= (uint32_t)((a[i] + n / 2) / n) << (24 - 8 * i);
		put_rgba(row + 4 * x, unpremultiply(p));
	}
}

/* ---------- stack.xml ---------- */

typedef struct {
	char *p;
	size_t n, cap;
	int failed;
} Buf;

static void bputs(Buf *b, const char *s, size_t n)
{
	if (b->failed)
		return;
	if (b->n + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 4096;
		while (cap < b->n + n + 1)
			cap *= 2;
		char *np = realloc(b->p, cap);
		if (!np) {
			b->failed = 1;
			return;
		}
		b->p = np, b->cap = cap;
	}
	memcpy(b->p + b->n, s, n);
	b->n += n;
	b->p[b->n] = 0;
}

__attribute__((format(printf, 2, 3))) static void bprintf(Buf *b, const char *fmt, ...)
{
	char tmp[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= sizeof tmp)
		b->failed = 1;
	else
		bputs(b, tmp, (size_t)n);
}

/* text for an attribute's value: the five XML escapes, tabs and line breaks as numbers, other control characters
   and bytes that aren't UTF-8 left out */
static void bescape(Buf *b, const char *s)
{
	const unsigned char *u = (const unsigned char *)s;
	while (*u) {
		unsigned char c = *u;
		int k = c < 0x80 ? 0 : c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 : c >= 0xf0 && c <= 0xf4 ? 3 : -1;
		int good = k >= 0;
		for (int j = 1; good && j <= k; j++)
			good = (u[j] & 0xc0) == 0x80;
		if (!good) {
			u++;
			continue;
		}
		if (k) {
			bputs(b, (const char *)u, (size_t)k + 1);
			u += k + 1;
			continue;
		}
		u++;
		switch (c) {
		case '&': bputs(b, "&amp;", 5); break;
		case '<': bputs(b, "&lt;", 4); break;
		case '>': bputs(b, "&gt;", 4); break;
		case '"': bputs(b, "&quot;", 6); break;
		case '\'': bputs(b, "&apos;", 6); break;
		case '\t': case '\n': case '\r': bprintf(b, "&#%d;", c); break;
		default:
			if (c >= 0x20)
				bputs(b, (const char *)&c, 1);
		}
	}
}

/* 0..255 as OpenRaster's 0.0..1.0 (four decimals: read back to the same number; no locale's decimal comma) */
static void bfraction(Buf *b, const char *attr, int v)
{
	int f = (v * 10000 + 127) / 255;
	bprintf(b, " %s=\"%d.%04d\"", attr, f / 10000, f % 10000);
}

/* the box (in pixels, inside the picture) of the tiles a layer has painted in (or its mask has); 0: none */
static int painted_box(CompImage *ci, CompLayer *l, int mask, int box[4])
{
	int tx0 = INT_MAX, ty0 = INT_MAX, tx1 = -1, ty1 = -1;
	for (int ty = 0; ty < comp_tiles_y(ci); ty++)
		for (int tx = 0; tx < comp_tiles_x(ci); tx++) {
			int used = 0;
			if (mask)
				used = comp_mask_tile(ci, l, tx, ty, 0) != NULL;
			else {
				const uint32_t *t = comp_tile(ci, l, tx, ty, 0);
				for (int k = 0; t && k < TP && !used; k++)
					used = t[k] >> 24 != 0;
			}
			if (!used)
				continue;
			tx0 = tx < tx0 ? tx : tx0, ty0 = ty < ty0 ? ty : ty0;
			tx1 = tx > tx1 ? tx : tx1, ty1 = ty > ty1 ? ty : ty1;
		}
	if (tx1 < 0)
		return 0;
	int w = comp_width(ci), h = comp_height(ci);
	box[0] = tx0 * TS, box[1] = ty0 * TS;
	box[2] = ((tx1 + 1) * TS < w ? (tx1 + 1) * TS : w) - box[0];
	box[3] = ((ty1 + 1) * TS < h ? (ty1 + 1) * TS : h) - box[1];
	return 1;
}

static void dos_time(Zip *z)
{
	time_t now = time(NULL);
	struct tm tm;
	if (!localtime_r(&now, &tm) || tm.tm_year < 80) {
		z->dtime = 0, z->ddate = 1 << 5 | 1;   /* (1 January 1980, zip's first day) */
		return;
	}
	z->dtime = (unsigned)(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
	z->ddate = (unsigned)((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
}

/* everything but the zip's start and end: 0, or -1 (no memory, or the zip failed) */
static int write_entries(Zip *z, CompImage *ci)
{
	int w = comp_width(ci), h = comp_height(ci), n = comp_count(ci);
	Buf x = {0};
	char name[64];
	bprintf(&x, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<image version=\"0.0.6\" w=\"%d\" h=\"%d\" xmlns:deskpad=\"%s\">\n <stack>\n",
	        w, h, NS_URI);
	for (int i = n - 1; i >= 0; i--) {   /* (the top layer first, as the spec lists them) */
		CompLayer *l = comp_layer(ci, i);
		int box[4] = {0, 0, 1, 1};   /* (nothing painted: a single transparent pixel) */
		painted_box(ci, l, 0, box);
		snprintf(name, sizeof name, "data/layer%d.png", i);
		Crop k = {ci, l, box[0], box[1], box[2]};
		if (zip_begin(z, name, 0) || write_png(z, box[2], box[3], 0, layer_row, &k))
			goto fail;
		zip_end(z);
		bputs(&x, "  <layer name=\"", 15);
		bescape(&x, l->name);
		bprintf(&x, "\" src=\"%s\" x=\"%d\" y=\"%d\"", name, box[0], box[1]);
		bfraction(&x, "opacity", l->opacity < 0 ? 0 : l->opacity > 255 ? 255 : l->opacity);
		bprintf(&x, " visibility=\"%s\" composite-op=\"%s\"", l->visible ? "visible" : "hidden",
		        l->blend >= 0 && l->blend < CB_COUNT ? blend_ops[l->blend] : blend_ops[CB_NORMAL]);
		if (l->fill != 255)
			bfraction(&x, "deskpad:fill", l->fill < 0 ? 0 : l->fill > 255 ? 255 : l->fill);
		if (l->clip)
			bputs(&x, " deskpad:clip=\"true\"", 20);
		if (l->lock_alpha)
			bputs(&x, " deskpad:lock-alpha=\"true\"", 26);
		if (l->kind == CL_ADJUST) {
			static const char hex[] = "0123456789abcdef";
			char t[1537];
			for (int c = 0; c < 3; c++)
				for (int v = 0; v < 256; v++)
					t[(c * 256 + v) * 2] = hex[l->lut[c][v] >> 4], t[(c * 256 + v) * 2 + 1] = hex[l->lut[c][v] & 15];
			t[1536] = 0;
			bprintf(&x, " deskpad:kind=\"adjust\" deskpad:lut=\"");
			bputs(&x, t, 1536);
			bputs(&x, "\"", 1);
		}
		if (l->mask) {
			bprintf(&x, " deskpad:mask-default=\"%d\" deskpad:mask-enabled=\"%s\"", l->mask_default,
			        l->mask_on ? "true" : "false");
			if (painted_box(ci, l, 1, box)) {
				snprintf(name, sizeof name, "data/mask%d.png", i);
				Crop m = {ci, l, box[0], box[1], box[2]};
				if (zip_begin(z, name, 0) || write_png(z, box[2], box[3], 1, mask_row, &m))
					goto fail;
				zip_end(z);
				bprintf(&x, " deskpad:mask=\"%s\" deskpad:mask-x=\"%d\" deskpad:mask-y=\"%d\"", name, box[0], box[1]);
			}
		}
		bputs(&x, "/>\n", 3);
		if (z->failed || z->toobig)
			goto fail;
	}
	bputs(&x, " </stack>\n</image>\n", 19);
	if (x.failed || zip_begin(z, "stack.xml", 8))
		goto fail;
	zip_write(z, x.p, x.n);
	zip_end(z);
	free(x.p);
	x.p = NULL;

	/* the flattened picture and its thumbnail */
	Merge m = {ci, w, h, -1, NULL, w, h, NULL};
	if (w > THUMB || h > THUMB) {
		int big = w > h ? w : h;
		m.tw = (int)(((int64_t)w * THUMB + big / 2) / big), m.th = (int)(((int64_t)h * THUMB + big / 2) / big);
		m.tw = m.tw < 1 ? 1 : m.tw, m.th = m.th < 1 ? 1 : m.th;
	}
	m.band = malloc(sizeof *m.band * (size_t)w * TS);
	m.acc = calloc((size_t)m.tw * (size_t)m.th * 5, sizeof *m.acc);
	int bad = !m.band || !m.acc || zip_begin(z, "mergedimage.png", 0) || write_png(z, w, h, 0, merged_row, &m);
	if (!bad) {
		zip_end(z);
		bad = zip_begin(z, "Thumbnails/thumbnail.png", 0) || write_png(z, m.tw, m.th, 0, thumb_row, &m);
		if (!bad)
			zip_end(z);
	}
	free(m.band);
	free(m.acc);
	return bad || z->failed || z->toobig ? -1 : 0;
fail:
	free(x.p);
	return -1;
}

int ora_save(const char *path, CompImage *ci, char *err, size_t errn)
{
	char real[PATH_MAX];
	const char *target = realpath(path, real) ? real : path;   /* (a link: what it points at is written) */
	char tmp[PATH_MAX + 32];
	snprintf(tmp, sizeof tmp, "%s.~ora%d", target, (int)getpid());
	struct stat st;
	int had = stat(target, &st) == 0;
	mode_t mode = had ? st.st_mode & 07777 : 0666;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	if (fd < 0) {
		set_err(err, errn, strerror(errno));
		return -1;
	}
	if (had)   /* (exactly the permissions it had, whatever the umask) */
		(void)!fchmod(fd, mode);
	Zip z = {0};
	if (!(z.f = fdopen(fd, "wb"))) {
		set_err(err, errn, strerror(errno));
		close(fd);
		unlink(tmp);
		return -1;
	}
	dos_time(&z);
	errno = 0;
	int ok = 0;
	/* (the first entry: stored, not deflated, and with nothing extra in its header, as the spec asks) */
	if (!zip_begin(&z, "mimetype", 0)) {
		zip_write(&z, "image/openraster", 16);
		zip_end(&z);
		if (!write_entries(&z, ci)) {
			zip_finish(&z);
			ok = !z.failed && !z.toobig;
		}
	}
	int saved = errno;
	if (fflush(z.f) || fsync(fileno(z.f)) < 0)
		ok = 0, saved = saved ? saved : errno;
	if (fclose(z.f))
		ok = 0, saved = saved ? saved : errno;
	if (ok && rename(tmp, target) < 0)
		ok = 0, saved = errno;
	for (int i = 0; i < z.n; i++)
		free(z.e[i].name);
	free(z.e);
	if (ok)
		return 0;
	unlink(tmp);
	if (z.toobig)
		set_err(err, errn, _("The picture is too large to save as an OpenRaster file."));
	else if (z.failed || saved)
		set_err(err, errn, strerror(saved ? saved : EIO));
	else
		set_err(err, errn, strerror(ENOMEM));
	return -1;
}

/* ======================================== reading ======================================== */

/* ---------- the zip ---------- */

typedef struct {
	const unsigned char *name;
	unsigned nlen, method, flags;
	uint32_t crc, csize, usize, offset;
} REntry;

typedef struct {
	unsigned char *d;
	size_t n;
	REntry *e;
	unsigned count;
	uint64_t unpacked;   /* (all that's been unpacked so far) */
	uint64_t pixels;     /* (all the PNGs' pixels so far, in bytes) */
} Reader;

enum { LD_OK, LD_DAMAGED, LD_NOMEM, LD_TOOBIG, LD_METHOD, LD_NOTORA, LD_MISSING };

static unsigned get16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static uint32_t get32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the end of the central directory found (searched for back from the end, past any comment), and the directory read */
static int zip_open(Reader *r)
{
	if (r->n < 22)
		return LD_NOTORA;
	size_t lowest = r->n > 22 + 65535 ? r->n - 22 - 65535 : 0, at = SIZE_MAX;
	for (size_t i = r->n - 22 + 1; i-- > lowest;)
		if (get32(r->d + i) == 0x06054b50 && i + 22 + get16(r->d + i + 20) <= r->n) {
			at = i;
			break;
		}
	if (at == SIZE_MAX)
		return LD_NOTORA;
	const unsigned char *eo = r->d + at;
	unsigned count = get16(eo + 10);
	uint32_t cd_size = get32(eo + 12), cd_off = get32(eo + 16);
	if (get16(eo + 4) || get16(eo + 6) || count != get16(eo + 8))
		return LD_METHOD;   /* (split over several disks) */
	if (count == 0xffff || cd_size == 0xffffffffu || cd_off == 0xffffffffu)
		return LD_METHOD;   /* (Zip64: never needed for what we accept) */
	if ((uint64_t)cd_off + cd_size > at)
		return LD_DAMAGED;
	if (!(r->e = calloc(count ? count : 1, sizeof *r->e)))
		return LD_NOMEM;
	const unsigned char *p = r->d + cd_off, *end = p + cd_size;
	for (unsigned i = 0; i < count; i++) {
		if (end - p < 46 || get32(p) != 0x02014b50)
			return LD_DAMAGED;
		REntry *e = &r->e[i];
		e->flags = get16(p + 8), e->method = get16(p + 10);
		e->crc = get32(p + 16), e->csize = get32(p + 20), e->usize = get32(p + 24);
		e->nlen = get16(p + 28);
		unsigned xlen = get16(p + 30), clen = get16(p + 32);
		e->offset = get32(p + 42);
		if ((size_t)(end - p) < 46 + (size_t)e->nlen + xlen + clen)
			return LD_DAMAGED;
		e->name = p + 46;
		p += 46 + (size_t)e->nlen + xlen + clen;
	}
	r->count = count;
	return LD_OK;
}

static const REntry *zip_find(const Reader *r, const char *name)
{
	size_t n = strlen(name);
	for (unsigned i = 0; i < r->count; i++)
		if (r->e[i].nlen == n && !memcmp(r->e[i].name, name, n))
			return &r->e[i];
	return NULL;
}

/* an entry's bytes, unpacked and checked against its CRC (one more byte, a 0, after them) */
static int zip_get(Reader *r, const char *name, unsigned char **out, size_t *len)
{
	*out = NULL, *len = 0;
	const REntry *e = zip_find(r, name);
	if (!e)
		return LD_MISSING;
	if (e->flags & 1)
		return LD_METHOD;   /* (encrypted) */
	if (e->method != 0 && e->method != 8)
		return LD_METHOD;
	if ((uint64_t)e->offset + 30 > r->n)
		return LD_DAMAGED;
	const unsigned char *lh = r->d + e->offset;
	if (get32(lh) != 0x04034b50)
		return LD_DAMAGED;
	uint64_t start = (uint64_t)e->offset + 30 + get16(lh + 26) + get16(lh + 28);
	if (start + e->csize > r->n)
		return LD_DAMAGED;
	if (e->usize > MAX_BYTES || r->unpacked + e->usize > MAX_BYTES)
		return LD_TOOBIG;
	if (e->method == 0 && e->csize != e->usize)
		return LD_DAMAGED;
	unsigned char *o = malloc((size_t)e->usize + 1);
	if (!o)
		return LD_NOMEM;
	const unsigned char *src = r->d + start;
	if (e->method == 0)
		memcpy(o, src, e->usize);
	else {
		z_stream zs;
		memset(&zs, 0, sizeof zs);
		if (inflateInit2(&zs, -15) != Z_OK) {
			free(o);
			return LD_NOMEM;
		}
		zs.next_in = (Bytef *)src, zs.avail_in = e->csize;
		zs.next_out = o, zs.avail_out = e->usize + 1;   /* (room for one more: a stream longer than it says shows) */
		int z = inflate(&zs, Z_FINISH);
		uLong got = zs.total_out;
		inflateEnd(&zs);
		if (z != Z_STREAM_END || got != e->usize) {
			free(o);
			return z == Z_MEM_ERROR ? LD_NOMEM : LD_DAMAGED;
		}
	}
	if ((uint32_t)crc32(0, o, e->usize) != e->crc) {
		free(o);
		return LD_DAMAGED;
	}
	r->unpacked += e->usize;
	o[e->usize] = 0;
	*out = o, *len = e->usize;
	return LD_OK;
}

/* a PNG entry's pixels: RGBA bytes (gray: one byte each) */
static int read_png(Reader *r, const char *name, int gray, unsigned char **px, int *w, int *h)
{
	unsigned char *data;
	size_t len;
	*px = NULL;
	int z = zip_get(r, name, &data, &len);
	if (z)
		return z;
	png_image im;
	memset(&im, 0, sizeof im);
	im.version = PNG_IMAGE_VERSION;
	int res = LD_DAMAGED;
	if (png_image_begin_read_from_memory(&im, data, len)) {
		uint64_t bytes = (uint64_t)im.width * im.height * (gray ? 1 : 4);
		if (!im.width || !im.height || im.width > MAX_SIDE || im.height > MAX_SIDE || bytes > MAX_BYTES ||
		    r->pixels + bytes > MAX_PIXELS)
			res = LD_TOOBIG;
		else {
			im.format = gray ? PNG_FORMAT_GRAY : PNG_FORMAT_RGBA;
			unsigned char *buf = calloc(1, (size_t)bytes);   /* (cleared: what transparency is laid on, made gray) */
			if (!buf)
				res = LD_NOMEM;
			else if (png_image_finish_read(&im, NULL, buf, 0, NULL)) {
				*px = buf, *w = (int)im.width, *h = (int)im.height;
				r->pixels += bytes;
				res = LD_OK;
			} else
				free(buf);
		}
	}
	png_image_free(&im);
	free(data);
	return res;
}

/* ---------- stack.xml ---------- */

typedef struct {
	char *src, *mask_src;
	char name[128];
	int x, y, mx, my, opacity, fill, visible, clip, lock_alpha, adjust;
	int has_mask, mask_default, mask_on;
	CompBlend blend;
	int has_lut;
	uint8_t lut[3][256];
} LayerRec;

typedef struct {
	const char *name, *val;
	size_t nlen, vlen;
} Attr;

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static size_t put_utf8(char *o, unsigned long cp)
{
	if (cp < 0x80)
		return o[0] = (char)cp, 1;
	if (cp < 0x800)
		return o[0] = (char)(0xc0 | cp >> 6), o[1] = (char)(0x80 | (cp & 0x3f)), 2;
	if (cp < 0x10000)
		return o[0] = (char)(0xe0 | cp >> 12), o[1] = (char)(0x80 | (cp >> 6 & 0x3f)), o[2] = (char)(0x80 | (cp & 0x3f)), 3;
	o[0] = (char)(0xf0 | cp >> 18), o[1] = (char)(0x80 | (cp >> 12 & 0x3f)), o[2] = (char)(0x80 | (cp >> 6 & 0x3f));
	o[3] = (char)(0x80 | (cp & 0x3f));
	return 4;
}

/* an attribute's value with its entities turned back into characters (never longer than it was); NULL: no memory */
static char *unescape(const char *s, size_t n)
{
	char *o = malloc(n + 1), *q = o;
	if (!o)
		return NULL;
	for (size_t i = 0; i < n;) {
		if (s[i] != '&') {
			*q++ = s[i++];
			continue;
		}
		const char *semi = memchr(s + i, ';', n - i < 12 ? n - i : 12);
		size_t el = semi ? (size_t)(semi - (s + i)) + 1 : 0;   /* (the whole of "&...;") */
		static const struct { const char *e; char c; } named[] = {
		    {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
		int done = 0;
		for (size_t k = 0; el && k < sizeof named / sizeof *named && !done; k++)
			if (strlen(named[k].e) == el && !memcmp(s + i, named[k].e, el))
				*q++ = named[k].c, done = 1;
		if (!done && el > 3 && s[i + 1] == '#') {
			int hex = s[i + 2] == 'x' || s[i + 2] == 'X';
			unsigned long cp = 0;
			int good = 1, digits = 0;
			for (size_t k = i + 2 + (size_t)hex; k < i + el - 1; k++) {
				char c = s[k];
				int d = c >= '0' && c <= '9' ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10
				        : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
				if (d < 0 || cp > 0x10ffff) {
					good = 0;
					break;
				}
				cp = cp * (hex ? 16 : 10) + (unsigned long)d, digits++;
			}
			if (good && digits && cp && cp <= 0x10ffff && !(cp >= 0xd800 && cp < 0xe000))
				q += put_utf8(q, cp), done = 1;
		}
		if (done)
			i += el;
		else
			*q++ = s[i++];   /* (not an entity we know: the '&' as it is) */
	}
	*q = 0;
	return o;
}

static const Attr *attr(const Attr *a, int n, const char *name)
{
	size_t l = strlen(name);
	for (int i = 0; i < n; i++)
		if (a[i].nlen == l && !memcmp(a[i].name, name, l))
			return &a[i];
	return NULL;
}

/* an attribute's value as text (unescaped, in buf, cut to its size); 0 if it isn't there */
static int attr_text(const Attr *a, int n, const char *name, char *buf, size_t size)
{
	const Attr *t = attr(a, n, name);
	if (!t)
		return 0;
	char *s = unescape(t->val, t->vlen);
	size_t l = s ? strlen(s) : 0;
	if (l >= size)
		l = size - 1;
	while (l > 0 && s && ((unsigned char)s[l] & 0xc0) == 0x80)   /* (not cut in the middle of a character) */
		l--;
	if (s)
		memcpy(buf, s, l);
	buf[l] = 0;
	free(s);
	return 1;
}

static long attr_int(const Attr *a, int n, const char *name, long def, long lo, long hi)
{
	char b[32];
	if (!attr_text(a, n, name, b, sizeof b))
		return def;
	const char *p = b;
	while (is_space(*p))
		p++;
	int neg = *p == '-';
	p += *p == '-' || *p == '+';
	if (*p < '0' || *p > '9')
		return def;
	long v = 0;
	for (; *p >= '0' && *p <= '9'; p++)
		if (v < 1000000000L)
			v = v * 10 + (*p - '0');
	v = neg ? -v : v;
	return v < lo ? lo : v > hi ? hi : v;
}

/* 0.0..1.0 read as 0..255, by hand (no locale's decimal comma) */
static int attr_fraction(const Attr *a, int n, const char *name, int def)
{
	char b[32];
	if (!attr_text(a, n, name, b, sizeof b))
		return def;
	const char *p = b;
	while (is_space(*p))
		p++;
	if (*p == '-')
		return 0;
	p += *p == '+';
	double v = 0, scale = 1;
	int digits = 0;
	for (; *p >= '0' && *p <= '9'; p++, digits++)
		if (v < 10)
			v = v * 10 + (*p - '0');
	if (*p == '.')
		for (p++; *p >= '0' && *p <= '9'; p++, digits++)
			if (scale > 1e-9)
				scale /= 10, v += (*p - '0') * scale;
	if (!digits)
		return def;
	if (*p == 'e' || *p == 'E') {   /* (an exponent, should a program write one) */
		int en = p[1] == '-', e = 0;
		for (p += 1 + (p[1] == '-' || p[1] == '+'); *p >= '0' && *p <= '9'; p++)
			e = e < 100 ? e * 10 + (*p - '0') : e;
		while (e-- > 0)
			v = en ? v / 10 : v * 10;
	}
	v = v < 0 ? 0 : v > 1 ? 1 : v;
	return (int)(v * 255 + 0.5);
}

static int attr_true(const Attr *a, int n, const char *name)
{
	char b[8];
	return attr_text(a, n, name, b, sizeof b) && (!strcmp(b, "true") || !strcmp(b, "1"));
}

static int hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

typedef struct {
	LayerRec *l;
	int n, cap;
	int w, h, seen_image;
	int depth, vis[MAX_DEPTH], opa[MAX_DEPTH];
} Stack;

static void rec_free(Stack *s)
{
	for (int i = 0; i < s->n; i++) {
		free(s->l[i].src);
		free(s->l[i].mask_src);
	}
	free(s->l);
}

static int take_layer(Stack *s, const Attr *a, int na)
{
	if (s->n >= MAX_LAYERS)
		return LD_TOOBIG;
	if (s->n == s->cap) {
		int cap = s->cap ? s->cap * 2 : 16;
		LayerRec *nl = realloc(s->l, sizeof *nl * (size_t)cap);
		if (!nl)
			return LD_NOMEM;
		s->l = nl, s->cap = cap;
	}
	const Attr *src = attr(a, na, "src");
	if (!src)
		return LD_DAMAGED;   /* (the spec's only attribute a layer must have) */
	LayerRec *l = &s->l[s->n];
	memset(l, 0, sizeof *l);
	if (!(l->src = unescape(src->val, src->vlen)))
		return LD_NOMEM;
	s->n++;
	attr_text(a, na, "name", l->name, sizeof l->name);
	l->x = (int)attr_int(a, na, "x", 0, -1000000000L, 1000000000L);
	l->y = (int)attr_int(a, na, "y", 0, -1000000000L, 1000000000L);
	int sv = s->depth > 0 ? s->vis[s->depth - 1] : 1, so = s->depth > 0 ? s->opa[s->depth - 1] : 255;
	l->opacity = attr_fraction(a, na, "opacity", 255) * so / 255;
	char t[64];
	l->visible = sv && !(attr_text(a, na, "visibility", t, sizeof t) && !strcmp(t, "hidden"));
	l->blend = attr_text(a, na, "composite-op", t, sizeof t) ? blend_from_op(t) : CB_NORMAL;
	l->fill = attr_fraction(a, na, "deskpad:fill", 255);
	l->clip = attr_true(a, na, "deskpad:clip");
	l->lock_alpha = attr_true(a, na, "deskpad:lock-alpha");
	l->adjust = attr_text(a, na, "deskpad:kind", t, sizeof t) && !strcmp(t, "adjust");
	const Attr *lut = attr(a, na, "deskpad:lut");
	if (l->adjust && lut && lut->vlen == 1536) {
		l->has_lut = 1;
		for (int i = 0; i < 768 && l->has_lut; i++) {
			int hi = hexval(lut->val[2 * i]), lo = hexval(lut->val[2 * i + 1]);
			if (hi < 0 || lo < 0)
				l->has_lut = 0;
			else
				l->lut[i / 256][i % 256] = (uint8_t)(hi << 4 | lo);
		}
	}
	if (attr(a, na, "deskpad:mask-default")) {
		l->has_mask = 1;
		l->mask_default = (int)attr_int(a, na, "deskpad:mask-default", 255, 0, 255);
		l->mask_on = !(attr_text(a, na, "deskpad:mask-enabled", t, sizeof t) && !strcmp(t, "false"));
		const Attr *ms = attr(a, na, "deskpad:mask");
		if (ms && !(l->mask_src = unescape(ms->val, ms->vlen)))
			return LD_NOMEM;
		l->mx = (int)attr_int(a, na, "deskpad:mask-x", 0, -1000000000L, 1000000000L);
		l->my = (int)attr_int(a, na, "deskpad:mask-y", 0, -1000000000L, 1000000000L);
	}
	return LD_OK;
}

static const char *find(const char *p, const char *end, const char *what)
{
	size_t n = strlen(what);
	for (; p + n <= end; p++)
		if (!memcmp(p, what, n))
			return p;
	return NULL;
}

/* the elements we need from stack.xml (image, stack, layer); the rest of it (text, comments, others' elements)
   passed over */
static int parse_stack(const char *x, size_t len, Stack *s)
{
	const char *p = x, *end = x + len;
	while ((p = memchr(p, '<', (size_t)(end - p)))) {
		const char *close;
		if (end - p >= 4 && !memcmp(p, "<!--", 4)) {
			if (!(close = find(p + 4, end, "-->")))
				return LD_DAMAGED;
			p = close + 3;
			continue;
		}
		if (end - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
			if (!(close = find(p + 9, end, "]]>")))
				return LD_DAMAGED;
			p = close + 3;
			continue;
		}
		if (end - p >= 2 && (p[1] == '?' || p[1] == '!')) {
			if (!(close = find(p + 2, end, p[1] == '?' ? "?>" : ">")))
				return LD_DAMAGED;
			p = close + 1;
			continue;
		}
		int ending = p + 1 < end && p[1] == '/';
		const char *q = p + 1 + ending, *nm = q;
		while (q < end && !is_space(*q) && *q != '>' && *q != '/')
			q++;
		size_t nlen = (size_t)(q - nm);
		/* the attributes */
		Attr a[48];
		int na = 0, empty = 0;
		for (;;) {
			while (q < end && is_space(*q))
				q++;
			if (q >= end)
				return LD_DAMAGED;
			if (*q == '>') {
				q++;
				break;
			}
			if (*q == '/') {
				if (q + 1 >= end || q[1] != '>')
					return LD_DAMAGED;
				empty = 1, q += 2;
				break;
			}
			const char *an = q;
			while (q < end && !is_space(*q) && *q != '=' && *q != '>' && *q != '/')
				q++;
			size_t anl = (size_t)(q - an);
			while (q < end && is_space(*q))
				q++;
			if (!anl || q >= end || *q != '=')
				return LD_DAMAGED;
			for (q++; q < end && is_space(*q); q++)
				;
			if (q >= end || (*q != '"' && *q != '\''))
				return LD_DAMAGED;
			const char *v = q + 1, *ve = memchr(v, *q, (size_t)(end - v));
			if (!ve)
				return LD_DAMAGED;
			if (na < (int)(sizeof a / sizeof *a))
				a[na++] = (Attr){an, v, anl, (size_t)(ve - v)};
			q = ve + 1;
		}
		p = q;
		if (ending) {
			if (nlen == 5 && !memcmp(nm, "stack", 5) && s->depth > 0)
				s->depth--;
			continue;
		}
		if (nlen == 5 && !memcmp(nm, "image", 5)) {
			if (s->seen_image)
				continue;
			s->seen_image = 1;
			s->w = (int)attr_int(a, na, "w", 0, 0, 1000000000L);
			s->h = (int)attr_int(a, na, "h", 0, 0, 1000000000L);
		} else if (nlen == 5 && !memcmp(nm, "stack", 5) && !empty) {
			if (s->depth >= MAX_DEPTH)
				return LD_DAMAGED;
			int pv = s->depth > 0 ? s->vis[s->depth - 1] : 1, po = s->depth > 0 ? s->opa[s->depth - 1] : 255;
			char t[16];
			int hidden = attr_text(a, na, "visibility", t, sizeof t) && !strcmp(t, "hidden");
			s->vis[s->depth] = pv && !hidden;
			s->opa[s->depth] = po * attr_fraction(a, na, "opacity", 255) / 255;
			s->depth++;
		} else if (nlen == 5 && !memcmp(nm, "layer", 5) && s->seen_image) {
			int r = take_layer(s, a, na);
			if (r)
				return r;
		}
	}
	return LD_OK;
}

/* ---------- the picture put together ---------- */

static int load_pixels(Reader *r, CompImage *ci, CompLayer *l, const LayerRec *rec)
{
	unsigned char *px;
	int w, h, cw = comp_width(ci), ch = comp_height(ci);
	int z = read_png(r, rec->src, 0, &px, &w, &h);
	if (z)
		return z == LD_MISSING ? LD_DAMAGED : z;
	for (int y = 0; y < h; y++) {
		long cy = (long)rec->y + y;
		if (cy < 0 || cy >= ch)
			continue;
		for (int x = 0; x < w; x++) {
			long cx = (long)rec->x + x;
			const unsigned char *s = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
			if (cx < 0 || cx >= cw || !s[3])
				continue;
			uint32_t *t = comp_tile(ci, l, (int)cx / TS, (int)cy / TS, 1);
			if (!t) {
				free(px);
				return LD_NOMEM;
			}
			t[(cy % TS) * TS + cx % TS] = premultiply((uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2]);
		}
	}
	free(px);
	return LD_OK;
}

static int load_mask(Reader *r, CompImage *ci, CompLayer *l, const LayerRec *rec)
{
	if (comp_mask_add(ci, l, 0))
		return LD_NOMEM;
	l->mask_default = (uint8_t)rec->mask_default;
	l->mask_on = rec->mask_on;
	if (!rec->mask_src)
		return LD_OK;
	unsigned char *px;
	int w, h, cw = comp_width(ci), ch = comp_height(ci);
	int z = read_png(r, rec->mask_src, 1, &px, &w, &h);
	if (z)
		return z == LD_MISSING ? LD_DAMAGED : z;
	for (int y = 0; y < h; y++) {
		long cy = (long)rec->my + y;
		if (cy < 0 || cy >= ch)
			continue;
		for (int x = 0; x < w; x++) {
			long cx = (long)rec->mx + x;
			unsigned char v = px[(size_t)y * (size_t)w + (size_t)x];
			if (cx < 0 || cx >= cw || v == l->mask_default)
				continue;
			uint8_t *t = comp_mask_tile(ci, l, (int)cx / TS, (int)cy / TS, 1);
			if (!t) {
				free(px);
				return LD_NOMEM;
			}
			t[(cy % TS) * TS + cx % TS] = v;
		}
	}
	free(px);
	return LD_OK;
}

static int read_all(const char *path, Reader *r, char *err, size_t errn)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0) {
		set_err(err, errn, strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size > MAX_BYTES) {
		set_err(err, errn, S_ISDIR(st.st_mode) ? strerror(EISDIR) : !S_ISREG(st.st_mode)
		        ? _("This is not an OpenRaster file.") : _("The file is too large to open."));
		close(fd);
		return -1;
	}
	r->n = (size_t)st.st_size;
	if (!(r->d = malloc(r->n ? r->n : 1))) {
		set_err(err, errn, strerror(ENOMEM));
		close(fd);
		return -1;
	}
	size_t got = 0;
	while (got < r->n) {
		ssize_t k = read(fd, r->d + got, r->n - got);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			set_err(err, errn, strerror(errno));
			close(fd);
			return -1;
		}
		if (k == 0)
			break;   /* (shorter than it said: made shorter while read) */
		got += (size_t)k;
	}
	r->n = got;
	close(fd);
	return 0;
}

static void reason(int z, char *err, size_t errn)
{
	set_err(err, errn, z == LD_NOMEM ? strerror(ENOMEM)
	        : z == LD_TOOBIG ? _("The picture is too large to open.")
	        : z == LD_METHOD ? _("The file is stored in a way Deskpad cannot read.")
	        : z == LD_NOTORA ? _("This is not an OpenRaster file.")
	        : _("The OpenRaster file is damaged."));
}

CompImage *ora_load(const char *path, char *err, size_t errn)
{
	Reader r = {0};
	Stack s = {0};
	CompImage *ci = NULL;
	unsigned char *x = NULL;
	size_t xl;
	if (read_all(path, &r, err, errn)) {
		free(r.d);
		return NULL;
	}
	int z = zip_open(&r);
	if (z)
		goto fail;
	/* (the mimetype, if there is one, must say so; a file without one is let through if it has a stack.xml) */
	unsigned char *mt;
	size_t ml;
	z = zip_get(&r, "mimetype", &mt, &ml);
	if (z == LD_OK) {
		while (ml && is_space((char)mt[ml - 1]))
			ml--;
		int ora = ml == 16 && !memcmp(mt, "image/openraster", 16);
		free(mt);
		if (!ora) {
			z = LD_NOTORA;
			goto fail;
		}
	} else if (z != LD_MISSING)
		goto fail;
	z = zip_get(&r, "stack.xml", &x, &xl);
	if (z) {
		z = z == LD_MISSING ? LD_NOTORA : z;
		goto fail;
	}
	if ((z = parse_stack((const char *)x, xl, &s)))
		goto fail;
	if (!s.seen_image || s.w <= 0 || s.h <= 0) {
		z = LD_DAMAGED;
		goto fail;
	}
	if (s.w > MAX_SIDE || s.h > MAX_SIDE) {
		z = LD_TOOBIG;
		goto fail;
	}
	if (!(ci = comp_new(s.w, s.h))) {
		z = LD_NOMEM;
		goto fail;
	}
	for (int i = s.n - 1; i >= 0; i--) {   /* (listed top first; the bottom one is our 0) */
		const LayerRec *rec = &s.l[i];
		CompLayer *l = comp_insert(ci, comp_count(ci), rec->adjust ? CL_ADJUST : CL_PIXELS, rec->name);
		if (!l) {
			z = LD_NOMEM;
			goto fail;
		}
		l->visible = rec->visible, l->opacity = rec->opacity, l->fill = rec->fill, l->blend = rec->blend;
		l->clip = rec->clip, l->lock_alpha = rec->lock_alpha;
		if (rec->has_lut)
			memcpy(l->lut, rec->lut, sizeof l->lut);
		if ((z = load_pixels(&r, ci, l, rec)) || (rec->has_mask && (z = load_mask(&r, ci, l, rec))))
			goto fail;
	}
	comp_damage_all(ci);
	rec_free(&s);
	free(x);
	free(r.e);
	free(r.d);
	return ci;
fail:
	reason(z, err, errn);
	comp_free(ci);
	rec_free(&s);
	free(x);
	free(r.e);
	free(r.d);
	return NULL;
}
