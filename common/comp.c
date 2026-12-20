/* Layers composited a tile at a time (comp.h). Each tile of the picture is worked out from the bottom layer up:
 * a layer's pixels over what's below in its blend mode (the W3C Compositing and Blending formulas, which are
 * Photoshop's), at its opacity, through its mask and, clipped, through the layer under it; an adjustment layer puts
 * what's below through its tables. Normal blending, by far the most used, is done four pixels at a time (SSE2); the
 * other modes a pixel at a time in floating point, which is exact enough and still quick at a tile's size. The
 * results are kept per tile until a change marks them; the tiles to work out are shared out between threads. */
#define _GNU_SOURCE
#include "comp.h"

#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TS COMP_TILE
#define TP (TS * TS)

struct CompImage {
	int w, h, tx, ty;
	CompLayer **layers;
	int n, cap;
	uint32_t **cache;        /* (the composited tiles, premultiplied) */
	unsigned char *valid;
	pthread_mutex_t lock;
};

static const char *const blend_names[CB_COUNT] = {
    "Normal", "Dissolve", "Darken", "Multiply", "Color Burn", "Linear Burn", "Darker Color", "Lighten", "Screen",
    "Color Dodge", "Linear Dodge (Add)", "Lighter Color", "Overlay", "Soft Light", "Hard Light", "Vivid Light",
    "Linear Light", "Pin Light", "Hard Mix", "Difference", "Exclusion", "Subtract", "Divide", "Hue", "Saturation",
    "Color", "Luminosity"};

const char *comp_blend_name(CompBlend mode) { return mode >= 0 && mode < CB_COUNT ? blend_names[mode] : "Normal"; }

/* ---------- the picture and its layers ---------- */

CompImage *comp_new(int w, int h)
{
	if (w <= 0 || h <= 0 || w > 65536 || h > 65536)
		return NULL;
	CompImage *ci = calloc(1, sizeof *ci);
	if (!ci)
		return NULL;
	ci->w = w, ci->h = h;
	ci->tx = (w + TS - 1) / TS, ci->ty = (h + TS - 1) / TS;
	ci->cache = calloc((size_t)ci->tx * (size_t)ci->ty, sizeof *ci->cache);
	ci->valid = calloc((size_t)ci->tx * (size_t)ci->ty, 1);
	if (!ci->cache || !ci->valid) {
		free(ci->cache);
		free(ci->valid);
		free(ci);
		return NULL;
	}
	pthread_mutex_init(&ci->lock, NULL);
	return ci;
}

static void layer_free(CompImage *ci, CompLayer *l)
{
	(void)ci;
	size_t nt = (size_t)l->ntiles;   /* (its own count: a layer the history kept may be from before a crop) */
	for (size_t i = 0; i < nt; i++) {
		free(l->tiles[i]);
		if (l->mask)
			free(l->mask[i]);
	}
	free(l->tiles);
	free(l->mask);
	free(l);
}

void comp_free(CompImage *ci)
{
	if (!ci)
		return;
	for (int i = 0; i < ci->n; i++)
		layer_free(ci, ci->layers[i]);
	free(ci->layers);
	size_t nt = (size_t)ci->tx * (size_t)ci->ty;
	for (size_t i = 0; i < nt; i++)
		free(ci->cache[i]);
	free(ci->cache);
	free(ci->valid);
	pthread_mutex_destroy(&ci->lock);
	free(ci);
}

int comp_width(const CompImage *ci) { return ci->w; }
int comp_height(const CompImage *ci) { return ci->h; }
int comp_count(const CompImage *ci) { return ci->n; }
CompLayer *comp_layer(CompImage *ci, int i) { return i >= 0 && i < ci->n ? ci->layers[i] : NULL; }

CompLayer *comp_insert(CompImage *ci, int i, CompKind kind, const char *name)
{
	if (i < 0 || i > ci->n)
		i = ci->n;
	if (ci->n == ci->cap) {
		int cap = ci->cap ? ci->cap * 2 : 8;
		CompLayer **nl = realloc(ci->layers, sizeof *nl * (size_t)cap);
		if (!nl)
			return NULL;
		ci->layers = nl, ci->cap = cap;
	}
	CompLayer *l = calloc(1, sizeof *l);
	if (!l)
		return NULL;
	l->tiles = calloc((size_t)ci->tx * (size_t)ci->ty, sizeof *l->tiles);
	if (!l->tiles) {
		free(l);
		return NULL;
	}
	l->kind = kind;
	l->ntiles = ci->tx * ci->ty;
	size_t n = strlen(name ? name : "");
	if (n >= sizeof l->name)
		n = sizeof l->name - 1;
	memcpy(l->name, name ? name : "", n);
	l->visible = 1, l->opacity = 255, l->fill = 255, l->blend = CB_NORMAL, l->mask_default = 255;
	for (int c = 0; c < 3; c++)
		for (int v = 0; v < 256; v++)
			l->lut[c][v] = (uint8_t)v;
	memmove(ci->layers + i + 1, ci->layers + i, sizeof *ci->layers * (size_t)(ci->n - i));
	ci->layers[i] = l;
	ci->n++;
	comp_damage_all(ci);
	return l;
}

void comp_remove(CompImage *ci, int i)
{
	if (i < 0 || i >= ci->n)
		return;
	layer_free(ci, ci->layers[i]);
	memmove(ci->layers + i, ci->layers + i + 1, sizeof *ci->layers * (size_t)(ci->n - i - 1));
	ci->n--;
	comp_damage_all(ci);
}

void comp_move(CompImage *ci, int from, int to)
{
	if (from < 0 || from >= ci->n || to < 0 || to >= ci->n || from == to)
		return;
	CompLayer *l = ci->layers[from];
	if (from < to)
		memmove(ci->layers + from, ci->layers + from + 1, sizeof *ci->layers * (size_t)(to - from));
	else
		memmove(ci->layers + to + 1, ci->layers + to, sizeof *ci->layers * (size_t)(from - to));
	ci->layers[to] = l;
	comp_damage_all(ci);
}

CompLayer *comp_detach(CompImage *ci, int i)
{
	if (i < 0 || i >= ci->n)
		return NULL;
	CompLayer *l = ci->layers[i];
	memmove(ci->layers + i, ci->layers + i + 1, sizeof *ci->layers * (size_t)(ci->n - i - 1));
	ci->n--;
	comp_damage_all(ci);
	return l;
}

void comp_attach(CompImage *ci, int i, CompLayer *l)
{
	if (!l)
		return;
	if (ci->n == ci->cap) {
		int cap = ci->cap ? ci->cap * 2 : 8;
		CompLayer **nl = realloc(ci->layers, sizeof *nl * (size_t)cap);
		if (!nl)
			return;
		ci->layers = nl, ci->cap = cap;
	}
	if (i < 0 || i > ci->n)
		i = ci->n;
	memmove(ci->layers + i + 1, ci->layers + i, sizeof *ci->layers * (size_t)(ci->n - i));
	ci->layers[i] = l;
	ci->n++;
	comp_damage_all(ci);
}

void comp_layer_free(CompImage *ci, CompLayer *l)
{
	if (l)
		layer_free(ci, l);
}

int comp_tiles_x(const CompImage *ci) { return ci->tx; }
int comp_tiles_y(const CompImage *ci) { return ci->ty; }

uint8_t *comp_mask_tile(CompImage *ci, CompLayer *l, int tx, int ty, int make)
{
	if (!l->mask || tx < 0 || ty < 0 || tx >= ci->tx || ty >= ci->ty)
		return NULL;
	uint8_t **t = &l->mask[(size_t)ty * (size_t)ci->tx + (size_t)tx];
	if (!*t && make && (*t = malloc(TP)))
		memset(*t, l->mask_default, TP);
	return *t;
}

int comp_mask_add(CompImage *ci, CompLayer *l, int hidden)
{
	if (!l->mask && !(l->mask = calloc((size_t)ci->tx * (size_t)ci->ty, sizeof *l->mask)))
		return -1;
	l->mask_default = hidden ? 0 : 255;
	l->mask_on = 1;
	comp_damage_all(ci);
	return 0;
}

CompLayer *comp_layer_dup(CompImage *ci, const CompLayer *src)
{
	CompLayer *l = malloc(sizeof *l);
	if (!l)
		return NULL;
	*l = *src;
	size_t nt = (size_t)ci->tx * (size_t)ci->ty;
	l->ntiles = (int)nt;
	l->tiles = calloc(nt, sizeof *l->tiles);
	l->mask = src->mask ? calloc(nt, sizeof *l->mask) : NULL;
	if (!l->tiles || (src->mask && !l->mask)) {
		free(l->tiles);
		free(l->mask);
		free(l);
		return NULL;
	}
	for (size_t i = 0; i < nt; i++) {
		if (src->tiles[i]) {
			if (!(l->tiles[i] = malloc(TP * sizeof **l->tiles)))
				goto nomem;
			memcpy(l->tiles[i], src->tiles[i], TP * sizeof **l->tiles);
		}
		if (src->mask && src->mask[i]) {
			if (!(l->mask[i] = malloc(TP)))
				goto nomem;
			memcpy(l->mask[i], src->mask[i], TP);
		}
	}
	return l;
nomem:   /* (a copy missing pieces would lose pixels without a word: none at all) */
	comp_layer_free(ci, l);
	return NULL;
}

CompImage *comp_reframe(CompImage *ci, int x, int y, int w, int h)
{
	CompImage *n = comp_new(w, h);
	if (!n)
		return NULL;
	uint32_t *row = malloc(sizeof *row * (size_t)w);
	uint8_t *mrow = malloc((size_t)w);
	int bad = !row || !mrow;
	for (int i = 0; !bad && i < ci->n; i++) {
		const CompLayer *s = ci->layers[i];
		CompLayer *l = comp_insert(n, n->n, s->kind, s->name);
		if (!l) {
			bad = 1;
			break;
		}
		uint32_t **tiles = l->tiles;
		*l = *s;   /* (its settings) */
		l->tiles = tiles, l->mask = NULL, l->ntiles = n->tx * n->ty;
		if (s->mask) {
			if (comp_mask_add(n, l, s->mask_default == 0) < 0) {
				bad = 1;
				break;
			}
			l->mask_on = s->mask_on, l->mask_default = s->mask_default;
		}
		for (int yy = 0; yy < h; yy++) {   /* (a row at a time, through the tiles: premultiplied as they are) */
			int sy = y + yy, any = 0;
			for (int xx = 0; xx < w; xx++) {
				int sx = x + xx;
				row[xx] = sx >= 0 && sy >= 0 && sx < ci->w && sy < ci->h ? comp_get(ci, s, sx, sy) : 0;
				any |= row[xx] != 0;
				if (s->mask) {
					const uint8_t *mt = sx >= 0 && sy >= 0 && sx < ci->w && sy < ci->h ? s->mask[(size_t)(sy / TS) * (size_t)ci->tx + (size_t)(sx / TS)] : NULL;
					mrow[xx] = mt ? mt[(sy % TS) * TS + sx % TS] : s->mask_default;
				}
			}
			for (int xx = 0; any && xx < w; xx++) {
				if (!row[xx])
					continue;
				uint32_t *t = comp_tile(n, l, xx / TS, yy / TS, 1);
				if (!t) {
					bad = 1;
					break;
				}
				t[(yy % TS) * TS + xx % TS] = row[xx];
			}
			for (int xx = 0; !bad && s->mask && xx < w; xx++) {
				if (mrow[xx] == l->mask_default)
					continue;
				uint8_t *mt = comp_mask_tile(n, l, xx / TS, yy / TS, 1);
				if (!mt) {
					bad = 1;
					break;
				}
				mt[(yy % TS) * TS + xx % TS] = mrow[xx];
			}
			if (bad)
				break;
		}
	}
	free(row);
	free(mrow);
	if (bad) {   /* (a picture missing layers or pixels mustn't pass for the real one: none at all) */
		comp_free(n);
		return NULL;
	}
	return n;
}

/* ---------- pixels ---------- */

uint32_t *comp_tile(CompImage *ci, CompLayer *l, int tx, int ty, int make)
{
	if (tx < 0 || ty < 0 || tx >= ci->tx || ty >= ci->ty)
		return NULL;
	uint32_t **t = &l->tiles[(size_t)ty * (size_t)ci->tx + (size_t)tx];
	if (!*t && make)
		*t = calloc(TP, sizeof **t);
	return *t;
}

uint32_t comp_get(const CompImage *ci, const CompLayer *l, int x, int y)
{
	if (x < 0 || y < 0 || x >= ci->w || y >= ci->h)
		return 0;
	const uint32_t *t = l->tiles[(size_t)(y / TS) * (size_t)ci->tx + (size_t)(x / TS)];
	return t ? t[(y % TS) * TS + x % TS] : 0;
}

static inline uint32_t premultiply(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255)
		return p;
	if (!a)
		return 0;
	uint32_t r = ((p >> 16 & 255) * a + 127) / 255, g = ((p >> 8 & 255) * a + 127) / 255, b = ((p & 255) * a + 127) / 255;
	return a << 24 | r << 16 | g << 8 | b;
}

static inline uint32_t unpremultiply(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255 || !a)
		return a ? p : 0;
	uint32_t r = ((p >> 16 & 255) * 255 + a / 2) / a, g = ((p >> 8 & 255) * 255 + a / 2) / a, b = ((p & 255) * 255 + a / 2) / a;
	return a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

int comp_put(CompImage *ci, CompLayer *l, const uint32_t *px, int w, int h, int stride, int x, int y)
{
	for (int ty = (y < 0 ? 0 : y) / TS; ty < ci->ty && ty * TS < y + h; ty++)
		for (int tx = (x < 0 ? 0 : x) / TS; tx < ci->tx && tx * TS < x + w; tx++) {
			int x0 = tx * TS > x ? tx * TS : x, x1 = (tx + 1) * TS < x + w ? (tx + 1) * TS : x + w;
			int y0 = ty * TS > y ? ty * TS : y, y1 = (ty + 1) * TS < y + h ? (ty + 1) * TS : y + h;
			if (x1 > ci->w)
				x1 = ci->w;
			if (y1 > ci->h)
				y1 = ci->h;
			int any = 0;   /* (a tile is made only for pixels that aren't transparent) */
			uint32_t *t = comp_tile(ci, l, tx, ty, 0);
			for (int yy = y0; yy < y1 && !any && !t; yy++)
				for (int xx = x0; xx < x1; xx++)
					if (px[(size_t)(yy - y) * (size_t)stride + (size_t)(xx - x)] >> 24) {
						any = 1;
						break;
					}
			if (!t && !any)
				continue;
			if (!t && !(t = comp_tile(ci, l, tx, ty, 1)))
				return -1;
			for (int yy = y0; yy < y1; yy++)
				for (int xx = x0; xx < x1; xx++)
					t[(yy % TS) * TS + xx % TS] = premultiply(px[(size_t)(yy - y) * (size_t)stride + (size_t)(xx - x)]);
		}
	comp_damage(ci, x, y, w, h);
	return 0;
}

void comp_trim(CompImage *ci, CompLayer *l)
{
	size_t nt = (size_t)ci->tx * (size_t)ci->ty;
	for (size_t i = 0; i < nt; i++) {
		uint32_t *t = l->tiles[i];
		if (!t)
			continue;
		uint32_t any = 0;
		for (int k = 0; k < TP && !any; k++)
			any |= t[k] >> 24;
		if (!any) {
			free(t);
			l->tiles[i] = NULL;
		}
	}
}

/* ---------- damage ---------- */

void comp_damage(CompImage *ci, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	int tx0 = x < 0 ? 0 : x / TS, ty0 = y < 0 ? 0 : y / TS;
	int tx1 = (x + w - 1) / TS, ty1 = (y + h - 1) / TS;
	if (tx1 >= ci->tx)
		tx1 = ci->tx - 1;
	if (ty1 >= ci->ty)
		ty1 = ci->ty - 1;
	pthread_mutex_lock(&ci->lock);
	for (int ty = ty0; ty <= ty1; ty++)
		for (int tx = tx0; tx <= tx1; tx++)
			ci->valid[(size_t)ty * (size_t)ci->tx + (size_t)tx] = 0;
	pthread_mutex_unlock(&ci->lock);
}

void comp_damage_all(CompImage *ci)
{
	pthread_mutex_lock(&ci->lock);
	memset(ci->valid, 0, (size_t)ci->tx * (size_t)ci->ty);
	pthread_mutex_unlock(&ci->lock);
}

/* ---------- blending ---------- */

static inline float lum(float r, float g, float b) { return 0.3f * r + 0.59f * g + 0.11f * b; }

static void clip_color(float *c)
{
	float l = lum(c[0], c[1], c[2]);
	float n = fminf(c[0], fminf(c[1], c[2])), x = fmaxf(c[0], fmaxf(c[1], c[2]));
	if (n < 0)
		for (int i = 0; i < 3; i++)
			c[i] = l + (c[i] - l) * l / (l - n);
	if (x > 1)
		for (int i = 0; i < 3; i++)
			c[i] = l + (c[i] - l) * (1 - l) / (x - l);
}

static void set_lum(float *c, float l)
{
	float d = l - lum(c[0], c[1], c[2]);
	for (int i = 0; i < 3; i++)
		c[i] += d;
	clip_color(c);
}

static void set_sat(float *c, float s)
{
	int mx = 0, mn = 0;
	for (int i = 1; i < 3; i++) {
		if (c[i] > c[mx])
			mx = i;
		if (c[i] < c[mn])
			mn = i;
	}
	if (mx == mn) {
		c[0] = c[1] = c[2] = 0;
		return;
	}
	int md = 3 - mx - mn;
	c[md] = (c[md] - c[mn]) * s / (c[mx] - c[mn]);
	c[mx] = s;
	c[mn] = 0;
}

static inline float sat(const float *c) { return fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2])); }

static inline float burn(float b, float s) { return b >= 1 ? 1 : s <= 0 ? 0 : 1 - fminf(1, (1 - b) / s); }
static inline float dodge(float b, float s) { return b <= 0 ? 0 : s >= 1 ? 1 : fminf(1, b / (1 - s)); }

static inline float sep(CompBlend m, float b, float s)
{
	switch (m) {
	case CB_DARKEN: return fminf(b, s);
	case CB_MULTIPLY: return b * s;
	case CB_COLOR_BURN: return burn(b, s);
	case CB_LINEAR_BURN: return fmaxf(0, b + s - 1);
	case CB_LIGHTEN: return fmaxf(b, s);
	case CB_SCREEN: return b + s - b * s;
	case CB_COLOR_DODGE: return dodge(b, s);
	case CB_LINEAR_DODGE: return fminf(1, b + s);
	case CB_OVERLAY: return b <= 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
	case CB_HARD_LIGHT: return s <= 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
	case CB_SOFT_LIGHT: {
		if (s <= 0.5f)
			return b - (1 - 2 * s) * b * (1 - b);
		float d = b <= 0.25f ? ((16 * b - 12) * b + 4) * b : sqrtf(b);
		return b + (2 * s - 1) * (d - b);
	}
	case CB_VIVID_LIGHT: return s <= 0.5f ? burn(b, 2 * s) : dodge(b, 2 * s - 1);
	case CB_LINEAR_LIGHT: return fminf(1, fmaxf(0, b + 2 * s - 1));
	case CB_PIN_LIGHT: return s <= 0.5f ? fminf(b, 2 * s) : fmaxf(b, 2 * s - 1);
	case CB_HARD_MIX: return b + s >= 1 ? 1 : 0;
	case CB_DIFFERENCE: return fabsf(b - s);
	case CB_EXCLUSION: return b + s - 2 * b * s;
	case CB_SUBTRACT: return fmaxf(0, b - s);
	case CB_DIVIDE: return s <= 0 ? (b <= 0 ? 0 : 1) : fminf(1, b / s);
	default: return s;
	}
}

/* B(Cb, Cs) for a whole colour (plain, 0..1) */
static void blend_rgb(CompBlend m, const float *cb, const float *cs, float *out)
{
	float t[3];
	switch (m) {
	case CB_HUE:
		memcpy(t, cs, sizeof t);
		set_sat(t, sat(cb));
		set_lum(t, lum(cb[0], cb[1], cb[2]));
		break;
	case CB_SATURATION:
		memcpy(t, cb, sizeof t);
		set_sat(t, sat(cs));
		set_lum(t, lum(cb[0], cb[1], cb[2]));
		break;
	case CB_COLOR:
		memcpy(t, cs, sizeof t);
		set_lum(t, lum(cb[0], cb[1], cb[2]));
		break;
	case CB_LUMINOSITY:
		memcpy(t, cb, sizeof t);
		set_lum(t, lum(cs[0], cs[1], cs[2]));
		break;
	case CB_DARKER_COLOR:
		memcpy(t, lum(cs[0], cs[1], cs[2]) < lum(cb[0], cb[1], cb[2]) ? cs : cb, sizeof t);
		break;
	case CB_LIGHTER_COLOR:
		memcpy(t, lum(cs[0], cs[1], cs[2]) > lum(cb[0], cb[1], cb[2]) ? cs : cb, sizeof t);
		break;
	default:
		for (int i = 0; i < 3; i++)
			t[i] = sep(m, cb[i], cs[i]);
	}
	memcpy(out, t, sizeof t);
}

/* (Dissolve: a pixel is all the source or none of it, by a fixed noise against its alpha) */
static inline uint32_t noise(int x, int y)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return (h ^ (h >> 16)) & 255;
}

/* one pixel: source s (premultiplied) over backdrop b (premultiplied) in mode m, at a (0..255, the mask's and the
   opacity's together) */
static inline uint32_t blend_one(uint32_t b, uint32_t s, CompBlend m, int a, int x, int y)
{
	uint32_t sa = s >> 24;
	if (!sa || !a)
		return b;
	if (m == CB_DISSOLVE) {
		if (noise(x, y) >= sa * (uint32_t)a / 255)
			return b;
		s = unpremultiply(s) | 0xff000000u;
		sa = 255, a = 255, m = CB_NORMAL;
	}
	float as = sa / 255.0f * a / 255.0f, ab = (b >> 24) / 255.0f;
	float cs[3], cb[3], bs[3], cbp[3];
	for (int i = 0; i < 3; i++) {
		int sh = 16 - 8 * i;
		float sp = (s >> sh & 255) / 255.0f, bp = (b >> sh & 255) / 255.0f;
		cs[i] = sp / (sa / 255.0f);
		cb[i] = ab > 0 ? bp / ab : 0;
		cbp[i] = bp;
	}
	if (m == CB_NORMAL)
		memcpy(bs, cs, sizeof bs);
	else
		blend_rgb(m, cb, cs, bs);
	float ao = as + ab * (1 - as);
	uint32_t o = (uint32_t)(ao * 255 + 0.5f) << 24;
	for (int i = 0; i < 3; i++) {
		float mixed = (1 - ab) * cs[i] + ab * bs[i];
		float c = as * mixed + (1 - as) * cbp[i];
		int v = (int)(c * 255 + 0.5f);
		v = v < 0 ? 0 : v > 255 ? 255 : v;
		if ((uint32_t)v > o >> 24)   /* (premultiplied: never more than its alpha) */
			v = (int)(o >> 24);
		o |= (uint32_t)v << (16 - 8 * i);
	}
	return o;
}

uint32_t comp_blend_px(uint32_t b, uint32_t s, CompBlend mode, int opacity)
{
	return blend_one(b, s, mode, opacity, 0, 0);
}

/* Normal at full opacity, no mask: d = s + d * (255 - sa) / 255, four pixels at a time */
static void over_row(uint32_t *d, const uint32_t *s, int n)
{
	int i = 0;
#ifdef __SSE2__
	const __m128i zero = _mm_setzero_si128(), c128 = _mm_set1_epi16(128);
	for (; i + 4 <= n; i += 4) {
		__m128i sv = _mm_loadu_si128((const __m128i *)(s + i));
		__m128i alpha = _mm_srli_epi32(sv, 24);
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(alpha, zero)) == 0xffff)
			continue;   /* (all four transparent: nothing to do) */
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(alpha, _mm_set1_epi32(255))) == 0xffff) {
			_mm_storeu_si128((__m128i *)(d + i), sv);   /* (all four opaque: the source) */
			continue;
		}
		__m128i dv = _mm_loadu_si128((const __m128i *)(d + i));
		/* (255 - alpha), spread to each pixel's four channels as 16-bit numbers */
		__m128i ia = _mm_sub_epi32(_mm_set1_epi32(255), alpha);
		ia = _mm_or_si128(ia, _mm_slli_epi32(ia, 16));
		__m128i ia_lo = _mm_shuffle_epi32(ia, _MM_SHUFFLE(1, 1, 0, 0)), ia_hi = _mm_shuffle_epi32(ia, _MM_SHUFFLE(3, 3, 2, 2));
		__m128i dlo = _mm_mullo_epi16(_mm_unpacklo_epi8(dv, zero), ia_lo);
		__m128i dhi = _mm_mullo_epi16(_mm_unpackhi_epi8(dv, zero), ia_hi);
		/* (x / 255, rounded: (x + 128 + ((x + 128) >> 8)) >> 8) */
		dlo = _mm_add_epi16(dlo, c128);
		dhi = _mm_add_epi16(dhi, c128);
		dlo = _mm_srli_epi16(_mm_add_epi16(dlo, _mm_srli_epi16(dlo, 8)), 8);
		dhi = _mm_srli_epi16(_mm_add_epi16(dhi, _mm_srli_epi16(dhi, 8)), 8);
		__m128i r = _mm_adds_epu8(_mm_packus_epi16(dlo, dhi), sv);
		_mm_storeu_si128((__m128i *)(d + i), r);
	}
#endif
	for (; i < n; i++) {
		uint32_t sp = s[i], sa = sp >> 24;
		if (!sa)
			continue;
		if (sa == 255) {
			d[i] = sp;
			continue;
		}
		uint32_t dp = d[i], ia = 255 - sa, o = 0;
		for (int sh = 0; sh < 32; sh += 8) {
			uint32_t x = (dp >> sh & 255) * ia + 128;
			x = (x + (x >> 8)) >> 8;
			x += sp >> sh & 255;
			o |= (x > 255 ? 255 : x) << sh;
		}
		d[i] = o;
	}
}

/* ---------- a tile, worked out ---------- */

static void compose_tile(CompImage *ci, int tx, int ty, uint32_t *dst)
{
	memset(dst, 0, TP * sizeof *dst);
	size_t ti = (size_t)ty * (size_t)ci->tx + (size_t)tx;
	const CompLayer *base = NULL;   /* (what a clipped layer is shown through) */
	for (int li = 0; li < ci->n; li++) {
		const CompLayer *l = ci->layers[li];
		if (!l->clip)
			base = l;
		if (!l->visible || (l->clip && (!base || !base->visible)))
			continue;
		int op = l->kind == CL_ADJUST ? l->opacity : l->opacity * l->fill / 255;
		if (!op)
			continue;
		const uint8_t *mask = l->mask && l->mask_on ? l->mask[ti] : NULL;
		int mdef = l->mask && l->mask_on ? l->mask_default : 255;
		if (!mask && !mdef)
			continue;
		const uint32_t *clip_px = NULL;
		const uint8_t *clip_mask = NULL;
		int clip_mdef = 255;
		if (l->clip) {
			clip_px = base->tiles[ti];
			if (!clip_px)
				continue;   /* (nothing of the layer under it here: nothing shows) */
			clip_mask = base->mask && base->mask_on ? base->mask[ti] : NULL;
			clip_mdef = base->mask && base->mask_on ? base->mask_default : 255;
		}
		if (l->kind == CL_ADJUST) {
			for (int k = 0; k < TP; k++) {
				int a = op * (mask ? mask[k] : mdef) / 255;
				if (clip_px)
					a = a * (int)(clip_px[k] >> 24) / 255 * (clip_mask ? clip_mask[k] : clip_mdef) / 255;
				uint32_t p = dst[k];
				if (!a || !(p >> 24))
					continue;
				uint32_t u = unpremultiply(p), r = u >> 16 & 255, g = u >> 8 & 255, b = u & 255;
				uint32_t nr = l->lut[0][r], ng = l->lut[1][g], nb = l->lut[2][b];
				r = (r * (255 - (uint32_t)a) + nr * (uint32_t)a + 127) / 255;
				g = (g * (255 - (uint32_t)a) + ng * (uint32_t)a + 127) / 255;
				b = (b * (255 - (uint32_t)a) + nb * (uint32_t)a + 127) / 255;
				dst[k] = premultiply((u & 0xff000000u) | r << 16 | g << 8 | b);
			}
			continue;
		}
		const uint32_t *src = l->tiles[ti];
		if (!src)
			continue;
		if (l->blend == CB_NORMAL && op == 255 && !mask && mdef == 255 && !clip_px) {
			over_row(dst, src, TP);
			continue;
		}
		for (int k = 0; k < TP; k++) {
			int a = op * (mask ? mask[k] : mdef) / 255;
			if (clip_px)
				a = a * (int)(clip_px[k] >> 24) / 255 * (clip_mask ? clip_mask[k] : clip_mdef) / 255;
			dst[k] = blend_one(dst[k], src[k], l->blend, a, tx * TS + k % TS, ty * TS + k / TS);
		}
	}
}

/* ---------- the threads ---------- */

static struct {
	pthread_mutex_t m;
	pthread_cond_t go, done;
	int n, started, gen, busy;
	CompImage *ci;
	int *list, count, next;
} pool = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0, 0, NULL, NULL, 0, 0};

static int take(void)
{
	pthread_mutex_lock(&pool.m);
	int i = pool.next < pool.count ? pool.list[pool.next++] : -1;
	pthread_mutex_unlock(&pool.m);
	return i;
}

static void work(CompImage *ci, int i)
{
	uint32_t *t = ci->cache[i];
	if (!t)
		return;
	compose_tile(ci, i % ci->tx, i / ci->tx, t);
	pthread_mutex_lock(&ci->lock);
	ci->valid[i] = 1;
	pthread_mutex_unlock(&ci->lock);
}

static void *worker(void *arg)
{
	(void)arg;
	int seen = 0;
	for (;;) {
		pthread_mutex_lock(&pool.m);
		while (pool.gen == seen)
			pthread_cond_wait(&pool.go, &pool.m);
		seen = pool.gen;
		pool.busy++;
		CompImage *ci = pool.ci;
		pthread_mutex_unlock(&pool.m);
		for (int i; (i = take()) >= 0;)
			work(ci, i);
		pthread_mutex_lock(&pool.m);
		if (--pool.busy == 0)
			pthread_cond_signal(&pool.done);
		pthread_mutex_unlock(&pool.m);
	}
	return NULL;
}

void comp_threads(int n)
{
	if (n <= 0) {
		long c = sysconf(_SC_NPROCESSORS_ONLN);
		n = c > 0 ? (int)c : 1;
	}
	pool.n = n > 16 ? 16 : n;
}

static void start_threads(void)
{
	if (!pool.n)
		comp_threads(0);
	while (pool.started < pool.n - 1) {   /* (the caller is one of them) */
		pthread_t t;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		if (pthread_create(&t, &at, worker, NULL)) {
			pthread_attr_destroy(&at);
			break;
		}
		pthread_attr_destroy(&at);
		pool.started++;
	}
}

/* the tiles of x, y, w, h not kept yet: worked out */
static void bring_up_to_date(CompImage *ci, int x, int y, int w, int h)
{
	int tx0 = x < 0 ? 0 : x / TS, ty0 = y < 0 ? 0 : y / TS;
	int tx1 = (x + w - 1) / TS, ty1 = (y + h - 1) / TS;
	if (tx1 >= ci->tx)
		tx1 = ci->tx - 1;
	if (ty1 >= ci->ty)
		ty1 = ci->ty - 1;
	if (tx1 < tx0 || ty1 < ty0)
		return;
	int *list = malloc(sizeof *list * (size_t)(tx1 - tx0 + 1) * (size_t)(ty1 - ty0 + 1)), n = 0;
	if (!list)
		return;
	for (int ty = ty0; ty <= ty1; ty++)
		for (int tx = tx0; tx <= tx1; tx++) {
			int i = ty * ci->tx + tx;
			if (ci->valid[i])
				continue;
			if (!ci->cache[i] && !(ci->cache[i] = malloc(TP * sizeof **ci->cache)))
				continue;
			list[n++] = i;
		}
	if (n > 1)
		start_threads();
	if (n <= 1 || pool.started == 0) {
		for (int k = 0; k < n; k++)
			work(ci, list[k]);
		free(list);
		return;
	}
	pthread_mutex_lock(&pool.m);
	pool.ci = ci, pool.list = list, pool.count = n, pool.next = 0;
	pool.gen++;
	pthread_cond_broadcast(&pool.go);
	pthread_mutex_unlock(&pool.m);
	for (int i; (i = take()) >= 0;)
		work(ci, i);
	pthread_mutex_lock(&pool.m);
	while (pool.busy > 0 || pool.next < pool.count)
		pthread_cond_wait(&pool.done, &pool.m);
	pool.list = NULL, pool.count = 0;
	pthread_mutex_unlock(&pool.m);
	free(list);
}

void comp_render(CompImage *ci, int x, int y, int w, int h, uint32_t *out, int stride)
{
	if (x < 0)
		w += x, out -= x, x = 0;
	if (y < 0)
		h += y, out -= (size_t)y * (size_t)stride, y = 0;
	if (x + w > ci->w)
		w = ci->w - x;
	if (y + h > ci->h)
		h = ci->h - y;
	if (w <= 0 || h <= 0)
		return;
	bring_up_to_date(ci, x, y, w, h);
	for (int yy = y; yy < y + h; yy++) {
		uint32_t *o = out + (size_t)(yy - y) * (size_t)stride;
		for (int xx = x; xx < x + w;) {
			int tx = xx / TS, run = (tx + 1) * TS - xx;
			if (run > x + w - xx)
				run = x + w - xx;
			const uint32_t *t = ci->cache[(size_t)(yy / TS) * (size_t)ci->tx + (size_t)tx];
			if (t)
				memcpy(o + (xx - x), t + (yy % TS) * TS + xx % TS, (size_t)run * sizeof *o);
			else
				memset(o + (xx - x), 0, (size_t)run * sizeof *o);
			xx += run;
		}
	}
}

void comp_flatten(CompImage *ci, int x, int y, int w, int h, uint32_t *out, int stride, long opaque)
{
	comp_render(ci, x, y, w, h, out, stride);
	if (x < 0)
		w += x, out -= x, x = 0;
	if (y < 0)
		h += y, out -= (size_t)y * (size_t)stride, y = 0;
	if (x + w > ci->w)
		w = ci->w - x;
	if (y + h > ci->h)
		h = ci->h - y;
	if (w <= 0 || h <= 0)
		return;
	uint32_t bg = opaque < 0 ? 0 : (uint32_t)opaque | 0xff000000u;
	uint32_t *row = opaque < 0 ? NULL : malloc((size_t)w * sizeof *row);
	if (opaque >= 0 && !row)
		return;
	for (int yy = 0; yy < h; yy++) {
		uint32_t *o = out + (size_t)yy * (size_t)stride;
		if (opaque < 0) {
			for (int xx = 0; xx < w; xx++)
				o[xx] = unpremultiply(o[xx]);
			continue;
		}
		for (int xx = 0; xx < w; xx++)
			row[xx] = bg;
		over_row(row, o, w);
		memcpy(o, row, (size_t)w * sizeof *o);
	}
	free(row);
}
