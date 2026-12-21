/* A picture of the project at a moment: the video tracks from the last (behind) to the first (in front), each
 * event's frame fitted into the picture and laid on what's under it. Where two events on one track overlap, the
 * overlap is the transition, as in Vegas: the later comes in over the earlier (a crossfade, a dip to black, a
 * wipe, a slide, an iris) from the overlap's start to its end. Fades in and out go to transparent, so a lower
 * track (or black) shows through. */
#define _GNU_SOURCE
#include "mm.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define OPEN_MAX 24   /* (files kept open by one renderer: the least lately used closed past this) */

typedef struct {
	char *path;
	MmMedia *m;
	MmInfo info;
	unsigned long used;
} Open;

struct Renderer {
	Open open[OPEN_MAX];
	int hw;
	unsigned long tick;
};

Renderer *renderer_new(int hw)
{
	Renderer *r = calloc(1, sizeof *r);
	if (r)
		r->hw = hw;
	return r;
}

void renderer_free(Renderer *r)
{
	if (!r)
		return;
	for (int i = 0; i < OPEN_MAX; i++)
		if (r->open[i].path) {
			mm_close(r->open[i].m);
			free(r->open[i].path);
		}
	free(r);
}

static Open *get(Renderer *r, const char *path)
{
	Open *free_slot = NULL, *oldest = NULL;
	for (int i = 0; i < OPEN_MAX; i++) {
		Open *o = &r->open[i];
		if (o->path && !strcmp(o->path, path)) {
			o->used = ++r->tick;
			return o->m ? o : NULL;
		}
		if (!o->path && !free_slot)
			free_slot = o;
		if (o->path && (!oldest || o->used < oldest->used))
			oldest = o;
	}
	Open *o = free_slot ? free_slot : oldest;
	if (o->path) {
		mm_close(o->m);
		free(o->path);
		memset(o, 0, sizeof *o);
	}
	char err[256];
	if (!(o->path = strdup(path)))
		return NULL;
	o->m = mm_open(path, r->hw, &o->info, err, sizeof err);   /* (a file that won't open: remembered as such) */
	o->used = ++r->tick;
	return o->m ? o : NULL;
}

/* ---------- laying one picture on another ---------- */

typedef struct {
	int x0, y0, x1, y1;   /* (only this part of the picture is touched) */
	int iris;             /* (and only within this circle: its radius squared, from the centre; 0: no circle) */
	double cx, cy;
} Clip;

/* src (premultiplied, sw x sh) laid over dst (opaque, dw x dh) at (ox, oy), its alpha times a (0..256) */
static void over(uint32_t *dst, int dw, int dh, const uint32_t *src, int sw, int sh, int ox, int oy, int a, const Clip *c)
{
	if (a <= 0)
		return;
	int x0 = ox < c->x0 ? c->x0 : ox, y0 = oy < c->y0 ? c->y0 : oy;
	int x1 = ox + sw > c->x1 ? c->x1 : ox + sw, y1 = oy + sh > c->y1 ? c->y1 : oy + sh;
	x1 = x1 > dw ? dw : x1, y1 = y1 > dh ? dh : y1;
	x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
	for (int y = y0; y < y1; y++) {
		uint32_t *d = dst + (size_t)y * (size_t)dw;
		const uint32_t *s = src + (size_t)(y - oy) * (size_t)sw - ox;
		double dy = y + 0.5 - c->cy;
		for (int x = x0; x < x1; x++) {
			if (c->iris) {
				double dx = x + 0.5 - c->cx;
				if (dx * dx + dy * dy > c->iris)
					continue;
			}
			uint32_t p = s[x];
			uint32_t sa = (p >> 24) * (uint32_t)a >> 8;
			if (!sa)
				continue;
			if (sa == 255 && a == 256) {
				d[x] = p | 0xff000000u;
				continue;
			}
			/* (premultiplied over: each channel src*a + dst*(1 - srcalpha*a)) */
			uint32_t inv = 255 - sa, q = d[x];
			uint32_t r = ((p >> 16 & 255) * (uint32_t)a >> 8) + ((q >> 16 & 255) * inv + 127) / 255;
			uint32_t g = ((p >> 8 & 255) * (uint32_t)a >> 8) + ((q >> 8 & 255) * inv + 127) / 255;
			uint32_t b = ((p & 255) * (uint32_t)a >> 8) + ((q & 255) * inv + 127) / 255;
			d[x] = 0xff000000u | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
		}
	}
}

static void fill_rect(uint32_t *dst, int dw, int dh, uint32_t argb, int a, const Clip *c)
{
	int x0 = c->x0 < 0 ? 0 : c->x0, y0 = c->y0 < 0 ? 0 : c->y0, x1 = c->x1 > dw ? dw : c->x1, y1 = c->y1 > dh ? dh : c->y1;
	uint32_t sa = (uint32_t)a * 255 >> 8, inv = 255 - sa;
	uint32_t r = (argb >> 16 & 255) * sa / 255, g = (argb >> 8 & 255) * sa / 255, b = (argb & 255) * sa / 255;
	for (int y = y0; y < y1; y++) {
		uint32_t *d = dst + (size_t)y * (size_t)dw;
		double dy = y + 0.5 - c->cy;
		for (int x = x0; x < x1; x++) {
			if (c->iris) {
				double dx = x + 0.5 - c->cx;
				if (dx * dx + dy * dy > c->iris)
					continue;
			}
			uint32_t q = d[x];
			d[x] = 0xff000000u | (r + ((q >> 16 & 255) * inv + 127) / 255) << 16 | (g + ((q >> 8 & 255) * inv + 127) / 255) << 8 |
			       (b + ((q & 255) * inv + 127) / 255);
		}
	}
}

/* ---------- Video FX ---------- */

/* a box blur, one way (a row or a column: n values `step` apart), r each side, in place */
static void box(uint32_t *p, int n, int step, int r, uint32_t *tmp)
{
	if (r <= 0 || n < 2)
		return;
	uint32_t s[4] = {0};
	for (int i = -r; i <= r; i++) {   /* (the edges held: the first and last repeated outwards) */
		uint32_t v = p[(size_t)(i < 0 ? 0 : i >= n ? n - 1 : i) * (size_t)step];
		for (int c = 0; c < 4; c++)
			s[c] += v >> (c * 8) & 255;
	}
	uint32_t div = (uint32_t)(2 * r + 1);
	for (int i = 0; i < n; i++) {
		tmp[i] = (s[0] + div / 2) / div | (s[1] + div / 2) / div << 8 | (s[2] + div / 2) / div << 16 | (s[3] + div / 2) / div << 24;
		uint32_t out = p[(size_t)(i - r < 0 ? 0 : i - r) * (size_t)step], in = p[(size_t)(i + r + 1 >= n ? n - 1 : i + r + 1) * (size_t)step];
		for (int c = 0; c < 4; c++)
			s[c] += (in >> (c * 8) & 255) - (out >> (c * 8) & 255);
	}
	for (int i = 0; i < n; i++)
		p[(size_t)i * (size_t)step] = tmp[i];
}

void fx_apply(const Event *e, uint32_t *px, int w, int h, double scale)
{
	if (!fx_any(e) || w <= 0 || h <= 0)
		return;
	/* (brightness and contrast: one table for every channel; saturation and sepia from each pixel's lightness) */
	uint8_t lut[256];
	double c = 1 + e->fx_contrast, b = e->fx_bright;
	c = c < 0 ? 0 : c;
	for (int i = 0; i < 256; i++) {
		double v = ((i / 255.0 - 0.5) * c + 0.5 + b) * 255;
		lut[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5);
	}
	int sat = (int)lround((1 + e->fx_sat) * 256), sepia = e->fx_sepia;
	int tone = e->fx_bright != 0 || e->fx_contrast != 0;
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
		uint32_t p = px[i], a = p >> 24;
		int r = p >> 16 & 255, g = p >> 8 & 255, bl = p & 255;
		if (tone && a == 255)   /* (premultiplied: only the opaque, as video is; titles keep their edges) */
			r = lut[r], g = lut[g], bl = lut[bl];
		if (sat != 256 || sepia) {
			int y = (r * 77 + g * 150 + bl * 29) >> 8;
			r = y + ((r - y) * sat >> 8), g = y + ((g - y) * sat >> 8), bl = y + ((bl - y) * sat >> 8);
			if (sepia) {   /* (the classic brown: from the lightness, then a little of the colour) */
				int sr = y * 240 / 255 + 16, sg = y * 200 / 255 + 8, sb = y * 145 / 255;
				r = (r + 3 * sr) / 4, g = (g + 3 * sg) / 4, bl = (bl + 3 * sb) / 4;
			}
			r = r < 0 ? 0 : r > (int)a ? (int)a : r;
			g = g < 0 ? 0 : g > (int)a ? (int)a : g;
			bl = bl < 0 ? 0 : bl > (int)a ? (int)a : bl;
		}
		px[i] = a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
	}
	int rad = (int)lround(e->fx_blur * scale);
	if (rad > 0) {   /* (three box blurs each way: close to a Gaussian) */
		uint32_t *tmp = malloc(sizeof *tmp * (size_t)(w > h ? w : h));
		if (!tmp)
			return;
		for (int pass = 0; pass < 3; pass++) {
			for (int y = 0; y < h; y++)
				box(px + (size_t)y * (size_t)w, w, 1, rad, tmp);
			for (int x = 0; x < w; x++)
				box(px + x, h, w, rad, tmp);
		}
		free(tmp);
	}
}

/* ---------- an event's look at a moment ---------- */

/* its opacity from its fades and level (0..1); the transition's part is the caller's */
static double ev_alpha(const Event *e, double t)
{
	double a = e->level;
	double in = t - e->start, out = e->start + e->length - t;
	if (e->fade_in > 0 && in < e->fade_in)
		a *= in / e->fade_in;
	if (e->fade_out > 0 && out < e->fade_out)
		a *= out / e->fade_out;
	a *= env_value(e, in);   /* (its opacity envelope, if it has one) */
	return a < 0 ? 0 : a > 1 ? 1 : a;
}

static void paint_event(Renderer *r, const Event *e, double t, double track_level, double alpha, uint32_t *out, int w, int h,
                       const Clip *clip, int shift_x)
{
	int a = (int)lround(alpha * track_level * 256);
	if (a <= 0)
		return;
	a = a > 256 ? 256 : a;
	if (e->kind == EV_COLOR) {
		fill_rect(out, w, h, e->color, a, clip);
		return;
	}
	if (e->kind == EV_TITLE) {   /* (drawn already, the frame's size, by titles.c) */
		const uint32_t *px = title_get(e, w, h);
		if (px) {
			over(out, w, h, px, w, h, shift_x, 0, a, clip);
			title_put(px);
		}
		return;
	}
	if (e->kind != EV_MEDIA || !e->path)
		return;
	Open *o = get(r, e->path);
	if (!o || !o->info.has_video)
		return;
	double z, pxo, pyo;
	pan_at(e, t - e->start, &z, &pxo, &pyo);
	if (z <= 1.0001 && !fx_any(e)) {
		MmFrame *f = mm_frame(o->m, e->offset + (t - e->start), w, h);
		if (!f)
			return;
		int ox = (w - f->w) / 2 + shift_x, oy = (h - f->h) / 2;   /* (fitted, keeping its shape: bars where it doesn't fill) */
		over(out, w, h, f->px, f->w, f->h, ox, oy, a, clip);
		mm_frame_free(f);
		return;
	}
	/* (Pan/Crop: the picture asked for z times as big, and the part around its middle that's the size it would have
	   fitted at cut out, so it's as sharp as the file allows; then its effects) */
	int zw = (int)lround(w * z), zh = (int)lround(h * z);
	zw = zw > 8192 ? 8192 : zw, zh = zh > 8192 ? 8192 : zh;
	MmFrame *f = mm_frame(o->m, e->offset + (t - e->start), zw, zh);
	if (!f)
		return;
	int vw = (int)lround(f->w / z), vh = (int)lround(f->h / z);
	vw = vw < 1 ? 1 : vw > f->w ? f->w : vw, vh = vh < 1 ? 1 : vh > f->h ? f->h : vh;
	int x0 = (int)lround(f->w * (0.5 + pxo) - vw / 2.0), y0 = (int)lround(f->h * (0.5 + pyo) - vh / 2.0);
	x0 = x0 < 0 ? 0 : x0 > f->w - vw ? f->w - vw : x0, y0 = y0 < 0 ? 0 : y0 > f->h - vh ? f->h - vh : y0;
	uint32_t *part = malloc(sizeof *part * (size_t)vw * (size_t)vh);
	if (part) {
		for (int y = 0; y < vh; y++)
			memcpy(part + (size_t)y * (size_t)vw, f->px + (size_t)(y0 + y) * (size_t)f->w + x0, sizeof *part * (size_t)vw);
		fx_apply(e, part, vw, vh, h / 1080.0);
		over(out, w, h, part, vw, vh, (w - vw) / 2 + shift_x, (h - vh) / 2, a, clip);
		free(part);
	}
	mm_frame_free(f);
}

int render_frame(Renderer *r, const Project *p, double t, uint32_t *out, int w, int h)
{
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
		out[i] = 0xff000000u;
	int any_solo = 0;
	for (int i = 0; i < p->ntr; i++)
		any_solo |= p->tr[i].kind == TR_VIDEO && p->tr[i].solo;
	for (int i = p->ntr - 1; i >= 0; i--) {
		const Track *tr = &p->tr[i];
		if (tr->kind != TR_VIDEO || tr->mute || (any_solo && !tr->solo) || tr->level <= 0)
			continue;
		/* (the events showing now: at most two overlap on a track, the earlier and the later coming in) */
		const Event *a = NULL, *b = NULL;
		for (int k = 0; k < tr->nev; k++) {
			const Event *e = &tr->ev[k];
			if (t >= e->start && t < e->start + e->length) {
				if (!a)
					a = e;
				else if (!b)
					b = e;
			}
		}
		Clip all = {0, 0, w, h, 0, 0, 0};
		if (!a)
			continue;
		if (!b) {
			paint_event(r, a, t, tr->level, ev_alpha(a, t), out, w, h, &all, 0);
			continue;
		}
		/* (b comes in over a across their overlap: how far along, 0..1) */
		double o0 = b->start, o1 = a->start + a->length < b->start + b->length ? a->start + a->length : b->start + b->length;
		double q = o1 > o0 ? (t - o0) / (o1 - o0) : 1;
		q = q < 0 ? 0 : q > 1 ? 1 : q;
		double aa = ev_alpha(a, t), ba = ev_alpha(b, t);
		/* (the overlap's own fades aren't counted twice: inside it the transition is the fade) */
		if (b->fade_in > 0 && t - b->start < b->fade_in)
			ba = b->level;
		if (a->fade_out > 0 && a->start + a->length - t < a->fade_out)
			aa = a->level;
		switch (b->trans) {
		case TX_DIP: {   /* (the first half to black, the second from it) */
			if (q < 0.5) {
				paint_event(r, a, t, tr->level, aa, out, w, h, &all, 0);
				fill_rect(out, w, h, 0, (int)(q * 2 * 256), &all);
			} else {
				paint_event(r, b, t, tr->level, ba, out, w, h, &all, 0);
				fill_rect(out, w, h, 0, (int)((1 - q) * 2 * 256), &all);
			}
			break;
		}
		case TX_WIPE: {   /* (from the left) */
			paint_event(r, a, t, tr->level, aa, out, w, h, &all, 0);
			Clip c = {0, 0, (int)lround(q * w), h, 0, 0, 0};
			paint_event(r, b, t, tr->level, ba, out, w, h, &c, 0);
			break;
		}
		case TX_SLIDE: {   /* (in from the right, pushing nothing: over it) */
			paint_event(r, a, t, tr->level, aa, out, w, h, &all, 0);
			paint_event(r, b, t, tr->level, ba, out, w, h, &all, (int)lround((1 - q) * w));
			break;
		}
		case TX_IRIS: {
			paint_event(r, a, t, tr->level, aa, out, w, h, &all, 0);
			double rad = q * sqrt((double)w * w + (double)h * h) / 2;
			Clip c = {0, 0, w, h, (int)(rad * rad) + 1, w / 2.0, h / 2.0};
			if (q > 0)
				paint_event(r, b, t, tr->level, ba, out, w, h, &c, 0);
			break;
		}
		default:   /* (a crossfade) */
			paint_event(r, a, t, tr->level, aa, out, w, h, &all, 0);
			paint_event(r, b, t, tr->level, ba * q, out, w, h, &all, 0);
		}
	}
	return 0;
}
