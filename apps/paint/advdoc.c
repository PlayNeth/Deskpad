/* Paint's advanced mode: the documents (adv.h), their files and their history. A picture opens as layers from an
 * OpenRaster or Photoshop file, else as one layer (FFmpeg, as classic Paint reads them); it's saved with its layers
 * to .ora and .psd, else flattened. Each change is a step in the history: what it's about to change is kept as it
 * goes (the tiles it touches, the layers, the selection, or the whole picture), and undoing swaps that back, so the
 * same step redoes it. Layers a step took out are kept while a step could bring them back. */
#define _GNU_SOURCE
#include "adv.h"
#include "i18n.h"
#include "image.h"
#include "imgio.h"
#include "ora.h"
#include "psd.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define TS COMP_TILE

/* ---------- documents ---------- */

static Doc *doc_alloc(CompImage *ci, const char *name)
{
	Doc *d = calloc(1, sizeof *d);
	if (!d)
		return NULL;
	d->ci = ci;
	d->zoom = 1;
	snprintf(d->name, sizeof d->name, "%s", name);
	d->active = comp_count(ci) - 1;
	sel_bounds(d);   /* (nothing selected: all of it) */
	return d;
}

Doc *doc_wrap(CompImage *ci, const char *name, const char *path)
{
	Doc *d = doc_alloc(ci, name);
	if (!d)
		return NULL;
	if (path && *path)
		snprintf(d->path, sizeof d->path, "%s", path);
	else
		d->untitled = 1;
	return d;
}

Doc *doc_new_blank(int w, int h, uint32_t fill, const char *name)
{
	CompImage *ci = comp_new(w, h);
	if (!ci)
		return NULL;
	CompLayer *l = comp_insert(ci, 0, CL_PIXELS, fill ? _("Background") : _("Layer 1"));
	if (!l) {
		comp_free(ci);
		return NULL;
	}
	if (fill) {
		uint32_t *row = malloc(sizeof *row * (size_t)w);
		for (int x = 0; row && x < w; x++)
			row[x] = fill | 0xff000000u;
		for (int y = 0; row && y < h; y++)
			comp_put(ci, l, row, w, 1, w, 0, y);
		free(row);
	}
	Doc *d = doc_alloc(ci, name);
	if (!d)
		comp_free(ci);
	else
		d->untitled = 1;
	return d;
}

static const char *ext_of(const char *path)
{
	const char *s = strrchr(path, '/'), *dot = strrchr(path, '.');
	return dot && (!s || dot > s) ? dot + 1 : "";
}

/* a file with layers (classic Paint can't keep them, so it doesn't take the name) */
int doc_layered_file(const char *path)
{
	const char *e = ext_of(path);
	return !strcasecmp(e, "ora") || !strcasecmp(e, "psd");
}

Doc *doc_open(const char *path, char *err, size_t errn)
{
	const char *ext = ext_of(path);
	CompImage *ci = NULL;
	if (!strcasecmp(ext, "ora"))
		ci = ora_load(path, err, errn);
	else if (!strcasecmp(ext, "psd"))
		ci = psd_load(path, err, errn);
	else {
		Image im = {0};
		if (!strcasecmp(ext, "png") && !image_load(path, &im))   /* (what's see-through in it stays so) */
			image_straight(&im);
		else if (imgio_load(path, &im, err, errn))
			return NULL;
		ci = comp_new(im.w, im.h);
		CompLayer *l = ci ? comp_insert(ci, 0, CL_PIXELS, _("Background")) : NULL;
		if (l)
			comp_put(ci, l, im.px, im.w, im.h, im.w, 0, 0);
		img_free(&im);
		if (!l) {
			comp_free(ci);
			snprintf(err, errn, "%s", _("There isn't enough memory to open the picture."));
			return NULL;
		}
	}
	if (!ci)
		return NULL;
	const char *s = strrchr(path, '/');
	Doc *d = doc_alloc(ci, s ? s + 1 : path);
	if (!d) {
		comp_free(ci);
		return NULL;
	}
	snprintf(d->path, sizeof d->path, "%s", path);
	return d;
}

/* a PNG with see-through parts, which imgio_save's haven't: beside the file, then renamed over it */
static int save_png(const char *path, const Image *im, char *err, size_t errn)
{
	char real[PATH_MAX], tmp[PATH_MAX + 32];
	const char *to = realpath(path, real) ? real : path;   /* (a link: what it points at) */
	struct stat st;
	int had = stat(to, &st) == 0, ok = 0;
	size_t n = 0;
	uint8_t *png = image_png(im->px, im->w, im->h, &n);
	if (!png) {
		snprintf(err, errn, "%s", _("There isn't enough memory to save the picture."));
		return -1;
	}
	snprintf(tmp, sizeof tmp, "%s.~%d", to, (int)getpid());
	FILE *f = fopen(tmp, "wbe");
	if (f) {
		if (had)
			(void)!fchmod(fileno(f), st.st_mode & 07777);
		ok = fwrite(png, 1, n, f) == n;
		ok = fclose(f) == 0 && ok && rename(tmp, to) == 0;
	}
	if (!ok) {
		snprintf(err, errn, "%s", strerror(errno));
		if (f)
			unlink(tmp);
	}
	free(png);
	return ok ? 0 : -1;
}

int doc_save(Doc *d, const char *path, int *flattened, char *err, size_t errn)
{
	const char *ext = ext_of(path);
	int r;
	*flattened = 0;
	if (!strcasecmp(ext, "ora"))
		r = ora_save(path, d->ci, err, errn);
	else if (!strcasecmp(ext, "psd"))
		r = psd_save(path, d->ci, err, errn);
	else {   /* (the rest hold one picture: the layers flattened into it) */
		int w = comp_width(d->ci), h = comp_height(d->ci);
		Image im = {0};
		if (img_alloc(&im, w, h)) {
			snprintf(err, errn, "%s", _("There isn't enough memory to save the picture."));
			return -1;
		}
		int through = 0;
		if (!strcasecmp(ext, "png")) {
			comp_flatten(d->ci, 0, 0, w, h, im.px, w, -1);
			for (size_t i = 0; !through && i < (size_t)w * (size_t)h; i++)
				through = im.px[i] >> 24 != 255;
		} else   /* (no transparency there: on white) */
			comp_flatten(d->ci, 0, 0, w, h, im.px, w, 0xffffff);
		r = through ? save_png(path, &im, err, errn) : imgio_save(path, &im, 90, err, errn);
		img_free(&im);
		*flattened = comp_count(d->ci) > 1;
	}
	if (!r) {
		if (path != d->path)
			snprintf(d->path, sizeof d->path, "%s", path);
		const char *s = strrchr(path, '/');
		snprintf(d->name, sizeof d->name, "%s", s ? s + 1 : path);
		d->modified = 0, d->untitled = 0;
	}
	return r;
}

static void step_clear(Doc *d, HStep *st);
static void gone_collect(Doc *d);

static int layer_in(CompImage *ci, const CompLayer *l);
static int in_a_whole(const Doc *d, const CompLayer *l);

void doc_free(Doc *d)
{
	if (!d)
		return;
	for (int i = 0; i < d->ngone; i++)   /* (what only the history kept: not what a picture freed below owns) */
		if (!layer_in(d->ci, d->gone[i]) && !in_a_whole(d, d->gone[i]))
			comp_layer_free(d->ci, d->gone[i]);
	free(d->gone);
	for (int i = 0; i < d->nhist; i++)
		step_clear(d, &d->hist[i]);
	if (d->open) {
		step_clear(d, d->open);
		free(d->open);
	}
	free(d->sel);
	comp_free(d->ci);
	free(d);
}

const char *doc_title(const Doc *d, char *buf, size_t n)
{
	char zoom[32];
	i18n_number(zoom, sizeof zoom, d->zoom * 100, fabs(d->zoom * 100 - round(d->zoom * 100)) > 0.05 ? 1 : 0);
	const CompLayer *l = comp_layer(d->ci, d->active);
	snprintf(buf, n, "%s @ %s%% (%s, RGB/8)%s", d->name, zoom, l ? l->name : "", d->modified ? " *" : "");
	return buf;
}

/* ---------- the history ---------- */

static int layer_in(CompImage *ci, const CompLayer *l)
{
	for (int i = 0; i < comp_count(ci); i++)
		if (comp_layer(ci, i) == l)
			return 1;
	return 0;
}

static void step_clear(Doc *d, HStep *st)
{
	for (int i = 0; i < st->ntiles; i++)
		free(st->tiles[i].px);
	free(st->tiles);
	free(st->stack);
	free(st->settings);
	free(st->sel);
	if (st->whole)
		comp_free(st->whole);
	(void)d;
	memset(st, 0, sizeof *st);
}

/* (a layer taken out stays while a step names it; then it goes) */
static int named_by(const HStep *st, const CompLayer *l)
{
	for (int i = 0; i < st->nstack; i++)
		if (st->stack[i] == l)
			return 1;
	for (int i = 0; i < st->ntiles; i++)
		if (st->tiles[i].l == l)
			return 1;
	return 0;
}

/* (inside a picture some step keeps whole, for a crop or a flip: that picture owns it) */
static int in_a_whole(const Doc *d, const CompLayer *l)
{
	for (int k = 0; k < d->nhist; k++)
		if (d->hist[k].whole && layer_in(d->hist[k].whole, l))
			return 1;
	return d->open && d->open->whole && layer_in(d->open->whole, l);
}

static void gone_collect(Doc *d)
{
	for (int i = 0; i < d->ngone;) {
		CompLayer *l = d->gone[i];
		int kept = layer_in(d->ci, l);
		for (int k = 0; !kept && k < d->nhist; k++)
			kept = named_by(&d->hist[k], l);
		if (!kept && d->open)
			kept = named_by(d->open, l);
		if ((kept && layer_in(d->ci, l)) || in_a_whole(d, l)) {   /* (back in a picture: no longer only the history's) */
			d->gone[i] = d->gone[--d->ngone];
			continue;
		}
		if (!kept) {
			comp_layer_free(d->ci, l);
			d->gone[i] = d->gone[--d->ngone];
			continue;
		}
		i++;
	}
}

static void gone_note(Doc *d, CompLayer *l)
{
	for (int i = 0; i < d->ngone; i++)
		if (d->gone[i] == l)
			return;
	CompLayer **g = realloc(d->gone, sizeof *g * (size_t)(d->ngone + 1));
	if (!g)
		return;
	d->gone = g;
	d->gone[d->ngone++] = l;
}

void (*hist_interrupt)(Doc *d);

void hist_begin(Doc *d, const char *name)
{
	if (d->open && hist_interrupt)   /* (a dialog's step still open: the dialog finishes it first) */
		hist_interrupt(d);
	if (d->open)
		hist_end(d);
	d->open = calloc(1, sizeof *d->open);
	if (!d->open)
		return;
	snprintf(d->open->name, sizeof d->open->name, "%s", name);
	d->open->active = d->active;
}

static int tile_noted(HStep *st, CompLayer *l, int t, int is_mask)
{
	for (int i = st->ntiles - 1; i >= 0; i--)
		if (st->tiles[i].l == l && st->tiles[i].t == t && st->tiles[i].is_mask == is_mask)
			return 1;
	return 0;
}

static void note_tile(Doc *d, CompLayer *l, int tx, int ty, int is_mask)
{
	HStep *st = d->open;
	int ntx = comp_tiles_x(d->ci);
	if (!st || !l || tx < 0 || ty < 0 || tx >= ntx || ty >= comp_tiles_y(d->ci))
		return;
	int t = ty * ntx + tx;
	if (tile_noted(st, l, t, is_mask))
		return;
	if (st->ntiles == st->cap) {
		int cap = st->cap ? st->cap * 2 : 64;
		HTile *nt = realloc(st->tiles, sizeof *nt * (size_t)cap);
		if (!nt)
			return;
		st->tiles = nt, st->cap = cap;
	}
	HTile *h = &st->tiles[st->ntiles];
	h->l = l, h->t = t, h->is_mask = is_mask, h->px = NULL;
	void *src = is_mask ? (void *)(l->mask ? l->mask[t] : NULL) : (void *)l->tiles[t];
	size_t sz = is_mask ? (size_t)TS * TS : (size_t)TS * TS * 4;
	if (src) {
		h->px = malloc(sz);
		if (!h->px)
			return;
		memcpy(h->px, src, sz);
	}
	st->ntiles++;
}

void hist_tile(Doc *d, CompLayer *l, int tx, int ty) { note_tile(d, l, tx, ty, 0); }
void hist_mask_tile(Doc *d, CompLayer *l, int tx, int ty) { note_tile(d, l, tx, ty, 1); }

void hist_layers(Doc *d)
{
	HStep *st = d->open;
	if (!st || st->has_stack)
		return;
	int n = comp_count(d->ci);
	st->stack = malloc(sizeof *st->stack * (size_t)(n + 1));
	st->settings = malloc(sizeof *st->settings * (size_t)(n + 1));
	if (!st->stack || !st->settings) {
		free(st->stack);
		free(st->settings);
		st->stack = NULL, st->settings = NULL;
		return;
	}
	for (int i = 0; i < n; i++) {
		st->stack[i] = comp_layer(d->ci, i);
		st->settings[i] = *st->stack[i];
	}
	st->nstack = n, st->has_stack = 1;
	st->active = d->active;
}

void hist_selection(Doc *d)
{
	HStep *st = d->open;
	if (!st || st->has_sel)
		return;
	st->has_sel = 1;
	if (d->sel) {
		size_t sz = (size_t)comp_width(d->ci) * (size_t)comp_height(d->ci);
		if ((st->sel = malloc(sz)))
			memcpy(st->sel, d->sel, sz);
	}
}

void hist_whole(Doc *d, CompImage *next)
{
	HStep *st = d->open;
	if (!st || st->whole || !next)
		return;
	hist_selection(d);
	st->whole = d->ci;   /* (the picture as it was goes to the step) */
	d->ci = next;
	free(d->sel);        /* (the selection was the old size's) */
	d->sel = NULL;
	sel_bounds(d);
	if (d->active >= comp_count(d->ci))
		d->active = comp_count(d->ci) - 1;
}

void hist_end(Doc *d)
{
	HStep *st = d->open;
	if (!st)
		return;
	d->open = NULL;
	if (!st->ntiles && !st->has_stack && !st->has_sel && !st->whole) {   /* (nothing changed: no step) */
		free(st);
		return;
	}
	/* (layers the step took out: kept, for it to bring back) */
	for (int i = 0; st->has_stack && i < st->nstack; i++)
		if (!layer_in(d->ci, st->stack[i]))
			gone_note(d, st->stack[i]);
	/* (the steps undone are gone now; the oldest goes when there are too many) */
	for (int i = d->at; i < d->nhist; i++)
		step_clear(d, &d->hist[i]);
	d->nhist = d->at;
	if (d->nhist == ADV_MAX_HIST) {
		step_clear(d, &d->hist[0]);
		memmove(d->hist, d->hist + 1, sizeof *d->hist * (ADV_MAX_HIST - 1));
		d->nhist--;
	}
	d->hist[d->nhist++] = *st;
	d->steps++;
	d->at = d->nhist;
	free(st);
	d->modified = 1;
	gone_collect(d);
}

void hist_drop(Doc *d)
{
	if (!d->open)
		return;
	step_clear(d, d->open);
	free(d->open);
	d->open = NULL;
	gone_collect(d);
}

/* a step applied backwards or forwards: what it kept swapped with what's there */
static void swap_step(Doc *d, HStep *st)
{
	if (st->whole) {   /* (the picture itself: everything else in the step belongs to the one it holds) */
		CompImage *t = d->ci;
		d->ci = st->whole;
		st->whole = t;
		view_free_doc(d);   /* (the screen's copies were the other picture's size: made again when next shown) */
	}
	for (int i = st->ntiles - 1; i >= 0; i--) {
		HTile *h = &st->tiles[i];
		if (h->is_mask) {
			if (!h->l->mask)
				continue;
			void *cur = h->l->mask[h->t];
			h->l->mask[h->t] = h->px;
			h->px = cur;
		} else {
			void *cur = h->l->tiles[h->t];
			h->l->tiles[h->t] = h->px;
			h->px = cur;
		}
	}
	if (st->has_stack) {
		int n = comp_count(d->ci);
		CompLayer **now = malloc(sizeof *now * (size_t)(n + 1));
		CompLayer *now_set = malloc(sizeof *now_set * (size_t)(n + 1));
		if (now && now_set) {
			for (int i = 0; i < n; i++) {
				now[i] = comp_layer(d->ci, i);
				now_set[i] = *now[i];
			}
			while (comp_count(d->ci))
				comp_detach(d->ci, comp_count(d->ci) - 1);
			for (int i = 0; i < st->nstack; i++) {
				CompLayer *l = st->stack[i];
				uint32_t **tiles = l->tiles;
				uint8_t **mask = l->mask;
				*l = st->settings[i];   /* (its settings back; its pixels are its own) */
				l->tiles = tiles, l->mask = mask;
				comp_attach(d->ci, i, l);
			}
			for (int i = 0; i < n; i++)
				if (!layer_in(d->ci, now[i]))
					gone_note(d, now[i]);
			for (int i = 0; i < d->ngone;)   /* (those brought back are the picture's again) */
				if (layer_in(d->ci, d->gone[i]))
					d->gone[i] = d->gone[--d->ngone];
				else
					i++;
			free(st->stack);
			free(st->settings);
			st->stack = now, st->settings = now_set, st->nstack = n;
		} else {
			free(now);
			free(now_set);
		}
		int a = st->active;
		st->active = d->active;
		d->active = a;
	}
	if (st->has_sel) {
		uint8_t *cur = d->sel;
		d->sel = st->sel;
		st->sel = cur;
		sel_bounds(d);
	}
	if (d->active >= comp_count(d->ci))
		d->active = comp_count(d->ci) - 1;
	comp_damage_all(d->ci);
	d->modified = 1;
}

int hist_undo(Doc *d)
{
	if (d->open && hist_interrupt)
		hist_interrupt(d);
	if (d->open)
		hist_end(d);
	if (d->at <= 0)
		return 0;
	swap_step(d, &d->hist[--d->at]);
	return 1;
}

int hist_redo(Doc *d)
{
	if (d->open && hist_interrupt)
		hist_interrupt(d);
	if (d->open)
		hist_end(d);
	if (d->at >= d->nhist)
		return 0;
	swap_step(d, &d->hist[d->at++]);
	return 1;
}

void hist_goto(Doc *d, int at)
{
	while (d->at > at && hist_undo(d))
		;
	while (d->at < at && hist_redo(d))
		;
}

/* ---------- the selection ---------- */

static uint8_t *sel_buf(Doc *d)
{
	size_t sz = (size_t)comp_width(d->ci) * (size_t)comp_height(d->ci);
	if (!d->sel)
		d->sel = calloc(sz, 1);
	return d->sel;
}

void sel_bounds(Doc *d)
{
	int w = comp_width(d->ci), h = comp_height(d->ci), x0 = w, y0 = h, x1 = -1, y1 = -1;
	if (!d->sel) {
		d->sel_x = d->sel_y = 0, d->sel_w = w, d->sel_h = h;
		return;
	}
	for (int y = 0; y < h; y++) {
		const uint8_t *r = d->sel + (size_t)y * (size_t)w;
		for (int x = 0; x < w; x++)
			if (r[x]) {
				if (x < x0)
					x0 = x;
				if (x > x1)
					x1 = x;
				if (y < y0)
					y0 = y;
				y1 = y;
			}
	}
	if (x1 < 0) {   /* (nothing left in it: no selection) */
		free(d->sel);
		d->sel = NULL;
		d->sel_x = d->sel_y = 0, d->sel_w = w, d->sel_h = h;
		return;
	}
	d->sel_x = x0, d->sel_y = y0, d->sel_w = x1 - x0 + 1, d->sel_h = y1 - y0 + 1;
}

void sel_none(Doc *d)
{
	free(d->sel);
	d->sel = NULL;
	sel_bounds(d);
}

void sel_all(Doc *d)
{
	if (sel_buf(d))
		memset(d->sel, 255, (size_t)comp_width(d->ci) * (size_t)comp_height(d->ci));
	sel_bounds(d);
}

void sel_invert(Doc *d)
{
	if (!d->sel) {
		sel_all(d);
		return;
	}
	size_t sz = (size_t)comp_width(d->ci) * (size_t)comp_height(d->ci);
	for (size_t i = 0; i < sz; i++)
		d->sel[i] = (uint8_t)(255 - d->sel[i]);
	sel_bounds(d);
}

static inline void combine(uint8_t *p, int v, int mode)
{
	int o = *p;
	*p = (uint8_t)(mode == 1 ? (v > o ? v : o) : mode == 2 ? o * (255 - v) / 255 : mode == 3 ? o * v / 255 : v);
}

/* (a new selection replaces the old one entirely: what's outside the shape goes too) */
static void sel_start(Doc *d, int mode)
{
	if (mode == 0 && d->sel)
		memset(d->sel, 0, (size_t)comp_width(d->ci) * (size_t)comp_height(d->ci));
	if (mode == 2 || mode == 3) {   /* (subtracting from, or crossing, no selection: the whole picture's) */
		if (!d->sel && sel_buf(d))
			memset(d->sel, 255, (size_t)comp_width(d->ci) * (size_t)comp_height(d->ci));
	}
}

void sel_rect(Doc *d, int x, int y, int w, int h, int ellipse, int mode)
{
	int W = comp_width(d->ci), H = comp_height(d->ci);
	if (w < 0)
		x += w, w = -w;
	if (h < 0)
		y += h, h = -h;
	sel_start(d, mode);
	if (!sel_buf(d))
		return;
	int ys = mode == 3 ? 0 : y, ye = mode == 3 ? H : y + h, xs = mode == 3 ? 0 : x, xe = mode == 3 ? W : x + w;
	for (int yy = ys < 0 ? 0 : ys; yy < ye && yy < H; yy++)
		for (int xx = xs < 0 ? 0 : xs; xx < xe && xx < W; xx++) {
			int v = 0;
			if (xx >= x && xx < x + w && yy >= y && yy < y + h) {
				if (!ellipse)
					v = 255;
				else {   /* (an ellipse with a soft edge: its coverage over the pixel, near enough) */
					double cx = x + w / 2.0, cy = y + h / 2.0, rx = w / 2.0, ry = h / 2.0;
					double dx = (xx + 0.5 - cx) / rx, dy = (yy + 0.5 - cy) / ry, dd = sqrt(dx * dx + dy * dy);
					double edge = (1 - dd) * fmin(rx, ry) + 0.5;
					v = edge >= 1 ? 255 : edge <= 0 ? 0 : (int)(edge * 255);
				}
			}
			combine(&d->sel[(size_t)yy * (size_t)W + (size_t)xx], v, mode);
		}
	sel_bounds(d);
}

/* a polygon (the lasso's), filled by the even-odd rule a row at a time, four samples a pixel down for its edges */
void sel_poly(Doc *d, const int *pts, int n, int mode)
{
	int W = comp_width(d->ci), H = comp_height(d->ci);
	if (n < 3)
		return;
	sel_start(d, mode);
	if (!sel_buf(d))
		return;
	uint16_t *cov = calloc((size_t)W, sizeof *cov);   /* (four rows of 64 a pixel: 256 does not fit a byte) */
	double *xs = malloc(sizeof *xs * (size_t)n);
	if (!cov || !xs) {
		free(cov);
		free(xs);
		return;
	}
	for (int y = 0; y < H; y++) {
		memset(cov, 0, sizeof *cov * (size_t)W);
		for (int sub = 0; sub < 4; sub++) {
			double sy = y + (sub + 0.5) / 4;
			int k = 0;
			for (int i = 0, j = n - 1; i < n; j = i++) {
				double y0 = pts[2 * j + 1], y1 = pts[2 * i + 1];
				if ((y0 <= sy) != (y1 <= sy))
					xs[k++] = pts[2 * j] + (sy - y0) * (pts[2 * i] - pts[2 * j]) / (y1 - y0);
			}
			for (int a = 1; a < k; a++)   /* (few crossings: sorted by insertion) */
				for (int b = a; b > 0 && xs[b - 1] > xs[b]; b--) {
					double t = xs[b];
					xs[b] = xs[b - 1], xs[b - 1] = t;
				}
			for (int a = 0; a + 1 < k; a += 2) {
				int x0 = (int)ceil(xs[a] - 0.5), x1 = (int)ceil(xs[a + 1] - 0.5);
				for (int x = x0 < 0 ? 0 : x0; x < x1 && x < W; x++)
					cov[x] += 64;
			}
		}
		uint8_t *r = d->sel + (size_t)y * (size_t)W;
		for (int x = 0; x < W; x++) {
			int v = cov[x] >= 255 ? 255 : cov[x];
			if (v || mode == 3)
				combine(&r[x], v, mode);
		}
	}
	free(cov);
	free(xs);
	sel_bounds(d);
}

/* the magic wand: the pixels like the one clicked (each channel within the tolerance), touching it or anywhere */
void sel_wand(Doc *d, int x, int y, int tolerance, int contiguous, int all_layers, int mode)
{
	int W = comp_width(d->ci), H = comp_height(d->ci);
	if (x < 0 || y < 0 || x >= W || y >= H)
		return;
	uint32_t *src = malloc(sizeof *src * (size_t)W * (size_t)H);
	uint8_t *hit = calloc((size_t)W * (size_t)H, 1);
	if (!src || !hit) {
		free(src);
		free(hit);
		return;
	}
	CompLayer *l = comp_layer(d->ci, d->active);
	if (all_layers || !l)
		comp_render(d->ci, 0, 0, W, H, src, W);
	else
		for (int yy = 0; yy < H; yy++)
			for (int xx = 0; xx < W; xx++)
				src[(size_t)yy * (size_t)W + (size_t)xx] = comp_get(d->ci, l, xx, yy);
	uint32_t c = src[(size_t)y * (size_t)W + (size_t)x];
	int tol = tolerance;
#define LIKE(p) (abs((int)((p) >> 24) - (int)(c >> 24)) <= tol && abs((int)((p) >> 16 & 255) - (int)(c >> 16 & 255)) <= tol && \
                 abs((int)((p) >> 8 & 255) - (int)(c >> 8 & 255)) <= tol && abs((int)((p) & 255) - (int)(c & 255)) <= tol)
	if (!contiguous) {
		for (size_t i = 0; i < (size_t)W * (size_t)H; i++)
			hit[i] = LIKE(src[i]) ? 255 : 0;
	} else {   /* (a scanline flood: rows filled out to their edges, the rows above and below queued) */
		int *stack = malloc(sizeof *stack * 2 * 65536), sp = 0, cap = 65536;
		if (stack) {
			stack[sp++] = x, stack[sp++] = y;
			while (sp) {
				int sy = stack[--sp], sx = stack[--sp];
				size_t row = (size_t)sy * (size_t)W;
				if (hit[row + (size_t)sx] || !LIKE(src[row + (size_t)sx]))
					continue;
				int a = sx, b = sx;
				while (a > 0 && !hit[row + (size_t)a - 1] && LIKE(src[row + (size_t)a - 1]))
					a--;
				while (b < W - 1 && !hit[row + (size_t)b + 1] && LIKE(src[row + (size_t)b + 1]))
					b++;
				memset(hit + row + a, 255, (size_t)(b - a + 1));
				for (int dy = -1; dy <= 1; dy += 2) {
					int ny = sy + dy;
					if (ny < 0 || ny >= H)
						continue;
					size_t nrow = (size_t)ny * (size_t)W;
					for (int xx = a; xx <= b; xx++) {
						if (hit[nrow + (size_t)xx] || !LIKE(src[nrow + (size_t)xx]))
							continue;
						if (sp + 2 > 2 * cap) {
							int *ns = realloc(stack, sizeof *stack * 4 * (size_t)cap);
							if (!ns)
								break;
							stack = ns, cap *= 2;
						}
						stack[sp++] = xx, stack[sp++] = ny;
						while (xx <= b && LIKE(src[nrow + (size_t)xx]))   /* (one seed a run) */
							xx++;
					}
				}
			}
			free(stack);
		}
	}
#undef LIKE
	sel_start(d, mode);
	if (sel_buf(d))
		for (size_t i = 0; i < (size_t)W * (size_t)H; i++)
			if (hit[i] || mode == 3)
				combine(&d->sel[i], hit[i], mode);
	free(src);
	free(hit);
	sel_bounds(d);
}
