/* A picture of the project at a moment: the video tracks from the last (behind) to the first (in front), each
 * event's frame fitted into the picture and laid on what's under it. Where two events on one track overlap, the
 * overlap is the transition, as in Vegas: the later comes in over the earlier (a crossfade, a dip to black, a
 * wipe, a slide, an iris) from the overlap's start to its end. Fades in and out go to transparent, so a lower
 * track (or black) shows through. */
#define _GNU_SOURCE
#include "mm.h"

#include <math.h>
#include <pthread.h>
#if defined(__SSE2__) && !defined(FX_PLAIN)
#include <emmintrin.h>
#define OVER_SSE2 1
#endif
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
	char *lost;   /* (renderer_lost) */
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
	free(r->lost);
	free(r);
}

const char *renderer_lost(const Renderer *r) { return r->lost; }

static void lost(Renderer *r, const char *path)
{
	if (!r->lost)
		r->lost = strdup(path);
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

#ifdef OVER_SSE2
/* x / 255 rounded down, for 0 <= x < 65535 (16-bit lanes) */
static inline __m128i div255_16(__m128i x)
{
	return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(x, _mm_set1_epi16(1)), _mm_srli_epi16(x, 8)), 8);
}

/* what's under, (q * inv + 127) / 255 a channel, two pixels' channels in 16-bit lanes (inv: each pixel's, in all
   four of its lanes) */
static inline __m128i under16(__m128i q, __m128i inv)
{
	return div255_16(_mm_add_epi16(_mm_mullo_epi16(q, inv), _mm_set1_epi16(127)));
}
#endif

/* src (premultiplied, sw x sh) laid over dst (opaque, dw x dh) at (ox, oy), its alpha times a (0..256). With SSE2 four
   pixels at once outside an iris, the same to the bit (the products and sums all under 65535) */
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
		int x = x0;
#ifdef OVER_SSE2
		if (!c->iris && a <= 256) {
			const __m128i zero = _mm_setzero_si128(), av = _mm_set1_epi16((short)a), ff = _mm_set1_epi32((int)0xff000000u);
			const __m128i av32 = _mm_set1_epi32(a), c255 = _mm_set1_epi16(255);
			for (; x + 4 <= x1; x += 4) {
				__m128i p = _mm_loadu_si128((const __m128i *)(s + x)), q = _mm_loadu_si128((const __m128i *)(d + x));
				/* (each pixel's alpha times a, the nothing-to-lay ones kept as they are) */
				__m128i sa32 = _mm_srli_epi32(_mm_mullo_epi16(_mm_srli_epi32(p, 24), av32), 8);
				__m128i none = _mm_cmpeq_epi32(sa32, zero);
				__m128i r[2];
				for (int h = 0; h < 2; h++) {
					__m128i p16 = h ? _mm_unpackhi_epi8(p, zero) : _mm_unpacklo_epi8(p, zero);
					__m128i q16 = h ? _mm_unpackhi_epi8(q, zero) : _mm_unpacklo_epi8(q, zero);
					__m128i top = _mm_srli_epi16(_mm_mullo_epi16(p16, av), 8);   /* (a channel times a: alpha's too) */
					__m128i sa = _mm_shufflehi_epi16(_mm_shufflelo_epi16(top, _MM_SHUFFLE(3, 3, 3, 3)), _MM_SHUFFLE(3, 3, 3, 3));
					r[h] = _mm_add_epi16(top, under16(q16, _mm_sub_epi16(c255, sa)));
				}
				__m128i out = _mm_or_si128(_mm_packus_epi16(r[0], r[1]), ff);   /* (each channel past 255 kept at it) */
				out = _mm_or_si128(_mm_and_si128(none, q), _mm_andnot_si128(none, out));
				_mm_storeu_si128((__m128i *)(d + x), out);
			}
		}
#endif
		for (; x < x1; x++) {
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
		int x = x0;
#ifdef OVER_SSE2
		if (!c->iris && sa <= 255) {   /* (its colour plus what's under, never past 255: no clamp, as below) */
			const __m128i zero = _mm_setzero_si128(), invv = _mm_set1_epi16((short)inv);
			const __m128i col = _mm_set_epi16(0, (short)r, (short)g, (short)b, 0, (short)r, (short)g, (short)b);
			const __m128i ff = _mm_set1_epi32((int)0xff000000u);
			for (; x + 4 <= x1; x += 4) {
				__m128i q = _mm_loadu_si128((const __m128i *)(d + x));
				__m128i lo = _mm_add_epi16(col, under16(_mm_unpacklo_epi8(q, zero), invv));
				__m128i hi = _mm_add_epi16(col, under16(_mm_unpackhi_epi8(q, zero), invv));
				_mm_storeu_si128((__m128i *)(d + x), _mm_or_si128(_mm_packus_epi16(lo, hi), ff));
			}
		}
#endif
		for (; x < x1; x++) {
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
	if (!o)
		lost(r, e->path);
	if (!o || !o->info.has_video)
		return;
	double z, pxo, pyo;
	pan_at(e, t - e->start, &z, &pxo, &pyo);
	if (z <= 1.0001 && !fx_any(e)) {
		MmFrame *f = mm_frame(o->m, e->offset + (t - e->start), w, h);
		if (!f || mm_broken(o->m))
			lost(r, e->path);
		if (!f)
			return;
		int ox = (w - f->w) / 2 + shift_x, oy = (h - f->h) / 2;   /* (fitted, keeping its shape: bars where it doesn't fill) */
		over(out, w, h, f->px, f->w, f->h, ox, oy, a, clip);
		mm_frame_free(f);
		return;
	}
	/* (Pan/Crop: the picture asked for z times as big, and the part around its middle that's the size it would have
	   fitted at cut out, so it's as sharp as the file allows; then its effects. Never bigger than 8192, which a 4K
	   project's would be: asked for smaller then, and the part made bigger) */
	double big = fmax(w, h) * z, less = big > 8192 ? 8192 / big : 1;
	int zw = (int)lround(w * z * less), zh = (int)lround(h * z * less);
	MmFrame *f = mm_frame(o->m, e->offset + (t - e->start), zw, zh);
	if (!f || mm_broken(o->m))
		lost(r, e->path);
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
		int bw = (int)lround(vw / less), bh = (int)lround(vh / less);
		uint32_t *bigger = less < 1 ? malloc(sizeof *bigger * (size_t)bw * (size_t)bh) : NULL;
		if (bigger && mm_scale(part, vw, vh, bigger, bw, bh) == 0) {
			free(part);
			part = bigger, vw = bw, vh = bh;
		} else
			free(bigger);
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
