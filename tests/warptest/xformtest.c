/* Paint's Free Transform (apps/paint/advxform.c) driven without a window: thousands of drags of its handles, with every key held
   and in every mode, on layers with a selection, a mask or neither (under the sanitizers). Given up, or undone after it's
   applied, everything must be as it was; its numbers are numbers, and its corners stay where they can be. Prints problems only. */
#include "adv.h"
#include "i18n.h"
#include "warp.h"

#include <X11/Xlib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (what of the program it asks for: there's no canvas here) */
void view_damage(Doc *d, int x, int y, int w, int h) { (void)d, (void)x, (void)y, (void)w, (void)h; }
void view_tool_changed(void) {}
void view_free_doc(Doc *d) { (void)d; }

static unsigned seed = 5;
static int rnd(int n) { return (int)((seed = seed * 1103515245u + 12345u) >> 8) % n; }

static uint64_t says(const Doc *d)   /* (all of its pixels, its masks and its selection, as one number) */
{
	uint64_t h = 1469598103934665603u;
	int W = comp_width(d->ci), H = comp_height(d->ci), ntx = comp_tiles_x(d->ci);
	for (int i = 0; i < comp_count(d->ci); i++) {
		CompLayer *l = comp_layer(d->ci, i);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const uint8_t *t = l->mask ? l->mask[(y / COMP_TILE) * ntx + x / COMP_TILE] : NULL;
				h = (h ^ comp_get(d->ci, l, x, y)) * 1099511628211u;
				h = (h ^ (t ? t[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] : l->mask_default)) * 1099511628211u;
			}
	}
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			h = (h ^ (uint64_t)sel_at(d, x, y)) * 1099511628211u;
	return h;
}

static void drag(void)
{
	static const unsigned keys[] = {0, 0, ControlMask, ControlMask, ShiftMask, Mod1Mask, ControlMask | ShiftMask, ControlMask | Mod1Mask | ShiftMask};
	unsigned state = keys[rnd(8)];
	double x, y;
	xform_point(rnd(9), &x, &y);
	if (!rnd(6))   /* (outside it, or anywhere) */
		x = rnd(400) - 50, y = rnd(300) - 50;
	xform_press(x, y, 1, state);
	for (int i = 1 + rnd(4); i > 0; i--) {
		int far = rnd(9) ? 120 : 100000;
		x += rnd(2 * far) - far, y += rnd(2 * far) - far;
		xform_motion(x, y, state);
		if (!rnd(2) && far < 1000)
			xform_show();
	}
	xform_release();
}

int main(void)
{
	for (int n = 0; n < 250; n++) {
		int W = 40 + rnd(260), H = 40 + rnd(180);
		Doc *d = doc_new_blank(W, H, rnd(2) ? 0xffffffffu : 0, "test");
		CompLayer *l = comp_layer(d->ci, d->active);
		int x0 = rnd(W / 2), y0 = rnd(H / 2), x1 = x0 + 1 + rnd(W / 2), y1 = y0 + 1 + rnd(H / 2);
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++)
				comp_tile(d->ci, l, x / COMP_TILE, y / COMP_TILE, 1)[(y % COMP_TILE) * COMP_TILE + x % COMP_TILE] =
				    0xff000000u | (uint32_t)(x * 5 & 255) << 16 | (uint32_t)(y * 7 & 255) << 8 | 90;
		if (n % 3 == 1)
			sel_rect(d, x0 + rnd(W / 3) - W / 6, y0 + rnd(H / 3) - H / 6, 20 + rnd(W), 20 + rnd(H), n & 1, 0);
		else if (n % 3 == 2) {
			l->mask = calloc((size_t)(comp_tiles_x(d->ci) * comp_tiles_y(d->ci)), sizeof *l->mask);
			l->mask_on = 1, l->mask_default = n & 1 ? 255 : 0;
			uint8_t *t = comp_mask_tile(d->ci, l, 0, 0, 1);
			for (int i = 0; i < 2000; i++)
				t[i] = (uint8_t)rnd(256);
		}
		uint64_t was = says(d);
		if (xform_begin(d, "test") != 1) {   /* (nothing selected of it) */
			doc_free(d);
			continue;
		}
		for (int i = 0; i < 24; i++) {
			double v[3], px[4], py[4], m[9];
			switch (rnd(12)) {
			case 0: xform_set_mode(rnd(3)); break;
			case 1: xform_undo(); break;
			case 2: xform_turn(rnd(4)); break;
			case 3: xform_mirror(rnd(2)); break;
			case 4: xform_nudge(rnd(21) - 10, rnd(21) - 10); break;
			case 5: xform_set_numbers((rnd(400) - 200) / 100.0, (rnd(400) - 200) / 100.0, rnd(720) - 360); break;
			default: drag();
			}
			xform_numbers(&v[0], &v[1], &v[2]);
			for (int k = 0; k < 4; k++)
				xform_point(k, &px[k], &py[k]);
			if (!isfinite(v[0]) || !isfinite(v[1]) || !isfinite(v[2]))
				printf("%d, step %d: its numbers are %g %g %g\n", n, i, v[0], v[1], v[2]);
			double big = fmax(hypot(px[2] - px[0], py[2] - py[0]), hypot(px[3] - px[1], py[3] - py[1]));
			if (big > 3 && big < 1e5 && fabs(v[0]) * W > 1 && fabs(v[1]) * H > 1 && !warp_corners(10, 10, px, py, m) &&
			    fabs((px[2] - px[0]) * (py[3] - py[1]) - (px[3] - px[1]) * (py[2] - py[0])) > big)
				printf("%d, step %d: a shape that can't be\n", n, i);
		}
		if (n % 2) {
			xform_end(0);
			if (says(d) != was)
				printf("%d: given up, it isn't as it was\n", n);
		} else {
			xform_end(1);
			uint64_t now = says(d);
			if (now != was) {
				hist_undo(d);
				if (says(d) != was)
					printf("%d: undone, it isn't as it was\n", n);
				hist_redo(d);
				if (says(d) != now)
					printf("%d: done again, it isn't what it was\n", n);
			}
		}
		doc_free(d);
	}
	return 0;
}
