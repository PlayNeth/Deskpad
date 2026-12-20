/* Filters and adjustments (compfx.h). The tables are worked out in floating point and rounded once. Adjustments
 * that need the whole colour take each pixel out of premultiplied form, change it and put it back. Filters work on
 * the premultiplied pixels themselves wherever they're sums of neighbours (blurs, sharpening, the median, the
 * mosaic), so a colour never bleeds out darkened into transparency; those that make new colours from differences
 * (Emboss, Find Edges, Add Noise) work on the plain colours and keep each pixel's alpha.
 *
 * Gaussian Blur is a true kernel for small radii and three "extended" boxes for the rest (boxes with a share of
 * one more pixel at each end, so their size isn't held to whole pixels: Gwosdek et al. 2011, as Pillow does it),
 * across each row and then down each strip of columns, SSE2 a pixel's four channels at a time. The running sums
 * are kept in whole numbers (4 bits finer than a pixel's), so a pixel comes out the same wherever the part being
 * filtered starts: a layer filtered whole, a tile at a time or as a preview of the part shown gives the same
 * pixels. Big pictures are shared out between threads by rows (and strips). */
#define _GNU_SOURCE
#include "compfx.h"
#include "i18n.h"

#if defined __SSE2__ && !defined FX_PLAIN   /* (FX_PLAIN: the plain code only, for the tests) */
#define FX_SSE2 1
#include <emmintrin.h>
#endif
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TS COMP_TILE
#define SW 8              /* (columns blurred together going down) */
#define MAX_MARGIN 65536  /* (a filter that may reach anywhere) */

static const char *const filter_names[FX_COUNT] = {
    N_("Gaussian Blur"), N_("Box Blur"), N_("Motion Blur"), N_("Radial Blur"), N_("Unsharp Mask"), N_("Sharpen"),
    N_("Sharpen More"), N_("Add Noise"), N_("Median"), N_("Mosaic"), N_("Emboss"), N_("Find Edges"), N_("Clouds")};
static const char *const adjust_names[FA_COUNT] = {N_("Hue/Saturation"), N_("Black & White"), N_("Vibrance"),
                                                   N_("Color Balance"), N_("Photo Filter"), N_("Gradient Map"),
                                                   N_("Threshold")};

const char *fx_filter_name(FxFilter f) { return f >= 0 && f < FX_COUNT ? filter_names[f] : ""; }
const char *fx_adjust_name(FxAdjustKind k) { return k >= 0 && k < FA_COUNT ? adjust_names[k] : ""; }

/* ---------- pixels ---------- */

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int to8(float v) { return v <= 0 ? 0 : v >= 255 ? 255 : (int)(v + 0.5f); }
static inline int to8d(double v) { return v <= 0 ? 0 : v >= 255 ? 255 : (int)(v + 0.5); }

/* (as comp.c rounds them) */
static inline uint32_t premul(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255)
		return p;
	if (!a)
		return 0;
	uint32_t r = ((p >> 16 & 255) * a + 127) / 255, g = ((p >> 8 & 255) * a + 127) / 255, b = ((p & 255) * a + 127) / 255;
	return a << 24 | r << 16 | g << 8 | b;
}

static inline uint32_t unpremul(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255 || !a)
		return a ? p : 0;
	uint32_t r = ((p >> 16 & 255) * 255 + a / 2) / a, g = ((p >> 8 & 255) * 255 + a / 2) / a, b = ((p & 255) * 255 + a / 2) / a;
	return a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

/* a premultiplied pixel from its four channels in byte order (blue, green, red, alpha): colours kept within alpha */
static inline uint32_t pack_pm(int b, int g, int r, int a)
{
	a = clampi(a, 0, 255);
	return (uint32_t)a << 24 | (uint32_t)clampi(r, 0, a) << 16 | (uint32_t)clampi(g, 0, a) << 8 | (uint32_t)clampi(b, 0, a);
}

/* a pixel the filter changed, given back the alpha it had (lock_alpha) */
static inline uint32_t relock(uint32_t p, uint32_t a)
{
	if (!a)
		return 0;
	return premul((unpremul(p) & 0xffffffu) | a << 24);
}

static inline uint32_t hash3(uint32_t x, uint32_t y, uint32_t z)
{
	uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	return h ^ (h >> 16);
}

static inline float unit(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }   /* (0 <= u < 1) */

/* ---------- threads ---------- */

static int fx_nthreads;

void fx_threads(int n) { fx_nthreads = n < 0 ? 0 : n > 16 ? 16 : n; }

typedef void (*RangeFn)(void *ctx, int i0, int i1);

typedef struct {
	RangeFn fn;
	void *ctx;
	int i0, i1;
} Range;

static void *range_run(void *arg)
{
	Range *r = arg;
	r->fn(r->ctx, r->i0, r->i1);
	return NULL;
}

/* fn over 0..n, shared between threads when there's enough work (pixels) to be worth starting them */
static void par_for(int n, double work, RangeFn fn, void *ctx)
{
	int t = fx_nthreads;
	if (!t) {
		long c = sysconf(_SC_NPROCESSORS_ONLN);
		t = c > 16 ? 16 : c > 0 ? (int)c : 1;
	}
	if (work < 262144)
		t = 1;
	if (t > n)
		t = n;
	if (t <= 1) {
		if (n > 0)
			fn(ctx, 0, n);
		return;
	}
	pthread_t th[16];
	Range r[16];
	int ok[16];
	for (int i = 0; i < t; i++)
		r[i] = (Range){fn, ctx, (int)((long)n * i / t), (int)((long)n * (i + 1) / t)};
	for (int i = 1; i < t; i++)
		ok[i] = !pthread_create(&th[i], NULL, range_run, &r[i]);
	range_run(&r[0]);
	for (int i = 1; i < t; i++) {
		if (ok[i])
			pthread_join(th[i], NULL);
		else
			range_run(&r[i]);   /* (no thread: done here) */
	}
}

/* ---------- lookup tables ---------- */

void fx_lut_identity(uint8_t lut[3][256])
{
	for (int c = 0; c < 3; c++)
		for (int v = 0; v < 256; v++)
			lut[c][v] = (uint8_t)v;
}

/* the chosen tables put through f after what they do already */
static void lut_through(uint8_t lut[3][256], int ch, const uint8_t f[256])
{
	for (int c = 0; c < 3; c++)
		if (ch & 1 << c)
			for (int v = 0; v < 256; v++)
				lut[c][v] = f[lut[c][v]];
}

void fx_lut_levels(uint8_t lut[3][256], int ch, int in_black, float gamma, int in_white, int out_black, int out_white)
{
	uint8_t f[256];
	double g = gamma < 0.01f ? 0.01 : gamma;
	for (int v = 0; v < 256; v++) {
		double t = in_white > in_black ? (double)(v - in_black) / (in_white - in_black) : v >= in_black;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		t = pow(t, 1 / g);
		f[v] = (uint8_t)to8d(out_black + (out_white - out_black) * t);
	}
	lut_through(lut, ch, f);
}

static double sgn(double v) { return (v > 0) - (v < 0); }

/* (an end's slope: the three-point guess, kept from overshooting, as PCHIP has it) */
static double pchip_end(double h0, double h1, double m0, double m1)
{
	double d = ((2 * h0 + h1) * m0 - h0 * m1) / (h0 + h1);
	if (sgn(d) != sgn(m0))
		d = 0;
	else if (sgn(m0) != sgn(m1) && fabs(d) > 3 * fabs(m0))
		d = 3 * m0;
	return d;
}

int fx_lut_curves(uint8_t lut[3][256], int ch, const int *xy, int n)
{
	if (!xy || n < 2 || n > 32)
		return -1;
	double x[32], y[32], h[32], m[32], d[32];
	for (int i = 0; i < n; i++) {
		x[i] = clampi(xy[2 * i], 0, 255), y[i] = clampi(xy[2 * i + 1], 0, 255);
		if (i && x[i] <= x[i - 1])
			return -1;
	}
	for (int i = 0; i < n - 1; i++)
		h[i] = x[i + 1] - x[i], m[i] = (y[i + 1] - y[i]) / h[i];
	if (n == 2)
		d[0] = d[1] = m[0];
	else {
		/* (inside: a weighted harmonic mean of the slopes either side, or flat where they disagree) */
		for (int i = 1; i < n - 1; i++) {
			if (m[i - 1] == 0 || m[i] == 0 || sgn(m[i - 1]) != sgn(m[i])) {
				d[i] = 0;
				continue;
			}
			double w1 = 2 * h[i] + h[i - 1], w2 = h[i] + 2 * h[i - 1];
			d[i] = (w1 + w2) / (w1 / m[i - 1] + w2 / m[i]);
		}
		d[0] = pchip_end(h[0], h[1], m[0], m[1]);
		d[n - 1] = pchip_end(h[n - 2], h[n - 3], m[n - 2], m[n - 3]);
	}
	uint8_t f[256];
	int k = 0;
	for (int v = 0; v < 256; v++) {
		if (v <= x[0]) {
			f[v] = (uint8_t)y[0];
			continue;
		}
		if (v >= x[n - 1]) {
			f[v] = (uint8_t)y[n - 1];
			continue;
		}
		while (v > x[k + 1])
			k++;
		double t = (v - x[k]) / h[k], t2 = t * t, t3 = t2 * t;
		double r = (2 * t3 - 3 * t2 + 1) * y[k] + (t3 - 2 * t2 + t) * h[k] * d[k] + (-2 * t3 + 3 * t2) * y[k + 1] +
		           (t3 - t2) * h[k] * d[k + 1];
		f[v] = (uint8_t)to8d(r);
	}
	lut_through(lut, ch, f);
	return 0;
}

void fx_lut_brightness_contrast(uint8_t lut[3][256], int ch, int brightness, int contrast)
{
	uint8_t f[256];
	double b = clampi(brightness, -150, 150) / 100.0, c = clampi(contrast, -50, 100);
	/* (brightness bends the midtones up or down, as a gamma; contrast is an S around the middle grey, steeper
	   for more: neither moves black or white, so nothing is clipped) */
	double e = b >= 0 ? 1 / (1 + b) : 1 - b;
	double p = c >= 0 ? 1 + c / 50 : 1 + c / 100;
	for (int v = 0; v < 256; v++) {
		double t = pow(v / 255.0, e);
		double a = pow(t, p), z = pow(1 - t, p);
		t = a + z > 0 ? a / (a + z) : t;
		f[v] = (uint8_t)to8d(t * 255);
	}
	lut_through(lut, ch, f);
}

static double to_linear(double c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
static double to_srgb(double l) { return l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055; }

void fx_lut_exposure(uint8_t lut[3][256], int ch, float exposure, float offset, float gamma)
{
	uint8_t f[256];
	double k = exp2(clampf(exposure, -20, 20)), g = gamma < 0.01f ? 0.01 : gamma;
	for (int v = 0; v < 256; v++) {
		double l = to_linear(v / 255.0) * k + offset;
		l = l <= 0 ? 0 : pow(l, 1 / g);
		f[v] = (uint8_t)to8d(to_srgb(l > 1 ? 1 : l) * 255);
	}
	lut_through(lut, ch, f);
}

void fx_lut_invert(uint8_t lut[3][256], int ch)
{
	uint8_t f[256];
	for (int v = 0; v < 256; v++)
		f[v] = (uint8_t)(255 - v);
	lut_through(lut, ch, f);
}

void fx_lut_posterize(uint8_t lut[3][256], int ch, int levels)
{
	uint8_t f[256];
	int n = clampi(levels, 2, 255);
	for (int v = 0; v < 256; v++)
		f[v] = (uint8_t)to8d(v * n / 256 * 255.0 / (n - 1));
	lut_through(lut, ch, f);
}

void fx_lut_threshold(uint8_t lut[3][256], int ch, int level)
{
	uint8_t f[256];
	for (int v = 0; v < 256; v++)
		f[v] = v >= level ? 255 : 0;
	lut_through(lut, ch, f);
}

void fx_lut_apply(uint8_t lut[3][256], uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride)
{
	for (int y = 0; y < h; y++) {
		uint32_t *row = px + (size_t)y * (size_t)stride;
		const uint8_t *srow = sel ? sel + (size_t)y * (size_t)sel_stride : NULL;
		for (int x = 0; x < w; x++) {
			uint32_t s = srow ? srow[x] : 255;
			if (!s || !(row[x] >> 24))
				continue;
			uint32_t u = unpremul(row[x]), r = u >> 16 & 255, g = u >> 8 & 255, b = u & 255;
			uint32_t nr = lut[0][r], ng = lut[1][g], nb = lut[2][b];
			if (s < 255) {
				nr = (r * (255 - s) + nr * s + 127) / 255;
				ng = (g * (255 - s) + ng * s + 127) / 255;
				nb = (b * (255 - s) + nb * s + 127) / 255;
			}
			row[x] = premul((u & 0xff000000u) | nr << 16 | ng << 8 | nb);
		}
	}
}

/* ---------- a layer's tiles, one by one ---------- */

typedef void (*TileFn)(const void *arg, uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride);

/* fn on each tile the layer has (only the part inside the picture), then the picture marked changed */
static int each_tile(CompImage *ci, CompLayer *l, const uint8_t *sel, TileFn fn, const void *arg)
{
	if (!ci || !l || l->kind != CL_PIXELS)
		return -1;
	int W = comp_width(ci), H = comp_height(ci);
	for (int ty = 0; ty * TS < H; ty++)
		for (int tx = 0; tx * TS < W; tx++) {
			uint32_t *t = comp_tile(ci, l, tx, ty, 0);
			if (t)
				fn(arg, t, imin(TS, W - tx * TS), imin(TS, H - ty * TS), TS,
				   sel ? sel + (size_t)ty * TS * (size_t)W + (size_t)tx * TS : NULL, W);
		}
	comp_damage_all(ci);
	return 0;
}

static void lut_tile(const void *arg, uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride)
{
	fx_lut_apply((uint8_t (*)[256])arg, px, w, h, stride, sel, sel_stride);
}

int fx_lut_layer(CompImage *ci, CompLayer *l, uint8_t lut[3][256], const uint8_t *sel)
{
	return each_tile(ci, l, sel, lut_tile, lut);
}

/* ---------- adjustments a pixel at a time ---------- */

/* HSL, each 0..1 (c: red, green, blue) */
static void rgb_hsl(const float *c, float *h, float *s, float *l)
{
	float mx = fmaxf(c[0], fmaxf(c[1], c[2])), mn = fminf(c[0], fminf(c[1], c[2])), d = mx - mn;
	*l = (mx + mn) / 2;
	if (d <= 0) {
		*h = *s = 0;
		return;
	}
	*s = *l > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
	float hh = mx == c[0] ? (c[1] - c[2]) / d + (c[1] < c[2] ? 6 : 0) : mx == c[1] ? (c[2] - c[0]) / d + 2
	                                                                                : (c[0] - c[1]) / d + 4;
	*h = hh / 6;
}

static float hue_part(float p, float q, float t)
{
	if (t < 0)
		t += 1;
	if (t > 1)
		t -= 1;
	if (t < 1.0f / 6)
		return p + (q - p) * 6 * t;
	if (t < 0.5f)
		return q;
	if (t < 2.0f / 3)
		return p + (q - p) * (2.0f / 3 - t) * 6;
	return p;
}

static void hsl_rgb(float h, float s, float l, float *c)
{
	if (s <= 0) {
		c[0] = c[1] = c[2] = l;
		return;
	}
	float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
	c[0] = hue_part(p, q, h + 1.0f / 3);
	c[1] = hue_part(p, q, h);
	c[2] = hue_part(p, q, h - 1.0f / 3);
}

/* (the blend modes' luminosity, and a colour brought back within 0..1 keeping it: comp.c's) */
static inline float lum(const float *c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

static void set_lum(float *c, float l)
{
	float d = l - lum(c);
	for (int i = 0; i < 3; i++)
		c[i] += d;
	l = lum(c);
	float n = fminf(c[0], fminf(c[1], c[2])), x = fmaxf(c[0], fmaxf(c[1], c[2]));
	if (n < 0)
		for (int i = 0; i < 3; i++)
			c[i] = l + (c[i] - l) * l / (l - n);
	if (x > 1)
		for (int i = 0; i < 3; i++)
			c[i] = l + (c[i] - l) * (1 - l) / (x - l);
}

static inline int luma8(int r, int g, int b) { return (299 * r + 587 * g + 114 * b + 500) / 1000; }

typedef struct {
	const FxAdjust *a;
	uint8_t map[256][3];   /* (Gradient Map: the colour for each lightness) */
} AdjPrep;

static void adj_prepare(AdjPrep *ap, const FxAdjust *a)
{
	ap->a = a;
	if (a->kind != FA_GRADIENT_MAP)
		return;
	const FxStop *st = a->gm.stops;
	int n = st ? a->gm.n : 0;
	for (int v = 0; v < 256; v++) {
		float t = (a->gm.reverse ? 255 - v : v) / 255.0f;
		uint32_t c0 = n ? st[0].rgb : 0, c1 = c0;
		float f = 0;
		if (n && t > st[0].pos) {
			int k = 0;
			while (k < n - 1 && t > st[k + 1].pos)
				k++;
			if (k == n - 1)
				c0 = c1 = st[n - 1].rgb;
			else {
				c0 = st[k].rgb, c1 = st[k + 1].rgb;
				float span = st[k + 1].pos - st[k].pos;
				f = span > 0 ? (t - st[k].pos) / span : 1;
			}
		}
		for (int i = 0; i < 3; i++) {
			int sh = 16 - 8 * i;
			ap->map[v][i] = (uint8_t)to8((c0 >> sh & 255) + ((int)(c1 >> sh & 255) - (int)(c0 >> sh & 255)) * f);
		}
	}
}

/* the black & white mix: the darkest channel, plus each step up by the weight of the colour it makes */
static float bw_gray(const int *w, const float *c)
{
	int mx = 0, mn = 0;
	for (int i = 1; i < 3; i++) {
		if (c[i] > c[mx])
			mx = i;
		if (c[i] <= c[mn])
			mn = i;
	}
	if (mx == mn)
		return c[0];
	int md = 3 - mx - mn;
	static const int primary[3] = {0, 2, 4};   /* (reds, greens, blues) */
	/* (the colour the two strongest make: red and green yellow, green and blue cyan, red and blue magenta) */
	int secondary = mx + md == 1 ? 1 : mx + md == 3 ? 3 : 5;
	return c[mn] + (c[md] - c[mn]) * w[secondary] / 100.0f + (c[mx] - c[md]) * w[primary[mx]] / 100.0f;
}

/* one colour (0..255, plain) through the adjustment */
static void adj_one(const AdjPrep *ap, int *rgb)
{
	const FxAdjust *a = ap->a;
	float c[3] = {rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f};
	switch (a->kind) {
	case FA_HUE_SAT: {
		float h, s, l;
		rgb_hsl(c, &h, &s, &l);
		if (a->hs.colorize)
			h = a->hs.hue / 360.0f, s = clampf(a->hs.sat / 100.0f, 0, 1);
		else {
			h += a->hs.hue / 360.0f;
			h -= floorf(h);
			s = clampf(s * (1 + a->hs.sat / 100.0f), 0, 1);
		}
		hsl_rgb(h, s, l, c);
		float lt = clampf(a->hs.light / 100.0f, -1, 1);   /* (towards white, or black) */
		for (int i = 0; i < 3; i++)
			c[i] = lt > 0 ? c[i] * (1 - lt) + lt : c[i] * (1 + lt);
		break;
	}
	case FA_BLACK_WHITE:
		c[0] = c[1] = c[2] = clampf(bw_gray(a->bw.w, c), 0, 1);
		break;
	case FA_VIBRANCE: {
		/* (vibrance: more where there's little colour yet, held short of clipping so hues stay; saturation: all
		   alike) */
		float y = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
		float mx = fmaxf(c[0], fmaxf(c[1], c[2])), mn = fminf(c[0], fminf(c[1], c[2]));
		float cs = mx > 0 ? (mx - mn) / mx : 0;
		float v = clampf(a->vib.vibrance / 100.0f, -1, 1), f = 1 + v * (v > 0 ? 1 - cs : 1);
		for (int i = 0; i < 3 && f > 1; i++) {
			if (c[i] > y)
				f = fminf(f, (1 - y) / (c[i] - y));
			else if (c[i] < y)
				f = fminf(f, y / (y - c[i]));
		}
		f = fmaxf(f, 1 + v * (v > 0 ? 0 : 1));
		for (int i = 0; i < 3; i++)
			c[i] = y + (c[i] - y) * f;
		float k = 1 + clampf(a->vib.sat / 100.0f, -1, 1);
		y = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
		for (int i = 0; i < 3; i++)
			c[i] = clampf(y + (c[i] - y) * k, 0, 1);
		break;
	}
	case FA_COLOR_BALANCE: {
		/* (each range's correction through a mask of the pixel's lightness, the three masks adding up to 1: GIMP's
		   way, modelled on Photoshop's) */
		float h, s, l;
		rgb_hsl(c, &h, &s, &l);
		const float ra = 0.25f, rb = 0.333f, scale = 0.7f;
		float ms = clampf((l - rb) / -ra + 0.5f, 0, 1) * scale;
		float mm = clampf((l - rb) / ra + 0.5f, 0, 1) * clampf((l + rb - 1) / -ra + 0.5f, 0, 1) * scale;
		float mh = clampf((l + rb - 1) / ra + 0.5f, 0, 1) * scale;
		const int *k[3] = {a->cb.cr, a->cb.mg, a->cb.yb};
		for (int i = 0; i < 3; i++)
			c[i] = clampf(c[i] + (k[i][0] * ms + k[i][1] * mm + k[i][2] * mh) / 100.0f, 0, 1);
		if (a->cb.preserve) {
			float h2, s2, l2;
			rgb_hsl(c, &h2, &s2, &l2);
			hsl_rgb(h2, s2, l, c);
		}
		break;
	}
	case FA_PHOTO_FILTER: {
		/* (the colour multiplied in, by the density; its lightness given back if asked) */
		float d = clampf(a->pf.density / 100.0f, 0, 1), l0 = lum(c);
		for (int i = 0; i < 3; i++) {
			float f = (a->pf.rgb >> (16 - 8 * i) & 255) / 255.0f;
			c[i] += (c[i] * f - c[i]) * d;
		}
		if (a->pf.preserve)
			set_lum(c, l0);
		break;
	}
	case FA_GRADIENT_MAP: {
		const uint8_t *m = ap->map[luma8(rgb[0], rgb[1], rgb[2])];
		rgb[0] = m[0], rgb[1] = m[1], rgb[2] = m[2];
		return;
	}
	case FA_THRESHOLD:
		rgb[0] = rgb[1] = rgb[2] = luma8(rgb[0], rgb[1], rgb[2]) >= a->th.level ? 255 : 0;
		return;
	default:
		return;
	}
	for (int i = 0; i < 3; i++)
		rgb[i] = to8(c[i] * 255);
}

int fx_adjust_buf(const FxAdjust *a, uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride)
{
	if (!a || a->kind < 0 || a->kind >= FA_COUNT)
		return -1;
	AdjPrep ap;
	adj_prepare(&ap, a);
	for (int y = 0; y < h; y++) {
		uint32_t *row = px + (size_t)y * (size_t)stride;
		const uint8_t *srow = sel ? sel + (size_t)y * (size_t)sel_stride : NULL;
		for (int x = 0; x < w; x++) {
			int s = srow ? srow[x] : 255;
			if (!s || !(row[x] >> 24))
				continue;
			uint32_t u = unpremul(row[x]);
			int o[3] = {u >> 16 & 255, u >> 8 & 255, u & 255}, c[3] = {o[0], o[1], o[2]};
			adj_one(&ap, c);
			if (s < 255)
				for (int i = 0; i < 3; i++)
					c[i] = (o[i] * (255 - s) + c[i] * s + 127) / 255;
			row[x] = premul((u & 0xff000000u) | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | (uint32_t)c[2]);
		}
	}
	return 0;
}

static void adjust_tile(const void *arg, uint32_t *px, int w, int h, int stride, const uint8_t *sel, int sel_stride)
{
	fx_adjust_buf(arg, px, w, h, stride, sel, sel_stride);
}

int fx_adjust(CompImage *ci, CompLayer *l, const FxAdjust *a, const uint8_t *sel)
{
	if (!a || a->kind < 0 || a->kind >= FA_COUNT)
		return -1;
	return each_tile(ci, l, sel, adjust_tile, a);
}

/* ---------- separable blurs: boxes and kernels ---------- */

/* a pixel's four channels (byte order) as four numbers, 16 times finer than a byte; and back, rounded */
static inline void to_lanes(int32_t *d, uint32_t p)
{
	d[0] = (int32_t)(p & 255) << 4, d[1] = (int32_t)(p >> 8 & 255) << 4;
	d[2] = (int32_t)(p >> 16 & 255) << 4, d[3] = (int32_t)(p >> 24) << 4;
}

static inline uint32_t from_lanes(const int32_t *s)
{
	return pack_pm((s[0] + 8) >> 4, (s[1] + 8) >> 4, (s[2] + 8) >> 4, (s[3] + 8) >> 4);
}

/* one pass of an extended box along n lines of cols pixels (four lanes each): the l pixels either side whole, and
   fr of the next one, src to dst. The first and last l + 1 lines are copied, not blurred: they're in the margin */
static void box_pass(const int32_t *src, int32_t *dst, int n, int cols, int l, float fr, float inv)
{
	size_t rs = (size_t)cols * 4;
	memcpy(dst, src, (size_t)(l + 1) * rs * sizeof *dst);
	memcpy(dst + (size_t)(n - l - 1) * rs, src + (size_t)(n - l - 1) * rs, (size_t)(l + 1) * rs * sizeof *dst);
#ifdef FX_SSE2
	__m128i s[SW];
	for (int c = 0; c < cols; c++) {
		s[c] = _mm_setzero_si128();
		for (int i = 1; i <= 2 * l + 1; i++)
			s[c] = _mm_add_epi32(s[c], _mm_loadu_si128((const __m128i *)(src + (size_t)i * rs + 4 * (size_t)c)));
	}
	const __m128 vfr = _mm_set1_ps(fr), vinv = _mm_set1_ps(inv), half = _mm_set1_ps(0.5f);
	for (int x = l + 1; x <= n - l - 2; x++) {
		const int32_t *lo = src + (size_t)(x - l - 1) * rs, *hi = src + (size_t)(x + l + 1) * rs;
		const int32_t *gone = src + (size_t)(x - l) * rs;
		int32_t *d = dst + (size_t)x * rs;
		for (int c = 0; c < cols; c++) {
			__m128i vl = _mm_loadu_si128((const __m128i *)(lo + 4 * c)), vh = _mm_loadu_si128((const __m128i *)(hi + 4 * c));
			__m128 e = _mm_mul_ps(vfr, _mm_cvtepi32_ps(_mm_add_epi32(vl, vh)));
			__m128 f = _mm_mul_ps(_mm_add_ps(_mm_cvtepi32_ps(s[c]), e), vinv);
			_mm_storeu_si128((__m128i *)(d + 4 * c), _mm_cvttps_epi32(_mm_add_ps(f, half)));
			s[c] = _mm_add_epi32(s[c], _mm_sub_epi32(vh, _mm_loadu_si128((const __m128i *)(gone + 4 * c))));
		}
	}
#else
	int32_t s[SW * 4];
	for (size_t k = 0; k < rs; k++) {
		s[k] = 0;
		for (int i = 1; i <= 2 * l + 1; i++)
			s[k] += src[(size_t)i * rs + k];
	}
	for (int x = l + 1; x <= n - l - 2; x++) {
		const int32_t *lo = src + (size_t)(x - l - 1) * rs, *hi = src + (size_t)(x + l + 1) * rs;
		const int32_t *gone = src + (size_t)(x - l) * rs;
		int32_t *d = dst + (size_t)x * rs;
		for (size_t k = 0; k < rs; k++) {
			float e = fr * (float)(lo[k] + hi[k]);
			float f = ((float)s[k] + e) * inv;
			d[k] = (int32_t)(f + 0.5f);
			s[k] += hi[k] - gone[k];
		}
	}
#endif
}

/* one pass of a kernel of 2K + 1 taps along n lines of cols pixels; the first and last K lines copied */
static void conv_pass(const int32_t *src, int32_t *dst, int n, int cols, const float *k, int K)
{
	size_t rs = (size_t)cols * 4;
	memcpy(dst, src, (size_t)K * rs * sizeof *dst);
	memcpy(dst + (size_t)(n - K) * rs, src + (size_t)(n - K) * rs, (size_t)K * rs * sizeof *dst);
	for (int x = K; x < n - K; x++) {
		const int32_t *s = src + (size_t)(x - K) * rs;
		int32_t *d = dst + (size_t)x * rs;
#ifdef FX_SSE2
		const __m128 half = _mm_set1_ps(0.5f);
		for (int c = 0; c < cols; c++) {
			__m128 acc = _mm_setzero_ps();
			for (int t = 0; t <= 2 * K; t++) {
				__m128 v = _mm_cvtepi32_ps(_mm_loadu_si128((const __m128i *)(s + (size_t)t * rs + 4 * (size_t)c)));
				acc = _mm_add_ps(acc, _mm_mul_ps(_mm_set1_ps(k[t]), v));
			}
			_mm_storeu_si128((__m128i *)(d + 4 * c), _mm_cvttps_epi32(_mm_add_ps(acc, half)));
		}
#else
		for (size_t j = 0; j < rs; j++) {
			float acc = 0;
			for (int t = 0; t <= 2 * K; t++)
				acc += k[t] * (float)s[(size_t)t * rs + j];
			d[j] = (int32_t)(acc + 0.5f);
		}
#endif
	}
}

typedef struct {
	uint32_t *px;
	int w, h, stride;
	int box;            /* (1: boxes; 0: the kernel) */
	int passes, l;      /* (boxes: how many, each l whole pixels either side and fr of one more) */
	float fr, inv;
	float k[64];        /* (the kernel: 2K + 1 taps) */
	int K;
	int P;              /* (what each line is padded with: as far as the blur reaches) */
	atomic_int fail;
} SepJob;

/* a padded line's blur, between a and b: where it ended up */
static const int32_t *sep_line(const SepJob *j, int32_t *a, int32_t *b, int n, int cols)
{
	if (!j->box) {
		conv_pass(a, b, n, cols, j->k, j->K);
		return b;
	}
	for (int i = 0; i < j->passes; i++) {
		box_pass(a, b, n, cols, j->l, j->fr, j->inv);
		int32_t *t = a;
		a = b, b = t;
	}
	return a;
}

static void sep_rows(void *ctx, int y0, int y1)
{
	SepJob *j = ctx;
	int n = j->w + 2 * j->P;
	int32_t *a = malloc(sizeof *a * 8 * (size_t)n);
	if (!a) {
		atomic_store(&j->fail, 1);
		return;
	}
	for (int y = y0; y < y1; y++) {
		uint32_t *row = j->px + (size_t)y * (size_t)j->stride;
		for (int i = 0; i < n; i++)
			to_lanes(a + 4 * (size_t)i, row[clampi(i - j->P, 0, j->w - 1)]);
		const int32_t *r = sep_line(j, a, a + 4 * (size_t)n, n, 1);
		for (int x = 0; x < j->w; x++)
			row[x] = from_lanes(r + 4 * (size_t)(x + j->P));
	}
	free(a);
}

static void sep_cols(void *ctx, int s0, int s1)
{
	SepJob *j = ctx;
	int n = j->h + 2 * j->P;
	int32_t *a = malloc(sizeof *a * 8 * SW * (size_t)n);
	if (!a) {
		atomic_store(&j->fail, 1);
		return;
	}
	int32_t *b = a + 4 * SW * (size_t)n;
	for (int s = s0; s < s1; s++) {
		int x0 = s * SW, cols = imin(SW, j->w - x0);
		for (int i = 0; i < n; i++) {
			const uint32_t *row = j->px + (size_t)clampi(i - j->P, 0, j->h - 1) * (size_t)j->stride + x0;
			for (int c = 0; c < cols; c++)
				to_lanes(a + ((size_t)i * cols + c) * 4, row[c]);
		}
		const int32_t *r = sep_line(j, a, b, n, cols);
		for (int y = 0; y < j->h; y++) {
			uint32_t *row = j->px + (size_t)y * (size_t)j->stride + x0;
			for (int c = 0; c < cols; c++)
				row[c] = from_lanes(r + ((size_t)(y + j->P) * cols + c) * 4);
		}
	}
	free(a);
}

static int sep_blur(SepJob *j, uint32_t *px, int w, int h, int stride)
{
	j->px = px, j->w = w, j->h = h, j->stride = stride;
	atomic_init(&j->fail, 0);
	par_for(h, (double)w * h, sep_rows, j);
	par_for((w + SW - 1) / SW, (double)w * h, sep_cols, j);
	return atomic_load(&j->fail) ? -1 : 0;
}

/* a Gaussian of standard deviation sigma set up (a kernel under 3, three extended boxes from there); its reach, or 0
   when it does nothing */
static int gauss_setup(SepJob *j, float sigma)
{
	if (!(sigma >= 0.1f))
		return 0;
	if (sigma > 250)
		sigma = 250;
	if (sigma < 3) {
		int K = imax(1, (int)(4 * sigma + 0.5f));   /* (as far as scipy's truncate = 4) */
		double k[64], sum = 0;
		for (int t = -K; t <= K; t++)
			sum += k[t + K] = exp(-0.5 * t * t / ((double)sigma * sigma));
		for (int t = 0; t <= 2 * K; t++)
			j->k[t] = (float)(k[t] / sum);
		j->box = 0, j->K = K, j->P = K;
		return K;
	}
	double s2 = (double)sigma * sigma / 3, L = sqrt(12 * s2 + 1), l = floor((L - 1) / 2);
	double a = (2 * l + 1) * (l * (l + 1) - 3 * s2) / (6 * (s2 - (l + 1) * (l + 1)));
	j->box = 1, j->passes = 3, j->l = (int)l, j->fr = (float)a, j->inv = (float)(1 / (2 * l + 1 + 2 * a));
	j->P = 3 * (j->l + 1);
	return j->P;
}

static int gaussian(uint32_t *px, int w, int h, int stride, float sigma)
{
	SepJob j;
	memset(&j, 0, sizeof j);
	if (!gauss_setup(&j, sigma))
		return 0;
	return sep_blur(&j, px, w, h, stride);
}

static int box_radius(float r) { return r >= 1 ? (int)fminf(r + 0.5f, 2000) : 0; }

static int box_blur(uint32_t *px, int w, int h, int stride, float radius)
{
	int r = box_radius(radius);
	if (!r)
		return 0;
	SepJob j;
	memset(&j, 0, sizeof j);
	j.box = 1, j.passes = 1, j.l = r, j.fr = 0, j.inv = 1.0f / (2 * r + 1), j.P = r + 1;
	return sep_blur(&j, px, w, h, stride);
}

/* ---------- filters from a padded copy ---------- */

/* the picture with m pixels more each side, its edge pixels carried on; plain colours if asked */
static uint32_t *pad_copy(const uint32_t *px, int w, int h, int stride, int m, int plain)
{
	size_t pw = (size_t)w + 2 * (size_t)m;
	uint32_t *p = malloc(sizeof *p * pw * ((size_t)h + 2 * (size_t)m));
	if (!p)
		return NULL;
	for (int y = 0; y < h + 2 * m; y++) {
		const uint32_t *s = px + (size_t)clampi(y - m, 0, h - 1) * (size_t)stride;
		uint32_t *d = p + (size_t)y * pw;
		for (int x = 0; x < w + 2 * m; x++) {
			uint32_t v = s[clampi(x - m, 0, w - 1)];
			d[x] = plain ? unpremul(v) : v;
		}
	}
	return p;
}

typedef struct {
	int dx, dy;
	float w;
} Tap;

/* bilinear weights of a point at (fx, fy) added to a (2m + 1)-square grid */
static void splat(float *grid, int m, float fx, float fy, float w)
{
	int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
	float ax = fx - x0, ay = fy - y0;
	int g = 2 * m + 1;
	grid[(y0 + m) * g + x0 + m] += w * (1 - ax) * (1 - ay);
	grid[(y0 + m) * g + x0 + 1 + m] += w * ax * (1 - ay);
	grid[(y0 + 1 + m) * g + x0 + m] += w * (1 - ax) * ay;
	grid[(y0 + 1 + m) * g + x0 + 1 + m] += w * ax * ay;
}

/* the grid's weights as a list of taps (nearly nothing left out) */
static Tap *grid_taps(const float *grid, int m, int *n)
{
	int g = 2 * m + 1, c = 0;
	for (int i = 0; i < g * g; i++)
		c += fabsf(grid[i]) > 1e-6f;
	Tap *t = malloc(sizeof *t * (size_t)(c ? c : 1));
	if (!t)
		return NULL;
	c = 0;
	for (int i = 0; i < g * g; i++)
		if (fabsf(grid[i]) > 1e-6f)
			t[c++] = (Tap){i % g - m, i / g - m, grid[i]};
	*n = c;
	return t;
}

typedef struct {
	const uint32_t *pad;
	size_t pw;
	int m;
	uint32_t *px;
	int w, h, stride;
	const Tap *t;
	int nt;
	int mode;             /* (0: the taps' sum, premultiplied; 1: Emboss; 2: Find Edges; 3: Sharpen) */
	float k;              /* (Emboss: its amount) */
	int median_r;
	atomic_int fail;
} TapJob;

static void tap_rows(void *ctx, int y0, int y1)
{
	TapJob *j = ctx;
	for (int y = y0; y < y1; y++) {
		uint32_t *row = j->px + (size_t)y * (size_t)j->stride;
		const uint32_t *base = j->pad + (size_t)(y + j->m) * j->pw + j->m;
		for (int x = 0; x < j->w; x++) {
			const uint32_t *c = base + x;
			float acc[4] = {0, 0, 0, 0};
			for (int i = 0; i < j->nt; i++) {
				uint32_t p = c[(ptrdiff_t)j->t[i].dy * (ptrdiff_t)j->pw + j->t[i].dx];
				float w = j->t[i].w;
				for (int q = 0; q < 4; q++)
					acc[q] += w * (float)(p >> (8 * q) & 255);
			}
			if (j->mode == 1) {   /* (Emboss: grey, and the difference across the light's way) */
				uint32_t a = row[x] >> 24;
				if (!a)
					continue;
				int o[3];
				for (int q = 0; q < 3; q++)
					o[q] = to8(128 + acc[q] * j->k);
				row[x] = premul(a << 24 | (uint32_t)o[2] << 16 | (uint32_t)o[1] << 8 | (uint32_t)o[0]);
			} else
				row[x] = pack_pm(to8(acc[0]), to8(acc[1]), to8(acc[2]), to8(acc[3]));
		}
	}
}

static int run_taps(const uint32_t *pad, int m, uint32_t *px, int w, int h, int stride, const Tap *t, int nt, int mode,
                    float k)
{
	TapJob j;
	memset(&j, 0, sizeof j);
	j.pad = pad, j.pw = (size_t)w + 2 * (size_t)m, j.m = m, j.px = px, j.w = w, j.h = h, j.stride = stride;
	j.t = t, j.nt = nt, j.mode = mode, j.k = k;
	par_for(h, (double)w * h * nt / 8, tap_rows, &j);
	return 0;
}

static int motion_n(float d) { return d >= 1 ? (int)fminf(d + 0.5f, 2000) : 1; }

/* Motion Blur: the average along a line of the given length through each pixel (bilinear, so any angle) */
static int motion_blur(uint32_t *px, int w, int h, int stride, float angle, float distance)
{
	int n = motion_n(distance);
	if (n <= 1)
		return 0;
	int m = n / 2 + 2, g = 2 * m + 1, nt;
	float *grid = calloc((size_t)g * (size_t)g, sizeof *grid);
	if (!grid)
		return -1;
	double th = angle * M_PI / 180;
	float cs = (float)cos(th), sn = (float)-sin(th);
	for (int i = 0; i < n; i++) {
		float t = i - (n - 1) * 0.5f;
		splat(grid, m, t * cs, t * sn, 1.0f / n);
	}
	Tap *t = grid_taps(grid, m, &nt);
	free(grid);
	uint32_t *pad = t ? pad_copy(px, w, h, stride, m, 0) : NULL;
	if (!pad) {
		free(t);
		return -1;
	}
	run_taps(pad, m, px, w, h, stride, t, nt, 0, 0);
	free(pad);
	free(t);
	return 0;
}

static int sharpen(uint32_t *px, int w, int h, int stride, int more)
{
	/* (Sharpen: the centre 2, the eight round it -1/8 each; Sharpen More: 9 and -1) */
	float side = more ? -1 : -0.125f, mid = more ? 9 : 2;
	Tap t[9];
	for (int i = 0; i < 9; i++)
		t[i] = (Tap){i % 3 - 1, i / 3 - 1, i == 4 ? mid : side};
	uint32_t *pad = pad_copy(px, w, h, stride, 1, 0);
	if (!pad)
		return -1;
	run_taps(pad, 1, px, w, h, stride, t, 9, 0, 0);
	free(pad);
	return 0;
}

static int emboss_h(float d) { return d >= 1 ? (int)fminf(d + 0.5f, 100) : 1; }

/* Emboss: grey, lighter where the picture rises towards the light (at angle) over height pixels */
static int emboss(uint32_t *px, int w, int h, int stride, float angle, float height, float amount)
{
	int hh = emboss_h(height), m = hh + 2, g = 2 * m + 1, nt;
	float *grid = calloc((size_t)g * (size_t)g, sizeof *grid);
	if (!grid)
		return -1;
	double th = angle * M_PI / 180;
	float dx = (float)cos(th) * hh * 0.5f, dy = (float)-sin(th) * hh * 0.5f;
	splat(grid, m, dx, dy, 1);
	splat(grid, m, -dx, -dy, -1);
	Tap *t = grid_taps(grid, m, &nt);
	free(grid);
	uint32_t *pad = t ? pad_copy(px, w, h, stride, m, 1) : NULL;
	if (!pad) {
		free(t);
		return -1;
	}
	run_taps(pad, m, px, w, h, stride, t, nt, 1, clampf(amount, 0, 500) / 100);
	free(pad);
	free(t);
	return 0;
}

/* Find Edges: each channel's slope (Sobel), white where it's flat and darker the steeper */
static void edge_rows(void *ctx, int y0, int y1)
{
	TapJob *j = ctx;
	for (int y = y0; y < y1; y++) {
		uint32_t *row = j->px + (size_t)y * (size_t)j->stride;
		const uint32_t *u = j->pad + (size_t)y * j->pw + 1, *c = u + j->pw, *d = c + j->pw;
		for (int x = 0; x < j->w; x++) {
			uint32_t a = row[x] >> 24;
			if (!a)
				continue;
			int o[3];
			for (int q = 0; q < 3; q++) {
				int sh = 8 * q;
#define V(r, i) ((int)((r)[x + (i)] >> sh & 255))
				int gx = V(u, 1) + 2 * V(c, 1) + V(d, 1) - V(u, -1) - 2 * V(c, -1) - V(d, -1);
				int gy = V(d, -1) + 2 * V(d, 0) + V(d, 1) - V(u, -1) - 2 * V(u, 0) - V(u, 1);
#undef V
				o[q] = 255 - to8(sqrtf((float)(gx * gx + gy * gy)) / 4);
			}
			row[x] = premul(a << 24 | (uint32_t)o[2] << 16 | (uint32_t)o[1] << 8 | (uint32_t)o[0]);
		}
	}
}

static int find_edges(uint32_t *px, int w, int h, int stride)
{
	uint32_t *pad = pad_copy(px, w, h, stride, 1, 1);
	if (!pad)
		return -1;
	TapJob j;
	memset(&j, 0, sizeof j);
	j.pad = pad, j.pw = (size_t)w + 2, j.m = 1, j.px = px, j.w = w, j.h = h, j.stride = stride;
	par_for(h, (double)w * h * 4, edge_rows, &j);
	free(pad);
	return 0;
}

/* Median: each channel's middle value over the (2r + 1)-square round the pixel, a histogram slid along each row
   (Huang's), the middle followed as it moves */
static void median_rows(void *ctx, int y0, int y1)
{
	TapJob *j = ctx;
	int r = j->median_r, d = 2 * r + 1, half = d * d / 2;
	uint16_t (*hist)[256] = malloc(sizeof *hist * 4);
	if (!hist) {
		atomic_store(&j->fail, 1);
		return;
	}
	for (int y = y0; y < y1; y++) {
		const uint32_t *top = j->pad + (size_t)y * j->pw;   /* (the window's top left, for x = 0) */
		uint32_t *row = j->px + (size_t)y * (size_t)j->stride;
		memset(hist, 0, sizeof *hist * 4);
		int med[4] = {0, 0, 0, 0}, below[4] = {0, 0, 0, 0};
		for (int i = 0; i < d; i++)
			for (int k = 0; k < d; k++) {
				uint32_t p = top[(size_t)i * j->pw + (size_t)k];
				for (int q = 0; q < 4; q++)
					hist[q][p >> (8 * q) & 255]++;
			}
		for (int x = 0; x < j->w; x++) {
			if (x) {
				for (int i = 0; i < d; i++) {
					uint32_t po = top[(size_t)i * j->pw + (size_t)x - 1], pn = top[(size_t)i * j->pw + (size_t)x + (size_t)d - 1];
					for (int q = 0; q < 4; q++) {
						int vo = po >> (8 * q) & 255, vn = pn >> (8 * q) & 255;
						hist[q][vo]--;
						below[q] -= vo < med[q];
						hist[q][vn]++;
						below[q] += vn < med[q];
					}
				}
			}
			int o[4];
			for (int q = 0; q < 4; q++) {
				while (below[q] > half)
					below[q] -= hist[q][--med[q]];
				while (below[q] + hist[q][med[q]] <= half)
					below[q] += hist[q][med[q]++];
				o[q] = med[q];
			}
			row[x] = pack_pm(o[0], o[1], o[2], o[3]);
		}
	}
	free(hist);
}

static int median_radius(float r) { return r >= 1 ? (int)fminf(r + 0.5f, 5) : 0; }

static int median(uint32_t *px, int w, int h, int stride, float radius)
{
	int r = median_radius(radius);
	if (!r)
		return 0;
	uint32_t *pad = pad_copy(px, w, h, stride, r, 0);
	if (!pad)
		return -1;
	TapJob j;
	memset(&j, 0, sizeof j);
	j.pad = pad, j.pw = (size_t)w + 2 * (size_t)r, j.m = r, j.px = px, j.w = w, j.h = h, j.stride = stride;
	j.median_r = r;
	atomic_init(&j.fail, 0);
	par_for(h, (double)w * h * 16, median_rows, &j);
	free(pad);
	return atomic_load(&j.fail) ? -1 : 0;
}

/* ---------- filters in place ---------- */

/* Radial Blur: the average along an arc round the centre (spin) or a line out to it (zoom), bilinear */
static int radial_blur(uint32_t *px, int w, int h, int stride, int zoom, float amount, float cx, float cy)
{
	float a = clampf(amount, 0, 100) / 100;
	if (a <= 0)
		return 0;
	uint32_t *src = pad_copy(px, w, h, stride, 0, 0);
	if (!src)
		return -1;
	float span = zoom ? a * 0.5f : a * (float)M_PI / 3;   /* (zoom: in by half at most; spin: 60 degrees) */
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			float rx = x - cx, ry = y - cy, r = sqrtf(rx * rx + ry * ry);
			int n = clampi((int)ceilf(r * span) + 1, 1, 256);
			if (n == 1)
				continue;
			float acc[4] = {0, 0, 0, 0}, sn = 0, cs = 1;
			for (int i = 0; i < n; i++) {
				float t = (float)i / (n - 1), sx, sy;
				if (zoom) {
					float k = 1 - span * t;
					sx = cx + rx * k, sy = cy + ry * k;
				} else {
					float ang = span * (t - 0.5f);
					sn = sinf(ang), cs = cosf(ang);
					sx = cx + rx * cs - ry * sn, sy = cy + rx * sn + ry * cs;
				}
				sx = clampf(sx, 0, (float)(w - 1)), sy = clampf(sy, 0, (float)(h - 1));
				int x0 = (int)sx, y0 = (int)sy, x1 = imin(x0 + 1, w - 1), y1 = imin(y0 + 1, h - 1);
				float fx = sx - x0, fy = sy - y0;
				uint32_t p00 = src[(size_t)y0 * w + x0], p10 = src[(size_t)y0 * w + x1];
				uint32_t p01 = src[(size_t)y1 * w + x0], p11 = src[(size_t)y1 * w + x1];
				for (int q = 0; q < 4; q++) {
					int s = 8 * q;
					acc[q] += (1 - fy) * ((1 - fx) * (p00 >> s & 255) + fx * (p10 >> s & 255)) +
					          fy * ((1 - fx) * (p01 >> s & 255) + fx * (p11 >> s & 255));
				}
			}
			px[(size_t)y * (size_t)stride + x] = pack_pm(to8(acc[0] / n), to8(acc[1] / n), to8(acc[2] / n), to8(acc[3] / n));
		}
	free(src);
	return 0;
}

/* Unsharp Mask: the difference from a blurred copy added back, amount percent of it, where it's over threshold
   (each channel, premultiplied; Pillow's sums) */
static int unsharp(uint32_t *px, int w, int h, int stride, float amount, float radius, int threshold)
{
	uint32_t *b = pad_copy(px, w, h, stride, 0, 0);
	if (!b)
		return -1;
	if (gaussian(b, w, h, w, radius)) {
		free(b);
		return -1;
	}
	int pct = (int)lroundf(clampf(amount, 0, 1000));
	for (int y = 0; y < h; y++) {
		uint32_t *row = px + (size_t)y * (size_t)stride;
		const uint32_t *brow = b + (size_t)y * w;
		for (int x = 0; x < w; x++) {
			int o[4];
			for (int q = 0; q < 4; q++) {
				int v = row[x] >> (8 * q) & 255, d = v - (int)(brow[x] >> (8 * q) & 255);
				o[q] = abs(d) > threshold ? clampi(v + d * pct / 100, 0, 255) : v;
			}
			row[x] = pack_pm(o[0], o[1], o[2], o[3]);
		}
	}
	free(b);
	return 0;
}

/* Add Noise: to each plain colour, from the pixel's place in the picture (the same wherever a part starts):
   uniform within amount % of 128 either way, or normal with the same spread */
static void add_noise(uint32_t *px, int w, int h, int stride, int ox, int oy, float amount, int gaussian, int mono,
                      uint32_t seed)
{
	float a = clampf(amount, 0, 400) * 1.28f;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint32_t *p = px + (size_t)y * (size_t)stride + x;
			if (!(*p >> 24))
				continue;
			uint32_t u = unpremul(*p), gx = (uint32_t)(x + ox), gy = (uint32_t)(y + oy), o = u & 0xff000000u;
			float nz = 0;
			for (int q = 0; q < 3; q++) {
				if (!q || !mono) {
					uint32_t r = hash3(gx, gy, seed * 4 + (uint32_t)q);
					if (gaussian) {
						float u1 = (float)((r >> 16) + 1) / 65536.0f, u2 = (float)(r & 0xffff) / 65536.0f;
						nz = sqrtf(-2 * logf(u1)) * cosf(2 * (float)M_PI * u2) * a / sqrtf(3);
					} else
						nz = (unit(r) * 2 - 1) * a;
				}
				int v = (int)(u >> (8 * q) & 255);
				o |= (uint32_t)clampi((int)lroundf(v + nz), 0, 255) << (8 * q);
			}
			*p = premul(o);
		}
}

/* value noise: a random number at each whole point, smoothly in between */
static float vnoise(float x, float y, uint32_t salt)
{
	float fx = floorf(x), fy = floorf(y);
	int32_t ix = (int32_t)fx, iy = (int32_t)fy;
	float ax = x - fx, ay = y - fy;
	ax = ax * ax * (3 - 2 * ax), ay = ay * ay * (3 - 2 * ay);
	float v00 = unit(hash3((uint32_t)ix, (uint32_t)iy, salt)), v10 = unit(hash3((uint32_t)ix + 1, (uint32_t)iy, salt));
	float v01 = unit(hash3((uint32_t)ix, (uint32_t)iy + 1, salt)), v11 = unit(hash3((uint32_t)ix + 1, (uint32_t)iy + 1, salt));
	return (v00 + (v10 - v00) * ax) * (1 - ay) + (v01 + (v11 - v01) * ax) * ay;
}

typedef struct {
	uint32_t *px;
	int w, stride, ox, oy;
	uint32_t fg, bg, seed;
} CloudJob;

static void cloud_rows(void *ctx, int y0, int y1)
{
	const CloudJob *j = ctx;
	for (int y = y0; y < y1; y++)
		for (int x = 0; x < j->w; x++) {
			/* (eight octaves, from squares of 256 pixels down to 2, each half as strong) */
			float v = 0, amp = 1, tot = 0, gx = (float)(x + j->ox), gy = (float)(y + j->oy);
			for (int o = 0; o < 8; o++) {
				float per = (float)(256 >> o);
				v += amp * vnoise(gx / per, gy / per, j->seed * 8 + (uint32_t)o);
				tot += amp;
				amp *= 0.5f;
			}
			float t = clampf((v / tot - 0.5f) * 1.8f + 0.5f, 0, 1);
			uint32_t o = 0xff000000u;
			for (int q = 0; q < 3; q++) {
				int b = (int)(j->bg >> (8 * q) & 255), f = (int)(j->fg >> (8 * q) & 255);
				o |= (uint32_t)to8(b + (f - b) * t) << (8 * q);
			}
			j->px[(size_t)y * (size_t)j->stride + x] = o;
		}
}

static void clouds(uint32_t *px, int w, int h, int stride, int ox, int oy, uint32_t fg, uint32_t bg, uint32_t seed)
{
	CloudJob j = {px, w, stride, ox, oy, fg, bg, seed};
	par_for(h, (double)w * h * 8, cloud_rows, &j);
}

static int pixel_cell(int c) { return clampi(c, 1, 1000); }

/* Mosaic: squares of cell pixels from the picture's corner, each its average */
static void pixelate(uint32_t *px, int w, int h, int stride, int ox, int oy, int cell)
{
	int c = pixel_cell(cell);
	if (c < 2)
		return;
	int sx = -(((ox % c) + c) % c), sy = -(((oy % c) + c) % c);
	for (int cy = sy; cy < h; cy += c)
		for (int cx = sx; cx < w; cx += c) {
			int x0 = imax(cx, 0), x1 = imin(cx + c, w), y0 = imax(cy, 0), y1 = imin(cy + c, h);
			uint64_t s[4] = {0, 0, 0, 0}, n = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
			for (int y = y0; y < y1; y++)
				for (int x = x0; x < x1; x++) {
					uint32_t p = px[(size_t)y * (size_t)stride + x];
					for (int q = 0; q < 4; q++)
						s[q] += p >> (8 * q) & 255;
				}
			uint32_t o = pack_pm((int)((s[0] + n / 2) / n), (int)((s[1] + n / 2) / n), (int)((s[2] + n / 2) / n),
			                     (int)((s[3] + n / 2) / n));
			for (int y = y0; y < y1; y++)
				for (int x = x0; x < x1; x++)
					px[(size_t)y * (size_t)stride + x] = o;
		}
}

/* ---------- filters: the whole ---------- */

int fx_margin(const FxParams *p)
{
	if (!p)
		return 0;
	SepJob j;
	switch (p->kind) {
	case FX_GAUSSIAN:
	case FX_UNSHARP:
		return gauss_setup(&j, p->radius);
	case FX_BOX: {
		int r = box_radius(p->radius);
		return r ? r + 1 : 0;
	}
	case FX_MOTION: return motion_n(p->distance) / 2 + 2;
	case FX_RADIAL: return MAX_MARGIN;
	case FX_SHARPEN:
	case FX_SHARPEN_MORE:
	case FX_FIND_EDGES: return 1;
	case FX_MEDIAN: return median_radius(p->radius);
	case FX_PIXELATE: return pixel_cell(p->cell);
	case FX_EMBOSS: return emboss_h(p->distance) + 2;
	default: return 0;
	}
}

int fx_filter_buf(const FxParams *p, uint32_t *px, int w, int h, int stride, int ox, int oy, const uint8_t *sel,
                  int sel_stride)
{
	if (!p || !px || p->kind < 0 || p->kind >= FX_COUNT)
		return -1;
	if (w <= 0 || h <= 0)
		return 0;
	uint32_t *orig = NULL;
	if (sel && !(orig = pad_copy(px, w, h, stride, 0, 0)))
		return -1;
	int r = 0;
	switch (p->kind) {
	case FX_GAUSSIAN: r = gaussian(px, w, h, stride, p->radius); break;
	case FX_BOX: r = box_blur(px, w, h, stride, p->radius); break;
	case FX_MOTION: r = motion_blur(px, w, h, stride, p->angle, p->distance); break;
	case FX_RADIAL: r = radial_blur(px, w, h, stride, p->zoom, p->amount, p->cx - (float)ox, p->cy - (float)oy); break;
	case FX_UNSHARP: r = unsharp(px, w, h, stride, p->amount, p->radius, p->threshold); break;
	case FX_SHARPEN:
	case FX_SHARPEN_MORE: r = sharpen(px, w, h, stride, p->kind == FX_SHARPEN_MORE); break;
	case FX_NOISE: add_noise(px, w, h, stride, ox, oy, p->amount, p->gaussian, p->mono, p->seed); break;
	case FX_MEDIAN: r = median(px, w, h, stride, p->radius); break;
	case FX_PIXELATE: pixelate(px, w, h, stride, ox, oy, p->cell); break;
	case FX_EMBOSS: r = emboss(px, w, h, stride, p->angle, p->distance, p->amount); break;
	case FX_FIND_EDGES: r = find_edges(px, w, h, stride); break;
	case FX_CLOUDS: clouds(px, w, h, stride, ox, oy, p->fg, p->bg, p->seed); break;
	default: break;
	}
	if (orig && !r)   /* (the selection: the filtered and the original mixed, premultiplied) */
		for (int y = 0; y < h; y++) {
			uint32_t *row = px + (size_t)y * (size_t)stride;
			const uint32_t *o = orig + (size_t)y * w;
			const uint8_t *s = sel + (size_t)y * (size_t)sel_stride;
			for (int x = 0; x < w; x++) {
				uint32_t k = s[x], v = 0;
				if (k == 255)
					continue;
				if (!k) {
					row[x] = o[x];
					continue;
				}
				for (int q = 0; q < 32; q += 8)
					v |= (((o[x] >> q & 255) * (255 - k) + (row[x] >> q & 255) * k + 127) / 255) << q;
				row[x] = v;
			}
		}
	free(orig);
	return r;
}

void fx_read(CompImage *ci, CompLayer *l, int x, int y, int w, int h, uint32_t *out, int stride)
{
	int W = comp_width(ci), H = comp_height(ci);
	for (int j = 0; j < h; j++) {
		int sy = clampi(y + j, 0, H - 1), ty = sy / TS;
		const uint32_t *trow;
		uint32_t *o = out + (size_t)j * (size_t)stride;
		for (int i = 0; i < w;) {
			int sx = clampi(x + i, 0, W - 1), n = 1;
			const uint32_t *t = comp_tile(ci, l, sx / TS, ty, 0);
			trow = t ? t + (sy % TS) * TS : NULL;
			if (x + i >= 0 && x + i < W)   /* (inside: the rest of this tile's row at once) */
				n = imin(w - i, imin(TS - sx % TS, W - sx));
			if (trow) {
				if (n == 1)
					o[i] = trow[sx % TS];
				else
					memcpy(o + i, trow + sx % TS, sizeof *o * (size_t)n);
			} else
				memset(o + i, 0, sizeof *o * (size_t)n);
			i += n;
		}
	}
}

/* where any tile is, in pixels (x0, y0, x1, y1): 0 when there's none */
static int content_box(CompImage *ci, CompLayer *l, int *b)
{
	int W = comp_width(ci), H = comp_height(ci);
	b[0] = b[1] = INT_MAX, b[2] = b[3] = INT_MIN;
	for (int ty = 0; ty * TS < H; ty++)
		for (int tx = 0; tx * TS < W; tx++)
			if (comp_tile(ci, l, tx, ty, 0)) {
				b[0] = imin(b[0], tx * TS), b[1] = imin(b[1], ty * TS);
				b[2] = imax(b[2], imin(W, (tx + 1) * TS)), b[3] = imax(b[3], imin(H, (ty + 1) * TS));
			}
	return b[2] > b[0];
}

/* b grown by m each way, within the picture */
static void grow(int *b, int m, int W, int H)
{
	b[0] = imax(0, b[0] - m), b[1] = imax(0, b[1] - m), b[2] = imin(W, b[2] + m), b[3] = imin(H, b[3] + m);
}

/* b brought in to where the selection has anything: 0 when it's nothing there */
static int sel_box(const uint8_t *sel, int W, int *b)
{
	int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
	for (int y = b[1]; y < b[3]; y++) {
		const uint8_t *s = sel + (size_t)y * (size_t)W;
		for (int x = b[0]; x < b[2]; x++)
			if (s[x]) {
				x0 = imin(x0, x), x1 = imax(x1, x + 1), y0 = imin(y0, y), y1 = y + 1;
			}
	}
	if (x1 <= x0)
		return 0;
	b[0] = x0, b[1] = y0, b[2] = x1, b[3] = y1;
	return 1;
}

/* b's part of buf (whose top left is the picture's bx, by) put in the layer's tiles: a tile made only where
   something shows, given back if it's left all transparent */
static int put_region(CompImage *ci, CompLayer *l, const uint32_t *buf, int bs, int bx, int by, const int *b)
{
	int W = comp_width(ci), ntx = (W + TS - 1) / TS;
	for (int ty = b[1] / TS; ty * TS < b[3]; ty++)
		for (int tx = b[0] / TS; tx * TS < b[2]; tx++) {
			int x0 = imax(tx * TS, b[0]), x1 = imin((tx + 1) * TS, b[2]), y0 = imax(ty * TS, b[1]), y1 = imin((ty + 1) * TS, b[3]);
			uint32_t *t = comp_tile(ci, l, tx, ty, 0);
			if (!t) {
				if (l->lock_alpha)
					continue;
				int any = 0;
				for (int y = y0; y < y1 && !any; y++)
					for (int x = x0; x < x1; x++)
						if (buf[(size_t)(y - by) * (size_t)bs + (size_t)(x - bx)]) {
							any = 1;
							break;
						}
				if (!any)
					continue;
				if (!(t = comp_tile(ci, l, tx, ty, 1)))
					return -1;
			}
			for (int y = y0; y < y1; y++) {
				const uint32_t *s = buf + (size_t)(y - by) * (size_t)bs + (size_t)(x0 - bx);
				uint32_t *d = t + (y % TS) * TS + x0 % TS;
				if (l->lock_alpha)
					for (int x = 0; x < x1 - x0; x++)
						d[x] = relock(s[x], d[x] >> 24);
				else
					memcpy(d, s, sizeof *d * (size_t)(x1 - x0));
			}
			uint32_t any = 0;
			for (int k = 0; k < TS * TS && !any; k++)
				any |= t[k];
			if (!any) {
				free(t);
				l->tiles[(size_t)ty * (size_t)ntx + (size_t)tx] = NULL;
			}
		}
	return 0;
}

int fx_filter(CompImage *ci, CompLayer *l, const FxParams *p, const uint8_t *sel)
{
	if (!ci || !l || !p || l->kind != CL_PIXELS || p->kind < 0 || p->kind >= FX_COUNT)
		return -1;
	int W = comp_width(ci), H = comp_height(ci), m = imin(fx_margin(p), imax(W, H)), ob[4] = {0, 0, W, H};
	/* (what may change: where the layer has something and as far as the filter reaches from it, or everywhere
	   for Clouds; within the selection. What's read: that, and as far again) */
	if (p->kind != FX_CLOUDS) {
		if (!content_box(ci, l, ob))
			return 0;
		grow(ob, m, W, H);
	}
	if (sel && !sel_box(sel, W, ob))
		return 0;
	int rb[4] = {ob[0], ob[1], ob[2], ob[3]};
	grow(rb, m, W, H);
	int rw = rb[2] - rb[0], rh = rb[3] - rb[1];
	uint32_t *buf = malloc(sizeof *buf * (size_t)rw * (size_t)rh);
	if (!buf)
		return -1;
	fx_read(ci, l, rb[0], rb[1], rw, rh, buf, rw);
	int r = fx_filter_buf(p, buf, rw, rh, rw, rb[0], rb[1], sel ? sel + (size_t)rb[1] * (size_t)W + (size_t)rb[0] : NULL, W);
	if (!r)
		r = put_region(ci, l, buf, rw, rb[0], rb[1], ob);
	free(buf);
	comp_damage(ci, ob[0], ob[1], ob[2] - ob[0], ob[3] - ob[1]);
	return r;
}

int fx_preview(CompImage *ci, CompLayer *l, const FxParams *p, int x, int y, int w, int h, uint32_t *out, int stride,
               const uint8_t *sel)
{
	if (!ci || !l || !p || !out || l->kind != CL_PIXELS || p->kind < 0 || p->kind >= FX_COUNT)
		return -1;
	int W = comp_width(ci), H = comp_height(ci), m = imin(fx_margin(p), imax(W, H));
	int ob[4] = {imax(x, 0), imax(y, 0), imin(x + w, W), imin(y + h, H)};
	if (ob[2] <= ob[0] || ob[3] <= ob[1])
		return 0;
	int rb[4] = {ob[0], ob[1], ob[2], ob[3]};
	grow(rb, m, W, H);
	int rw = rb[2] - rb[0], rh = rb[3] - rb[1];
	uint32_t *buf = malloc(sizeof *buf * (size_t)rw * (size_t)rh);
	if (!buf)
		return -1;
	fx_read(ci, l, rb[0], rb[1], rw, rh, buf, rw);
	int r = fx_filter_buf(p, buf, rw, rh, rw, rb[0], rb[1], sel ? sel + (size_t)rb[1] * (size_t)W + (size_t)rb[0] : NULL, W);
	if (!r)
		for (int yy = ob[1]; yy < ob[3]; yy++)
			for (int xx = ob[0]; xx < ob[2]; xx++) {
				uint32_t v = buf[(size_t)(yy - rb[1]) * (size_t)rw + (size_t)(xx - rb[0])];
				if (l->lock_alpha)
					v = relock(v, comp_get(ci, l, xx, yy) >> 24);
				out[(size_t)(yy - y) * (size_t)stride + (size_t)(xx - x)] = v;
			}
	free(buf);
	return r;
}

/* ---------- each by name ---------- */

int fx_gaussian(CompImage *ci, CompLayer *l, float radius, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_GAUSSIAN, .radius = radius}, sel);
}

int fx_gaussian_buf(uint32_t *px, int w, int h, int stride, float radius, const uint8_t *sel, int sel_stride)
{
	return fx_filter_buf(&(FxParams){.kind = FX_GAUSSIAN, .radius = radius}, px, w, h, stride, 0, 0, sel, sel_stride);
}

int fx_box_blur(CompImage *ci, CompLayer *l, int radius, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_BOX, .radius = (float)radius}, sel);
}

int fx_motion_blur(CompImage *ci, CompLayer *l, float angle, float distance, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_MOTION, .angle = angle, .distance = distance}, sel);
}

int fx_radial_blur(CompImage *ci, CompLayer *l, int zoom, float amount, float cx, float cy, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_RADIAL, .zoom = zoom, .amount = amount, .cx = cx, .cy = cy}, sel);
}

int fx_unsharp(CompImage *ci, CompLayer *l, float amount, float radius, int threshold, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_UNSHARP, .amount = amount, .radius = radius, .threshold = threshold},
	                 sel);
}

int fx_sharpen(CompImage *ci, CompLayer *l, int more, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = more ? FX_SHARPEN_MORE : FX_SHARPEN}, sel);
}

int fx_add_noise(CompImage *ci, CompLayer *l, float amount, int gaussian, int mono, uint32_t seed, const uint8_t *sel)
{
	return fx_filter(ci, l,
	                 &(FxParams){.kind = FX_NOISE, .amount = amount, .gaussian = gaussian, .mono = mono, .seed = seed},
	                 sel);
}

int fx_median(CompImage *ci, CompLayer *l, int radius, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_MEDIAN, .radius = (float)radius}, sel);
}

int fx_pixelate(CompImage *ci, CompLayer *l, int cell, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_PIXELATE, .cell = cell}, sel);
}

int fx_emboss(CompImage *ci, CompLayer *l, float angle, int height, float amount, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_EMBOSS, .angle = angle, .distance = (float)height, .amount = amount},
	                 sel);
}

int fx_find_edges(CompImage *ci, CompLayer *l, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_FIND_EDGES}, sel);
}

int fx_clouds(CompImage *ci, CompLayer *l, uint32_t fg, uint32_t bg, uint32_t seed, const uint8_t *sel)
{
	return fx_filter(ci, l, &(FxParams){.kind = FX_CLOUDS, .fg = fg, .bg = bg, .seed = seed}, sel);
}
