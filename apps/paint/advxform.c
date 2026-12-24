/* Paint's advanced mode: Free Transform (Ctrl+T). What's selected on the layer (or all of it, its mask too) is taken out as a
 * picture of its own with a matrix from it to the layer; dragging the box's handles changes the matrix, and what's
 * seen is the layer as it was without it, with it put through the matrix (common/warp.c) over that. It's always made from the
 * picture taken out, never from the last step, so however often it's changed it's as sharp as if it was done at once.
 * All of it is one step of the history, begun with it and dropped if it's given up. */
#define _GNU_SOURCE
#include "adv.h"
#include "i18n.h"
#include "warp.h"

#include <X11/Xlib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TS COMP_TILE
#define UNDOS 32
#define REACH 7            /* (how near a handle a press is on it: the screen's pixels) */

typedef struct {
	uint32_t *px;          /* (what's put through the matrix: its box at x, y in the picture) */
	int x, y, w, h;
} Piece;

static Doc *D;             /* (NULL: nothing's being transformed) */
static CompLayer *L;
static Piece pic, sel, mask;   /* (the pixels; the selection, and the mask, as alpha: px NULL without) */
static uint8_t *sel_was;       /* (the selection as it was, all the picture's) */
static uint8_t *mask_was;
static uint32_t **tile_was;    /* (the layer's tiles as they were, taken as each is first changed) */
static uint8_t *tile_noted;
static double M[9];            /* (from the box, its corner 0, 0, to the picture) */
static double undos[UNDOS][9];
static int nundo;
static int shown[4];           /* (what the last drawing covered: x0, y0, x1, y1) */
static int stale;              /* (the matrix changed since) */
/* the drag */
enum { G_NONE, G_MOVE, G_SCALE, G_SKEW, G_TURN, G_CORNER, G_SLANT };   /* (a corner alone, or a side: Distort; Perspective) */
static int grip, handle, mode;   /* (mode: what a handle does without a key held: XFORM_...) */
static double M0[9], px0, py0;

/* the handles' places on the box: the corners, then the sides */
static const double HX[8] = {0, 1, 1, 0, 0.5, 1, 0.5, 0}, HY[8] = {0, 0, 1, 1, 0, 0.5, 1, 0.5};

int xform_active(const Doc *d) { return D && (!d || d == D); }
int xform_dragging(void) { return grip != G_NONE; }

/* ---------- matrices ---------- */

/* done about a point: there, and back */
static void about(double x, double y, const double lin[4], double out[9])
{
	double r[9] = {lin[0], lin[1], lin[2], lin[3], x - lin[0] * x - lin[2] * y, y - lin[1] * x - lin[3] * y, 0, 0, 1};
	memcpy(out, r, sizeof r);
}

static int upright(const double m[9])   /* (its sides along the picture's: 1 as they were, 2 a quarter turned) */
{
	double e = 1e-7 * (fabs(m[0]) + fabs(m[1]) + fabs(m[2]) + fabs(m[3]));
	if (warp_slanted(m))
		return 0;
	return fabs(m[1]) <= e && fabs(m[2]) <= e ? 1 : fabs(m[0]) <= e && fabs(m[3]) <= e ? 2 : 0;
}

/* a corner (0-3, round it), a side's middle (4-7) or the middle (8) of the box */
static int place(const double m[9], int i, double *x, double *y) { return warp_point(m, (i > 7 ? 0.5 : HX[i]) * pic.w, (i > 7 ? 0.5 : HY[i]) * pic.h, x, y); }

static void corners(const double m[9], double x[4], double y[4])
{
	for (int i = 0; i < 4; i++)
		place(m, i, &x[i], &y[i]);
}

/* the matrix with no perspective that's like it at its middle: its first four */
static void flat(const double m[9], double lin[4])
{
	double x, y, d = m[6] * pic.w / 2 + m[7] * pic.h / 2 + m[8];
	memcpy(lin, m, 4 * sizeof *lin);
	if (!warp_slanted(m))
		return;
	place(m, 8, &x, &y);
	lin[0] = (m[0] - x * m[6]) / d, lin[1] = (m[1] - y * m[6]) / d, lin[2] = (m[2] - x * m[7]) / d, lin[3] = (m[3] - y * m[7]) / d;
}

/* the box put by its four corners. 0: it can't be that way, and stays as it is */
static int set_corners(const double x[4], const double y[4])
{
	double m[9];
	if (!warp_corners(pic.w, pic.h, x, y, m))
		return 0;
	memcpy(M, m, sizeof M);
	return 1;
}

/* M0 with something done to the box first (t). In perspective it's put by where its corners come to: not past the horizon */
static void done_first(const double t[9])
{
	double m[9], x[4], y[4];
	warp_times(M0, t, m);
	if (!warp_slanted(m)) {
		memcpy(M, m, sizeof M);
		return;
	}
	for (int i = 0; i < 4; i++)
		if (!place(m, i, &x[i], &y[i]))
			return;
	set_corners(x, y);
}

/* a side from a to a + len, on whole pixels: at least one long */
static void side(double *a, double *len)
{
	double p = floor(*a + 0.5), q = floor(*a + *len + 0.5);
	if (p == q)
		q = p + (*len < 0 ? -1 : 1);
	*a = p, *len = q - p;
}

/* an upright box's edges put on whole pixels, so they're sharp; one that's only moved, as far as whole pixels go */
static void settle(void)
{
	int u = upright(M);
	double w, h;
	if (u == 1) {
		w = M[0] * pic.w, h = M[3] * pic.h;
		side(&M[4], &w), side(&M[5], &h);
		M[0] = w / pic.w, M[1] = 0, M[2] = 0, M[3] = h / pic.h;
	} else if (u == 2) {
		w = M[2] * pic.h, h = M[1] * pic.w;
		side(&M[4], &w), side(&M[5], &h);
		M[0] = 0, M[1] = h / pic.w, M[2] = w / pic.h, M[3] = 0;
	}
}

static void changed(void)
{
	stale = 1;
	view_tool_changed();
}

static void undo_note(void)
{
	if (nundo == UNDOS)
		memmove(undos, undos + 1, sizeof undos[0] * (UNDOS - 1)), nundo--;
	memcpy(undos[nundo++], M, sizeof M);
}

/* ---------- the layer as it was, and as it is ---------- */

static void note(int tx, int ty)
{
	int t = ty * comp_tiles_x(D->ci) + tx;
	if (tile_noted[t])
		return;
	tile_noted[t] = 1;
	hist_tile(D, L, tx, ty);
	const uint32_t *px = comp_tile(D->ci, L, tx, ty, 0);
	if (px && (tile_was[t] = malloc(sizeof *px * TS * TS)))
		memcpy(tile_was[t], px, sizeof *px * TS * TS);
}

/* a piece's part of the picture's clip, put through the matrix: *x, *y, *w, *h where it is. NULL: nothing there */
static uint32_t *warped(const Piece *p, int best, int *x, int *y, int *w, int *h)
{
	/* (the matrix is the pixels' box's: a piece of its own place goes along with it) */
	double shift[9] = {1, 0, 0, 1, p->x - pic.x, p->y - pic.y, 0, 0, 1}, m[9];
	int x1, y1;
	warp_times(M, shift, m);
	warp_bounds(m, p->w, p->h, x, y, &x1, &y1);
	*x = *x < 0 ? 0 : *x, *y = *y < 0 ? 0 : *y;
	x1 = x1 > comp_width(D->ci) ? comp_width(D->ci) : x1, y1 = y1 > comp_height(D->ci) ? comp_height(D->ci) : y1;
	*w = x1 - *x, *h = y1 - *y;
	if (*w < 1 || *h < 1)
		return NULL;
	uint32_t *out = malloc(sizeof *out * (size_t)*w * (size_t)*h);
	if (out && warp_draw(p->px, p->w, p->h, m, *x, *y, *w, *h, out, *w, best)) {
		free(out);
		out = NULL;
	}
	return out;
}

static inline uint32_t less(uint32_t p, uint32_t keep)   /* (keep of 255 of it) */
{
	uint32_t o = 0;
	for (int sh = 0; sh < 32; sh += 8)
		o |= (((p >> sh & 255) * keep + 127) / 255) << sh;
	return o;
}

static void put_mask(int best)
{
	int W = comp_width(D->ci), H = comp_height(D->ci), ntx = comp_tiles_x(D->ci), x, y, w, h, def = L->mask_default;
	uint32_t *m = warped(&mask, best, &x, &y, &w, &h);
	for (int ty = 0; ty < comp_tiles_y(D->ci); ty++)
		for (int tx = 0; tx < ntx; tx++) {
			hist_mask_tile(D, L, tx, ty);
			int there = L->mask[ty * ntx + tx] != NULL;
			if (!there && (!m || tx * TS >= x + w || (tx + 1) * TS <= x || ty * TS >= y + h || (ty + 1) * TS <= y))
				continue;
			uint8_t *t = comp_mask_tile(D->ci, L, tx, ty, 1);
			if (!t)
				continue;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++) {
					int in = m && xx >= x && yy >= y && xx < x + w && yy < y + h;
					int v = in ? (int)(m[(size_t)(yy - y) * (size_t)w + (size_t)(xx - x)] >> 24) : 0;
					t[(yy % TS) * TS + xx % TS] = (uint8_t)(def ? 255 - v : v);   /* (kept as how far it is from what's round it) */
				}
		}
	free(m);
}

static void put(int best)
{
	int W = comp_width(D->ci), H = comp_height(D->ci), ntx = comp_tiles_x(D->ci), x, y, w, h;
	uint32_t *now = warped(&pic, best, &x, &y, &w, &h);
	if (!now)
		x = shown[0], y = shown[1], w = h = 0;
	/* (all that was drawn on the last time, and is now) */
	int x0 = x < shown[0] ? x : shown[0], y0 = y < shown[1] ? y : shown[1];
	int x1 = x + w > shown[2] ? x + w : shown[2], y1 = y + h > shown[3] ? y + h : shown[3];
	for (int ty = y0 / TS; ty * TS < y1; ty++)
		for (int tx = x0 / TS; tx * TS < x1; tx++) {
			note(tx, ty);
			const uint32_t *was = tile_was[ty * ntx + tx];
			uint32_t *px = comp_tile(D->ci, L, tx, ty, 0);
			int over = now && tx * TS < x + w && (tx + 1) * TS > x && ty * TS < y + h && (ty + 1) * TS > y;
			if (!px && !over && !(sel_was && was))
				continue;
			if (!px && !(px = comp_tile(D->ci, L, tx, ty, 1)))
				continue;
			for (int yy = ty * TS; yy < (ty + 1) * TS && yy < H; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++) {
					int k = (yy % TS) * TS + xx % TS;
					uint32_t p = 0;
					if (sel_was && was)   /* (what isn't selected stays) */
						p = less(was[k], 255u - sel_was[(size_t)yy * (size_t)W + (size_t)xx]);
					if (over && xx >= x && yy >= y && xx < x + w && yy < y + h) {
						uint32_t s = now[(size_t)(yy - y) * (size_t)w + (size_t)(xx - x)];
						p = !p ? s : s ? comp_blend_px(p, s, CB_NORMAL, 255) : p;
					}
					px[k] = p;
				}
		}
	free(now);
	if (mask.px) {
		put_mask(best);
		view_damage(D, 0, 0, W, H);
	} else
		view_damage(D, x0, y0, x1 - x0, y1 - y0);
	shown[0] = x, shown[1] = y, shown[2] = x + w, shown[3] = y + h;
	stale = 0;
}

void xform_show(void)   /* (the view's about to draw: once for all the motion there was) */
{
	if (D && stale)
		put(0);
}

/* ---------- beginning and ending ---------- */

static void forget(void)
{
	for (int t = 0; D && tile_was && t < comp_tiles_x(D->ci) * comp_tiles_y(D->ci); t++)
		free(tile_was[t]);
	free(tile_was), free(tile_noted), free(sel_was), free(mask_was), free(pic.px), free(sel.px), free(mask.px);
	tile_was = NULL, tile_noted = NULL, sel_was = NULL, mask_was = NULL;
	pic = sel = mask = (Piece){0};
	D = NULL, L = NULL, nundo = 0, stale = 0, grip = G_NONE;
}

/* the box of what isn't see-through in a layer, within what's selected. 0: nothing */
static int extent(Doc *d, CompLayer *l, Piece *p)
{
	int W = comp_width(d->ci), H = comp_height(d->ci), x0 = W, y0 = H, x1 = 0, y1 = 0, ntx = comp_tiles_x(d->ci);
	for (int ty = 0; ty < comp_tiles_y(d->ci); ty++)
		for (int tx = 0; tx < ntx; tx++) {
			const uint32_t *px = comp_tile(d->ci, l, tx, ty, 0);
			for (int yy = ty * TS; px && yy < (ty + 1) * TS && yy < H; yy++)
				for (int xx = tx * TS; xx < (tx + 1) * TS && xx < W; xx++)
					if (px[(yy % TS) * TS + xx % TS] >> 24 && sel_at(d, xx, yy))
						x0 = xx < x0 ? xx : x0, x1 = xx >= x1 ? xx + 1 : x1, y0 = yy < y0 ? yy : y0, y1 = yy >= y1 ? yy + 1 : y1;
		}
	*p = (Piece){NULL, x0, y0, x1 - x0, y1 - y0};
	return x1 > x0 && y1 > y0;
}

/* the mask, as how far each of it is from what's round it (its default), for that to come in from outside */
static int mask_take(void)
{
	int W = comp_width(D->ci), H = comp_height(D->ci), ntx = comp_tiles_x(D->ci);
	mask = (Piece){malloc(sizeof *mask.px * (size_t)W * (size_t)H), 0, 0, W, H};
	mask_was = malloc((size_t)W * (size_t)H);
	if (!mask.px || !mask_was)
		return 0;
	for (int yy = 0; yy < H; yy++)
		for (int xx = 0; xx < W; xx++) {
			const uint8_t *t = L->mask[(yy / TS) * ntx + xx / TS];
			uint8_t v = t ? t[(yy % TS) * TS + xx % TS] : L->mask_default;
			mask_was[(size_t)yy * (size_t)W + (size_t)xx] = v;
			mask.px[(size_t)yy * (size_t)W + (size_t)xx] = (L->mask_default ? 255u - v : v) * 0x01010101u;
		}
	return 1;
}

/* -1: the layer can't be (an adjustment), 0: nothing there, 1: begun */
int xform_begin(Doc *d, const char *name)
{
	CompLayer *l = comp_layer(d->ci, d->active);
	Piece p;
	if (!l || l->kind != CL_PIXELS)
		return -1;
	if (D)
		xform_end(1);
	if (!extent(d, l, &p))
		return 0;
	int W = comp_width(d->ci), H = comp_height(d->ci), nt = comp_tiles_x(d->ci) * comp_tiles_y(d->ci), ok = 1;
	hist_begin(d, name);
	if (!d->open)
		return 0;
	D = d, L = l, pic = p;
	pic.px = malloc(sizeof *pic.px * (size_t)p.w * (size_t)p.h);
	tile_was = calloc((size_t)nt, sizeof *tile_was), tile_noted = calloc((size_t)nt, 1);
	ok = pic.px && tile_was && tile_noted;
	if (ok && d->sel) {
		sel_was = malloc((size_t)W * (size_t)H);
		sel = (Piece){malloc(sizeof *sel.px * (size_t)d->sel_w * (size_t)d->sel_h), d->sel_x, d->sel_y, d->sel_w, d->sel_h};
		if ((ok = sel_was && sel.px)) {
			memcpy(sel_was, d->sel, (size_t)W * (size_t)H);
			for (int yy = 0; yy < sel.h; yy++)
				for (int xx = 0; xx < sel.w; xx++)
					sel.px[(size_t)yy * (size_t)sel.w + (size_t)xx] = (uint32_t)sel_at(d, sel.x + xx, sel.y + yy) * 0x01010101u;
		}
	} else if (ok && l->mask && l->mask_on)   /* (all of the layer: its mask stays on it) */
		ok = mask_take();
	if (!ok) {
		hist_drop(d);
		forget();
		return 0;
	}
	for (int yy = 0; yy < p.h; yy++)
		for (int xx = 0; xx < p.w; xx++) {
			uint32_t v = comp_get(d->ci, l, p.x + xx, p.y + yy);
			pic.px[(size_t)yy * (size_t)p.w + (size_t)xx] = v && sel_was ? less(v, (uint32_t)sel_at(d, p.x + xx, p.y + yy)) : v;
		}
	double at[9] = {1, 0, 0, 1, p.x, p.y, 0, 0, 1};
	memcpy(M, at, sizeof M);
	shown[0] = p.x, shown[1] = p.y, shown[2] = p.x + p.w, shown[3] = p.y + p.h;
	nundo = 0, stale = 0, grip = G_NONE, mode = XFORM_FREE;
	view_tool_changed();
	return 1;
}

static void put_back(void)
{
	int W = comp_width(D->ci), H = comp_height(D->ci), ntx = comp_tiles_x(D->ci);
	for (int ty = 0; ty < comp_tiles_y(D->ci); ty++)
		for (int tx = 0; tx < ntx; tx++) {
			int t = ty * ntx + tx;
			uint32_t *px = tile_noted[t] ? comp_tile(D->ci, L, tx, ty, tile_was[t] != NULL) : NULL;
			if (px && tile_was[t])
				memcpy(px, tile_was[t], sizeof *px * TS * TS);
			else if (px)
				memset(px, 0, sizeof *px * TS * TS);
		}
	for (int yy = 0; mask_was && yy < H; yy++)
		for (int xx = 0; xx < W; xx++) {
			uint8_t *t = comp_mask_tile(D->ci, L, xx / TS, yy / TS, 0);
			if (t)
				t[(yy % TS) * TS + xx % TS] = mask_was[(size_t)yy * (size_t)W + (size_t)xx];
		}
}

/* it's done (commit), or given up and all of it as it was */
void xform_end(int commit)
{
	if (!D)
		return;
	Doc *d = D;
	double none[9] = {1, 0, 0, 1, pic.x, pic.y, 0, 0, 1};
	if (!memcmp(M, none, sizeof M))   /* (nothing done to it) */
		commit = 0;
	if (commit) {
		put(1);
		if (sel.px) {
			int W = comp_width(d->ci), H = comp_height(d->ci), x, y, w, h;
			uint32_t *s = warped(&sel, 1, &x, &y, &w, &h);
			hist_selection(d);
			memset(d->sel, 0, (size_t)W * (size_t)H);
			for (int yy = 0; s && yy < h; yy++)
				for (int xx = 0; xx < w; xx++)
					d->sel[(size_t)(y + yy) * (size_t)W + (size_t)(x + xx)] = (uint8_t)(s[(size_t)yy * (size_t)w + (size_t)xx] >> 24);
			free(s);
			sel_bounds(d);
		}
		comp_trim(d->ci, L);
		forget();
		hist_end(d);
	} else {
		put_back();
		comp_trim(d->ci, L);
		forget();
		hist_drop(d);
	}
	view_damage(d, 0, 0, comp_width(d->ci), comp_height(d->ci));
	view_tool_changed();
}

/* ---------- changing it ---------- */

void xform_point(int i, double *x, double *y) { place(M, i, x, y); }

/* its width and height, of what they were, and how far it's turned, clockwise in degrees (in perspective: at its middle) */
static void numbers(const double lin[4], double *w, double *h, double *angle)
{
	double sx = hypot(lin[0], lin[1]), a = atan2(lin[1], lin[0]), sy = (lin[0] * lin[3] - lin[1] * lin[2]) / sx;
	if (sy < 0 && fabs(a) > M_PI / 2)   /* (mirrored: whichever way it's the less turned) */
		a += a > 0 ? -M_PI : M_PI, sx = -sx, sy = -sy;
	*w = sx, *h = sy, *angle = a * 180 / M_PI;
}

void xform_numbers(double *w, double *h, double *angle)
{
	double lin[4];
	flat(M, lin);
	numbers(lin, w, h, angle);
}

static double exact(double v) { return fabs(v) < 1e-12 ? 0 : fabs(v - 1) < 1e-12 ? 1 : fabs(v + 1) < 1e-12 ? -1 : v; }

void xform_set_numbers(double w, double h, double angle)
{
	double sx, sy, a, cx, cy, was[4];
	if (!D || !isfinite(w) || !isfinite(h) || !isfinite(angle))
		return;
	flat(M, was);
	numbers(was, &sx, &sy, &a);
	w = fabs(w) < 0.001 ? 0.001 : fmin(fmax(w, -100), 100), h = fabs(h) < 0.001 ? 0.001 : fmin(fmax(h, -100), 100);
	if (fabs(w - sx) < 1e-9 && fabs(h - sy) < 1e-9 && fabs(angle - a) < 1e-9)
		return;
	/* (how much it's skewed: kept, as the turned x axis's part of the y axis) */
	double r = a * M_PI / 180, k = (cos(r) * was[2] + sin(r) * was[3]) / sy * h;
	place(M, 8, &cx, &cy);
	r = fmod(angle, 360) * M_PI / 180;
	double c = exact(cos(r)), s = exact(sin(r));
	double m[9] = {c * w, s * w, c * k - s * h, s * k + c * h, 0, 0, 0, 0, 1};
	m[4] = cx - m[0] * pic.w / 2 - m[2] * pic.h / 2, m[5] = cy - m[1] * pic.w / 2 - m[3] * pic.h / 2;
	if (warp_slanted(M)) {   /* (its perspective kept: from how it's now at its middle, to how it's to be) */
		double old[9] = {was[0], was[1], was[2], was[3], 0, 0, 0, 0, 1}, back[9], t[9];
		if (!warp_invert(old, back))
			return;
		undo_note();
		warp_times(m, back, t);
		about(cx, cy, t, t);
		warp_times(t, M, M);
	} else {
		undo_note();
		memcpy(M, m, sizeof M);
	}
	settle();
	changed();
}

static void moved(double dx, double dy) { warp_times((double[9]){1, 0, 0, 1, dx, dy, 0, 0, 1}, M, M); }

void xform_nudge(int dx, int dy)
{
	undo_note();
	moved(dx, dy);
	changed();
}

/* turned (quarters, clockwise) or mirrored about its middle */
void xform_turn(int quarters)
{
	static const double lin[4][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}};
	double x, y, t[9];
	undo_note();
	place(M, 8, &x, &y);
	about(x, y, lin[quarters & 3], t);
	warp_times(t, M, M);
	settle();
	changed();
}

void xform_mirror(int across)
{
	double x, y, t[9], lin[4] = {across ? -1 : 1, 0, 0, across ? 1 : -1};
	undo_note();
	place(M, 8, &x, &y);
	about(x, y, lin, t);
	warp_times(t, M, M);
	settle();
	changed();
}

int xform_undo(void)   /* (the last thing done to it taken back; 0: there's none) */
{
	if (!D || !nundo)
		return 0;
	memcpy(M, undos[--nundo], sizeof M);
	changed();
	return 1;
}

void xform_set_mode(int m)   /* (a menu's: until it ends) */
{
	mode = m;
	view_tool_changed();
}

int xform_mode(void) { return mode; }

/* ---------- the pointer (in the picture's pixels, zoom: the screen's to one) ---------- */

void xform_press(double x, double y, double zoom, unsigned state)
{
	double best = REACH / zoom, inv[9], u, v;
	memcpy(M0, M, sizeof M0);
	px0 = x, py0 = y, handle = -1;
	for (int i = 0; i < 8; i++) {
		double hx, hy;
		xform_point(i, &hx, &hy);
		if (hypot(hx - x, hy - y) <= best)
			best = hypot(hx - x, hy - y), handle = i;
	}
	int ctrl = (state & ControlMask) != 0, all = ctrl && state & Mod1Mask && state & ShiftMask;
	if (handle >= 4)
		grip = ctrl || mode == XFORM_PERSPECTIVE ? G_SKEW : mode == XFORM_DISTORT ? G_CORNER : G_SCALE;
	else if (handle >= 0)
		grip = all || (mode == XFORM_PERSPECTIVE && !ctrl) ? G_SLANT : ctrl || mode == XFORM_DISTORT ? G_CORNER : G_SCALE;
	else if (warp_invert(M, inv) && warp_point(inv, x, y, &u, &v) && u >= 0 && v >= 0 && u <= pic.w && v <= pic.h)
		grip = G_MOVE;
	else
		grip = G_TURN;
	undo_note();
}

static void drag_scale(double x, double y, unsigned state)
{
	double hx = HX[handle], hy = HY[handle], ax = state & Mod1Mask ? 0.5 : 1 - hx, ay = state & Mod1Mask ? 0.5 : 1 - hy;
	double gx, gy, inv[9], u, v, sx = 1, sy = 1, t[9], cx[4], cy[4];
	place(M0, handle, &gx, &gy);
	if (!warp_invert(M0, inv) || !warp_point(inv, gx + x - px0, gy + y - py0, &u, &v))
		return;   /* (where the handle's been taken, on the box) */
	u /= pic.w, v /= pic.h;
	if (hx != 0.5)
		sx = (u - ax) / (hx - ax);
	if (hy != 0.5)
		sy = (v - ay) / (hy - ay);
	if (state & ShiftMask) {   /* (its shape kept: as far as it went along the line from the point that stays) */
		if (handle < 4) {
			double fx, fy;
			warp_point(M0, ax * pic.w, ay * pic.h, &fx, &fy);
			sx = ((gx + x - px0 - fx) * (gx - fx) + (gy + y - py0 - fy) * (gy - fy)) / ((gx - fx) * (gx - fx) + (gy - fy) * (gy - fy));
		} else if (hx == 0.5)
			sx = sy;
		sy = sx;
	}
	/* (never flat: a pixel of it at least) */
	corners(M0, cx, cy);
	double lx = 1 / fmax(hypot(cx[1] - cx[0], cy[1] - cy[0]), hypot(cx[2] - cx[3], cy[2] - cy[3]));
	double ly = 1 / fmax(hypot(cx[3] - cx[0], cy[3] - cy[0]), hypot(cx[2] - cx[1], cy[2] - cy[1]));
	sx = fabs(sx) < lx ? (sx < 0 ? -lx : lx) : sx, sy = fabs(sy) < ly ? (sy < 0 ? -ly : ly) : sy;
	about(ax * pic.w, ay * pic.h, (double[4]){sx, 0, 0, sy}, t);
	done_first(t);
	settle();
}

static void drag_skew(double x, double y)
{
	double inv[9], u0, v0, u, v, t[9];
	if (!warp_invert(M0, inv) || !warp_point(inv, px0, py0, &u0, &v0) || !warp_point(inv, x, y, &u, &v))
		return;
	double hx = HX[handle], hy = HY[handle];
	if (hx == 0.5)   /* (the top or the bottom slid along: the other one stays) */
		about(0, (1 - hy) * pic.h, (double[4]){1, 0, (u - u0) / ((2 * hy - 1) * pic.h), 1}, t);
	else
		about((1 - hx) * pic.w, 0, (double[4]){1, (v - v0) / ((2 * hx - 1) * pic.w), 0, 1}, t);
	done_first(t);
}

static void along(double *dx, double *dy)   /* (one way only: the one it's gone farther) */
{
	if (fabs(*dx) > fabs(*dy))
		*dy = 0;
	else
		*dx = 0;
}

/* a corner by itself, or a side's two; on whole pixels. Where the shape can't be (a corner past the line between the ones
 * beside it), it stays as it last could */
static void drag_corner(double x, double y, unsigned state)
{
	double cx[4], cy[4], dx = x - px0, dy = y - py0;
	if (state & ShiftMask)
		along(&dx, &dy);
	corners(M0, cx, cy);
	for (int i = 0; i < 4; i++)
		if (i == handle || (handle >= 4 && (i == handle - 4 || i == (handle - 3) % 4))) {
			cx[i] = dx != 0 ? round(cx[i] + dx) : cx[i];
			cy[i] = dy != 0 ? round(cy[i] + dy) : cy[i];
		}
	set_corners(cx, cy);
}

/* Perspective: a corner along one of its two sides, and the one at that side's other end as far the other way */
static void drag_slant(double x, double y)
{
	double cx[4], cy[4], go[2], ux[2], uy[2];
	corners(M0, cx, cy);
	for (int i = 0; i < 2; i++) {
		int o = (handle + (i ? 3 : 1)) % 4;
		double l = hypot(cx[o] - cx[handle], cy[o] - cy[handle]);
		ux[i] = (cx[o] - cx[handle]) / l, uy[i] = (cy[o] - cy[handle]) / l;
		go[i] = round((x - px0) * ux[i] + (y - py0) * uy[i]);
	}
	int i = fabs(go[1]) > fabs(go[0]), o = (handle + (i ? 3 : 1)) % 4;
	cx[handle] += go[i] * ux[i], cy[handle] += go[i] * uy[i];
	cx[o] -= go[i] * ux[i], cy[o] -= go[i] * uy[i];
	set_corners(cx, cy);
}

static void drag_turn(double x, double y, unsigned state)
{
	double cx, cy, t[9], was[4];
	place(M0, 8, &cx, &cy);
	double a = atan2(y - cy, x - cx) - atan2(py0 - cy, px0 - cx);
	if (state & ShiftMask) {   /* (to a whole step of 15 degrees from upright) */
		flat(M0, was);
		double now = atan2(was[1], was[0]), step = M_PI / 12;
		a = round((now + a) / step) * step - now;
	}
	double c = exact(cos(a)), s = exact(sin(a));
	about(cx, cy, (double[4]){c, s, -s, c}, t);
	warp_times(t, M0, M);
	if (state & ShiftMask)
		settle();
}

void xform_motion(double x, double y, unsigned state)
{
	switch (grip) {
	case G_NONE: return;
	case G_MOVE: {
		double dx = round(x - px0), dy = round(y - py0);
		if (state & ShiftMask)
			along(&dx, &dy);
		memcpy(M, M0, sizeof M);
		moved(dx, dy);
		break;
	}
	case G_SCALE: drag_scale(x, y, state); break;
	case G_SKEW: drag_skew(x, y); break;
	case G_TURN: drag_turn(x, y, state); break;
	case G_CORNER: drag_corner(x, y, state); break;
	case G_SLANT: drag_slant(x, y); break;
	}
	changed();
}

void xform_release(void)
{
	grip = G_NONE;
	if (nundo && !memcmp(undos[nundo - 1], M, sizeof M))   /* (only a click) */
		nundo--;
}
