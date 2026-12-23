/* common/psd.c checked (psdtest.sh drives it):
 *   psdtest roundtrip DIR    a picture of many layers (every blend mode, opacity, fill, hidden, clipped, masks,
 *                            partial cover, an adjustment layer) saved to DIR/rt.psd and read back: compared exactly.
 *                            What psd-tools should find is written beside it (rt.txt, rt.flat, rt.L<i>, rt.M<i>).
 *   psdtest load FILE OUT    FILE read; OUT.txt (its layers), OUT.flat and OUT.L<i>/OUT.M<i> (raw RGBA / masks)
 *   psdtest fuzz FILE N SEED N damaged copies of FILE (cut short, bytes changed, lengths made odd) read: must fail or
 *                            succeed, never crash (ASan watching)
 *   psdtest bad              files that aren't: refused with a message
 * Prints problems; exit 0 when none. */
#include "comp.h"
#include "psd.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int problems;
#define FAIL(...) (problems++, printf(__VA_ARGS__), putchar('\n'))

static uint32_t rs = 2463534242u;
static uint32_t rnd(void)
{
	rs ^= rs << 13, rs ^= rs >> 17, rs ^= rs << 5;
	return rs;
}

static int mask_at(CompImage *ci, const CompLayer *l, int x, int y)
{
	if (!l->mask)
		return 255;
	int tx = (comp_width(ci) + COMP_TILE - 1) / COMP_TILE;
	const uint8_t *t = l->mask[(y / COMP_TILE) * tx + x / COMP_TILE];
	return t ? t[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] : l->mask_default;
}

static void set_mask(CompImage *ci, CompLayer *l, int x, int y, int v)
{
	int tx = (comp_width(ci) + COMP_TILE - 1) / COMP_TILE, ty = (comp_height(ci) + COMP_TILE - 1) / COMP_TILE;
	if (!l->mask)
		l->mask = calloc((size_t)tx * ty, sizeof *l->mask);
	uint8_t **t = &l->mask[(y / COMP_TILE) * tx + x / COMP_TILE];
	if (!*t) {
		*t = malloc(COMP_TILE * COMP_TILE);
		memset(*t, l->mask_default, COMP_TILE * COMP_TILE);
	}
	(*t)[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = (uint8_t)v;
}

/* the layer as plain RGBA bytes over the canvas, its mask as bytes */
static void dump(CompImage *ci, const char *prefix)
{
	int w = comp_width(ci), h = comp_height(ci);
	char p[4096];
	snprintf(p, sizeof p, "%s.txt", prefix);
	FILE *f = fopen(p, "w");
	fprintf(f, "%d %d %d\n", w, h, comp_count(ci));
	uint32_t *px = malloc(sizeof *px * w * h);
	uint8_t *b = malloc((size_t)w * h * 4);
	for (int i = 0; i < comp_count(ci); i++) {
		CompLayer *l = comp_layer(ci, i);
		fprintf(f, "%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", l->kind == CL_ADJUST ? "adjust" : "pixels", l->name,
		        l->blend, l->opacity, l->fill, l->visible, l->clip, l->mask != NULL, l->mask_default, l->mask_on, l->lock_alpha);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				uint32_t v = comp_get(ci, l, x, y), a = v >> 24;
				uint8_t *o = b + ((size_t)y * w + x) * 4;
				o[3] = (uint8_t)a;
				for (int c = 0; c < 3; c++) {
					uint32_t cv = v >> (16 - 8 * c) & 255;
					o[c] = (uint8_t)(a ? (cv * 255 + a / 2) / a : 0);
				}
			}
		snprintf(p, sizeof p, "%s.L%d", prefix, i);
		FILE *g = fopen(p, "wb");
		fwrite(b, 4, (size_t)w * h, g);
		fclose(g);
		if (l->mask) {
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					b[(size_t)y * w + x] = (uint8_t)mask_at(ci, l, x, y);
			snprintf(p, sizeof p, "%s.M%d", prefix, i);
			g = fopen(p, "wb");
			fwrite(b, 1, (size_t)w * h, g);
			fclose(g);
		}
	}
	fclose(f);
	comp_flatten(ci, 0, 0, w, h, px, w, -1);
	for (int i = 0; i < w * h; i++)
		b[i * 4] = px[i] >> 16 & 255, b[i * 4 + 1] = px[i] >> 8 & 255, b[i * 4 + 2] = px[i] & 255, b[i * 4 + 3] = px[i] >> 24;
	snprintf(p, sizeof p, "%s.flat", prefix);
	FILE *g = fopen(p, "wb");
	fwrite(b, 4, (size_t)w * h, g);
	fclose(g);
	free(px);
	free(b);
}

static CompImage *make(void)
{
	int W = 150, H = 100;
	CompImage *ci = comp_new(W, H);
	uint32_t *px = malloc(sizeof *px * W * H);
	/* the background: opaque, a gradient */
	CompLayer *l = comp_insert(ci, -1, CL_PIXELS, "Background");
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			px[y * W + x] = 0xff000000u | (uint32_t)(x * 255 / W) << 16 | (uint32_t)(y * 255 / H) << 8 | 0x40;
	comp_put(ci, l, px, W, H, W, 0, 0);
	/* one small layer in each blend mode, alpha varied, some holes */
	for (int m = 0; m < CB_COUNT; m++) {
		char name[64];
		snprintf(name, sizeof name, "%s mode", comp_blend_name((CompBlend)m));
		l = comp_insert(ci, -1, CL_PIXELS, name);
		l->blend = (CompBlend)m;
		l->opacity = 255 - m * 7;
		l->fill = 255 - m * 3;
		int x0 = (m % 9) * 16 + 1, y0 = (m / 9) * 20 + 3, w = 13 + m % 3, h = 11;
		for (int i = 0; i < w * h; i++) {
			uint32_t a = (i % 7 == 3) ? 0 : 40 + rnd() % 216;
			px[i] = a << 24 | (rnd() & 0xffffff);
		}
		comp_put(ci, l, px, w, h, w, x0, y0);
	}
	/* partial cover over a tile edge, multiply, hidden */
	l = comp_insert(ci, -1, CL_PIXELS, "Hidden über layer");
	l->visible = 0;
	l->blend = CB_SCREEN;
	for (int i = 0; i < 70 * 40; i++)
		px[i] = (uint32_t)(i % 256) << 24 | 0x00ff8800u;
	comp_put(ci, l, px, 70, 40, 70, 40, 50);
	/* the layer under a clipped one, then the clipped one */
	l = comp_insert(ci, -1, CL_PIXELS, "Clip base");
	for (int i = 0; i < 60 * 30; i++)
		px[i] = (i % 60 < 30 ? 0xff000000u : 0x80000000u) | 0x2040c0;
	comp_put(ci, l, px, 60, 30, 60, 85, 65);
	l = comp_insert(ci, -1, CL_PIXELS, "Clipped overlay");
	l->clip = 1, l->blend = CB_OVERLAY, l->fill = 128, l->lock_alpha = 1;
	for (int i = 0; i < 150 * 40; i++)
		px[i] = 0xff000000u | (uint32_t)(rnd() & 0xffffff);
	comp_put(ci, l, px, 150, 40, 150, 0, 60);
	/* an adjustment layer (not written as one; in the composite) */
	l = comp_insert(ci, -1, CL_ADJUST, "Invert");
	for (int c = 0; c < 3; c++)
		for (int v = 0; v < 256; v++)
			l->lut[c][v] = (uint8_t)(255 - v);
	l->opacity = 100;
	/* masked: hides all but a gradient patch, which runs to the canvas's corner */
	l = comp_insert(ci, -1, CL_PIXELS, "Masked 😀 layer");
	l->mask_default = 0, l->mask_on = 1;
	for (int i = 0; i < 150 * 100; i++)
		px[i] = 0xc0000000u | (uint32_t)(i * 7 & 0xffffff);
	comp_put(ci, l, px, 150, 100, 150, 0, 0);
	for (int y = 30; y < 100; y++)
		for (int x = 100; x < 150; x++)
			set_mask(ci, l, x, y, (x * 5 + y) & 255);
	/* a mask turned off, mostly showing; difference */
	l = comp_insert(ci, -1, CL_PIXELS, "Mask off");
	l->mask_default = 255, l->mask_on = 0, l->blend = CB_DIFFERENCE, l->opacity = 77;
	for (int i = 0; i < 20 * 20; i++)
		px[i] = 0xff00ff00u;
	comp_put(ci, l, px, 20, 20, 20, 5, 5);
	for (int y = 0; y < 10; y++)
		for (int x = 0; x < 10; x++)
			set_mask(ci, l, x + 70, y + 2, 0);
	/* a mask all at its default, and an empty layer */
	l = comp_insert(ci, -1, CL_PIXELS, "Mask all default");
	l->mask_default = 255, l->mask_on = 1;
	set_mask(ci, l, 3, 3, 255);
	px[0] = 0xff123456u;
	comp_put(ci, l, px, 1, 1, 1, 149, 99);
	comp_insert(ci, -1, CL_PIXELS, "");
	comp_insert(ci, -1, CL_PIXELS, "A name that is long enough to need many bytes in it, more than sixty-four of them for sure");
	free(px);
	comp_damage_all(ci);
	return ci;
}

static void compare(CompImage *a, CompImage *b)
{
	int W = comp_width(a), H = comp_height(a);
	if (comp_width(b) != W || comp_height(b) != H) {
		FAIL("roundtrip: size %dx%d came back %dx%d", W, H, comp_width(b), comp_height(b));
		return;
	}
	int j = 0;
	for (int i = 0; i < comp_count(a); i++) {
		CompLayer *x = comp_layer(a, i);
		if (x->kind != CL_PIXELS)
			continue;
		CompLayer *y = comp_layer(b, j++);
		if (!y) {
			FAIL("roundtrip: layer %d (%s) missing", i, x->name);
			return;
		}
		if (strcmp(x->name, y->name) || x->kind != y->kind || x->visible != y->visible || x->opacity != y->opacity ||
		    x->fill != y->fill || x->blend != y->blend || x->clip != y->clip || x->lock_alpha != y->lock_alpha ||
		    !x->mask != !y->mask || (x->mask && (x->mask_default != y->mask_default || !x->mask_on != !y->mask_on)))
			FAIL("roundtrip: layer %d settings differ: '%s'/'%s' vis %d/%d op %d/%d fill %d/%d blend %d/%d clip %d/%d "
			     "lock %d/%d mask %d/%d def %d/%d on %d/%d", i, x->name, y->name, x->visible, y->visible, x->opacity,
			     y->opacity, x->fill, y->fill, x->blend, y->blend, x->clip, y->clip, x->lock_alpha, y->lock_alpha,
			     !!x->mask, !!y->mask, x->mask_default, y->mask_default, x->mask_on, y->mask_on);
		int bad = 0;
		for (int yy = 0; yy < H && bad < 3; yy++)
			for (int xx = 0; xx < W && bad < 3; xx++) {
				uint32_t p = comp_get(a, x, xx, yy), q = comp_get(b, y, xx, yy);
				if (p != q)
					FAIL("roundtrip: layer %d (%s) pixel %d,%d %08x came back %08x", i, x->name, xx, yy, p, q), bad++;
				if (x->mask && mask_at(a, x, xx, yy) != mask_at(b, y, xx, yy))
					FAIL("roundtrip: layer %d mask %d,%d %d came back %d", i, xx, yy, mask_at(a, x, xx, yy),
					     mask_at(b, y, xx, yy)), bad++;
			}
	}
	if (j != comp_count(b))
		FAIL("roundtrip: %d pixel layers saved, %d read back", j, comp_count(b));
}

static int roundtrip(const char *dir)
{
	CompImage *ci = make();
	char p[4096], err[256] = "";
	snprintf(p, sizeof p, "%s/rt.psd", dir);
	if (psd_save(p, ci, err, sizeof err) < 0) {
		FAIL("roundtrip: psd_save: %s", err);
		return 1;
	}
	CompImage *back = psd_load(p, err, sizeof err);
	if (!back) {
		FAIL("roundtrip: psd_load: %s", err);
		return 1;
	}
	compare(ci, back);
	/* what psd-tools should see: the saved layers, the composite of the original */
	snprintf(p, sizeof p, "%s/rt", dir);
	dump(ci, p);
	/* saved again from what was read, read and saved once more: the same bytes */
	snprintf(p, sizeof p, "%s/rt2.psd", dir);
	if (psd_save(p, back, err, sizeof err) < 0)
		FAIL("roundtrip: second psd_save: %s", err);
	CompImage *again = psd_load(p, err, sizeof err);
	snprintf(p, sizeof p, "%s/rt3.psd", dir);
	if (!again || psd_save(p, again, err, sizeof err) < 0)
		FAIL("roundtrip: third save: %s", err);
	comp_free(again);
	/* a picture with no layers: just the composite, read back as one */
	CompImage *empty = comp_new(70, 66);
	snprintf(p, sizeof p, "%s/empty.psd", dir);
	if (psd_save(p, empty, err, sizeof err) < 0)
		FAIL("roundtrip: empty psd_save: %s", err);
	else {
		CompImage *e2 = psd_load(p, err, sizeof err);
		if (!e2 || comp_count(e2) != 1 || comp_width(e2) != 70)
			FAIL("roundtrip: empty picture read back wrong (%s)", e2 ? "layers" : err);
		comp_free(e2);
	}
	comp_free(empty);
	comp_free(ci);
	comp_free(back);
	return 0;
}

static int load(const char *file, const char *out)
{
	char err[256] = "";
	CompImage *ci = psd_load(file, err, sizeof err);
	if (!ci) {
		FAIL("load %s: %s", file, err);
		return 1;
	}
	dump(ci, out);
	comp_free(ci);
	return 0;
}

static int fuzz(const char *file, int n, unsigned seed)
{
	FILE *f = fopen(file, "rb");
	if (!f) {
		FAIL("fuzz: can't read %s", file);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *orig = malloc((size_t)len), *b = malloc((size_t)len + 16);
	if (fread(orig, 1, (size_t)len, f) != (size_t)len)
		FAIL("fuzz: short read");
	fclose(f);
	rs = seed ? seed : 1;
	char tmp[64];
	snprintf(tmp, sizeof tmp, "/tmp/psdfuzz-%d.psd", (int)getpid());
	int loaded = 0;
	for (int it = 0; it < n; it++) {
		memcpy(b, orig, (size_t)len);
		size_t bl = (size_t)len;
		int kind = (int)(rnd() % 5);
		/* (most changes early on, where the lengths are) */
		size_t span = rnd() % 3 ? (bl < 4096 ? bl : 4096) : bl;
		if (kind == 0)
			bl = rnd() % bl;
		else if (kind == 1)
			for (int k = 1 + (int)(rnd() % 8); k > 0; k--)
				b[rnd() % span] ^= (uint8_t)(1u << (rnd() % 8));
		else if (kind == 2)
			for (int k = 1 + (int)(rnd() % 4); k > 0; k--)
				b[rnd() % span] = (uint8_t)rnd();
		else if (kind == 3 && span > 4) {   /* (a 32-bit field made large, small or negative) */
			size_t at = rnd() % (span - 4);
			uint32_t v = rnd() % 4 == 0 ? 0xffffffffu : rnd() % 3 == 0 ? 0x7fffffffu : rnd() % 2 ? rnd() % 70000 : 0;
			b[at] = (uint8_t)(v >> 24), b[at + 1] = (uint8_t)(v >> 16), b[at + 2] = (uint8_t)(v >> 8), b[at + 3] = (uint8_t)v;
		} else {   /* (anywhere: cut, and a byte changed) */
			bl = bl / 2 + rnd() % (bl / 2 + 1);
			if (bl)
				b[rnd() % bl] = (uint8_t)rnd();
		}
		f = fopen(tmp, "wb");
		fwrite(b, 1, bl, f);
		fclose(f);
		char err[256] = "";
		CompImage *ci = psd_load(tmp, err, sizeof err);
		if (ci) {
			loaded++;
			uint32_t px[64];
			comp_render(ci, 0, 0, 8, 8, px, 8);   /* (what was read is usable) */
			comp_free(ci);
		} else if (!err[0])
			FAIL("fuzz: %s copy %d refused with no message", file, it);
	}
	unlink(tmp);
	free(orig);
	free(b);
	fprintf(stderr, "fuzz %s: %d of %d copies still read\n", file, loaded, n);
	return 0;
}

static void bad(void)
{
	char err[256];
	const char *paths[] = {"/nonexistent/x.psd", "/tmp", "/dev/null"};
	for (int i = 0; i < 3; i++) {
		err[0] = 0;
		CompImage *ci = psd_load(paths[i], err, sizeof err);
		if (ci || !err[0])
			FAIL("bad: %s not refused properly", paths[i]);
		comp_free(ci);
	}
	/* headers that are refused, each with its reason */
	static const struct {
		uint16_t ver, ch;
		uint32_t h, w;
		uint16_t depth, mode;
	} hd[] = {{2, 3, 10, 10, 8, 3}, {1, 3, 30001, 10, 8, 3}, {1, 4, 10, 10, 8, 4}, {1, 3, 10, 10, 32, 3},
	          {1, 3, 10, 10, 1, 0}, {1, 0, 10, 10, 8, 3}, {3, 3, 10, 10, 8, 3}};
	for (size_t i = 0; i < sizeof hd / sizeof *hd; i++) {
		uint8_t b[64] = "8BPS";
		b[4] = hd[i].ver >> 8, b[5] = (uint8_t)hd[i].ver, b[12] = hd[i].ch >> 8, b[13] = (uint8_t)hd[i].ch;
		for (int k = 0; k < 4; k++)
			b[14 + k] = (uint8_t)(hd[i].h >> (24 - 8 * k)), b[18 + k] = (uint8_t)(hd[i].w >> (24 - 8 * k));
		b[22] = hd[i].depth >> 8, b[23] = (uint8_t)hd[i].depth, b[24] = hd[i].mode >> 8, b[25] = (uint8_t)hd[i].mode;
		FILE *f = fopen("/tmp/psdbad.psd", "wb");
		fwrite(b, 1, sizeof b, f);
		fclose(f);
		err[0] = 0;
		CompImage *ci = psd_load("/tmp/psdbad.psd", err, sizeof err);
		if (ci || !err[0])
			FAIL("bad: header %zu not refused", i);
		else
			fprintf(stderr, "header %zu: %s\n", i, err);
		comp_free(ci);
	}
	unlink("/tmp/psdbad.psd");
	/* too large to save */
	CompImage *big = comp_new(30001, 1);
	if (psd_save("/tmp/psdbig.psd", big, err, sizeof err) == 0)
		FAIL("bad: 30001 pixels wide saved");
	comp_free(big);
}

int main(int argc, char **argv)
{
	comp_threads(4);
	if (argc >= 3 && !strcmp(argv[1], "roundtrip"))
		roundtrip(argv[2]);
	else if (argc >= 4 && !strcmp(argv[1], "load"))
		load(argv[2], argv[3]);
	else if (argc >= 5 && !strcmp(argv[1], "fuzz"))
		fuzz(argv[2], atoi(argv[3]), (unsigned)strtoul(argv[4], NULL, 10));
	else if (argc >= 2 && !strcmp(argv[1], "bad"))
		bad();
	else {
		fprintf(stderr, "usage: psdtest roundtrip DIR | load FILE OUT | fuzz FILE N SEED | bad\n");
		return 2;
	}
	return problems ? 1 : 0;
}
