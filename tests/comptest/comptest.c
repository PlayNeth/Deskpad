/* comp.c checked: (1) each blend mode on pixel pairs read from stdin ("mode b s opacity", hex, premultiplied),
 * printed for compptest.py to compare with its own reference; (2) Normal's SSE2 path against the plain one, on
 * random tiles; (3) a picture rendered by the threads against one rendered tile by tile on one thread, and its
 * damage: a change seen only where it was made. Prints problems; exit 0 when none.
 *   comptest blends < pairs.txt      comptest self */
#include "comp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rnd_state = 12345;
static uint32_t rnd(void)
{
	rnd_state ^= rnd_state << 13, rnd_state ^= rnd_state >> 17, rnd_state ^= rnd_state << 5;
	return rnd_state;
}

static uint32_t rnd_px(void)   /* (plain colour, random alpha; a quarter opaque, an eighth transparent) */
{
	uint32_t p = rnd(), a = rnd() % 8;
	a = a == 0 ? 0 : a < 3 ? 255 : rnd() & 255;
	return (p & 0xffffff) | a << 24;
}

static int self_test(void)
{
	int bad = 0;
	comp_threads(4);
	/* Normal, opaque layer over opaque background, against a pixel at a time through comp_blend_px */
	int W = 300, H = 170;
	CompImage *ci = comp_new(W, H), *one = comp_new(W, H);
	uint32_t *px = malloc(sizeof *px * (size_t)W * H);
	const CompBlend modes[] = {CB_NORMAL, CB_NORMAL, CB_MULTIPLY, CB_SCREEN, CB_DIFFERENCE, CB_COLOR};
	for (int li = 0; li < 6; li++) {
		for (int i = 0; i < W * H; i++)
			px[i] = li == 0 ? (rnd() | 0xff000000u) : rnd_px();
		CompLayer *a = comp_insert(ci, li, CL_PIXELS, "a"), *b = comp_insert(one, li, CL_PIXELS, "a");
		/* (layer 3 covers only a part: tiles left empty elsewhere) */
		int x0 = li == 3 ? 70 : 0, w = li == 3 ? 90 : W;
		comp_put(ci, a, px + x0, w, H, W, x0, 0);
		comp_put(one, b, px + x0, w, H, W, x0, 0);
		a->blend = b->blend = modes[li];
		a->opacity = b->opacity = li == 4 ? 128 : 255;
	}
	CompLayer *adj = comp_insert(ci, 6, CL_ADJUST, "inv"), *adj1 = comp_insert(one, 6, CL_ADJUST, "inv");
	for (int c = 0; c < 3; c++)
		for (int v = 0; v < 256; v++)
			adj->lut[c][v] = adj1->lut[c][v] = (uint8_t)(255 - v);
	adj->opacity = adj1->opacity = 100;
	uint32_t *o1 = calloc((size_t)W * H, 4), *o2 = calloc((size_t)W * H, 4);
	comp_render(ci, 0, 0, W, H, o1, W);
	comp_threads(1);
	for (int y = 0; y < H; y += 37)   /* (one thread, in odd pieces) */
		for (int x = 0; x < W; x += 53)
			comp_render(one, x, y, 53, 37, o2 + y * W + x, W);
	if (memcmp(o1, o2, sizeof *o1 * (size_t)W * H)) {
		printf("threads and one thread disagree\n");
		bad = 1;
	}
	/* (by hand: each pixel through comp_blend_px, the same layers) */
	int diffs = 0;
	for (int i = 0; i < W * H; i += 7) {
		int x = i % W, y = i / W;
		uint32_t d = 0;
		for (int li = 0; li < 6; li++) {
			CompLayer *l = comp_layer(one, li);
			uint32_t s = comp_get(one, l, x, y);
			d = l->blend == CB_NORMAL && l->opacity == 255 && s >> 24 ? (s >> 24 == 255 ? s : d) : d;
			if (!(l->blend == CB_NORMAL && l->opacity == 255))
				d = comp_blend_px(d, s, l->blend, l->opacity);
			else if (s >> 24 && s >> 24 != 255)
				d = comp_blend_px(d, s, CB_NORMAL, 255);
		}
		/* adjustment: invert at 100/255 */
		uint32_t a = d >> 24;
		if (a) {
			uint32_t o = a << 24;
			for (int sh = 0; sh < 24; sh += 8) {
				uint32_t c = ((d >> sh & 255) * 255 + a / 2) / a;
				c = c > 255 ? 255 : c;
				uint32_t n = 255 - c;
				c = (c * 155 + n * 100 + 127) / 255;
				o |= ((c * a + 127) / 255) << sh;
			}
			d = o;
		}
		uint32_t g = o1[i];
		for (int sh = 0; sh < 32; sh += 8) {
			int dv = (int)(d >> sh & 255) - (int)(g >> sh & 255);
			if (dv > 2 || dv < -2) {
				if (diffs++ < 5)
					printf("pixel %d,%d: by hand %08x, rendered %08x\n", x, y, d, g);
				bad = 1;
				break;
			}
		}
	}
	/* damage: a change in one place redone there, the rest kept */
	CompLayer *top = comp_layer(ci, 5);
	uint32_t red = 0xffff0000u;
	comp_put(ci, top, &red, 1, 1, 1, 250, 160);
	comp_render(ci, 0, 0, W, H, o2, W);
	for (int i = 0; i < W * H; i++)
		if (o1[i] != o2[i] && !(i % W >= 192 && i / W >= 128)) {
			printf("a change at 250,160 changed %d,%d too\n", i % W, i / W);
			bad = 1;
			break;
		}
	if (o2[160 * W + 250] == o1[160 * W + 250]) {
		printf("the change at 250,160 wasn't seen\n");
		bad = 1;
	}
	comp_free(ci);
	comp_free(one);
	free(px);
	free(o1);
	free(o2);
	return bad;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "self"))
		return self_test();
	char line[256];
	while (fgets(line, sizeof line, stdin)) {
		unsigned m, b, s, op;
		if (sscanf(line, "%u %x %x %u", &m, &b, &s, &op) == 4)
			printf("%08x\n", comp_blend_px(b, s, (CompBlend)m, (int)op));
	}
	return 0;
}
