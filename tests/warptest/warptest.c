/* common/warp.c checked: what must come out exactly as it was, against a slow and plain version of the same sums, and
   on odd sizes and matrices (under the sanitizers). Prints problems only. */
#include "warp.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned seed = 1;
static unsigned rnd(void) { return seed = seed * 1103515245u + 12345u, seed >> 8; }
static double frnd(double a, double b) { return a + (b - a) * (rnd() % 100001) / 100000; }

static uint32_t *noise(int w, int h, int clear)   /* (premultiplied; clear: some of it see-through) */
{
	uint32_t *p = malloc(4u * (size_t)w * (size_t)h);
	for (int i = 0; i < w * h; i++) {
		uint32_t a = clear ? rnd() % 256 : 255;
		p[i] = a << 24 | (rnd() % (a + 1)) << 16 | (rnd() % (a + 1)) << 8 | rnd() % (a + 1);
	}
	return p;
}

static int far_off(uint32_t a, uint32_t b)
{
	int d = 0;
	for (int s = 0; s < 32; s += 8) {
		int e = abs((int)(a >> s & 255) - (int)(b >> s & 255));
		d = e > d ? e : d;
	}
	return d;
}

/* moved by whole pixels, turned by quarters, mirrored: the very same pixels */
static void same(void)
{
	static const double lin[8][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}, {-1, 0, 0, 1}, {1, 0, 0, -1}, {0, 1, 1, 0}, {0, -1, -1, 0}};
	for (int n = 0; n < 200; n++) {
		int w = 1 + (int)(rnd() % 40), h = 1 + (int)(rnd() % 40), best = n & 1, bad = 0;
		const double *l = lin[n % 8];
		uint32_t *s = noise(w, h, 1), out[100 * 100];
		double m[9] = {l[0], l[1], l[2], l[3], 50, 50, 0, 0, 1};
		warp_draw(s, w, h, m, 0, 0, 100, 100, out, 100, best);
		int seen = 0;
		for (int y = 0; y < 100; y++)
			for (int x = 0; x < 100; x++) {
				double u = l[0] * (x - 49.5) + l[1] * (y - 49.5), v = l[2] * (x - 49.5) + l[3] * (y - 49.5);
				int in = u > 0 && v > 0 && u < w && v < h;
				seen += in;
				bad += out[y * 100 + x] != (in ? s[(int)v * w + (int)u] : 0);
			}
		if (bad || seen != w * h)
			printf("the same picture (way %d, %dx%d, best %d): %d pixels aren't\n", n % 8, w, h, best, bad);
		free(s);
	}
}

/* made a whole number of times smaller: each pixel the average of what it covers */
static void smaller(void)
{
	for (int k = 2; k < 6; k++) {
		int w = 12 * k, h = 9 * k, bad = 0;
		uint32_t *s = noise(w, h, 1), out[12 * 9];
		warp_draw(s, w, h, (double[9]){1.0 / k, 0, 0, 1.0 / k, 0, 0, 0, 0, 1}, 0, 0, 12, 9, out, 12, 0);
		for (int y = 0; y < 9; y++)
			for (int x = 0; x < 12; x++) {
				uint32_t want = 0;
				for (int c = 0; c < 32; c += 8) {
					int sum = 0;
					for (int i = 0; i < k * k; i++)
						sum += (int)(s[(y * k + i / k) * w + x * k + i % k] >> c & 255);
					want |= (uint32_t)((sum + k * k / 2) / (k * k)) << c;
				}
				bad += far_off(want, out[y * 12 + x]) > 1;
			}
		if (bad)
			printf("%d times smaller: %d pixels aren't the average\n", k, bad);
		free(s);
	}
}

/* turned, larger: each pixel within the picture as the plain sums between its four nearest have it */
static void plain(void)
{
	for (int n = 0; n < 60; n++) {
		int w = 5 + (int)(rnd() % 40), h = 5 + (int)(rnd() % 40), bad = 0;
		double a = frnd(0, 6.28), sx = frnd(1, 3), sy = frnd(1, 3), inv[9];
		double m[9] = {cos(a) * sx, sin(a) * sx, -sin(a) * sy, cos(a) * sy, 100 + frnd(0, 1), 100 + frnd(0, 1), 0, 0, 1};
		uint32_t *s = noise(w, h, 1), *out = malloc(200 * 200 * 4);
		warp_draw(s, w, h, m, 0, 0, 200, 200, out, 200, 0);
		warp_invert(m, inv);
		for (int y = 0; y < 200; y++)
			for (int x = 0; x < 200; x++) {
				double u, v;
				warp_point(inv, x + 0.5, y + 0.5, &u, &v);
				if (u < 1 || v < 1 || u > w - 1 || v > h - 1) {
					if ((u < -1 || v < -1 || u > w + 1 || v > h + 1) && out[y * 200 + x])
						bad++;
					continue;
				}
				int iu = (int)floor(u - 0.5), iv = (int)floor(v - 0.5);
				double fu = u - 0.5 - iu, fv = v - 0.5 - iv;
				uint32_t want = 0;
				iu = iu > w - 2 ? w - 2 : iu, iv = iv > h - 2 ? h - 2 : iv;
				for (int c = 0; c < 32; c += 8) {
#define P(i, j) (double)(s[(iv + (j)) * w + iu + (i)] >> c & 255)
					double t = (P(0, 0) * (1 - fu) + P(1, 0) * fu) * (1 - fv) + (P(0, 1) * (1 - fu) + P(1, 1) * fu) * fv;
					want |= (uint32_t)(t + 0.5) << c;
				}
				bad += far_off(want, out[y * 200 + x]) > 2;
			}
		if (bad)
			printf("turned by %.2f, %.2f x %.2f as large: %d pixels are off\n", a, sx, sy, bad);
		free(s), free(out);
	}
}

/* one colour stays that colour, never more than its alpha, whatever's done to it; and as much of it as its area says */
static void whole(void)
{
	for (int n = 0; n < 120; n++) {
		int w = 1 + (int)(rnd() % 60), h = 1 + (int)(rnd() % 60), bad = 0;
		double m[9] = {frnd(-3, 3), frnd(-3, 3), frnd(-3, 3), frnd(-3, 3), 0, 0, 0, 0, 1}, area = 0;
		int x0, y0, x1, y1;
		uint32_t *s = malloc(4u * (size_t)(w * h));
		for (int i = 0; i < w * h; i++)
			s[i] = 0xffc08040;
		warp_bounds(m, w, h, &x0, &y0, &x1, &y1);
		int ow = x1 - x0, oh = y1 - y0;
		uint32_t *out = malloc(4u * (size_t)ow * (size_t)oh);
		warp_draw(s, w, h, m, x0, y0, ow, oh, out, ow, n & 1);
		for (int i = 0; i < ow * oh; i++) {
			uint32_t p = out[i], al = p >> 24;
			area += al / 255.0;
			bad += (p >> 16 & 255) > al || (p >> 8 & 255) > al || (p & 255) > al || (al == 255 && p != 0xffc08040);
		}
		double want = fabs(m[0] * m[3] - m[1] * m[2]) * w * h, edge = (hypot(m[0], m[1]) * w + hypot(m[2], m[3]) * h) * 0.12 + 3;
		if (bad || fabs(area - want) > edge)
			printf("one colour (%dx%d by %.2f %.2f %.2f %.2f): %d pixels wrong, %.0f of it, not %.0f\n", w, h, m[0], m[1], m[2], m[3], bad, area, want);
		free(s), free(out);
	}
}

/* in perspective: its corners go where they're told, the way back leads back, and it's all there: a picture of one colour by
   its area, others as they are between the four nearest where it's not made smaller, and where it is, as the average of
   what's there */
static void slanted(void)
{
	for (int n = 0; n < 150; n++) {
		int w = 20 + (int)(rnd() % 60), h = 20 + (int)(rnd() % 60), bad = 0, x0, y0, x1, y1;
		double big = n % 3 ? 3 : 0.4, m[9], inv[9], area = 0, want = 0, edge = 3, x[4], y[4];
		for (int i = 0; i < 4; i++) {
			x[i] = 20 + ((i == 1 || i == 2) ? w * big : 0) + frnd(-0.25, 0.25) * w * big;
			y[i] = 20 + (i > 1 ? h * big : 0) + frnd(-0.25, 0.25) * h * big;
		}
		if (!warp_corners(w, h, x, y, m) || !warp_invert(m, inv)) {
			printf("in perspective: a box with four fair corners isn't taken\n");
			continue;
		}
		for (int i = 0; i < 4; i++) {
			double a, b, u, v, bx = i == 1 || i == 2 ? w : 0, by = i > 1 ? h : 0;
			if (!warp_point(m, bx, by, &a, &b) || hypot(a - x[i], b - y[i]) > 1e-6 || !warp_point(inv, a, b, &u, &v) || hypot(u - bx, v - by) > 1e-6)
				printf("in perspective: a corner isn't where it's put\n");
			want += (x[i] * y[(i + 1) % 4] - x[(i + 1) % 4] * y[i]) / 2, edge += 0.08 * hypot(x[i] - x[(i + 1) % 4], y[i] - y[(i + 1) % 4]);
		}
		warp_bounds(m, w, h, &x0, &y0, &x1, &y1);
		int ow = x1 - x0, oh = y1 - y0;
		uint32_t *out = malloc(4u * (size_t)ow * (size_t)oh), *s = malloc(4u * (size_t)(w * h));
		for (int i = 0; i < w * h; i++)
			s[i] = 0xffc08040;
		warp_draw(s, w, h, m, x0, y0, ow, oh, out, ow, n & 1);
		for (int i = 0; i < ow * oh; i++) {
			area += (out[i] >> 24) / 255.0;
			bad += out[i] >> 24 == 255 && out[i] != 0xffc08040;
		}
		if (bad || fabs(area - want) > edge)
			printf("in perspective, one colour: %d pixels wrong, %.1f of it, not %.1f\n", bad, area, want);
		/* (a smooth picture: u and v themselves, seen) */
		for (int i = 0; i < w * h; i++)
			s[i] = 0xff000000u | (uint32_t)(i % w * 3) << 16 | (uint32_t)(i / w * 3) << 8;
		warp_draw(s, w, h, m, x0, y0, ow, oh, out, ow, n & 1);
		bad = 0;
		for (int i = 0; i < ow * oh; i++) {
			double u, v;
			if (out[i] >> 24 != 255 || !warp_point(inv, x0 + i % ow + 0.5, y0 + i / ow + 0.5, &u, &v))
				continue;
			double r = (fmin(fmax(u, 0.5), w - 0.5) - 0.5) * 3, g = (fmin(fmax(v, 0.5), h - 0.5) - 0.5) * 3, near = big < 1 ? 6 : 2.5;
			bad += fabs((out[i] >> 16 & 255) - r) > near || fabs((out[i] >> 8 & 255) - g) > near;
		}
		if (bad)
			printf("in perspective, %.1f as large: %d pixels aren't from where they should be\n", big, bad);
		free(s), free(out);
	}
	/* (black and white lines going far away: gray there, never one or the other) */
	int w = 400, h = 400, bad = 0;
	uint32_t *s = malloc(4u * (size_t)(w * h)), *out = malloc(4u * 400 * 200);
	double m[9];
	for (int i = 0; i < w * h; i++)
		s[i] = i / w & 1 ? 0xffffffff : 0xff000000;
	warp_corners(w, h, (double[4]){190, 210, 400, 0}, (double[4]){0, 0, 200, 200}, m);
	warp_draw(s, w, h, m, 0, 0, 400, 200, out, 400, 1);
	for (int y = 2; y < 20; y++)
		bad += abs((int)(out[y * 400 + 200] & 255) - 128) > 30;
	if (bad)
		printf("in perspective, far away: %d rows of 18 aren't gray\n", bad);
	/* (corners that can't be: one past the line between those beside it, all on a line, turned inside out) */
	static const double no[4][8] = {{0, 100, 20, 0, 0, 0, 20, 100}, {0, 1, 2, 3, 0, 1, 2, 3}, {0, 100, 0, 100, 0, 0, 100, 100}, {5, 5, 5, 5, 5, 5, 5, 5}};
	for (int i = 0; i < 4; i++)
		if (warp_corners(10, 10, no[i], no[i] + 4, m))
			printf("corners that can't be (%d) are taken\n", i);
	free(s), free(out);
}

/* anything asked of it: flat, tiny, huge, off the part that's drawn */
static void odd(void)
{
	static const double v[] = {0, 1, -1, 1e-9, 1e-3, 0.4999, 77.7, 1e6, -1e7, 1e12};
	for (int n = 0; n < 3000; n++) {
		int w = 1 + (int)(rnd() % 9), h = 1 + (int)(rnd() % 9), x0, y0, x1, y1;
		double m[9] = {[8] = 1};
		for (int i = 0; i < (n % 3 ? 9 : 6); i++)
			m[i] = v[rnd() % 10];
		uint32_t *s = noise(w, h, 1), out[16 * 16];
		warp_bounds(m, w, h, &x0, &y0, &x1, &y1);
		warp_draw(s, w, h, m, (int)(rnd() % 9) - 4, (int)(rnd() % 9) - 4, 16, 16, out, 16, n & 1);
		free(s);
	}
	/* (in threads: the same as alone, row for row) */
	int w = 700, h = 500;
	double m[2][9] = {{0.9, 0.35, -0.3, 1.1, 60, -20, 0, 0, 1}, {0.9, 0.35, -0.3, 1.1, 60, -20, 0.0003, 0.0011, 1}};
	uint32_t *s = noise(w, h, 0), *all = malloc(4u * 800 * 700), *row = malloc(4u * 800);
	for (int i = 0; i < 2; i++) {
		int bad = 0;
		warp_draw(s, w, h, m[i], 0, 0, 800, 700, all, 800, 1);
		for (int y = 0; y < 700; y += 7) {
			warp_draw(s, w, h, m[i], 0, y, 800, 1, row, 800, 1);
			bad += memcmp(row, all + (size_t)y * 800, 4 * 800) != 0;
		}
		if (bad)
			printf("%d rows made by threads aren't as they'd be alone (%s)\n", bad, i ? "in perspective" : "turned");
	}
	free(s), free(all), free(row);
}

int main(void)
{
	same();
	smaller();
	plain();
	whole();
	slanted();
	odd();
	return 0;
}
