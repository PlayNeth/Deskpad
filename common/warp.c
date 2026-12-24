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

int warp_point(const double m[9], double x, double y, double *ox, double *oy)
{
	double px = m[0] * x + m[2] * y + m[4], py = m[1] * x + m[3] * y + m[5], d = 1;
	if (warp_slanted(m) || m[8] != 1) {
		d = m[6] * x + m[7] * y + m[8];
		if (!(d > 1e-9))
			return 0;
	}
	*ox = px / d, *oy = py / d;
	return 1;
}

int warp_invert(const double m[9], double out[9])
{
	double det = m[0] * m[3] - m[1] * m[2];
	if (!warp_slanted(m) && m[8] == 1) {
		if (!(fabs(det) > 1e-12))
			return 0;
		double a = m[3] / det, b = -m[1] / det, c = -m[2] / det, d = m[0] / det;
		out[0] = a, out[1] = b, out[2] = c, out[3] = d;
		out[4] = -(a * m[4] + c * m[5]), out[5] = -(b * m[4] + d * m[5]);
		out[6] = out[7] = 0, out[8] = 1;
		return 1;
	}
	double r[9] = {m[3] * m[8] - m[5] * m[7], m[5] * m[6] - m[1] * m[8], m[4] * m[7] - m[2] * m[8], m[0] * m[8] - m[4] * m[6],
	               m[2] * m[5] - m[3] * m[4], m[1] * m[4] - m[0] * m[5], m[1] * m[7] - m[3] * m[6], m[2] * m[6] - m[0] * m[7], det};
	det = m[0] * r[0] + m[2] * r[1] + m[4] * r[6];
	if (!(fabs(det) > 1e-14))
		return 0;
	for (int i = 0; i < 9; i++)   /* (divided by it, its sign too: what's in front stays in front) */
		out[i] = r[i] / det;
	return 1;
}

void warp_times(const double a[9], const double b[9], double out[9])
{
	double r[9];
	for (int c = 0; c < 3; c++) {   /* (a column at a time: 0 1 6, 2 3 7, 4 5 8) */
		double x = b[2 * c], y = b[2 * c + 1], z = b[6 + c];
		r[2 * c] = a[0] * x + a[2] * y + a[4] * z, r[2 * c + 1] = a[1] * x + a[3] * y + a[5] * z;
		r[6 + c] = a[6] * x + a[7] * y + a[8] * z;
	}
	memcpy(out, r, sizeof r);
}

int warp_corners(double w, double h, const double x[4], const double y[4], double m[9])
{
	double ax = x[1] - x[2], ay = y[1] - y[2], bx = x[3] - x[2], by = y[3] - y[2];
	double sx = x[0] - x[1] + x[2] - x[3], sy = y[0] - y[1] + y[2] - y[3], det = ax * by - bx * ay, g = 0, k = 0;
	if (!(fabs(det) > 1e-6))
		return 0;
	if (fabs(sx) > 1e-9 || fabs(sy) > 1e-9)   /* (else its sides are parallel: no perspective) */
		g = (sx * by - bx * sy) / det, k = (ax * sy - sx * ay) / det;
	/* (how far each corner is, the first 1: none behind, and none so much farther that nothing could be told there) */
	double lo = fmin(fmin(1, 1 + g), fmin(1 + k, 1 + g + k)), hi = fmax(fmax(1, 1 + g), fmax(1 + k, 1 + g + k));
	if (!(lo > hi * 0.01))
		return 0;
	double r[9] = {(x[1] - x[0] + g * x[1]) / w, (y[1] - y[0] + g * y[1]) / w, (x[3] - x[0] + k * x[3]) / h, (y[3] - y[0] + k * y[3]) / h,
	               x[0], y[0], g / w, k / h, 1};
	if (!(fabs(r[0] * r[3] - r[1] * r[2]) > 1e-12))
		return 0;
	memcpy(m, r, sizeof r);
	return 1;
}

static int whole(double v) { return v < -1e8 ? -100000000 : v > 1e8 ? 100000000 : (int)v; }

void warp_bounds(const double m[9], int sw, int sh, int *x0, int *y0, int *x1, int *y1)
{
	double lx = INFINITY, ly = INFINITY, hx = -INFINITY, hy = -INFINITY;
	for (int i = 0; i < 4; i++) {
		double x, y;
		if (!warp_point(m, i & 1 ? sw : 0, i & 2 ? sh : 0, &x, &y)) {
			*x0 = *y0 = whole(-INFINITY), *x1 = *y1 = whole(INFINITY);
			return;
		}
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
	double inv[9], du, dv;       /* (...back to the picture; how many pixels one of the picture's is, across each edge) */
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

static inline uint32_t part_of(uint32_t p, uint32_t k)   /* (k of 256 of it) */
{
	return k > 255 ? p : (((p & 0xff00ff) * k + 0x800080) >> 8 & 0xff00ff) | (((p >> 8 & 0xff00ff) * k + 0x800080) & 0xff00ff00);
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
			out[x] = part_of(p, k);
		}
	}
}

/* in perspective. Its edges are straight there: how far a pixel is from each goes by the same step along a row. How much smaller
 * the picture is goes from place to place: as many looks at it in a pixel as it takes for none of it to be passed over */
static void slanted_rows(const Job *j, int from, int to)
{
	const double *n = j->inv, most = j->best ? 32 : 8;
	/* (the edges: u = 0, u = sw, v = 0, v = sh, each as ax + by + c, a pixel's worth being 1) */
	double e[4][3] = {{n[0], n[2], n[4]}, {j->sw * n[6] - n[0], j->sw * n[7] - n[2], j->sw * n[8] - n[4]},
	                  {n[1], n[3], n[5]}, {j->sh * n[6] - n[1], j->sh * n[7] - n[3], j->sh * n[8] - n[5]}};
	for (int i = 0; i < 4; i++) {
		double l = hypot(e[i][0], e[i][1]);
		for (int k = 0; k < 3; k++)   /* (none: an edge that's not to be seen from here) */
			e[i][k] = l > 1e-300 ? e[i][k] / l : k == 2 ? 1 : 0;
	}
	for (int y = from; y < to; y++) {
		uint32_t *out = j->out + (size_t)y * (size_t)j->stride;
		double px = j->x0 + 0.5, py = j->y0 + y + 0.5, d0[4];
		int a = 0, b = j->w;
		for (int i = 0; i < 4; i++) {
			d0[i] = e[i][0] * px + e[i][1] * py + e[i][2];
			narrow(d0[i], e[i][0], -0.5, INFINITY, &a, &b);
		}
		double u0 = n[0] * px + n[2] * py + n[4], v0 = n[1] * px + n[3] * py + n[5], z0 = n[6] * px + n[7] * py + n[8];
		memset(out, 0, sizeof *out * (size_t)j->w);
		for (int x = a; x < b; x++) {
			double z = z0 + n[6] * x, cover[4];
			if (!(z > 1e-12))
				continue;
			for (int i = 0; i < 4; i++) {
				double c = d0[i] + e[i][0] * x + 0.5;
				cover[i] = c < 0 ? 0 : c > 1 ? 1 : c;
			}
			double cu = cover[0] + cover[1] - 1, cv = cover[2] + cover[3] - 1;
			uint32_t k = cu > 0 && cv > 0 ? (uint32_t)(cu * cv * 256 + 0.5) : 0, p;
			if (!k)
				continue;
			double u = (u0 + n[0] * x) / z, v = (v0 + n[1] * x) / z;
			/* (how far a step across, and one down, goes in the picture) */
			double across = fmax(fabs(n[0] - u * n[6]), fabs(n[1] - v * n[6])) / z, down = fmax(fabs(n[2] - u * n[7]), fabs(n[3] - v * n[7])) / z;
			int nx = (int)fmin(ceil(across - 0.1), most), ny = (int)fmin(ceil(down - 0.1), most);
			if (nx <= 1 && ny <= 1) {
				u = fmin(fmax(u, -1), j->sw + 1), v = fmin(fmax(v, -1), j->sh + 1);   /* (a little past an edge can be far away here) */
				p = j->best ? between16(j, u - 0.5, v - 0.5) : between4(j, u - 0.5, v - 0.5);
			} else {
				nx = nx < 1 ? 1 : nx, ny = ny < 1 ? 1 : ny;
				uint32_t sum[4] = {0, 0, 0, 0}, all = 0;
				for (int yy = 0; yy < ny; yy++)
					for (int xx = 0; xx < nx; xx++) {
						double ax = x + (xx + 0.5) / nx - 0.5, ay = (yy + 0.5) / ny - 0.5, zz = z0 + n[6] * ax + n[7] * ay;
						if (!(zz > 1e-12))
							continue;
						u = (u0 + n[0] * ax + n[2] * ay) / zz, v = (v0 + n[1] * ax + n[3] * ay) / zz;
						if (u < 0 || v < 0 || u > j->sw || v > j->sh)   /* (outside: that's in k) */
							continue;
						p = between4(j, u - 0.5, v - 0.5);
						sum[0] += p & 255, sum[1] += p >> 8 & 255, sum[2] += p >> 16 & 255, sum[3] += p >> 24, all++;
					}
				if (!all) {
					u = fmin(fmax((u0 + n[0] * x) / z, 0), j->sw), v = fmin(fmax((v0 + n[1] * x) / z, 0), j->sh);
					p = between4(j, u - 0.5, v - 0.5);
				} else
					p = (sum[0] + all / 2) / all | (sum[1] + all / 2) / all << 8 | (sum[2] + all / 2) / all << 16 | (sum[3] + all / 2) / all << 24;
			}
			out[x] = part_of(p, k);
		}
	}
}

/* how large the picture's own pixels come out at the most, across and down (somewhere in it: 1 when it can't be told) */
static void largest(const double m[9], int sw, int sh, double *ax, double *ay)
{
	*ax = *ay = 0;
	if (!warp_slanted(m) && m[8] == 1) {
		*ax = hypot(m[0], m[1]), *ay = hypot(m[2], m[3]);
		return;
	}
	for (int i = 0; i < 9; i++) {
		double u = sw * (i % 3) / 2.0, v = sh * (i / 3) / 2.0, x, y;
		if (!warp_point(m, u, v, &x, &y)) {
			*ax = *ay = 1;
			return;
		}
		double d = m[6] * u + m[7] * v + m[8];
		*ax = fmax(*ax, hypot(m[0] - x * m[6], m[1] - y * m[6]) / d), *ay = fmax(*ay, hypot(m[2] - x * m[7], m[3] - y * m[7]) / d);
	}
}

int warp_draw(const uint32_t *src, int sw, int sh, const double m[9], int x0, int y0, int w, int h, uint32_t *out, int stride, int best)
{
	if (w < 1 || h < 1)
		return 0;
	double to[9], ax, ay;
	memcpy(to, m, sizeof to);
	largest(m, sw, sh, &ax, &ay);
	/* (smaller one way or both: made that size first) */
	int tw = ax < 1 ? (int)ceil(sw * ax - 1e-6) : sw, th = ay < 1 ? (int)ceil(sh * ay - 1e-6) : sh;
	tw = tw < 1 ? 1 : tw, th = th < 1 ? 1 : th;
	uint32_t *small = NULL;
	if (tw < sw || th < sh) {
		if (!(small = malloc(sizeof *small * (size_t)tw * (size_t)th)))
			return -1;
		Job j = {.rows = shrink_rows, .src = src, .sw = sw, .sh = sh, .out = small, .w = tw, .h = th, .stride = tw};
		share(&j);
		to[0] *= (double)sw / tw, to[1] *= (double)sw / tw, to[6] *= (double)sw / tw;
		to[2] *= (double)sh / th, to[3] *= (double)sh / th, to[7] *= (double)sh / th;
		src = small, sw = tw, sh = th;
	}
	Job j = {.rows = draw_rows, .src = src, .sw = sw, .sh = sh, .out = out, .w = w, .h = h, .stride = stride, .x0 = x0, .y0 = y0, .best = best};
	if (!warp_invert(to, j.inv)) {   /* (flat: nothing of it to see) */
		for (int y = 0; y < h; y++)
			memset(out + (size_t)y * (size_t)stride, 0, sizeof *out * (size_t)w);
	} else if (warp_slanted(to) || to[8] != 1) {
		j.rows = slanted_rows;
		share(&j);
	} else {
		double det = fabs(to[0] * to[3] - to[1] * to[2]);
		j.du = det / hypot(to[2], to[3]), j.dv = det / hypot(to[0], to[1]);
		share(&j);
	}
	free(small);
	return 0;
}
