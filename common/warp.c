/* A picture put through a matrix (warp.h). */
#include "warp.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

#define MOST_THREADS 8
#define ALONE (200 * 200)   /* (fewer pixels than this: not worth other threads) */

void warp_point(const double m[6], double x, double y, double *ox, double *oy)
{
	*ox = m[0] * x + m[2] * y + m[4], *oy = m[1] * x + m[3] * y + m[5];
}

int warp_invert(const double m[6], double out[6])
{
	double det = m[0] * m[3] - m[1] * m[2];
	if (!(fabs(det) > 1e-12))
		return 0;
	double a = m[3] / det, b = -m[1] / det, c = -m[2] / det, d = m[0] / det;
	out[0] = a, out[1] = b, out[2] = c, out[3] = d;
	out[4] = -(a * m[4] + c * m[5]), out[5] = -(b * m[4] + d * m[5]);
	return 1;
}

static int whole(double v) { return v < -1e8 ? -100000000 : v > 1e8 ? 100000000 : (int)v; }

void warp_bounds(const double m[6], int sw, int sh, int *x0, int *y0, int *x1, int *y1)
{
	double lx = INFINITY, ly = INFINITY, hx = -INFINITY, hy = -INFINITY;
	for (int i = 0; i < 4; i++) {
		double x, y;
		warp_point(m, i & 1 ? sw : 0, i & 2 ? sh : 0, &x, &y);
		lx = fmin(lx, x), ly = fmin(ly, y), hx = fmax(hx, x), hy = fmax(hy, y);
	}
	/* (half a pixel more: a slanted edge's smoothness reaches as far) */
	*x0 = whole(floor(lx - 0.499)), *y0 = whole(floor(ly - 0.499)), *x1 = whole(ceil(hx + 0.499)), *y1 = whole(ceil(hy + 0.499));
}

/* ---------- the work shared by rows ---------- */

typedef struct Job Job;
struct Job {
	void (*rows)(const Job *j, int y0, int y1);
	const uint32_t *src;
	int sw, sh;                  /* (the picture) */
	uint32_t *out;
	int w, h, stride;            /* (what's made) */
	int x0, y0;                  /* (drawing: where it is) */
	double inv[6], du, dv;       /* (...back to the picture; how many pixels one of the picture's is, across each edge) */
	int best;
	int from, to;                /* (a thread's rows) */
};

static void *work(void *arg)
{
	Job *j = arg;
	j->rows(j, j->from, j->to);
	return NULL;
}

static void share(const Job *all)
{
	static long cpus;
	if (!cpus)
		cpus = sysconf(_SC_NPROCESSORS_ONLN);
	int n = cpus < 1 ? 1 : cpus > MOST_THREADS ? MOST_THREADS : (int)cpus;
	if ((long)all->w * all->h < ALONE || all->h < n)
		n = 1;
	pthread_t t[MOST_THREADS];
	Job part[MOST_THREADS];
	int made[MOST_THREADS] = {0};
	for (int i = 0; i < n; i++) {
		part[i] = *all;
		part[i].from = (int)((long)all->h * i / n), part[i].to = (int)((long)all->h * (i + 1) / n);
		if (i)
			made[i] = !pthread_create(&t[i], NULL, work, &part[i]);
	}
	work(&part[0]);
	for (int i = 1; i < n; i++) {
		if (made[i])
			pthread_join(t[i], NULL);
		else
			work(&part[i]);
	}
}

/* ---------- made smaller: each pixel the average of what it covers ---------- */

static void shrink_rows(const Job *j, int from, int to)
{
	double kx = (double)j->sw / j->w, ky = (double)j->sh / j->h;
	for (int y = from; y < to; y++) {
		double top = y * ky, bottom = (y + 1) * ky;
		int iy0 = (int)top, iy1 = (int)ceil(bottom - 1e-9);
		iy1 = iy1 > j->sh ? j->sh : iy1;
		uint32_t *out = j->out + (size_t)y * (size_t)j->stride;
		for (int x = 0; x < j->w; x++) {
			double left = x * kx, right = (x + 1) * kx;
			int ix0 = (int)left, ix1 = (int)ceil(right - 1e-9);
			ix1 = ix1 > j->sw ? j->sw : ix1;
			float sum[4] = {0, 0, 0, 0}, all = 0;
			for (int yy = iy0; yy < iy1; yy++) {
				float wy = (float)(fmin(bottom, yy + 1) - fmax(top, yy));
				const uint32_t *row = j->src + (size_t)yy * (size_t)j->sw;
				for (int xx = ix0; xx < ix1; xx++) {
					float k = wy;
					if (xx == ix0 || xx == ix1 - 1)
						k *= (float)(fmin(right, xx + 1) - fmax(left, xx));
					uint32_t p = row[xx];
					sum[0] += k * (float)(p & 255), sum[1] += k * (float)(p >> 8 & 255);
					sum[2] += k * (float)(p >> 16 & 255), sum[3] += k * (float)(p >> 24);
					all += k;
				}
			}
			uint32_t v = 0;
			for (int c = 0; c < 4 && all > 0; c++)
				v |= (uint32_t)(sum[c] / all + 0.5f) << (8 * c);
			out[x] = v;
		}
	}
}

/* ---------- looked up ---------- */

static inline int held(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }   /* (past an edge: the edge's own) */

/* between the four nearest, by 256ths */
static inline uint32_t between4(const Job *j, double u, double v)
{
	double fu = floor(u), fv = floor(v);
	int x = (int)fu, y = (int)fv;
	uint32_t a = (uint32_t)((u - fu) * 256 + 0.5), b = (uint32_t)((v - fv) * 256 + 0.5);
	const uint32_t *r0 = j->src + (size_t)held(y, j->sh) * (size_t)j->sw, *r1 = j->src + (size_t)held(y + 1, j->sh) * (size_t)j->sw;
	int x0 = held(x, j->sw), x1 = held(x + 1, j->sw);
	uint32_t p = r0[x0], q = r0[x1], r = r1[x0], s = r1[x1];
#ifdef __SSE2__
	const __m128i zero = _mm_setzero_si128(), across = _mm_set1_epi32((int)(a << 16 | (256 - a)));
	__m128i top = _mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)p), _mm_cvtsi32_si128((int)q)), zero);
	__m128i low = _mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)r), _mm_cvtsi32_si128((int)s)), zero);
	top = _mm_srli_epi32(_mm_madd_epi16(top, across), 1), low = _mm_srli_epi32(_mm_madd_epi16(low, across), 1);
	__m128i both = _mm_madd_epi16(_mm_or_si128(top, _mm_slli_epi32(low, 16)), _mm_set1_epi32((int)(b << 16 | (256 - b))));
	both = _mm_srli_epi32(_mm_add_epi32(both, _mm_set1_epi32(1 << 14)), 15);
	both = _mm_packs_epi32(both, both);
	return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(both, both));
#else
	uint32_t w00 = (256 - a) * (256 - b), w10 = a * (256 - b), w01 = (256 - a) * b, w11 = a * b, o = 0;
	for (int sh = 0; sh < 32; sh += 8)
		o |= ((w00 * (p >> sh & 255) + w10 * (q >> sh & 255) + w01 * (r >> sh & 255) + w11 * (s >> sh & 255) + 32768) >> 16) << sh;
	return o;
#endif
}

/* between the sixteen nearest (Catmull-Rom's curve) */
static inline uint32_t between16(const Job *j, double u, double v)
{
	double fu = floor(u), fv = floor(v);
	int x = (int)fu, y = (int)fv;
	float t[2] = {(float)(u - fu), (float)(v - fv)}, k[2][4], sum[4] = {0, 0, 0, 0};
	if (t[0] < 1e-4f && t[1] < 1e-4f)
		return j->src[(size_t)held(y, j->sh) * (size_t)j->sw + (size_t)held(x, j->sw)];
	for (int i = 0; i < 2; i++) {
		float f = t[i];
		k[i][0] = ((-0.5f * f + 1) * f - 0.5f) * f, k[i][1] = (1.5f * f - 2.5f) * f * f + 1;
		k[i][2] = ((-1.5f * f + 2) * f + 0.5f) * f, k[i][3] = (0.5f * f - 0.5f) * f * f;
	}
	for (int yy = 0; yy < 4; yy++) {
		const uint32_t *row = j->src + (size_t)held(y - 1 + yy, j->sh) * (size_t)j->sw;
		for (int xx = 0; xx < 4; xx++) {
			uint32_t p = row[held(x - 1 + xx, j->sw)];
			float w = k[1][yy] * k[0][xx];
			sum[0] += w * (float)(p & 255), sum[1] += w * (float)(p >> 8 & 255);
			sum[2] += w * (float)(p >> 16 & 255), sum[3] += w * (float)(p >> 24);
		}
	}
	float a = sum[3] < 0 ? 0 : sum[3] > 255 ? 255 : sum[3];   /* (it can go a little past: no colour more than its alpha) */
	uint32_t o = (uint32_t)(a + 0.5f) << 24;
	for (int c = 0; c < 3; c++) {
		float s = sum[c] < 0 ? 0 : sum[c] > a ? a : sum[c];
		o |= (uint32_t)(s + 0.5f) << (8 * c);
	}
	return o;
}

/* how much of a pixel is within the picture across one way: v from its edge, n its size, k pixels to each of its own */
static inline double within(double v, double n, double k)
{
	double a = v * k + 0.5, b = (n - v) * k + 0.5;
	double c = (a > 1 ? 1 : a) + (b > 1 ? 1 : b) - 1;
	return c < 0 ? 0 : c;
}

/* the x's (of n) where lo <= a + bx <= hi */
static void narrow(double a, double b, double lo, double hi, int *from, int *to)
{
	if (fabs(b) < 1e-12) {
		if (a < lo || a > hi)
			*to = *from;
		return;
	}
	double p = (lo - a) / b, q = (hi - a) / b;
	if (p > q) {
		double t = p;
		p = q, q = t;
	}
	int f = whole(floor(p)), t = whole(ceil(q)) + 1;
	*from = f > *from ? f : *from, *to = t < *to ? t : *to;
}

static void draw_rows(const Job *j, int from, int to)
{
	const double *n = j->inv;
	for (int y = from; y < to; y++) {
		uint32_t *out = j->out + (size_t)y * (size_t)j->stride;
		double py = j->y0 + y + 0.5, u0 = n[0] * (j->x0 + 0.5) + n[2] * py + n[4], v0 = n[1] * (j->x0 + 0.5) + n[3] * py + n[5];
		int a = 0, b = j->w;
		narrow(u0, n[0], -0.5 / j->du, j->sw + 0.5 / j->du, &a, &b);
		narrow(v0, n[1], -0.5 / j->dv, j->sh + 0.5 / j->dv, &a, &b);
		int ia = a, ib = b;   /* (the ones all within it: a pixel in from where it begins and ends) */
		narrow(u0, n[0], 0.5 / j->du, j->sw - 0.5 / j->du, &ia, &ib);
		narrow(v0, n[1], 0.5 / j->dv, j->sh - 0.5 / j->dv, &ia, &ib);
		ia += 2, ib -= 2;
		memset(out, 0, sizeof *out * (size_t)j->w);
		for (int x = a; x < b; x++) {
			double u = u0 + n[0] * x, v = v0 + n[1] * x;
			uint32_t k = 256;
			if ((x < ia || x >= ib) && !(k = (uint32_t)(within(u, j->sw, j->du) * within(v, j->sh, j->dv) * 256 + 0.5)))
				continue;
			uint32_t p = j->best ? between16(j, u - 0.5, v - 0.5) : between4(j, u - 0.5, v - 0.5);
			if (k < 256)
				p = (((p & 0xff00ff) * k + 0x800080) >> 8 & 0xff00ff) | (((p >> 8 & 0xff00ff) * k + 0x800080) & 0xff00ff00);
			out[x] = p;
		}
	}
}

int warp_draw(const uint32_t *src, int sw, int sh, const double m[6], int x0, int y0, int w, int h, uint32_t *out, int stride, int best)
{
	if (w < 1 || h < 1)
		return 0;
	double to[6], ax = hypot(m[0], m[1]), ay = hypot(m[2], m[3]);
	memcpy(to, m, sizeof to);
	/* (smaller one way or both: made that size first) */
	int tw = ax < 1 ? (int)ceil(sw * ax - 1e-6) : sw, th = ay < 1 ? (int)ceil(sh * ay - 1e-6) : sh;
	tw = tw < 1 ? 1 : tw, th = th < 1 ? 1 : th;
	uint32_t *small = NULL;
	if (tw < sw || th < sh) {
		if (!(small = malloc(sizeof *small * (size_t)tw * (size_t)th)))
			return -1;
		Job j = {.rows = shrink_rows, .src = src, .sw = sw, .sh = sh, .out = small, .w = tw, .h = th, .stride = tw};
		share(&j);
		to[0] *= (double)sw / tw, to[1] *= (double)sw / tw, to[2] *= (double)sh / th, to[3] *= (double)sh / th;
		src = small, sw = tw, sh = th;
	}
	Job j = {.rows = draw_rows, .src = src, .sw = sw, .sh = sh, .out = out, .w = w, .h = h, .stride = stride, .x0 = x0, .y0 = y0, .best = best};
	if (!warp_invert(to, j.inv)) {   /* (flat: nothing of it to see) */
		for (int y = 0; y < h; y++)
			memset(out + (size_t)y * (size_t)stride, 0, sizeof *out * (size_t)w);
	} else {
		double det = fabs(to[0] * to[3] - to[1] * to[2]);
		j.du = det / hypot(to[2], to[3]), j.dv = det / hypot(to[0], to[1]);
		share(&j);
	}
	free(small);
	return 0;
}
