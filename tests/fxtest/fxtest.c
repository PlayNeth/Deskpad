/* fxtest: drives common/compfx.c for fxtest.py. Pictures are raw premultiplied 0xAARRGGBB, little-endian.
 *   fxtest filter buf|layer|preview FILTER in w h out sel|- key=value...
 *   fxtest adjust buf|layer KIND in w h out sel|- key=value...
 *   fxtest lut out OP key=value... [/ OP key=value...]...        (writes the 768-byte tables)
 *   fxtest lutapply in w h out sel|- OP key=value... [/ ...]
 *   fxtest time w h radius threads
 */
#define _GNU_SOURCE
#include "comp.h"
#include "compfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void *load(const char *path, size_t n)
{
	void *p = malloc(n ? n : 1);
	FILE *f = fopen(path, "rb");
	if (!p || !f || fread(p, 1, n, f) != n) {
		fprintf(stderr, "can't read %s\n", path);
		exit(2);
	}
	fclose(f);
	return p;
}

static void save(const char *path, const void *p, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(p, 1, n, f) != n) {
		fprintf(stderr, "can't write %s\n", path);
		exit(2);
	}
	fclose(f);
}

static const char *val(int argc, char **argv, const char *key)
{
	size_t k = strlen(key);
	for (int i = 0; i < argc; i++)
		if (!strncmp(argv[i], key, k) && argv[i][k] == '=')
			return argv[i] + k + 1;
	return NULL;
}

static float fv(int argc, char **argv, const char *key, float d)
{
	const char *v = val(argc, argv, key);
	return v ? strtof(v, NULL) : d;
}

static long iv(int argc, char **argv, const char *key, long d)
{
	const char *v = val(argc, argv, key);
	return v ? (long)strtoul(v, NULL, 0) : d;
}

static int ints(const char *s, int *out, int max)
{
	int n = 0;
	while (s && *s && n < max) {
		char *e;
		out[n++] = (int)strtol(s, &e, 0);
		s = *e == ',' ? e + 1 : e;
		if (e == s && *e != ',')
			break;
	}
	return n;
}

static const char *const filters[FX_COUNT] = {"gaussian", "box", "motion", "radial", "unsharp", "sharpen",
                                              "sharpenmore", "noise", "median", "pixelate", "emboss", "edges", "clouds"};
static const char *const adjusts[FA_COUNT] = {"huesat", "bw", "vibrance", "colorbalance", "photofilter", "gradmap",
                                              "threshold"};

static int lookup(const char *const *names, int n, const char *s)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(names[i], s))
			return i;
	fprintf(stderr, "unknown: %s\n", s);
	exit(2);
}

static CompImage *make_layer(const uint32_t *px, int w, int h, CompLayer **lp, int lock)
{
	CompImage *ci = comp_new(w, h);
	CompLayer *l = comp_insert(ci, 0, CL_PIXELS, "test");
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (px[(size_t)y * w + x])
				comp_tile(ci, l, x / COMP_TILE, y / COMP_TILE, 1)[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] =
				    px[(size_t)y * w + x];
	l->lock_alpha = lock;
	*lp = l;
	return ci;
}

static int count_tiles(CompImage *ci, CompLayer *l)
{
	int n = 0;
	for (int ty = 0; ty * COMP_TILE < comp_height(ci); ty++)
		for (int tx = 0; tx * COMP_TILE < comp_width(ci); tx++)
			n += comp_tile(ci, l, tx, ty, 0) != NULL;
	return n;
}

/* (invert and threshold: made here from the tables, nothing in the program needs them) */
static void through(uint8_t lut[3][256], int ch, const uint8_t f[256])
{
	for (int c = 0; c < 3; c++)
		for (int v = 0; v < 256 && ch & 1 << c; v++)
			lut[c][v] = f[lut[c][v]];
}

static void parse_lut(uint8_t lut[3][256], int argc, char **argv)
{
	fx_lut_identity(lut);
	for (int i = 0; i < argc;) {
		int j = i + 1;
		while (j < argc && strcmp(argv[j], "/"))
			j++;
		const char *op = argv[i];
		int n = j - i - 1;
		char **a = argv + i + 1;
		int ch = (int)iv(n, a, "ch", 7);
		if (!strcmp(op, "levels"))
			fx_lut_levels(lut, ch, (int)iv(n, a, "ib", 0), fv(n, a, "g", 1), (int)iv(n, a, "iw", 255),
			              (int)iv(n, a, "ob", 0), (int)iv(n, a, "ow", 255));
		else if (!strcmp(op, "curves")) {
			int xy[64], k = ints(val(n, a, "pts"), xy, 64);
			if (fx_lut_curves(lut, ch, xy, k / 2))
				fprintf(stderr, "curves refused\n"), exit(3);
		} else if (!strcmp(op, "bc"))
			fx_lut_brightness_contrast(lut, ch, (int)iv(n, a, "b", 0), (int)iv(n, a, "c", 0));
		else if (!strcmp(op, "exposure"))
			fx_lut_exposure(lut, ch, fv(n, a, "e", 0), fv(n, a, "o", 0), fv(n, a, "g", 1));
		else if (!strcmp(op, "invert"))
		{
			uint8_t f[256];
			for (int v = 0; v < 256; v++)
				f[v] = (uint8_t)(255 - v);
			through(lut, ch, f);
		}
		else if (!strcmp(op, "posterize"))
			fx_lut_posterize(lut, ch, (int)iv(n, a, "n", 4));
		else if (!strcmp(op, "threshold"))
		{
			uint8_t f[256];
			for (int v = 0; v < 256; v++)
				f[v] = v >= iv(n, a, "level", 128) ? 255 : 0;
			through(lut, ch, f);
		}
		else
			fprintf(stderr, "unknown lut op %s\n", op), exit(2);
		i = j + 1;
	}
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return 2;
	if (!strcmp(argv[1], "lut") && argc >= 3) {
		uint8_t lut[3][256];
		parse_lut(lut, argc - 3, argv + 3);
		save(argv[2], lut, sizeof lut);
		return 0;
	}
	if (!strcmp(argv[1], "time") && argc >= 6) {
		int w = atoi(argv[2]), h = atoi(argv[3]);
		float r = strtof(argv[4], NULL);
		fx_threads(atoi(argv[5]));
		uint32_t *px = malloc(sizeof *px * (size_t)w * h);
		for (size_t i = 0; i < (size_t)w * h; i++) {
			uint32_t v = (uint32_t)(i * 2654435761u);
			px[i] = 0xff000000u | (v & 0xffffff);
		}
		double t0 = now();
		fx_filter_buf(&(FxParams){.kind = FX_GAUSSIAN, .radius = r}, px, w, h, w, 0, 0, NULL, 0);
		double t1 = now();
		CompLayer *l;
		CompImage *ci = make_layer(px, w, h, &l, 0);
		double t2 = now();
		fx_filter(ci, l, &(FxParams){.kind = FX_GAUSSIAN, .radius = r}, NULL);
		double t3 = now();
		printf("%.3f %.3f\n", t1 - t0, t3 - t2);
		comp_free(ci);
		free(px);
		return 0;
	}
	if (argc < 9 && strcmp(argv[1], "lutapply"))
		return 2;
	if (!strcmp(argv[1], "lutapply")) {
		int w = atoi(argv[3]), h = atoi(argv[4]);
		uint32_t *px = load(argv[2], sizeof *px * (size_t)w * h);
		uint8_t *sel = strcmp(argv[6], "-") ? load(argv[6], (size_t)w * h) : NULL;
		uint8_t lut[3][256];
		parse_lut(lut, argc - 7, argv + 7);
		fx_lut_apply(lut, px, w, h, w, sel, w);
		save(argv[5], px, sizeof *px * (size_t)w * h);
		free(px);
		free(sel);
		return 0;
	}
	const char *mode = argv[2];
	int w = atoi(argv[5]), h = atoi(argv[6]), n = argc - 9;
	char **a = argv + 9;
	uint32_t *px = load(argv[4], sizeof *px * (size_t)w * h);
	uint8_t *sel = strcmp(argv[8], "-") ? load(argv[8], (size_t)w * h) : NULL;
	int lock = (int)iv(n, a, "lock", 0), r = 0;
	fx_threads((int)iv(n, a, "threads", 0));
	if (!strcmp(argv[1], "filter")) {
		FxParams p = {.kind = lookup(filters, FX_COUNT, argv[3])};
		p.radius = fv(n, a, "radius", 0), p.amount = fv(n, a, "amount", 0), p.angle = fv(n, a, "angle", 0);
		p.distance = fv(n, a, "distance", 0), p.threshold = (int)iv(n, a, "threshold", 0);
		p.cell = (int)iv(n, a, "cell", 0), p.gaussian = (int)iv(n, a, "gaussian", 0), p.mono = (int)iv(n, a, "mono", 0);
		p.zoom = (int)iv(n, a, "zoom", 0), p.cx = fv(n, a, "cx", 0), p.cy = fv(n, a, "cy", 0);
		p.fg = (uint32_t)iv(n, a, "fg", 0), p.bg = (uint32_t)iv(n, a, "bg", 0), p.seed = (uint32_t)iv(n, a, "seed", 0);
		if (!strcmp(mode, "buf")) {
			r = fx_filter_buf(&p, px, w, h, w, 0, 0, sel, w);
			save(argv[7], px, sizeof *px * (size_t)w * h);
		} else if (!strcmp(mode, "layer")) {
			CompLayer *l;
			CompImage *ci = make_layer(px, w, h, &l, lock);
			int before = count_tiles(ci, l);
			r = fx_filter(ci, l, &p, sel);
			printf("tiles %d %d\n", before, count_tiles(ci, l));
			fx_read(ci, l, 0, 0, w, h, px, w);
			save(argv[7], px, sizeof *px * (size_t)w * h);
			comp_free(ci);
		} else if (!strcmp(mode, "preview")) {
			int x = (int)iv(n, a, "px", 0), y = (int)iv(n, a, "py", 0), pw = (int)iv(n, a, "pw", w), ph = (int)iv(n, a, "ph", h);
			CompLayer *l;
			CompImage *ci = make_layer(px, w, h, &l, lock);
			uint32_t *out = calloc((size_t)pw * ph, sizeof *out);
			/* (a part, read with as much round it as the filter reaches: the same there as the whole) */
			int m = fx_margin(&p), big = w > h ? w : h, x0, y0, x1, y1;
			m = m > big ? big : m;
			x0 = x - m < 0 ? 0 : x - m, y0 = y - m < 0 ? 0 : y - m;
			x1 = x + pw + m > w ? w : x + pw + m, y1 = y + ph + m > h ? h : y + ph + m;
			int rw = x1 - x0, rh = y1 - y0;
			uint32_t *b = malloc(sizeof *b * (size_t)rw * rh), *was = malloc(sizeof *b * (size_t)rw * rh);
			fx_read(ci, l, x0, y0, rw, rh, b, rw);
			memcpy(was, b, sizeof *b * (size_t)rw * rh);
			r = fx_filter_buf(&p, b, rw, rh, rw, x0, y0, sel ? sel + (size_t)y0 * w + x0 : NULL, w);
			for (int j = 0; j < ph; j++)
				for (int i = 0; i < pw; i++)
					if (x + i >= 0 && y + j >= 0 && x + i < w && y + j < h) {
						size_t at = (size_t)(y + j - y0) * rw + (size_t)(x + i - x0);
						uint32_t v = b[at];
						if (lock) {   /* (its transparency kept) */
							uint32_t na = was[at] >> 24;
							v = na ? comp_premul((comp_unpremul(v) & 0xffffffu) | na << 24) : 0;
						}
						out[(size_t)j * pw + i] = v;
					}
			free(b), free(was);
			save(argv[7], out, sizeof *out * (size_t)pw * ph);
			free(out);
			comp_free(ci);
		} else
			return 2;
	} else if (!strcmp(argv[1], "adjust")) {
		FxAdjust ad;
		memset(&ad, 0, sizeof ad);
		ad.kind = lookup(adjusts, FA_COUNT, argv[3]);
		FxStop stops[16];
		switch (ad.kind) {
		case FA_HUE_SAT:
			ad.hs.hue = (int)fv(n, a, "hue", 0), ad.hs.sat = (int)fv(n, a, "sat", 0);
			ad.hs.light = (int)fv(n, a, "light", 0), ad.hs.colorize = (int)iv(n, a, "colorize", 0);
			break;
		case FA_BLACK_WHITE: {
			int d[6] = {40, 60, 40, 60, 20, 80};
			if (val(n, a, "w"))
				ints(val(n, a, "w"), d, 6);
			memcpy(ad.bw.w, d, sizeof d);
			break;
		}
		case FA_VIBRANCE: ad.vib.vibrance = (int)fv(n, a, "vib", 0), ad.vib.sat = (int)fv(n, a, "vsat", 0); break;
		case FA_COLOR_BALANCE:
			ints(val(n, a, "cr"), ad.cb.cr, 3), ints(val(n, a, "mg"), ad.cb.mg, 3), ints(val(n, a, "yb"), ad.cb.yb, 3);
			ad.cb.preserve = (int)iv(n, a, "preserve", 0);
			break;
		case FA_PHOTO_FILTER:
			ad.pf.rgb = (uint32_t)iv(n, a, "rgb", 0xec8a00), ad.pf.density = (int)iv(n, a, "density", 25);
			ad.pf.preserve = (int)iv(n, a, "preserve", 0);
			break;
		case FA_GRADIENT_MAP: {
			const char *s = val(n, a, "stops");
			int k = 0;
			while (s && *s && k < 16) {
				char *e;
				stops[k].pos = strtof(s, &e);
				stops[k].rgb = (uint32_t)strtoul(e + 1, &e, 0);
				k++;
				s = *e == ',' ? e + 1 : e;
			}
			ad.gm.stops = stops, ad.gm.n = k, ad.gm.reverse = (int)iv(n, a, "reverse", 0);
			break;
		}
		case FA_THRESHOLD: ad.th.level = (int)iv(n, a, "level", 128); break;
		default: break;
		}
		if (!strcmp(mode, "buf"))
			r = fx_adjust_buf(&ad, px, w, h, w, sel, w);
		else {
			CompLayer *l;
			CompImage *ci = make_layer(px, w, h, &l, lock);
			r = fx_adjust(ci, l, &ad, sel);
			fx_read(ci, l, 0, 0, w, h, px, w);
			comp_free(ci);
		}
		save(argv[7], px, sizeof *px * (size_t)w * h);
	} else
		return 2;
	free(px);
	free(sel);
	if (r) {
		fprintf(stderr, "returned %d\n", r);
		return 1;
	}
	return 0;
}
