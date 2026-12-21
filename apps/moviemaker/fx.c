/* Video FX on an event's picture: brightness and contrast, saturation, sepia and a blur (three box blurs each way,
 * close to a Gaussian). Premultiplied ARGB, as the renderer composes. With SSE2 four pixels go at once, and the blur
 * divides by multiplying; the plain code below gives the same pixels, to the bit (fxtest compares them). */
#include "mm.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) && !defined(FX_PLAIN)
#include <emmintrin.h>
#define FX_SSE2 1
#endif

/* the tone table: brightness and contrast, one for every channel */
static void tone_table(const Event *e, uint8_t lut[256])
{
	double c = 1 + e->fx_contrast, b = e->fx_bright;
	c = c < 0 ? 0 : c;
	for (int i = 0; i < 256; i++) {
		double v = ((i / 255.0 - 0.5) * c + 0.5 + b) * 255;
		lut[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5);
	}
}

/* one pixel's colour: the tone table (the opaque only: titles keep their edges), then saturation and sepia from its
   lightness, kept inside its alpha */
static uint32_t colour_one(uint32_t p, const uint8_t *lut, int sat, int sepia)
{
	uint32_t a = p >> 24;
	int r = p >> 16 & 255, g = p >> 8 & 255, bl = p & 255;
	if (lut && a == 255)
		r = lut[r], g = lut[g], bl = lut[bl];
	if (sat != 256 || sepia) {
		int y = (r * 77 + g * 150 + bl * 29) >> 8;
		r = y + ((r - y) * sat >> 8), g = y + ((g - y) * sat >> 8), bl = y + ((bl - y) * sat >> 8);
		if (sepia) {   /* (the classic brown: from the lightness, then a little of the colour) */
			int sr = y * 240 / 255 + 16, sg = y * 200 / 255 + 8, sb = y * 145 / 255;
			r = (r + 3 * sr) / 4, g = (g + 3 * sg) / 4, bl = (bl + 3 * sb) / 4;
		}
		r = r < 0 ? 0 : r > (int)a ? (int)a : r;
		g = g < 0 ? 0 : g > (int)a ? (int)a : g;
		bl = bl < 0 ? 0 : bl > (int)a ? (int)a : bl;
	}
	return a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
}

/* a box blur, one way (a row or a column: n values `step` apart), r each side, in place (edges held: the first and
   last repeated outwards) */
static void box(uint32_t *p, int n, int step, int r, uint32_t *tmp)
{
	if (r <= 0 || n < 2)
		return;
	uint32_t s[4] = {0};
	for (int i = -r; i <= r; i++) {
		uint32_t v = p[(size_t)(i < 0 ? 0 : i >= n ? n - 1 : i) * (size_t)step];
		for (int c = 0; c < 4; c++)
			s[c] += v >> (c * 8) & 255;
	}
	uint32_t div = (uint32_t)(2 * r + 1);
	for (int i = 0; i < n; i++) {
		tmp[i] = (s[0] + div / 2) / div | (s[1] + div / 2) / div << 8 | (s[2] + div / 2) / div << 16 |
		         (s[3] + div / 2) / div << 24;
		uint32_t out = p[(size_t)(i - r < 0 ? 0 : i - r) * (size_t)step];
		uint32_t in = p[(size_t)(i + r + 1 >= n ? n - 1 : i + r + 1) * (size_t)step];
		for (int c = 0; c < 4; c++)
			s[c] += (in >> (c * 8) & 255) - (out >> (c * 8) & 255);
	}
	for (int i = 0; i < n; i++)
		p[(size_t)i * (size_t)step] = tmp[i];
}

#ifdef FX_SSE2

/* each 32-bit lane times the other's (the low 32 bits: SSE2 has no pmulld) */
static inline __m128i mul32(__m128i a, __m128i b)
{
	__m128i ev = _mm_mul_epu32(a, b), od = _mm_mul_epu32(_mm_srli_si128(a, 4), _mm_srli_si128(b, 4));
	return _mm_unpacklo_epi32(_mm_shuffle_epi32(ev, _MM_SHUFFLE(0, 0, 2, 0)), _mm_shuffle_epi32(od, _MM_SHUFFLE(0, 0, 2, 0)));
}

static inline __m128i clamp32(__m128i v, __m128i lo, __m128i hi)   /* (signed lanes, lo..hi) */
{
	__m128i m = _mm_cmplt_epi32(v, lo);
	v = _mm_or_si128(_mm_and_si128(m, lo), _mm_andnot_si128(m, v));
	m = _mm_cmpgt_epi32(v, hi);
	return _mm_or_si128(_mm_and_si128(m, hi), _mm_andnot_si128(m, v));
}

/* x / 255 for 0 <= x < 65535, rounded down */
static inline __m128i div255(__m128i x)
{
	return _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(x, _mm_set1_epi32(1)), _mm_srli_epi32(x, 8)), 8);
}

/* x / 4 rounded toward zero, as C divides */
static inline __m128i div4(__m128i x)
{
	return _mm_srai_epi32(_mm_add_epi32(x, _mm_and_si128(_mm_srai_epi32(x, 31), _mm_set1_epi32(3))), 2);
}

/* saturation and sepia, four pixels (the tone table's been done) */
static inline __m128i colour4(__m128i p, __m128i satv, int sepia)
{
	const __m128i ff = _mm_set1_epi32(255), zero = _mm_setzero_si128();
	__m128i a = _mm_srli_epi32(p, 24), r = _mm_and_si128(_mm_srli_epi32(p, 16), ff);
	__m128i g = _mm_and_si128(_mm_srli_epi32(p, 8), ff), b = _mm_and_si128(p, ff);
	/* (the lightness: each product and their sum below 65536, so 16-bit multiplies of the low halves will do) */
	__m128i y = _mm_add_epi32(_mm_add_epi32(_mm_mullo_epi16(r, _mm_set1_epi32(77)), _mm_mullo_epi16(g, _mm_set1_epi32(150))),
	                          _mm_mullo_epi16(b, _mm_set1_epi32(29)));
	y = _mm_srli_epi32(y, 8);
	r = _mm_add_epi32(y, _mm_srai_epi32(mul32(_mm_sub_epi32(r, y), satv), 8));
	g = _mm_add_epi32(y, _mm_srai_epi32(mul32(_mm_sub_epi32(g, y), satv), 8));
	b = _mm_add_epi32(y, _mm_srai_epi32(mul32(_mm_sub_epi32(b, y), satv), 8));
	if (sepia) {
		__m128i sr = _mm_add_epi32(div255(_mm_mullo_epi16(y, _mm_set1_epi32(240))), _mm_set1_epi32(16));
		__m128i sg = _mm_add_epi32(div255(_mm_mullo_epi16(y, _mm_set1_epi32(200))), _mm_set1_epi32(8));
		__m128i sb = div255(_mm_mullo_epi16(y, _mm_set1_epi32(145)));
		r = div4(_mm_add_epi32(r, _mm_add_epi32(sr, _mm_add_epi32(sr, sr))));
		g = div4(_mm_add_epi32(g, _mm_add_epi32(sg, _mm_add_epi32(sg, sg))));
		b = div4(_mm_add_epi32(b, _mm_add_epi32(sb, _mm_add_epi32(sb, sb))));
	}
	r = clamp32(r, zero, a), g = clamp32(g, zero, a), b = clamp32(b, zero, a);
	return _mm_or_si128(_mm_or_si128(_mm_slli_epi32(a, 24), _mm_slli_epi32(r, 16)), _mm_or_si128(_mm_slli_epi32(g, 8), b));
}

/* a pixel's channels as four 32-bit lanes, and back */
static inline __m128i spread(uint32_t p)
{
	__m128i z = _mm_setzero_si128();
	return _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)p), z), z);
}

static inline uint32_t gather(__m128i v)
{
	v = _mm_packs_epi32(v, v);
	return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v));
}

/* the four sums' (s + d/2) / d at once: (n * m) >> 32 with m = 2^32 / d rounded up, exact while n * d < 2^32 (n is
   at most 255 d + d / 2: d below 4096) */
static inline __m128i divide(__m128i s, __m128i half, __m128i m)
{
	__m128i n = _mm_add_epi32(s, half);
	__m128i ev = _mm_srli_epi64(_mm_mul_epu32(n, m), 32), od = _mm_mul_epu32(_mm_srli_epi64(n, 32), m);
	return _mm_or_si128(ev, _mm_and_si128(od, _mm_set_epi32(-1, 0, -1, 0)));
}

/* box(), every row at once (in place; tmp: a row) */
static void box_rows(uint32_t *px, int w, int h, int r, uint32_t *tmp)
{
	uint32_t d = (uint32_t)(2 * r + 1);
	__m128i half = _mm_set1_epi32((int)(d / 2)), m = _mm_set1_epi32((int)(uint32_t)((0x100000000ull + d - 1) / d));
	for (int y = 0; y < h; y++) {
		uint32_t *p = px + (size_t)y * (size_t)w;
		__m128i s = _mm_setzero_si128();
		for (int i = -r; i <= r; i++)
			s = _mm_add_epi32(s, spread(p[i < 0 ? 0 : i >= w ? w - 1 : i]));
		for (int i = 0; i < w; i++) {
			tmp[i] = gather(divide(s, half, m));
			s = _mm_add_epi32(s, _mm_sub_epi32(spread(p[i + r + 1 >= w ? w - 1 : i + r + 1]), spread(p[i - r < 0 ? 0 : i - r])));
		}
		memcpy(p, tmp, sizeof *p * (size_t)w);
	}
}

/* box(), down every column at once, a row at a time (the picture's own order: no jumping a row per pixel); src is a
   copy of the picture as it was, sums one per column */
static void box_cols(uint32_t *px, const uint32_t *src, int w, int h, int r, __m128i *sum)
{
	uint32_t d = (uint32_t)(2 * r + 1);
	__m128i half = _mm_set1_epi32((int)(d / 2)), m = _mm_set1_epi32((int)(uint32_t)((0x100000000ull + d - 1) / d));
	for (int x = 0; x < w; x++)
		sum[x] = _mm_setzero_si128();
	for (int i = -r; i <= r; i++) {
		const uint32_t *row = src + (size_t)(i < 0 ? 0 : i >= h ? h - 1 : i) * (size_t)w;
		for (int x = 0; x < w; x++)
			sum[x] = _mm_add_epi32(sum[x], spread(row[x]));
	}
	for (int y = 0; y < h; y++) {
		uint32_t *o = px + (size_t)y * (size_t)w;
		const uint32_t *in = src + (size_t)(y + r + 1 >= h ? h - 1 : y + r + 1) * (size_t)w;
		const uint32_t *out = src + (size_t)(y - r < 0 ? 0 : y - r) * (size_t)w;
		for (int x = 0; x < w; x++) {
			o[x] = gather(divide(sum[x], half, m));
			sum[x] = _mm_add_epi32(sum[x], _mm_sub_epi32(spread(in[x]), spread(out[x])));
		}
	}
}

#endif

void fx_apply(const Event *e, uint32_t *px, int w, int h, double scale)
{
	if (!fx_any(e) || w <= 0 || h <= 0)
		return;
	uint8_t table[256];
	const uint8_t *lut = NULL;
	if (e->fx_bright != 0 || e->fx_contrast != 0) {
		tone_table(e, table);
		lut = table;
	}
	int sat = (int)lround((1 + e->fx_sat) * 256), sepia = e->fx_sepia;
	size_t n = (size_t)w * (size_t)h, i = 0;
	if (lut || sat != 256 || sepia) {
#ifdef FX_SSE2
		if (sat >= 0 && sat <= 4096 && (sat != 256 || sepia)) {   /* (a saved project's own numbers: past these, the plain way) */
			__m128i satv = _mm_set1_epi32(sat);
			for (; i + 4 <= n; i += 4) {
				if (lut)   /* (a table's lookups: one at a time, whatever the hardware) */
					for (size_t k = i; k < i + 4; k++) {
						uint32_t p = px[k];
						if (p >> 24 == 255)
							px[k] = 0xff000000u | (uint32_t)lut[p >> 16 & 255] << 16 | (uint32_t)lut[p >> 8 & 255] << 8 | lut[p & 255];
					}
				__m128i v = _mm_loadu_si128((const __m128i *)(px + i));
				_mm_storeu_si128((__m128i *)(px + i), colour4(v, satv, sepia));
			}
		}
#endif
		for (; i < n; i++)
			px[i] = colour_one(px[i], lut, sat, sepia);
	}
	int rad = (int)lround(e->fx_blur * scale);
	if (rad <= 0)
		return;
#ifdef FX_SSE2
	if (rad < 2047) {
		uint32_t *src = malloc(sizeof *src * n), *tmp = malloc(sizeof *tmp * (size_t)w);
		__m128i *sum = malloc(sizeof *sum * (size_t)w);
		if (src && tmp && sum) {
			for (int pass = 0; pass < 3; pass++) {
				if (w >= 2)
					box_rows(px, w, h, rad, tmp);
				if (h >= 2) {
					memcpy(src, px, sizeof *src * n);
					box_cols(px, src, w, h, rad, sum);
				}
			}
		}
		free(src);
		free(tmp);
		free(sum);
		if (src && tmp && sum)
			return;
	}
#endif
	uint32_t *tmp = malloc(sizeof *tmp * (size_t)(w > h ? w : h));
	if (!tmp)
		return;
	for (int pass = 0; pass < 3; pass++) {
		for (int y = 0; y < h; y++)
			box(px + (size_t)y * (size_t)w, w, 1, rad, tmp);
		for (int x = 0; x < w; x++)
			box(px + x, h, w, rad, tmp);
	}
	free(tmp);
}
