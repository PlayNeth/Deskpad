/* common/ora.c checked: pictures of several layers (each blend mode, opacity, fill, hidden, masks painted and not,
 * a clipping mask, an adjustment layer, layers covering part of the picture, at its edges, or nothing) saved and
 * loaded back, every layer's pixels and settings compared exactly, and the composited result too. What Python
 * checks of the file is left beside it: the flattened picture (raw RGBA) and the layers' names, top first.
 * Then files that aren't right (damaged, cut short, made up) loaded: nothing may crash. Prints problems; exit 0
 * when none.
 *   oratest make DIR      (DIR/a.ora, DIR/big.ora, DIR/modes.ora and what Python compares them with)
 *   oratest load FILE...  (each loaded and freed; only crashes and sanitizer reports count)
 *   oratest dump FILE OUT (what loaded, for Python to compare with a file it made as another program would: OUT.txt
 *                          a line for each layer, bottom first; OUT.N.raw its premultiplied pixels) */
#include "comp.h"
#include "ora.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad;
#define FAIL(...) (printf(__VA_ARGS__), putchar('\n'), bad = 1)

static uint32_t rs = 2463534242u;
static uint32_t rnd(void)
{
	rs ^= rs << 13, rs ^= rs >> 17, rs ^= rs << 5;
	return rs;
}

/* plain (not premultiplied) pixels, w x h, of some kind: 0 opaque noise, 1 a soft disc, 2 random alpha */
static uint32_t *pattern(int w, int h, int kind)
{
	uint32_t *p = malloc(sizeof *p * (size_t)w * (size_t)h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint32_t c = rnd() & 0xffffff, a = 255;
			if (kind == 1) {
				float dx = (x - w / 2.0f) / (w / 2.0f), dy = (y - h / 2.0f) / (h / 2.0f), d = dx * dx + dy * dy;
				a = d >= 1 ? 0 : d > 0.7f ? (uint32_t)((1 - d) / 0.3f * 255) : 255;
			} else if (kind == 2) {
				uint32_t r = rnd() % 4;
				a = r == 0 ? 0 : r == 1 ? 255 : rnd() & 255;
			}
			p[(size_t)y * (size_t)w + (size_t)x] = a << 24 | c;
		}
	return p;
}

static CompLayer *add(CompImage *ci, const char *name, int kind, int x, int y, int w, int h)
{
	CompLayer *l = comp_insert(ci, comp_count(ci), CL_PIXELS, name);
	if (w > 0) {
		uint32_t *p = pattern(w, h, kind);
		comp_put(ci, l, p, w, h, w, x, y);
		free(p);
		comp_trim(ci, l);
	}
	return l;
}

static void paint_mask(CompImage *ci, CompLayer *l, int x0, int y0, int w, int h)
{
	for (int y = y0; y < y0 + h; y++)
		for (int x = x0; x < x0 + w; x++) {
			uint8_t *t = comp_mask_tile(ci, l, x / COMP_TILE, y / COMP_TILE, 1);
			if (t)
				t[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] = (uint8_t)(rnd() & 255);
		}
}

static int mask_at(CompImage *ci, CompLayer *l, int x, int y)
{
	const uint8_t *t = comp_mask_tile(ci, l, x / COMP_TILE, y / COMP_TILE, 0);
	return t ? t[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] : l->mask_default;
}

static void compare(const char *what, CompImage *a, CompImage *b)
{
	if (!b) {
		FAIL("%s: didn't load", what);
		return;
	}
	int w = comp_width(a), h = comp_height(a);
	if (comp_width(b) != w || comp_height(b) != h || comp_count(b) != comp_count(a)) {
		FAIL("%s: %dx%d, %d layers came back as %dx%d, %d layers", what, w, h, comp_count(a), comp_width(b),
		     comp_height(b), comp_count(b));
		return;
	}
	for (int i = 0; i < comp_count(a); i++) {
		CompLayer *p = comp_layer(a, i), *q = comp_layer(b, i);
#define SAME(f) \
	if (p->f != q->f) \
		FAIL("%s: layer %d (%s): " #f " %d came back as %d", what, i, p->name, (int)p->f, (int)q->f)
		SAME(kind);
		SAME(visible);
		SAME(opacity);
		SAME(fill);
		SAME(blend);
		SAME(clip);
		SAME(lock_alpha);
		if (strcmp(p->name, q->name))
			FAIL("%s: layer %d: name \"%s\" came back as \"%s\"", what, i, p->name, q->name);
		if (!p->mask != !q->mask)
			FAIL("%s: layer %d (%s): mask %s came back %s", what, i, p->name, p->mask ? "there" : "none",
			     q->mask ? "there" : "none");
		if (p->mask && q->mask) {
			SAME(mask_default);
			SAME(mask_on);
			int diff = 0;
			for (int y = 0; y < h && !diff; y++)
				for (int x = 0; x < w && !diff; x++)
					if (mask_at(a, p, x, y) != mask_at(b, q, x, y)) {
						FAIL("%s: layer %d (%s): mask at %d,%d %d came back as %d", what, i, p->name, x, y,
						     mask_at(a, p, x, y), mask_at(b, q, x, y));
						diff = 1;
					}
		}
		if (p->kind == CL_ADJUST && memcmp(p->lut, q->lut, sizeof p->lut))
			FAIL("%s: layer %d (%s): its tables changed", what, i, p->name);
		int diff = 0;
		for (int y = 0; y < h && !diff; y++)
			for (int x = 0; x < w && !diff; x++)
				if (comp_get(a, p, x, y) != comp_get(b, q, x, y)) {
					FAIL("%s: layer %d (%s): pixel %d,%d %08x came back as %08x", what, i, p->name, x, y,
					     comp_get(a, p, x, y), comp_get(b, q, x, y));
					diff = 1;
				}
	}
	uint32_t *ra = malloc(sizeof *ra * (size_t)w * (size_t)h), *rb = malloc(sizeof *rb * (size_t)w * (size_t)h);
	comp_render(a, 0, 0, w, h, ra, w);
	comp_render(b, 0, 0, w, h, rb, w);
	if (memcmp(ra, rb, sizeof *ra * (size_t)w * (size_t)h))
		FAIL("%s: the composited picture isn't the same", what);
	free(ra);
	free(rb);
}

/* what Python compares the file with: the flattened picture as RGBA bytes, and the names top first */
static void leave_for_python(CompImage *ci, const char *base)
{
	int w = comp_width(ci), h = comp_height(ci);
	uint32_t *px = malloc(sizeof *px * (size_t)w * (size_t)h);
	comp_flatten(ci, 0, 0, w, h, px, w, -1);
	char p[4096];
	snprintf(p, sizeof p, "%s.flat", base);
	FILE *f = fopen(p, "wb");
	for (size_t i = 0; f && i < (size_t)w * (size_t)h; i++) {
		unsigned char o[4] = {(unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8), (unsigned char)px[i],
		                      (unsigned char)(px[i] >> 24)};
		fwrite(o, 1, 4, f);
	}
	if (f)
		fclose(f);
	free(px);
	snprintf(p, sizeof p, "%s.names", base);
	if ((f = fopen(p, "w"))) {
		for (int i = comp_count(ci) - 1; i >= 0; i--)
			fprintf(f, "%s\n", comp_layer(ci, i)->name);
		fclose(f);
	}
}

static void round_trip(const char *what, CompImage *ci, const char *dir, const char *file)
{
	char path[4096], err[256] = "";
	snprintf(path, sizeof path, "%s/%s", dir, file);
	if (ora_save(path, ci, err, sizeof err)) {
		FAIL("%s: not saved: %s", what, err);
		return;
	}
	CompImage *back = ora_load(path, err, sizeof err);
	if (!back)
		FAIL("%s: not loaded: %s", what, err);
	compare(what, ci, back);
	/* (saved again from what was loaded: the same once more) */
	char again[4200];
	snprintf(again, sizeof again, "%s/again-%s", dir, file);
	if (back && ora_save(again, back, err, sizeof err))
		FAIL("%s: not saved the second time: %s", what, err);
	CompImage *back2 = back ? ora_load(again, err, sizeof err) : NULL;
	if (back)
		compare(what, ci, back2);
	comp_free(back);
	comp_free(back2);
	unlink(again);
	path[strlen(path) - 4] = 0;
	leave_for_python(ci, path);
}

static int make(const char *dir)
{
	comp_threads(3);
	/* the main picture: not a whole number of tiles either way */
	CompImage *ci = comp_new(300, 200);
	CompLayer *l = add(ci, "Background", 0, 0, 0, 300, 200);
	l = add(ci, "Multiply \"ü\" & <x> 'y'\ttab", 1, 40, 30, 150, 110);
	l->blend = CB_MULTIPLY, l->opacity = 128;
	l = add(ci, "Hidden linear burn", 2, 100, 0, 70, 64);
	l->blend = CB_LINEAR_BURN, l->visible = 0, l->opacity = 1;
	l = add(ci, "Masked overlay", 2, 0, 100, 300, 100);
	l->blend = CB_OVERLAY, l->opacity = 254;
	comp_mask_add(ci, l, 1);
	paint_mask(ci, l, 20, 120, 130, 70);
	l = add(ci, "Clipped dodge", 1, 10, 90, 200, 110);
	l->blend = CB_COLOR_DODGE, l->clip = 1, l->fill = 200;
	l = comp_insert(ci, comp_count(ci), CL_ADJUST, "Curves");
	for (int v = 0; v < 256; v++)
		l->lut[0][v] = (uint8_t)(255 - v), l->lut[1][v] = (uint8_t)(v * v / 255), l->lut[2][v] = (uint8_t)(rnd() & 255);
	l->opacity = 200, l->blend = CB_SCREEN;
	comp_mask_add(ci, l, 0);
	paint_mask(ci, l, 200, 10, 64, 64);
	l = add(ci, "Empty, locked", 0, 0, 0, 0, 0);
	l->lock_alpha = 1, l->blend = CB_DISSOLVE;
	l = add(ci, "Corner vivid", 2, 270, 180, 30, 20);
	l->blend = CB_VIVID_LIGHT, l->opacity = 77;
	l = add(ci, "Mask off, nothing painted", 2, 128, 64, 64, 64);
	comp_mask_add(ci, l, 1);
	l->mask_on = 0, l->blend = CB_HUE;
	l = add(ci, "Partly off the edge", 0, 290, -5, 10, 10);
	l->blend = CB_LUMINOSITY;
	l = add(ci, "Top", 2, 5, 5, 3, 3);
	round_trip("picture", ci, dir, "a.ora");

	/* saved over: the old file replaced, nothing left beside it */
	char path[4096], err[256];
	snprintf(path, sizeof path, "%s/a.ora", dir);
	struct stat st0, st1;
	stat(path, &st0);
	if (ora_save(path, ci, err, sizeof err))
		FAIL("saved over: %s", err);
	if (stat(path, &st1) || st1.st_size != st0.st_size)
		FAIL("saved over: not the same size");
	char tmp[4200];
	snprintf(tmp, sizeof tmp, "%s.~ora%d", path, (int)getpid());
	if (!access(tmp, F_OK))
		FAIL("saved over: %s left behind", tmp);
	/* not saved where it can't be: an error, and nothing made */
	snprintf(path, sizeof path, "%s/no such folder/x.ora", dir);
	err[0] = 0;
	if (!ora_save(path, ci, err, sizeof err) || !err[0])
		FAIL("saving in a folder that isn't there didn't fail with a reason");
	comp_free(ci);

	/* a picture larger than a thumbnail, one way more than the other */
	ci = comp_new(700, 90);
	add(ci, "Wide", 2, 0, 0, 700, 90);
	l = add(ci, "Half", 1, 350, 0, 350, 90);
	l->blend = CB_DIFFERENCE;
	round_trip("wide picture", ci, dir, "big.ora");
	comp_free(ci);

	/* each blend mode */
	ci = comp_new(70, 66);
	add(ci, "Base", 0, 0, 0, 70, 66);
	for (int m = 0; m < CB_COUNT; m++) {
		char name[64];
		snprintf(name, sizeof name, "%s", comp_blend_name((CompBlend)m));
		l = add(ci, name, 2, m * 2, m, 20, 20);
		l->blend = (CompBlend)m, l->opacity = 255 - m * 9;
		l->fill = m * 9;
	}
	round_trip("blend modes", ci, dir, "modes.ora");
	comp_free(ci);

	/* a one-pixel picture with no layers at all */
	ci = comp_new(1, 1);
	round_trip("no layers", ci, dir, "none.ora");
	comp_free(ci);

	/* files that aren't: a reason each time */
	err[0] = 0;
	snprintf(path, sizeof path, "%s/missing.ora", dir);
	if (ora_load(path, err, sizeof err) || !err[0])
		FAIL("a missing file loaded or gave no reason");
	snprintf(path, sizeof path, "%s/a.names", dir);
	err[0] = 0;
	if (ora_load(path, err, sizeof err) || !err[0])
		FAIL("a text file loaded or gave no reason");
	err[0] = 0;
	if (ora_load(dir, err, sizeof err) || !err[0])
		FAIL("a folder loaded or gave no reason");
	return bad;
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "make"))
		return make(argv[2]);
	if (argc >= 2 && !strcmp(argv[1], "load")) {
		for (int i = 2; i < argc; i++) {
			char err[256] = "";
			CompImage *ci = ora_load(argv[i], err, sizeof err);
			if (ci) {   /* (what loaded is used: rendered, and saved again) */
				int w = comp_width(ci), h = comp_height(ci) < 64 ? comp_height(ci) : 64;
				uint32_t *px = malloc(sizeof *px * (size_t)w * (size_t)h);
				if (px)
					comp_render(ci, 0, 0, w, h, px, w);
				free(px);
				comp_free(ci);
			} else if (!err[0])
				FAIL("%s: not loaded, and no reason given", argv[i]);
		}
		return bad;
	}
	if (argc == 4 && !strcmp(argv[1], "dump")) {
		char err[256] = "", p[4096];
		CompImage *ci = ora_load(argv[2], err, sizeof err);
		if (!ci) {
			FAIL("%s: not loaded: %s", argv[2], err);
			return 1;
		}
		snprintf(p, sizeof p, "%s.txt", argv[3]);
		FILE *f = fopen(p, "w");
		fprintf(f, "%d %d %d\n", comp_width(ci), comp_height(ci), comp_count(ci));
		for (int i = 0; i < comp_count(ci); i++) {
			CompLayer *l = comp_layer(ci, i);
			fprintf(f, "%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", l->name, l->visible, l->opacity, l->fill, (int)l->blend, l->clip,
			        (int)l->kind, l->mask != NULL);
			char q[4200];
			snprintf(q, sizeof q, "%s.%d.raw", argv[3], i);
			FILE *r = fopen(q, "wb");
			for (int y = 0; y < comp_height(ci); y++)
				for (int x = 0; x < comp_width(ci); x++) {
					uint32_t v = comp_get(ci, l, x, y);
					fwrite(&v, 4, 1, r);
				}
			fclose(r);
		}
		fclose(f);
		comp_free(ci);
		return bad;
	}
	fprintf(stderr, "usage: oratest make DIR | load FILE... | dump FILE OUT\n");
	return 2;
}
