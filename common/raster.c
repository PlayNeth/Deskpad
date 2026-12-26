/* Drawing on pictures in memory. Shapes are worked out as distances: each pixel's distance from the shape's edge
 * says how much of it is covered (a pixel's width of soft edge), or, for Paint's hard edges, whether its middle is
 * in. Outlines only visit the rows' parts near their edge. Painting, the average of blocks (pixelate) and putting
 * the screen's pixels in are SSE2, four pixels at a time. */
#define _GNU_SOURCE
#include "raster.h"
#include "draw.h"
#include "font.h"

#include <X11/Xutil.h>
#include <emmintrin.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

/* ---------- pictures ---------- */

int img_alloc(Image *im, int w, int h)
{
	im->w = im->h = 0;
	im->px = NULL;
	if (w <= 0 || h <= 0 || (size_t)w * (size_t)h > (size_t)1 << 28)
		return -1;
	im->px = malloc((size_t)w * (size_t)h * 4);
	if (!im->px)
		return -1;
	im->w = w, im->h = h;
	img_fill_rect(im, 0, 0, w, h, 0xffffffff);
	return 0;
}

void img_free(Image *im)
{
	free(im->px);
	im->px = NULL;
	im->w = im->h = 0;
}

int img_copy(Image *dst, const Image *src)
{
	return img_crop(dst, src, 0, 0, src->w, src->h);
}

int img_crop(Image *dst, const Image *src, int x, int y, int w, int h)
{
	int x0 = imax(x, 0), y0 = imax(y, 0), x1 = imin(x + w, src->w), y1 = imin(y + h, src->h);
	if (x1 <= x0 || y1 <= y0 || img_alloc(dst, x1 - x0, y1 - y0))
		return -1;
	for (int r = y0; r < y1; r++)
		memcpy(dst->px + (size_t)(r - y0) * (size_t)dst->w, src->px + (size_t)r * (size_t)src->w + x0,
		       (size_t)(x1 - x0) * 4);
	return 0;
}

void img_fill_rect(Image *im, int x, int y, int w, int h, uint32_t c)
{
	int x0 = imax(x, 0), y0 = imax(y, 0), x1 = imin(x + w, im->w), y1 = imin(y + h, im->h);
	if (x1 <= x0)
		return;
	__m128i v = _mm_set1_epi32((int)c);
	for (int r = y0; r < y1; r++) {
		uint32_t *p = im->px + (size_t)r * (size_t)im->w + x0;
		int n = x1 - x0, i = 0;
		for (; i + 4 <= n; i += 4)
			_mm_storeu_si128((__m128i *)(p + i), v);
		for (; i < n; i++)
			p[i] = c;
	}
}

void img_blit(Image *im, const Image *src, int x, int y, long key)
{
	int x0 = imax(x, 0), y0 = imax(y, 0), x1 = imin(x + src->w, im->w), y1 = imin(y + src->h, im->h);
	if (x1 <= x0)
		return;
	for (int r = y0; r < y1; r++) {
		uint32_t *d = im->px + (size_t)r * (size_t)im->w;
		const uint32_t *s = src->px + (size_t)(r - y) * (size_t)src->w - x;
		if (key < 0) {
			memcpy(d + x0, s + x0, (size_t)(x1 - x0) * 4);
			continue;
		}
		/* (four at a time: where the source is the key colour, the picture's own pixel stays) */
		const __m128i rgb = _mm_set1_epi32(0x00ffffff), k = _mm_set1_epi32((int)((uint32_t)key & 0xffffff));
		int c = x0;
		for (; c + 4 <= x1; c += 4) {
			__m128i sv = _mm_loadu_si128((const __m128i *)(s + c)), dv = _mm_loadu_si128((const __m128i *)(d + c));
			__m128i keep = _mm_cmpeq_epi32(_mm_and_si128(sv, rgb), k);
			_mm_storeu_si128((__m128i *)(d + c), _mm_or_si128(_mm_and_si128(keep, dv), _mm_andnot_si128(keep, sv)));
		}
		for (; c < x1; c++)
			if ((s[c] & 0xffffff) != ((uint32_t)key & 0xffffff))
				d[c] = s[c];
	}
}

/* ---------- masks ---------- */

int cover_init(Cover *m, int x, int y, int w, int h)
{
	m->x = x, m->y = y;
	m->w = w > 0 ? w : 0, m->h = h > 0 ? h : 0;
	m->a = calloc((size_t)(m->w ? m->w : 1) * (size_t)(m->h ? m->h : 1), 1);
	return m->a ? 0 : -1;
}

void cover_free(Cover *m)
{
	free(m->a);
	m->a = NULL;
	m->w = m->h = 0;
}

static inline void put(Cover *m, int px, int py, float cover)
{
	if (cover <= 0)
		return;
	uint8_t v = cover >= 1 ? 255 : (uint8_t)(cover * 255 + 0.5f);
	uint8_t *a = &m->a[(size_t)(py - m->y) * (size_t)m->w + (size_t)(px - m->x)];
	if (v > *a)
		*a = v;
}

/* (a distance from the edge, negative inside: how much of the pixel is in) */
static inline float cover_of(float d, int aa)
{
	if (!aa)
		return d <= 0 ? 1 : 0;
	return d <= -0.5f ? 1 : d >= 0.5f ? 0 : 0.5f - d;
}

/* the rows and columns of the cover a box reaches */
static int span(const Cover *m, float x0, float y0, float x1, float y1, int *cx0, int *cy0, int *cx1, int *cy1)
{
	*cx0 = imax((int)floorf(x0) - 1, m->x);
	*cy0 = imax((int)floorf(y0) - 1, m->y);
	*cx1 = imin((int)ceilf(x1) + 1, m->x + m->w);
	*cy1 = imin((int)ceilf(y1) + 1, m->y + m->h);
	return *cx1 > *cx0 && *cy1 > *cy0;
}

void cover_line(Cover *m, float x0, float y0, float x1, float y1, float width, int aa)
{
	float r = width / 2;
	int cx0, cy0, cx1, cy1;
	if (!span(m, fminf(x0, x1) - r, fminf(y0, y1) - r, fmaxf(x0, x1) + r, fmaxf(y0, y1) + r, &cx0, &cy0, &cx1, &cy1))
		return;
	float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, inv = len2 > 0 ? 1 / len2 : 0;
	/* four pixels at a time: each one's distance from the segment, then how much of it that covers */
	const __m128 vdx = _mm_set1_ps(dx), vdy = _mm_set1_ps(dy), vinv = _mm_set1_ps(inv), vr = _mm_set1_ps(r);
	const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1), half = _mm_set1_ps(0.5f), k255 = _mm_set1_ps(255);
	const __m128 step = _mm_setr_ps(0, 1, 2, 3);
	for (int py = cy0; py < cy1; py++) {
		float qy = py + 0.5f - y0;   /* (the pixels' middles) */
		__m128 vqy = _mm_set1_ps(qy), vqydy = _mm_set1_ps(qy * dy);
		uint8_t *row = m->a + (size_t)(py - m->y) * (size_t)m->w - m->x;
		int px = cx0;
		for (; px + 4 <= cx1; px += 4) {
			__m128 qx = _mm_add_ps(_mm_set1_ps(px + 0.5f - x0), step);
			__m128 t = _mm_mul_ps(_mm_add_ps(_mm_mul_ps(qx, vdx), vqydy), vinv);
			t = _mm_min_ps(_mm_max_ps(t, zero), one);
			__m128 ex = _mm_sub_ps(qx, _mm_mul_ps(t, vdx)), ey = _mm_sub_ps(vqy, _mm_mul_ps(t, vdy));
			__m128 d = _mm_sub_ps(_mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(ex, ex), _mm_mul_ps(ey, ey))), vr);
			__m128 cov = aa ? _mm_min_ps(_mm_max_ps(_mm_sub_ps(half, d), zero), one)
			                : _mm_and_ps(_mm_cmple_ps(d, zero), one);
			__m128i c32 = _mm_cvtps_epi32(_mm_mul_ps(cov, k255));
			__m128i c8 = _mm_packus_epi16(_mm_packs_epi32(c32, c32), c32);
			uint32_t old;
			memcpy(&old, row + px, 4);
			uint32_t now = (uint32_t)_mm_cvtsi128_si32(_mm_max_epu8(c8, _mm_cvtsi32_si128((int)old)));
			memcpy(row + px, &now, 4);
		}
		for (; px < cx1; px++) {
			float qx = px + 0.5f - x0;
			float t = (qx * dx + qy * dy) * inv;
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			float ex = qx - t * dx, ey = qy - t * dy;
			put(m, px, py, cover_of(sqrtf(ex * ex + ey * ey) - r, aa));
		}
	}
}

/* a rounded box's distance (r: its corners' radius) from a point relative to its middle, half-size hw x hh */
static inline float box_dist(float qx, float qy, float hw, float hh, float r)
{
	float ax = fabsf(qx) - hw + r, ay = fabsf(qy) - hh + r;
	float ox = ax > 0 ? ax : 0, oy = ay > 0 ? ay : 0;
	float in = ax > ay ? ax : ay;
	return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

static inline void put4_dist(uint8_t *row, int px, __m128 d, float width, float half_w, int aa)
{
	const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1), half = _mm_set1_ps(0.5f), k255 = _mm_set1_ps(255);
	const __m128 sign_mask = _mm_set1_ps(-0.0f);
	if (width > 0)
		d = _mm_sub_ps(_mm_andnot_ps(sign_mask, d), _mm_set1_ps(half_w));
	__m128 cov = aa ? _mm_min_ps(_mm_max_ps(_mm_sub_ps(half, d), zero), one)
	                : _mm_and_ps(_mm_cmple_ps(d, zero), one);
	__m128i c32 = _mm_cvtps_epi32(_mm_mul_ps(cov, k255));
	__m128i c8 = _mm_packus_epi16(_mm_packs_epi32(c32, c32), c32);
	uint32_t old;
	memcpy(&old, row + px, 4);
	uint32_t now = (uint32_t)_mm_cvtsi128_si32(_mm_max_epu8(c8, _mm_cvtsi32_si128((int)old)));
	memcpy(row + px, &now, 4);
}

void cover_round_rect(Cover *m, float x0, float y0, float x1, float y1, float radius, float width, int aa)
{
	if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
	if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
	float hw = (x1 - x0) / 2, hh = (y1 - y0) / 2, mx = x0 + hw, my = y0 + hh;
	float half = width / 2;
	if (radius > hw) radius = hw;
	if (radius > hh) radius = hh;
	int cx0, cy0, cx1, cy1;
	if (!span(m, x0 - half, y0 - half, x1 + half, y1 + half, &cx0, &cy0, &cx1, &cy1))
		return;
	/* (an outline: inside the inner box, nothing; those rows visit only their two ends) */
	float inner = width > 0 ? half + radius + 2 : 1e9f;
	const __m128 sign_mask = _mm_set1_ps(-0.0f), zero = _mm_setzero_ps(), step = _mm_setr_ps(0, 1, 2, 3);
	const __m128 vhw_r = _mm_set1_ps(hw - radius), vr = _mm_set1_ps(radius);
	for (int py = cy0; py < cy1; py++) {
		float qy = py + 0.5f - my;
		float ay_s = fabsf(qy) - hh + radius;
		float oy_s = ay_s > 0 ? ay_s : 0;
		__m128 vay = _mm_set1_ps(ay_s), voy2 = _mm_set1_ps(oy_s * oy_s);
		int skip0 = cx1, skip1 = cx1;
		if (width > 0 && fabsf(qy) < hh - inner) {
			skip0 = imax(cx0, (int)ceilf(x0 + inner));
			skip1 = imin(cx1, (int)floorf(x1 - inner));
		}
		uint8_t *row = m->a + (size_t)(py - m->y) * (size_t)m->w - m->x;
		int segs[2][2] = {{cx0, skip1 > skip0 ? skip0 : cx1}, {skip1 > skip0 ? skip1 : cx1, cx1}};
		for (int sg = 0; sg < 2; sg++) {
			int px = segs[sg][0], end = segs[sg][1];
			for (; px + 4 <= end; px += 4) {
				__m128 qx = _mm_add_ps(_mm_set1_ps(px + 0.5f - mx), step);
				__m128 ax = _mm_sub_ps(_mm_andnot_ps(sign_mask, qx), vhw_r);
				__m128 ox = _mm_max_ps(ax, zero);
				__m128 in = _mm_min_ps(_mm_max_ps(ax, vay), zero);
				__m128 d = _mm_sub_ps(_mm_add_ps(_mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(ox, ox), voy2)), in), vr);
				put4_dist(row, px, d, width, half, aa);
			}
			for (; px < end; px++) {
				float d = box_dist(px + 0.5f - mx, qy, hw, hh, radius);
				put(m, px, py, cover_of(width > 0 ? fabsf(d) - half : d, aa));
			}
		}
	}
}

void cover_rect(Cover *m, float x0, float y0, float x1, float y1, float width, int aa)
{
	cover_round_rect(m, x0, y0, x1, y1, 0, width, aa);
}

void cover_ellipse(Cover *m, float x0, float y0, float x1, float y1, float width, int aa)
{
	if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
	if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
	float rx = (x1 - x0) / 2, ry = (y1 - y0) / 2, mx = x0 + rx, my = y0 + ry, half = width / 2;
	if (rx < 0.5f || ry < 0.5f) {   /* (flat: a line) */
		cover_line(m, x0, y0, x1, y1, width > 0 ? width : 1, aa);
		return;
	}
	int cx0, cy0, cx1, cy1;
	if (!span(m, x0 - half, y0 - half, x1 + half, y1 + half, &cx0, &cy0, &cx1, &cy1))
		return;
	float irx = rx - half - 1.5f, iry = ry - half - 1.5f;   /* (an outline's inside, skipped) */
	float inv_rx = 1.0f / rx, inv_rx2 = inv_rx * inv_rx, minr = -fminf(rx, ry);
	const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1), step = _mm_setr_ps(0, 1, 2, 3);
	const __m128 virx = _mm_set1_ps(inv_rx), virx2 = _mm_set1_ps(inv_rx2), vminr = _mm_set1_ps(minr);
	for (int py = cy0; py < cy1; py++) {
		float qy = py + 0.5f - my;
		float uy = qy / ry, gy = qy / (ry * ry);
		__m128 vuy2 = _mm_set1_ps(uy * uy), vgy2 = _mm_set1_ps(gy * gy);
		int skip0 = cx1, skip1 = cx1;
		if (width > 0 && irx > 0 && iry > 0 && fabsf(qy) < iry) {
			float ix = irx * sqrtf(1 - qy * qy / (iry * iry));
			skip0 = imax(cx0, (int)ceilf(mx - ix));
			skip1 = imin(cx1, (int)floorf(mx + ix));
		}
		uint8_t *row = m->a + (size_t)(py - m->y) * (size_t)m->w - m->x;
		int segs[2][2] = {{cx0, skip1 > skip0 ? skip0 : cx1}, {skip1 > skip0 ? skip1 : cx1, cx1}};
		for (int sg = 0; sg < 2; sg++) {
			int px = segs[sg][0], end = segs[sg][1];
			for (; px + 4 <= end; px += 4) {
				__m128 qx = _mm_add_ps(_mm_set1_ps(px + 0.5f - mx), step);
				__m128 ux = _mm_mul_ps(qx, virx);
				__m128 k = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(ux, ux), vuy2));
				__m128 gx = _mm_mul_ps(qx, virx2);
				__m128 g = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(gx, gx), vgy2));
				__m128 pos = _mm_cmpgt_ps(g, zero);
				__m128 d_ok = _mm_div_ps(_mm_mul_ps(_mm_sub_ps(k, one), k), _mm_or_ps(_mm_and_ps(pos, g), _mm_andnot_ps(pos, one)));
				__m128 d = _mm_or_ps(_mm_and_ps(pos, d_ok), _mm_andnot_ps(pos, vminr));
				put4_dist(row, px, d, width, half, aa);
			}
			for (; px < end; px++) {
				float qx = px + 0.5f - mx;
				float ux = qx / rx, k = sqrtf(ux * ux + uy * uy);
				float gx = qx / (rx * rx), g = sqrtf(gx * gx + gy * gy);
				float d = g > 0 ? (k - 1) * k / g : minr;
				put(m, px, py, cover_of(width > 0 ? fabsf(d) - half : d, aa));
			}
		}
	}
}

/* filled, even-odd: each row's crossings, four rows to a pixel for smooth edges (sixteen steps across) */
void cover_polygon(Cover *m, const float *xy, int n, int aa)
{
	if (n < 3)
		return;
	float minx = xy[0], maxx = xy[0], miny = xy[1], maxy = xy[1];
	for (int i = 1; i < n; i++) {
		minx = fminf(minx, xy[2 * i]), maxx = fmaxf(maxx, xy[2 * i]);
		miny = fminf(miny, xy[2 * i + 1]), maxy = fmaxf(maxy, xy[2 * i + 1]);
	}
	int cx0, cy0, cx1, cy1;
	if (!span(m, minx, miny, maxx, maxy, &cx0, &cy0, &cx1, &cy1))
		return;
	int sub = aa ? 4 : 1, w = cx1 - cx0;
	float *xs = malloc(sizeof *xs * (size_t)n);
	uint16_t *acc = calloc((size_t)w, sizeof *acc);
	if (!xs || !acc) {
		free(xs);
		free(acc);
		return;
	}
	for (int py = cy0; py < cy1; py++) {
		memset(acc, 0, sizeof *acc * (size_t)w);
		for (int s = 0; s < sub; s++) {
			float y = py + (s + 0.5f) / sub;
			int k = 0;
			for (int i = 0, j = n - 1; i < n; j = i++) {
				float ay = xy[2 * i + 1], by = xy[2 * j + 1];
				if ((ay > y) != (by > y))
					xs[k++] = xy[2 * i] + (y - ay) * (xy[2 * j] - xy[2 * i]) / (by - ay);
			}
			for (int a = 1; a < k; a++)   /* (few crossings: insertion sort) */
				for (int b = a; b > 0 && xs[b - 1] > xs[b]; b--) {
					float t = xs[b];
					xs[b] = xs[b - 1], xs[b - 1] = t;
				}
			for (int a = 0; a + 1 < k; a += 2) {
				float l = xs[a] - cx0, r = xs[a + 1] - cx0;
				if (!aa) {   /* (the pixels whose middles are in) */
					for (int px = imax((int)ceilf(l - 0.5f), 0); px < imin((int)ceilf(r - 0.5f), w); px++)
						acc[px] += 16;
					continue;
				}
				int pl = imax((int)floorf(l), 0), pr = imin((int)floorf(r), w - 1);
				for (int px = pl; px <= pr; px++) {
					float a0 = fmaxf(l, (float)px), a1 = fminf(r, (float)px + 1);
					if (a1 > a0)
						acc[px] += (uint16_t)((a1 - a0) * 4 + 0.5f);
				}
			}
		}
		for (int px = 0; px < w; px++)
			if (acc[px])
				put(m, cx0 + px, py, acc[px] / 16.0f);
	}
	free(xs);
	free(acc);
}

void cover_pixel_line(Cover *m, int x0, int y0, int x1, int y1)
{
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
	for (;;) {
		if (x0 >= m->x && y0 >= m->y && x0 < m->x + m->w && y0 < m->y + m->h)
			m->a[(size_t)(y0 - m->y) * (size_t)m->w + (size_t)(x0 - m->x)] = 255;
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = 2 * err;
		if (e2 >= dy)
			err += dy, x0 += sx;
		if (e2 <= dx)
			err += dx, y0 += sy;
	}
}

/* ---------- painting ---------- */

/* four pixels: (src * a + dst * (255 - a)) / 255, per channel, rounded (a: 16-bit, a pixel's four channels each) */
static inline __m128i lerp4(__m128i dst, __m128i src, __m128i a_lo, __m128i a_hi)
{
	__m128i z = _mm_setzero_si128(), k255 = _mm_set1_epi16(255), k128 = _mm_set1_epi16(128);
	__m128i tl = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(src, z), a_lo),
	                           _mm_mullo_epi16(_mm_unpacklo_epi8(dst, z), _mm_sub_epi16(k255, a_lo)));
	__m128i th = _mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(src, z), a_hi),
	                           _mm_mullo_epi16(_mm_unpackhi_epi8(dst, z), _mm_sub_epi16(k255, a_hi)));
	tl = _mm_add_epi16(tl, k128), th = _mm_add_epi16(th, k128);   /* (at most 65153: unsigned 16 bits hold it) */
	tl = _mm_srli_epi16(_mm_add_epi16(tl, _mm_srli_epi16(tl, 8)), 8);
	th = _mm_srli_epi16(_mm_add_epi16(th, _mm_srli_epi16(th, 8)), 8);
	return _mm_packus_epi16(tl, th);
}

static inline uint32_t lerp1(uint32_t d, uint32_t s, unsigned a)
{
	uint32_t o = 0xff000000;
	for (int sh = 0; sh < 24; sh += 8) {   /* (the same sum as lerp4's: the two never differ) */
		unsigned t = (s >> sh & 255) * a + (d >> sh & 255) * (255 - a) + 128;
		o |= ((t + (t >> 8)) >> 8) << sh;
	}
	return o;
}

/* (a marker's colour on a pixel: the two multiplied) */
static inline uint32_t mul1(uint32_t d, uint32_t c)
{
	uint32_t o = 0xff000000;
	for (int sh = 0; sh < 24; sh += 8)
		o |= ((d >> sh & 255) * (c >> sh & 255) + 127) / 255 << sh;
	return o;
}

void img_paint(Image *im, const Cover *m, uint32_t c, int alpha, int mode)
{
	int x0 = imax(m->x, 0), y0 = imax(m->y, 0), x1 = imin(m->x + m->w, im->w), y1 = imin(m->y + m->h, im->h);
	c |= 0xff000000;
	__m128i src = _mm_set1_epi32((int)c), z = _mm_setzero_si128();
	__m128i c16 = _mm_unpacklo_epi8(src, z);   /* (the colour's channels, 16 bits each, twice) */
	__m128i valpha = _mm_set1_epi16((short)alpha);
	for (int y = y0; y < y1; y++) {
		uint32_t *d = im->px + (size_t)y * (size_t)im->w;
		const uint8_t *a = m->a + (size_t)(y - m->y) * (size_t)m->w - m->x;
		int x = x0;
		for (; x + 4 <= x1; x += 4) {
			uint32_t av;
			memcpy(&av, a + x, 4);
			if (!av)
				continue;
			if (av == 0xffffffff && alpha == 255 && mode == PAINT_NORMAL) {   /* (wholly covered: the colour itself) */
				_mm_storeu_si128((__m128i *)(d + x), src);
				continue;
			}
			/* (the four covers times alpha / 255, each then spread over its pixel's four channels) */
			__m128i a16 = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)av), z), valpha);
			a16 = _mm_add_epi16(a16, _mm_set1_epi16(128));
			a16 = _mm_srli_epi16(_mm_add_epi16(a16, _mm_srli_epi16(a16, 8)), 8);
			__m128i pairs = _mm_unpacklo_epi16(a16, a16);
			__m128i al = _mm_unpacklo_epi32(pairs, pairs), ah = _mm_unpackhi_epi32(pairs, pairs);
			__m128i dst = _mm_loadu_si128((const __m128i *)(d + x)), s = src;
			if (mode == PAINT_HIGHLIGHT) {   /* (the target: the pixels times the colour) */
				__m128i lo = _mm_mullo_epi16(_mm_unpacklo_epi8(dst, z), c16);
				__m128i hi = _mm_mullo_epi16(_mm_unpackhi_epi8(dst, z), c16);
				lo = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(lo, _mm_set1_epi16(128)),
				                                  _mm_srli_epi16(_mm_add_epi16(lo, _mm_set1_epi16(128)), 8)), 8);
				hi = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(hi, _mm_set1_epi16(128)),
				                                  _mm_srli_epi16(_mm_add_epi16(hi, _mm_set1_epi16(128)), 8)), 8);
				s = _mm_packus_epi16(lo, hi);
			}
			__m128i r = lerp4(dst, s, al, ah);
			_mm_storeu_si128((__m128i *)(d + x), _mm_or_si128(r, _mm_set1_epi32((int)0xff000000)));
		}
		for (; x < x1; x++)
			if (a[x]) {
				uint32_t s = mode == PAINT_HIGHLIGHT ? mul1(d[x], c) : c;
				unsigned k = (unsigned)a[x] * (unsigned)alpha + 128;
				d[x] = lerp1(d[x], s, (k + (k >> 8)) >> 8);
			}
	}
}

/* ---------- effects ---------- */

void img_pixelate(Image *im, int x, int y, int w, int h, int block)
{
	int x0 = imax(x, 0), y0 = imax(y, 0), x1 = imin(x + w, im->w), y1 = imin(y + h, im->h);
	if (block < 2 || x1 <= x0 || y1 <= y0)
		return;
	__m128i z = _mm_setzero_si128();
	for (int by = y0; by < y1; by += block)
		for (int bx = x0; bx < x1; bx += block) {
			int bw = imin(block, x1 - bx), bh = imin(block, y1 - by);
			__m128i sum = z;   /* (the channels' sums, 32 bits each) */
			for (int r = by; r < by + bh; r++) {
				const uint32_t *p = im->px + (size_t)r * (size_t)im->w + bx;
				int i = 0;
				for (; i + 2 <= bw; i += 2) {   /* (two pixels: their channels, 16 bits each, added) */
					__m128i v = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(p + i)), z);
					v = _mm_add_epi16(v, _mm_srli_si128(v, 8));
					sum = _mm_add_epi32(sum, _mm_unpacklo_epi16(v, z));
				}
				for (; i < bw; i++)
					sum = _mm_add_epi32(sum, _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)p[i]), z), z));
			}
			uint32_t s[4];
			_mm_storeu_si128((__m128i *)s, sum);
			unsigned n = (unsigned)(bw * bh);
			uint32_t avg = 0xff000000 | (s[2] + n / 2) / n << 16 | (s[1] + n / 2) / n << 8 | (s[0] + n / 2) / n;
			img_fill_rect(im, bx, by, bw, bh, avg);
		}
}

static int alike(uint32_t a, uint32_t b, int tol)
{
	for (int sh = 0; sh < 24; sh += 8)
		if (abs((int)(a >> sh & 255) - (int)(b >> sh & 255)) > tol)
			return 0;
	return 1;
}

/* how far a run of pixels exactly `old` goes from row[i], to the right (not past n) or to the left (not past 0):
   four pixels compared at a time */
static int run_right(const uint32_t *row, int i, int n, uint32_t old)
{
	const __m128i rgb = _mm_set1_epi32(0x00ffffff), k = _mm_set1_epi32((int)(old & 0xffffff));
	while (i + 4 < n) {
		int eq = _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(_mm_loadu_si128((const __m128i *)(row + i + 1)), rgb), k));
		if (eq != 0xffff)
			break;
		i += 4;
	}
	while (i + 1 < n && ((row[i + 1] ^ old) & 0xffffff) == 0)
		i++;
	return i;
}

static int run_left(const uint32_t *row, int i, uint32_t old)
{
	const __m128i rgb = _mm_set1_epi32(0x00ffffff), k = _mm_set1_epi32((int)(old & 0xffffff));
	while (i >= 4) {
		int eq = _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(_mm_loadu_si128((const __m128i *)(row + i - 4)), rgb), k));
		if (eq != 0xffff)
			break;
		i -= 4;
	}
	while (i > 0 && ((row[i - 1] ^ old) & 0xffffff) == 0)
		i--;
	return i;
}

/* a row's run at a time, the runs still to do on a stack. With no tolerance the colour itself says what's been
   done (it isn't the old one any more), and runs are found four pixels at a time; with one, a map keeps it. */
void img_flood(Image *im, int x, int y, uint32_t c, int tol, int box[4])
{
	if (box)
		box[0] = box[1] = box[2] = box[3] = 0;
	if (x < 0 || y < 0 || x >= im->w || y >= im->h)
		return;
	c |= 0xff000000;
	uint32_t old = im->px[(size_t)y * (size_t)im->w + x];
	if (((old ^ c) & 0xffffff) == 0)
		return;   /* (that colour already) */
	uint8_t *done = tol > 0 ? calloc((size_t)im->w * (size_t)im->h, 1) : NULL;
	size_t cap = 1024, n = 0;
	int *st = malloc(cap * 2 * sizeof *st);
	if ((tol > 0 && !done) || !st) {
		free(done);
		free(st);
		return;
	}
	int bx0 = x, by0 = y, bx1 = x, by1 = y;
#define SAME(row, drow, i) ((drow) ? !(drow)[i] && alike((row)[i], old, tol) : (((row)[i] ^ old) & 0xffffff) == 0)
	st[n * 2] = x, st[n * 2 + 1] = y, n++;
	while (n) {
		n--;
		int sx = st[n * 2], sy = st[n * 2 + 1];
		uint32_t *row = im->px + (size_t)sy * (size_t)im->w;
		uint8_t *drow = done ? done + (size_t)sy * (size_t)im->w : NULL;
		if (!SAME(row, drow, sx))
			continue;
		int l = sx, r = sx;
		if (!done) {
			l = run_left(row, sx, old);
			r = run_right(row, sx, im->w, old);
		} else {
			while (l > 0 && SAME(row, drow, l - 1))
				l--;
			while (r + 1 < im->w && SAME(row, drow, r + 1))
				r++;
			memset(drow + l, 1, (size_t)(r - l + 1));
		}
		img_fill_rect(im, l, sy, r - l + 1, 1, c);
		bx0 = imin(bx0, l), bx1 = imax(bx1, r), by0 = imin(by0, sy), by1 = imax(by1, sy);
		for (int dy = -1; dy <= 1; dy += 2) {   /* (the rows above and below: a seed per run of theirs) */
			int ny = sy + dy;
			if (ny < 0 || ny >= im->h)
				continue;
			uint32_t *nrow = im->px + (size_t)ny * (size_t)im->w;
			uint8_t *ndone = done ? done + (size_t)ny * (size_t)im->w : NULL;
			for (int i = l; i <= r; i++) {
				if (!SAME(nrow, ndone, i))
					continue;
				if (n == cap) {
					int *b = realloc(st, cap * 4 * sizeof *st);
					if (!b)
						goto out;
					st = b, cap *= 2;
				}
				st[n * 2] = i, st[n * 2 + 1] = ny, n++;
				if (!done)
					i = run_right(nrow, i, r + 1, old);
				else
					while (i + 1 <= r && SAME(nrow, ndone, i + 1))
						i++;
			}
		}
	}
out:
#undef SAME
	if (box)
		box[0] = bx0, box[1] = by0, box[2] = bx1 - bx0 + 1, box[3] = by1 - by0 + 1;
	free(done);
	free(st);
}

/* ---------- undo ---------- */

int patch_save(Patch *p, const Image *im, int x, int y, int w, int h)
{
	int x0 = imax(x, 0), y0 = imax(y, 0), x1 = imin(x + w, im->w), y1 = imin(y + h, im->h);
	memset(p, 0, sizeof *p);
	if (x1 <= x0 || y1 <= y0)
		return -1;
	p->x = x0, p->y = y0, p->w = x1 - x0, p->h = y1 - y0;
	p->px = malloc((size_t)p->w * (size_t)p->h * 4);
	if (!p->px)
		return -1;
	for (int r = 0; r < p->h; r++)
		memcpy(p->px + (size_t)r * (size_t)p->w, im->px + (size_t)(p->y + r) * (size_t)im->w + p->x, (size_t)p->w * 4);
	return 0;
}

void patch_swap(Patch *p, Image *im)
{
	if (!p->px || p->x + p->w > im->w || p->y + p->h > im->h)
		return;
	for (int r = 0; r < p->h; r++) {
		uint32_t *a = p->px + (size_t)r * (size_t)p->w, *b = im->px + (size_t)(p->y + r) * (size_t)im->w + p->x;
		int i = 0;
		for (; i + 4 <= p->w; i += 4) {
			__m128i va = _mm_loadu_si128((const __m128i *)(a + i)), vb = _mm_loadu_si128((const __m128i *)(b + i));
			_mm_storeu_si128((__m128i *)(a + i), vb);
			_mm_storeu_si128((__m128i *)(b + i), va);
		}
		for (; i < p->w; i++) {
			uint32_t t = a[i];
			a[i] = b[i], b[i] = t;
		}
	}
}

void patch_free(Patch *p)
{
	free(p->px);
	memset(p, 0, sizeof *p);
}

/* ---------- text ---------- */

/* drawn white on black on a scratch pixmap by the font code, read back: how much each pixel is covered */
void img_text(Image *im, Display *d, struct BFont *f, int x, int baseline, const char *s, uint32_t c, int aa)
{
	int tw = font_width(f, s, -1) + 4, th = font_height(f) + 4, asc = font_ascent(f);
	if (tw <= 4 || !*s)
		return;
	if (tw > 16384)   /* (wider than a pixmap may be: what fits) */
		tw = 16384;
	Surface sf = {0};
	draw_scratch_begin();
	surface_ensure(&sf, tw, th);
	fill(sf.pm, 0, 0, tw, th, (RGB){0, 0, 0});
	font_draw(f, &sf, 2, 2 + asc, (RGB){255, 255, 255}, s, -1);
	XImage *xi = XGetImage(d, sf.pm, 0, 0, (unsigned)tw, (unsigned)th, AllPlanes, ZPixmap);
	draw_scratch_end();
	if (xi) {
		unsigned long gmask = xi->green_mask ? xi->green_mask : DefaultVisual(d, DefaultScreen(d))->green_mask;
		int gshift = gmask ? __builtin_ctzl(gmask) : 0;
		unsigned long gmax = gmask >> gshift;
		Cover m;
		if (!cover_init(&m, x - 2, baseline - asc - 2, tw, th)) {
			int direct = xi->bits_per_pixel == 32 && xi->byte_order == LSBFirst && gmask == 0xff00;
			const __m128i mff = _mm_set1_epi32(0xff), m127 = _mm_set1_epi32(127);
			for (int yy = 0; yy < th; yy++) {
				const unsigned char *line = (const unsigned char *)xi->data + (size_t)yy * (size_t)xi->bytes_per_line;
				uint8_t *dst = m.a + (size_t)yy * (size_t)tw;
				int xx = 0;
				if (direct) {
					for (; xx + 4 <= tw; xx += 4) {
						__m128i p = _mm_loadu_si128((const __m128i *)(line + 4 * xx));
						__m128i g = _mm_and_si128(_mm_srli_epi32(p, 8), mff);
						if (!aa)
							g = _mm_and_si128(_mm_cmpgt_epi32(g, m127), mff);
						__m128i c8 = _mm_packus_epi16(_mm_packs_epi32(g, g), g);
						uint32_t out4 = (uint32_t)_mm_cvtsi128_si32(c8);
						memcpy(dst + xx, &out4, 4);
					}
				}
				for (; xx < tw; xx++) {
					unsigned v;
					if (direct)   /* (the usual screen: its green byte, as it is) */
						v = line[4 * xx + 1];
					else {
						unsigned long p = XGetPixel(xi, xx, yy);
						v = gmax ? (unsigned)((p & gmask) >> gshift) * 255 / (unsigned)gmax : 0;
					}
					dst[xx] = (uint8_t)(aa ? v : v >= 128 ? 255 : 0);
				}
			}
			img_paint(im, &m, c, 255, PAINT_NORMAL);
			cover_free(&m);
		}
		XDestroyImage(xi);
	}
	surface_free(&sf);
}

/* ---------- to and from X ---------- */

static int plain_visual(Display *d)   /* (the usual 24-bit TrueColor, 32 bits a pixel: ours, as it is) */
{
	static int known = -1;
	if (known >= 0)
		return known;
	Visual *v = DefaultVisual(d, DefaultScreen(d));
	int depth = DefaultDepth(d, DefaultScreen(d)), n = 0, bpp = 0;
	XPixmapFormatValues *pf = XListPixmapFormats(d, &n);
	for (int i = 0; pf && i < n; i++)
		if (pf[i].depth == depth)
			bpp = pf[i].bits_per_pixel;
	if (pf)
		XFree(pf);
	known = depth >= 24 && bpp == 32 && ImageByteOrder(d) == LSBFirst && v->red_mask == 0xff0000 &&
	        v->green_mask == 0xff00 && v->blue_mask == 0xff;
	return known;
}

void img_upload(const Image *im, Display *d, Drawable dst, GC gc, int x, int y, int w, int h)
{
	int x0 = imax(x, 0), y0 = imax(y, 0), x1 = imin(x + w, im->w), y1 = imin(y + h, im->h);
	if (x1 <= x0 || y1 <= y0)
		return;
	int scr = DefaultScreen(d);
	if (plain_visual(d)) {
		XImage xi = {0};
		xi.width = im->w, xi.height = im->h;
		xi.format = ZPixmap;
		xi.data = (char *)im->px;
		xi.byte_order = LSBFirst;
		xi.bitmap_unit = xi.bitmap_pad = 32;
		xi.depth = DefaultDepth(d, scr);
		xi.bytes_per_line = im->w * 4;
		xi.bits_per_pixel = 32;
		xi.red_mask = 0xff0000, xi.green_mask = 0xff00, xi.blue_mask = 0xff;
		if (XInitImage(&xi)) {
			XPutImage(d, dst, gc, &xi, x0, y0, x0, y0, (unsigned)(x1 - x0), (unsigned)(y1 - y0));
			return;
		}
	}
	/* (any other screen: a pixel at a time, through Xlib's conversion) */
	XImage *xi = XCreateImage(d, DefaultVisual(d, scr), (unsigned)DefaultDepth(d, scr), ZPixmap, 0, NULL,
	                          (unsigned)(x1 - x0), (unsigned)(y1 - y0), 32, 0);
	if (!xi)
		return;
	xi->data = malloc((size_t)xi->bytes_per_line * (size_t)(y1 - y0));
	if (xi->data) {
		for (int r = y0; r < y1; r++)
			for (int c = x0; c < x1; c++) {
				uint32_t p = im->px[(size_t)r * (size_t)im->w + c];
				XPutPixel(xi, c - x0, r - y0, pixel((RGB){(unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p}));
			}
		XPutImage(d, dst, gc, xi, 0, 0, x0, y0, (unsigned)(x1 - x0), (unsigned)(y1 - y0));
	}
	XDestroyImage(xi);
}

int img_grab(Image *im, Display *d, Drawable src, int x, int y, int w, int h)
{
	XImage *xi = XGetImage(d, src, x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
	if (!xi)
		return -1;
	if (!xi->red_mask && !xi->green_mask && !xi->blue_mask) {   /* (a pixmap's has none: the screen's visual's) */
		Visual *v = DefaultVisual(d, DefaultScreen(d));
		xi->red_mask = v->red_mask, xi->green_mask = v->green_mask, xi->blue_mask = v->blue_mask;
	}
	if (img_alloc(im, w, h)) {
		XDestroyImage(xi);
		return -1;
	}
	if (xi->bits_per_pixel == 32 && xi->red_mask == 0xff0000 && xi->green_mask == 0xff00 && xi->blue_mask == 0xff &&
	    xi->byte_order == LSBFirst) {
		__m128i opaque = _mm_set1_epi32((int)0xff000000);
		for (int r = 0; r < h; r++) {
			const uint32_t *s = (const uint32_t *)(xi->data + (size_t)r * (size_t)xi->bytes_per_line);
			uint32_t *o = im->px + (size_t)r * (size_t)w;
			int i = 0;
			for (; i + 4 <= w; i += 4)
				_mm_storeu_si128((__m128i *)(o + i), _mm_or_si128(_mm_loadu_si128((const __m128i *)(s + i)), opaque));
			for (; i < w; i++)
				o[i] = s[i] | 0xff000000;
		}
	} else {
		int rs = __builtin_ctzl(xi->red_mask ? xi->red_mask : 1), gs = __builtin_ctzl(xi->green_mask ? xi->green_mask : 1),
		    bs = __builtin_ctzl(xi->blue_mask ? xi->blue_mask : 1);
		unsigned long rm = xi->red_mask >> rs, gm = xi->green_mask >> gs, bm = xi->blue_mask >> bs;
		for (int r = 0; r < h; r++)
			for (int c = 0; c < w; c++) {
				unsigned long p = XGetPixel(xi, c, r);
				uint32_t R = rm ? (uint32_t)(((p >> rs & rm) * 255 + rm / 2) / rm) : 0, G = gm ? (uint32_t)(((p >> gs & gm) * 255 + gm / 2) / gm) : 0,
				         B = bm ? (uint32_t)(((p >> bs & bm) * 255 + bm / 2) / bm) : 0;   /* (to the nearest) */
				im->px[(size_t)r * (size_t)w + c] = 0xff000000 | R << 16 | G << 8 | B;
			}
	}
	XDestroyImage(xi);
	return 0;
}
