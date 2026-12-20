/* Photoshop files (.psd, version 1 of Adobe's file format; the large .psb kind is refused) read into layers and
 * written from them (psd.h). Read: RGB, grayscale, duotone (as grayscale) and indexed colour, 8 or 16 bits a
 * channel (16 brought down to 8: the layer engine is 8-bit for now); each layer's pixels (raw, PackBits or ZIP, with
 * or without prediction), its name (the Unicode one when there is one), blend mode, opacity, fill, visibility,
 * clipping, locked transparency and pixel mask (its own rectangle and its colour outside it). Groups aren't layers
 * here yet: their layers are kept in one flat list, a hidden group's hidden, a group's opacity multiplied into each
 * of its layers' (close, but not what Photoshop shows where they overlap); the group's blend mode and mask are
 * dropped. Invert, Posterize and Levels adjustment layers become adjustment layers; other adjustments and fill
 * layers keep their pixels if they have any and are left out otherwise. Layer effects, vector masks, text and smart
 * objects' own data are dropped (their pixels are kept). A file with no layers comes in as one layer, from the
 * picture composited. Written: 8-bit RGB, each pixel layer PackBits-compressed with its settings and mask, its name
 * in Unicode too, and the picture composited (adjustment layers in it; they aren't written as layers). The file is
 * read whole into memory (2 GB at most), and every length in it is checked before it's used: a damaged or hostile
 * file is refused, never read past its end. Saving writes a new file beside the old and renames it over. */
#define _GNU_SOURCE
#include "psd.h"
#include "i18n.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define TS COMP_TILE
#define TP (TS * TS)
#define MAX_FILE ((uint64_t)2 << 30)
#define MAX_SIDE 30000                     /* (Photoshop's own limit for .psd) */
#define MAX_PIXELS ((uint64_t)1 << 28)     /* (the picture's) */
#define MAX_LAYER_PIXELS ((uint64_t)1 << 30) /* (all its layers' together) */
#define MAX_CHANNELS 56

/* the blend modes' keys, in CompBlend's order */
static const char blend_keys[CB_COUNT][5] = {
    "norm", "diss", "dark", "mul ", "idiv", "lbrn", "dkCl", "lite", "scrn", "div ", "lddg", "lgCl", "over", "sLit",
    "hLit", "vLit", "lLit", "pLit", "hMix", "diff", "smud", "fsub", "fdiv", "hue ", "sat ", "colr", "lum "};

/* the keys of adjustment and fill layers (they have no pixels of their own) */
static const char adjust_keys[][5] = {"SoCo", "GdFl", "PtFl", "brit", "levl", "curv", "expA", "vibA", "hue ", "hue2",
                                      "blnc", "blwh", "phfl", "mixr", "clrL", "nvrt", "post", "thrs", "grdm", "selc"};

/* Mac OS Roman's 0x80..0xff: Photoshop's names before Unicode ones (and other programs' still) */
static const uint16_t mac_roman[128] = {
    0x00c4, 0x00c5, 0x00c7, 0x00c9, 0x00d1, 0x00d6, 0x00dc, 0x00e1, 0x00e0, 0x00e2, 0x00e4, 0x00e3,
    0x00e5, 0x00e7, 0x00e9, 0x00e8, 0x00ea, 0x00eb, 0x00ed, 0x00ec, 0x00ee, 0x00ef, 0x00f1, 0x00f3,
    0x00f2, 0x00f4, 0x00f6, 0x00f5, 0x00fa, 0x00f9, 0x00fb, 0x00fc, 0x2020, 0x00b0, 0x00a2, 0x00a3,
    0x00a7, 0x2022, 0x00b6, 0x00df, 0x00ae, 0x00a9, 0x2122, 0x00b4, 0x00a8, 0x2260, 0x00c6, 0x00d8,
    0x221e, 0x00b1, 0x2264, 0x2265, 0x00a5, 0x00b5, 0x2202, 0x2211, 0x220f, 0x03c0, 0x222b, 0x00aa,
    0x00ba, 0x03a9, 0x00e6, 0x00f8, 0x00bf, 0x00a1, 0x00ac, 0x221a, 0x0192, 0x2248, 0x2206, 0x00ab,
    0x00bb, 0x2026, 0x00a0, 0x00c0, 0x00c3, 0x00d5, 0x0152, 0x0153, 0x2013, 0x2014, 0x201c, 0x201d,
    0x2018, 0x2019, 0x00f7, 0x25ca, 0x00ff, 0x0178, 0x2044, 0x20ac, 0x2039, 0x203a, 0xfb01, 0xfb02,
    0x2021, 0x00b7, 0x201a, 0x201e, 0x2030, 0x00c2, 0x00ca, 0x00c1, 0x00cb, 0x00c8, 0x00cd, 0x00ce,
    0x00cf, 0x00cc, 0x00d3, 0x00d4, 0xf8ff, 0x00d2, 0x00da, 0x00db, 0x00d9, 0x0131, 0x02c6, 0x02dc,
    0x00af, 0x02d8, 0x02d9, 0x02da, 0x00b8, 0x02dd, 0x02db, 0x02c7};

static void damaged(char *err, size_t errn) { snprintf(err, errn, "%s", _("The file is damaged or incomplete.")); }

/* ---------- reading: a cursor over bytes that never goes past them ---------- */

typedef struct {
	const uint8_t *b;
	size_t n, pos;
	int bad;   /* (something was asked for past the end) */
} Rd;

static const uint8_t *rd_take(Rd *r, size_t k)
{
	if (r->bad || k > r->n - r->pos) {
		r->bad = 1;
		return NULL;
	}
	const uint8_t *p = r->b + r->pos;
	r->pos += k;
	return p;
}

static unsigned rd_u8(Rd *r)
{
	const uint8_t *p = rd_take(r, 1);
	return p ? p[0] : 0;
}

static unsigned rd_u16(Rd *r)
{
	const uint8_t *p = rd_take(r, 2);
	return p ? (unsigned)p[0] << 8 | p[1] : 0;
}

static uint32_t rd_u32(Rd *r)
{
	const uint8_t *p = rd_take(r, 4);
	return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
}

static int32_t rd_s32(Rd *r)
{
	uint32_t v = rd_u32(r);
	return v < 0x80000000u ? (int32_t)v : (int32_t)(v - 0x80000000u) - INT32_MAX - 1;
}

static int rd_s16(Rd *r)
{
	unsigned v = rd_u16(r);
	return v < 0x8000 ? (int)v : (int)v - 0x10000;
}

/* the next k bytes as a cursor of their own (bad, and the parent too, when there aren't so many) */
static Rd rd_sub(Rd *r, size_t k)
{
	Rd s = {0};
	const uint8_t *p = rd_take(r, k);
	if (!p) {
		s.bad = 1;
		return s;
	}
	s.b = p, s.n = k;
	return s;
}

/* the next tagged block: '8BIM' (or '8B64'), its key, its data; up to three bytes of padding before it skipped
   (writers pad them to two or four, or not at all). 0 at the end or at anything else */
static int next_block(Rd *r, char key[4], Rd *data)
{
	if (r->bad)
		return 0;
	size_t p = r->pos;
	for (int k = 0;; k++, p++) {
		if (k > 3 || r->n - p < 12)
			return 0;
		if (!memcmp(r->b + p, "8BIM", 4) || !memcmp(r->b + p, "8B64", 4))
			break;
	}
	r->pos = p + 4;
	memcpy(key, rd_take(r, 4), 4);
	uint32_t len = rd_u32(r);
	*data = rd_sub(r, len);
	if (data->bad) {
		r->bad = 0, r->pos = r->n;   /* (a block running past its section: the rest isn't read) */
		return 0;
	}
	return 1;
}

/* ---------- a channel's rows, decompressed ---------- */

typedef struct {
	int comp, bps, w, h, y, zon, zdone;
	const uint8_t *cnt;   /* (PackBits: each row's byte count, two bytes) */
	const uint8_t *p;     /* (the data) */
	size_t n, off;
	uint8_t *raw;         /* (a row as stored: w * bps bytes) */
	z_stream z;
} Dec;

static void unpack_bits(const uint8_t *s, size_t k, uint8_t *d, size_t rb)
{
	size_t i = 0, o = 0;
	while (i < k && o < rb) {
		int h = s[i] > 127 ? (int)s[i] - 256 : s[i];
		i++;
		if (h >= 0) {   /* (h + 1 bytes as they are) */
			size_t m = (size_t)h + 1;
			if (m > k - i)
				m = k - i;
			if (m > rb - o)
				m = rb - o;
			memcpy(d + o, s + i, m);
			o += m;
			i += (size_t)h + 1;
		} else if (h != -128) {   /* (the next byte, 1 - h times) */
			if (i >= k)
				break;
			size_t m = (size_t)(1 - h);
			if (m > rb - o)
				m = rb - o;
			memset(d + o, s[i++], m);
			o += m;
		}
	}
	memset(d + o, 0, rb - o);   /* (a short row: the rest left black) */
}

/* comp: 0 raw, 1 PackBits (cnt: the rows' counts), 2 ZIP, 3 ZIP with prediction. -1: a kind we don't know */
static int dec_init(Dec *d, int comp, int depth, int w, int h, const uint8_t *cnt, const uint8_t *p, size_t n)
{
	memset(d, 0, sizeof *d);
	if (comp < 0 || comp > 3)
		return -1;
	d->comp = comp, d->bps = depth / 8, d->w = w, d->h = h, d->cnt = cnt, d->p = p, d->n = n;
	d->raw = malloc((size_t)w * (size_t)d->bps + 1);
	if (!d->raw)
		return -1;
	if (comp >= 2) {
		d->z.next_in = (Bytef *)(uintptr_t)p;   /* (zlib doesn't write to its input) */
		d->z.avail_in = (uInt)n;
		if (inflateInit(&d->z) != Z_OK) {
			free(d->raw);
			d->raw = NULL;
			return -1;
		}
		d->zon = 1;
	}
	return 0;
}

static void dec_end(Dec *d)
{
	if (d->zon)
		inflateEnd(&d->z);
	free(d->raw);
	d->raw = NULL, d->zon = 0;
}

/* the next row, 8 bits a sample, into out (w bytes). -1: the data is damaged */
static int dec_row(Dec *d, uint8_t *out)
{
	size_t rb = (size_t)d->w * (size_t)d->bps;
	if (d->y >= d->h) {
		memset(out, 0, (size_t)d->w);
		return 0;
	}
	switch (d->comp) {
	case 0:
		if (rb > d->n - d->off)
			return -1;
		memcpy(d->raw, d->p + d->off, rb);
		d->off += rb;
		break;
	case 1: {
		size_t k = (size_t)d->cnt[2 * (size_t)d->y] << 8 | d->cnt[2 * (size_t)d->y + 1];
		if (k > d->n - d->off)
			return -1;
		unpack_bits(d->p + d->off, k, d->raw, rb);
		d->off += k;
		break;
	}
	default: {
		d->z.next_out = d->raw;
		d->z.avail_out = (uInt)rb;
		while (d->z.avail_out && !d->zdone) {
			int e = inflate(&d->z, Z_NO_FLUSH);
			if (e == Z_STREAM_END || (e == Z_BUF_ERROR && !d->z.avail_in))
				d->zdone = 1;   /* (ended early: the rest left black) */
			else if (e != Z_OK)
				return -1;
		}
		memset(d->raw + (rb - d->z.avail_out), 0, d->z.avail_out);
		if (d->comp == 3) {   /* (prediction: each sample kept as its difference from the one before) */
			if (d->bps == 1)
				for (size_t i = 1; i < rb; i++)
					d->raw[i] = (uint8_t)(d->raw[i] + d->raw[i - 1]);
			else
				for (size_t i = 2; i + 1 < rb; i += 2) {
					unsigned v = ((unsigned)d->raw[i] << 8 | d->raw[i + 1]) + ((unsigned)d->raw[i - 2] << 8 | d->raw[i - 1]);
					d->raw[i] = (uint8_t)(v >> 8), d->raw[i + 1] = (uint8_t)v;
				}
		}
	}
	}
	d->y++;
	if (d->bps == 1)
		memcpy(out, d->raw, (size_t)d->w);
	else
		for (int i = 0; i < d->w; i++)
			out[i] = (uint8_t)((((unsigned)d->raw[2 * i] << 8 | d->raw[2 * i + 1]) * 255u + 32767u) / 65535u);
	return 0;
}

/* a layer's channel (its compression first, w x h) into out: the part from (sx, sy), cw x ch of it */
static int read_channel(const uint8_t *p, size_t len, int depth, int w, int h, int sx, int sy, int cw, int ch, uint8_t *out)
{
	if (len < 2)
		return 0;   /* (no data: left as it was) */
	int comp = p[0] << 8 | p[1];
	p += 2, len -= 2;
	const uint8_t *cnt = NULL;
	if (comp == 1) {
		if ((size_t)h * 2 > len)
			return -1;
		cnt = p, p += (size_t)h * 2, len -= (size_t)h * 2;
	}
	Dec d;
	if (dec_init(&d, comp, depth, w, h, cnt, p, len) < 0)
		return -1;
	uint8_t *row = malloc((size_t)w + 1);
	int ok = row != NULL;
	for (int y = 0; ok && y < sy + ch; y++) {
		if (dec_row(&d, row) < 0)
			ok = 0;
		else if (y >= sy)
			memcpy(out + (size_t)(y - sy) * (size_t)cw, row + sx, (size_t)cw);
	}
	free(row);
	dec_end(&d);
	return ok ? 0 : -1;
}

/* ---------- text ---------- */

static size_t put_utf8(char *o, size_t room, unsigned cp)
{
	char b[4];
	size_t k;
	if (cp < 0x80)
		b[0] = (char)cp, k = 1;
	else if (cp < 0x800)
		b[0] = (char)(0xc0 | cp >> 6), b[1] = (char)(0x80 | (cp & 0x3f)), k = 2;
	else if (cp < 0x10000)
		b[0] = (char)(0xe0 | cp >> 12), b[1] = (char)(0x80 | (cp >> 6 & 0x3f)), b[2] = (char)(0x80 | (cp & 0x3f)), k = 3;
	else
		b[0] = (char)(0xf0 | cp >> 18), b[1] = (char)(0x80 | (cp >> 12 & 0x3f)), b[2] = (char)(0x80 | (cp >> 6 & 0x3f)),
		b[3] = (char)(0x80 | (cp & 0x3f)), k = 4;
	if (k > room)
		return 0;   /* (no room for the whole character: none of it) */
	memcpy(o, b, k);
	return k;
}

/* the Pascal name: UTF-8 when it is that, otherwise Mac OS Roman */
static void name_pascal(char *o, size_t on, const uint8_t *s, size_t n)
{
	int utf8 = 1;
	for (size_t i = 0; i < n && utf8;) {
		int k = s[i] < 0x80 ? 0 : s[i] >= 0xc2 && s[i] <= 0xdf ? 1 : s[i] >= 0xe0 && s[i] <= 0xef ? 2
		        : s[i] >= 0xf0 && s[i] <= 0xf4 ? 3 : -1;
		if (k < 0)
			utf8 = 0;
		for (int j = 1; j <= k && utf8; j++)
			if (i + (size_t)j >= n || (s[i + (size_t)j] & 0xc0) != 0x80)
				utf8 = 0;
		i += (size_t)k + 1;
	}
	size_t w = 0;
	for (size_t i = 0; i < n; i++) {
		if (utf8) {   /* (whole characters only) */
			size_t k = s[i] < 0x80 ? 1 : s[i] >= 0xf0 ? 4 : s[i] >= 0xe0 ? 3 : 2;
			if (w + k >= on)
				break;
			memcpy(o + w, s + i, k);
			w += k, i += k - 1;
			continue;
		}
		size_t k = put_utf8(o + w, on - 1 - w, s[i] < 0x80 ? s[i] : mac_roman[s[i] - 0x80]);
		if (!k)
			break;
		w += k;
	}
	o[w] = 0;
}

/* 'luni': a count of UTF-16 units, then the units (big-endian) */
static void name_unicode(char *o, size_t on, Rd d)
{
	uint32_t n = rd_u32(&d);
	if (d.bad || n > (d.n - d.pos) / 2)
		return;
	size_t w = 0;
	for (uint32_t i = 0; i < n; i++) {
		unsigned u = rd_u16(&d);
		if (u >= 0xd800 && u < 0xdc00 && i + 1 < n) {
			size_t save = d.pos;
			unsigned lo = rd_u16(&d);
			if (lo >= 0xdc00 && lo < 0xe000)
				u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00), i++;
			else
				d.pos = save;
		}
		if (!u)
			break;
		if (u >= 0xd800 && u < 0xe000)
			u = 0xfffd;
		size_t k = put_utf8(o + w, on - 1 - w, u);
		if (!k)
			break;
		w += k;
	}
	o[w] = 0;
}

/* ---------- reading the layers ---------- */

enum { ADJ_NONE, ADJ_OTHER, ADJ_INVERT, ADJ_POSTERIZE, ADJ_LEVELS };

typedef struct {
	int32_t top, left, bottom, right;
	int nch;
	struct {
		int id;
		const uint8_t *p;
		size_t len;
	} ch[MAX_CHANNELS];
	char key[4];
	int opacity, clip, flags, fill;
	int has_mask, mdef, mflags;
	int32_t mtop, mleft, mbottom, mright;
	char name[128];
	int section;   /* (lsct: 1, 2 a group's top, 3 its bottom) */
	int adjust;
	int levels;    /* (Posterize: how many) */
	uint16_t lev[4][5];   /* (Levels: RGB, red, green, blue: in floor, in ceiling, out floor, out ceiling, gamma x 100) */
	int hidden, eff_opacity;   /* (with the groups it's in) */
} PLayer;

typedef struct {
	CompImage *ci;
	int w, h, depth, mode;
	const uint8_t *pal;   /* (indexed colour: 256 reds, then greens, then blues) */
	uint64_t pixels;      /* (the layers' so far) */
	char *err;
	size_t errn;
} Ctx;

static int rect_ok(int32_t t, int32_t l, int32_t b, int32_t r)
{
	int64_t w = (int64_t)r - l, h = (int64_t)b - t;
	return w >= 0 && h >= 0 && w <= MAX_SIDE && h <= MAX_SIDE;
}

static void parse_blocks(Rd *ex, PLayer *L, int rgb)
{
	char key[4];
	Rd d;
	while (next_block(ex, key, &d)) {
		if (!memcmp(key, "luni", 4))
			name_unicode(L->name, sizeof L->name, d);
		else if (!memcmp(key, "iOpa", 4) && d.n >= 1)
			L->fill = d.b[0];
		else if (!memcmp(key, "lsct", 4) || !memcmp(key, "lsdk", 4)) {
			uint32_t t = rd_u32(&d);
			if (!d.bad && t >= 1 && t <= 3)
				L->section = (int)t;
		} else if (!memcmp(key, "nvrt", 4))
			L->adjust = ADJ_INVERT;
		else if (!memcmp(key, "post", 4)) {
			unsigned n = rd_u16(&d);
			L->adjust = !d.bad && n >= 2 && n <= 255 ? ADJ_POSTERIZE : ADJ_OTHER;
			L->levels = (int)n;
		} else if (!memcmp(key, "levl", 4)) {
			rd_u16(&d);   /* (the version) */
			for (int r = 0; r < 4; r++)
				for (int k = 0; k < 5; k++)
					L->lev[r][k] = (uint16_t)rd_u16(&d);
			L->adjust = d.bad ? ADJ_OTHER : ADJ_LEVELS;
			if (!rgb)   /* (one channel: only its composite counts) */
				for (int r = 1; r < 4; r++)
					L->lev[r][0] = 0, L->lev[r][1] = 255, L->lev[r][2] = 0, L->lev[r][3] = 255, L->lev[r][4] = 100;
		} else
			for (size_t i = 0; i < sizeof adjust_keys / sizeof *adjust_keys; i++)
				if (!memcmp(key, adjust_keys[i], 4) && !L->adjust)
					L->adjust = ADJ_OTHER;
	}
}

static void level_lut(const uint16_t *v, uint8_t *lut)
{
	double in0 = v[0] > 255 ? 255 : v[0], in1 = v[1] > 255 ? 255 : v[1], o0 = v[2] > 255 ? 255 : v[2];
	double o1 = v[3] > 255 ? 255 : v[3], g = v[4] < 10 ? 1.0 : v[4] > 999 ? 9.99 : v[4] / 100.0;
	for (int i = 0; i < 256; i++) {
		double t = in1 > in0 ? (i - in0) / (in1 - in0) : i >= in0 ? 1 : 0;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		if (g != 1.0 && t > 0)
			t = pow(t, 1.0 / g);
		double o = o0 + t * (o1 - o0) + 0.5;
		lut[i] = (uint8_t)(o < 0 ? 0 : o > 255 ? 255 : o);
	}
}

/* the adjustment's tables */
static void adjust_luts(const PLayer *L, CompLayer *cl)
{
	for (int c = 0; c < 3; c++)
		for (int i = 0; i < 256; i++) {
			int v = i;
			if (L->adjust == ADJ_INVERT)
				v = 255 - i;
			else if (L->adjust == ADJ_POSTERIZE) {
				int n = L->levels;
				v = (i * n / 256) * 255 / (n - 1);
			}
			cl->lut[c][i] = (uint8_t)v;
		}
	if (L->adjust == ADJ_LEVELS) {   /* (each channel's own, then the composite's) */
		uint8_t all[256], one[256];
		level_lut(L->lev[0], all);
		for (int c = 0; c < 3; c++) {
			level_lut(L->lev[c + 1], one);
			for (int i = 0; i < 256; i++)
				cl->lut[c][i] = all[one[i]];
		}
	}
}

static int put_mask(Ctx *c, const PLayer *L, CompLayer *cl)
{
	int tx = (c->w + TS - 1) / TS, ty = (c->h + TS - 1) / TS;
	cl->mask = calloc((size_t)tx * (size_t)ty, sizeof *cl->mask);
	if (!cl->mask)
		return -1;
	cl->mask_default = (uint8_t)L->mdef;
	cl->mask_on = !(L->mflags & 2);
	int64_t x0 = L->mleft > 0 ? L->mleft : 0, y0 = L->mtop > 0 ? L->mtop : 0;
	int64_t x1 = L->mright < c->w ? L->mright : c->w, y1 = L->mbottom < c->h ? L->mbottom : c->h;
	if (x1 <= x0 || y1 <= y0)
		return 0;
	const uint8_t *p = NULL;
	size_t len = 0;
	for (int k = 0; k < L->nch; k++)
		if (L->ch[k].id == -2)
			p = L->ch[k].p, len = L->ch[k].len;
	if (!p)
		return 0;
	int cw = (int)(x1 - x0), ch = (int)(y1 - y0);
	c->pixels += (uint64_t)cw * (uint64_t)ch;   /* (masks count against the limit too: a tiny file mustn't fill memory) */
	if (c->pixels > MAX_LAYER_PIXELS) {
		snprintf(c->err, c->errn, "%s", _("The picture is too large to open."));
		return -2;
	}
	uint8_t *m = malloc((size_t)cw * (size_t)ch);
	if (!m)
		return -1;
	memset(m, L->mdef, (size_t)cw * (size_t)ch);
	if (read_channel(p, len, c->depth, L->mright - L->mleft, L->mbottom - L->mtop, (int)(x0 - L->mleft),
	                 (int)(y0 - L->mtop), cw, ch, m) < 0) {
		free(m);
		damaged(c->err, c->errn);
		return -2;
	}
	for (int y = (int)y0; y < y1; y++)
		for (int x = (int)x0; x < x1; x++) {
			uint8_t v = m[(size_t)(y - y0) * (size_t)cw + (size_t)(x - x0)];
			uint8_t **t = &cl->mask[(size_t)(y / TS) * (size_t)tx + (size_t)(x / TS)];
			if (!*t && v == L->mdef)   /* (the default needs no tile, as in ora.c) */
				continue;
			if (!*t) {
				if (!(*t = malloc(TP))) {
					free(m);
					return -1;
				}
				memset(*t, L->mdef, TP);
			}
			(*t)[(y % TS) * TS + x % TS] = v;
		}
	free(m);
	return 0;
}

/* a layer's pixels, the part on the canvas, into cl */
static int put_pixels(Ctx *c, const PLayer *L, CompLayer *cl)
{
	int64_t x0 = L->left > 0 ? L->left : 0, y0 = L->top > 0 ? L->top : 0;
	int64_t x1 = L->right < c->w ? L->right : c->w, y1 = L->bottom < c->h ? L->bottom : c->h;
	if (x1 <= x0 || y1 <= y0)
		return 0;
	int cw = (int)(x1 - x0), ch = (int)(y1 - y0), lw = L->right - L->left, lh = L->bottom - L->top;
	size_t np = (size_t)cw * (size_t)ch;
	c->pixels += np;
	if (c->pixels > MAX_LAYER_PIXELS) {
		snprintf(c->err, c->errn, "%s", _("The picture is too large to open."));
		return -2;
	}
	uint8_t *pl = malloc(np * 4);   /* (planes: alpha, red, green, blue) */
	uint32_t *px = malloc(np * sizeof *px);
	if (!pl || !px) {
		free(pl);
		free(px);
		return -1;
	}
	memset(pl, 255, np);
	memset(pl + np, 0, np * 3);
	int one = c->mode != 3;   /* (one channel of colour: grayscale, duotone or indexed) */
	for (int k = 0; k < L->nch; k++) {
		int id = L->ch[k].id;
		if (id < -1 || id > (one ? 0 : 2))
			continue;
		if (read_channel(L->ch[k].p, L->ch[k].len, c->depth, lw, lh, (int)(x0 - L->left), (int)(y0 - L->top), cw, ch,
		                 pl + np * (size_t)(id + 1)) < 0) {
			free(pl);
			free(px);
			damaged(c->err, c->errn);
			return -2;
		}
	}
	for (size_t i = 0; i < np; i++) {
		uint32_t a = pl[i], r = pl[np + i], g = pl[2 * np + i], b = pl[3 * np + i];
		if (c->mode == 2)
			g = c->pal[256 + r], b = c->pal[512 + r], r = c->pal[r];
		else if (one)
			g = b = r;
		px[i] = a << 24 | r << 16 | g << 8 | b;
	}
	free(pl);
	int e = comp_put(c->ci, cl, px, cw, ch, cw, (int)x0, (int)y0);
	free(px);
	return e;
}

/* the layer info (a count, the records, then each layer's channels); -1 with err set when it's refused */
static int load_layers(Ctx *c, Rd li, int *count_out)
{
	*count_out = 0;
	if (li.n < 2)
		return 0;
	int count = rd_s16(&li);
	*count_out = count;
	if (count < 0)
		count = -count;
	if (!count)
		return 0;
	PLayer *pl = calloc((size_t)count, sizeof *pl);
	if (!pl) {
		snprintf(c->err, c->errn, "%s", strerror(ENOMEM));
		return -1;
	}
	int ret = -1, rgb = c->mode == 3;
	for (int i = 0; i < count; i++) {
		PLayer *L = &pl[i];
		L->top = rd_s32(&li), L->left = rd_s32(&li), L->bottom = rd_s32(&li), L->right = rd_s32(&li);
		L->nch = (int)rd_u16(&li);
		if (li.bad || L->nch > MAX_CHANNELS || !rect_ok(L->top, L->left, L->bottom, L->right))
			goto bad;
		for (int k = 0; k < L->nch; k++) {
			L->ch[k].id = rd_s16(&li);
			L->ch[k].len = rd_u32(&li);
		}
		const uint8_t *sig = rd_take(&li, 4), *key = rd_take(&li, 4);
		if (!sig || !key || memcmp(sig, "8BIM", 4))
			goto bad;
		memcpy(L->key, key, 4);
		L->opacity = (int)rd_u8(&li), L->clip = (int)rd_u8(&li), L->flags = (int)rd_u8(&li);
		rd_u8(&li);
		L->fill = 255;
		Rd ex = rd_sub(&li, rd_u32(&li));
		if (li.bad)
			goto bad;
		Rd m = rd_sub(&ex, rd_u32(&ex));
		if (m.n >= 18) {
			L->mtop = rd_s32(&m), L->mleft = rd_s32(&m), L->mbottom = rd_s32(&m), L->mright = rd_s32(&m);
			L->mdef = (int)rd_u8(&m), L->mflags = (int)rd_u8(&m);
			L->has_mask = rect_ok(L->mtop, L->mleft, L->mbottom, L->mright);
		}
		rd_sub(&ex, rd_u32(&ex));   /* (the blending ranges) */
		unsigned nl = rd_u8(&ex);
		const uint8_t *nm = rd_take(&ex, nl);
		if (ex.bad)
			goto bad;
		name_pascal(L->name, sizeof L->name, nm, nl);
		parse_blocks(&ex, L, rgb);
	}
	for (int i = 0; i < count; i++)   /* (the channels' data, one after another) */
		for (int k = 0; k < pl[i].nch; k++) {
			pl[i].ch[k].p = rd_take(&li, pl[i].ch[k].len);
			if (!pl[i].ch[k].p)
				goto bad;
		}
	/* the groups, from the top down: a hidden group hides its layers, its opacity is theirs too */
	int *hid = malloc(sizeof *hid * ((size_t)count + 1)), *op = malloc(sizeof *op * ((size_t)count + 1)), depth = 0;
	if (!hid || !op) {
		free(hid);
		free(op);
		snprintf(c->err, c->errn, "%s", strerror(ENOMEM));
		goto out;
	}
	hid[0] = 0, op[0] = 255;
	for (int i = count - 1; i >= 0; i--) {
		PLayer *L = &pl[i];
		L->hidden = hid[depth] || (L->flags & 2);
		L->eff_opacity = L->opacity * op[depth] / 255;
		if (L->section == 1 || L->section == 2) {
			depth++;
			hid[depth] = L->hidden, op[depth] = L->eff_opacity;
		} else if (L->section == 3 && depth > 0)
			depth--;
	}
	free(hid);
	free(op);
	/* from the bottom up, as the engine has them */
	for (int i = 0; i < count; i++) {
		PLayer *L = &pl[i];
		if (L->section)
			continue;   /* (a group's own record) */
		int pixels = 0;
		for (int k = 0; k < L->nch; k++)
			pixels |= L->ch[k].id >= 0 && L->ch[k].len > 2;
		pixels = pixels && L->right > L->left && L->bottom > L->top;
		int adj = L->adjust == ADJ_INVERT || L->adjust == ADJ_POSTERIZE || L->adjust == ADJ_LEVELS;
		if (L->adjust == ADJ_OTHER && !pixels)
			continue;   /* (an adjustment we can't do, or a fill: left out) */
		CompLayer *cl = comp_insert(c->ci, comp_count(c->ci), adj ? CL_ADJUST : CL_PIXELS, L->name);
		if (!cl) {
			snprintf(c->err, c->errn, "%s", strerror(ENOMEM));
			goto out;
		}
		cl->visible = !L->hidden;
		cl->opacity = L->eff_opacity;
		cl->fill = L->fill;
		cl->clip = L->clip != 0;
		cl->lock_alpha = L->flags & 1;
		cl->blend = CB_NORMAL;
		for (int b = 0; b < CB_COUNT; b++)
			if (!memcmp(L->key, blend_keys[b], 4))
				cl->blend = (CompBlend)b;
		int e = 0;
		if (adj)
			adjust_luts(L, cl);
		else
			e = put_pixels(c, L, cl);
		if (!e && L->has_mask)
			e = put_mask(c, L, cl);
		if (e == -1)
			snprintf(c->err, c->errn, "%s", strerror(ENOMEM));
		if (e)
			goto out;
	}
	ret = 0;
	goto out;
bad:
	damaged(c->err, c->errn);
out:
	free(pl);
	return ret;
}

/* the picture composited (a file with no layers), as one layer */
static int load_merged(Ctx *c, Rd im, int nch, int alpha)
{
	int colors = c->mode == 3 ? 3 : 1, use = colors + (alpha ? 1 : 0), w = c->w, h = c->h;
	int comp = (int)rd_u16(&im);
	if (im.bad || nch < use) {
		damaged(c->err, c->errn);
		return -1;
	}
	Dec d[4];
	int nd = 0, ret = -1;
	uint8_t *rows = malloc((size_t)w * 4);
	uint32_t *px = malloc((size_t)w * TS * sizeof *px);
	CompLayer *cl = comp_insert(c->ci, 0, CL_PIXELS, _("Background"));
	if (!rows || !px || !cl) {
		snprintf(c->err, c->errn, "%s", strerror(ENOMEM));
		goto out;
	}
	const uint8_t *data = im.b + im.pos, *cnt = NULL;
	size_t len = im.n - im.pos;
	uint64_t bpr = (uint64_t)w * (uint64_t)(c->depth / 8);
	if (comp == 1) {   /* (every channel's rows' counts, then every channel's data) */
		uint64_t nc = (uint64_t)nch * (uint64_t)h * 2;
		if (nc > len)
			goto bad;
		cnt = data, data += nc, len -= (size_t)nc;
	}
	for (int k = 0; k < use; k++) {
		uint64_t off = 0;
		if (comp == 0)
			off = bpr * (uint64_t)h * (uint64_t)k;
		else if (comp == 1)
			for (uint64_t r = 0; r < (uint64_t)h * (uint64_t)k; r++)
				off += (uint64_t)cnt[2 * r] << 8 | cnt[2 * r + 1];
		if (off > len)
			goto bad;
		/* (ZIP: one stream for all of them, this channel's rows after the others') */
		if (dec_init(&d[k], comp, c->depth, w, comp >= 2 ? h * (k + 1) : h, cnt ? cnt + 2 * (size_t)h * (size_t)k : NULL,
		             comp >= 2 ? data : data + off, comp >= 2 ? len : len - (size_t)off) < 0)
			goto bad;
		nd++;
		if (comp >= 2)
			for (int r = 0; r < h * k; r++)
				if (dec_row(&d[k], rows) < 0)
					goto bad;
	}
	for (int y0 = 0; y0 < h; y0 += TS) {
		int sh = h - y0 < TS ? h - y0 : TS;
		for (int y = 0; y < sh; y++) {
			for (int k = 0; k < use; k++)
				if (dec_row(&d[k], rows + (size_t)w * (size_t)k) < 0)
					goto bad;
			uint32_t *o = px + (size_t)y * (size_t)w;
			for (int x = 0; x < w; x++) {
				uint32_t r = rows[x], g = r, b = r, a = alpha ? rows[(size_t)w * (size_t)colors + (size_t)x] : 255;
				if (colors == 3)
					g = rows[(size_t)w + (size_t)x], b = rows[2 * (size_t)w + (size_t)x];
				else if (c->mode == 2)
					g = c->pal[256 + r], b = c->pal[512 + r], r = c->pal[r];
				if (alpha && a < 255) {   /* (stored over white: taken off it) */
					uint32_t v[3] = {r, g, b};
					for (int i = 0; i < 3; i++) {
						int q = (int)v[i] + (int)a - 255;
						q = q <= 0 || !a ? 0 : (q * 255 + (int)a / 2) / (int)a;
						v[i] = q > 255 ? 255 : (uint32_t)q;
					}
					r = v[0], g = v[1], b = v[2];
				}
				o[x] = a << 24 | r << 16 | g << 8 | b;
			}
		}
		if (comp_put(c->ci, cl, px, w, sh, w, 0, y0) < 0) {
			snprintf(c->err, c->errn, "%s", strerror(ENOMEM));
			goto out;
		}
	}
	ret = 0;
	goto out;
bad:
	damaged(c->err, c->errn);
out:
	for (int k = 0; k < nd; k++)
		dec_end(&d[k]);
	free(rows);
	free(px);
	return ret;
}

static uint8_t *read_file(const char *path, size_t *len, char *err, size_t errn)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0) {
		snprintf(err, errn, "%s", strerror(errno));
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size > MAX_FILE) {
		snprintf(err, errn, "%s", S_ISDIR(st.st_mode) ? strerror(EISDIR) : !S_ISREG(st.st_mode)
		         ? _("This is not a Photoshop file.") : _("The file is too large to open."));
		close(fd);
		return NULL;
	}
	size_t cap = (size_t)st.st_size + 1, got = 0;
	uint8_t *b = malloc(cap);
	while (b) {
		if (got == cap) {   /* (it grew while we read it) */
			if ((uint64_t)cap * 2 > MAX_FILE) {
				snprintf(err, errn, "%s", _("The file is too large to open."));
				free(b);
				close(fd);
				return NULL;
			}
			uint8_t *more = realloc(b, cap * 2);
			if (!more) {
				free(b);
				b = NULL;
				break;
			}
			b = more, cap *= 2;
		}
		ssize_t r = read(fd, b + got, cap - got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			snprintf(err, errn, "%s", strerror(errno));
			free(b);
			close(fd);
			return NULL;
		}
		if (r == 0)
			break;
		got += (size_t)r;
	}
	close(fd);
	if (!b)
		snprintf(err, errn, "%s", strerror(ENOMEM));
	*len = got;
	return b;
}

CompImage *psd_load(const char *path, char *err, size_t errn)
{
	size_t n = 0;
	uint8_t *buf = read_file(path, &n, err, errn);
	if (!buf)
		return NULL;
	Rd r = {buf, n, 0, 0};
	CompImage *ci = NULL;
	const uint8_t *sig = rd_take(&r, 4);
	unsigned version = rd_u16(&r);
	rd_take(&r, 6);
	int nch = (int)rd_u16(&r);
	uint32_t h = rd_u32(&r), w = rd_u32(&r);
	int depth = (int)rd_u16(&r), mode = (int)rd_u16(&r);
	if (!sig || memcmp(sig, "8BPS", 4) || (version != 1 && version != 2)) {
		snprintf(err, errn, "%s", r.bad ? _("The file is damaged or incomplete.") : _("This is not a Photoshop file."));
		goto fail;
	}
	if (version == 2) {
		snprintf(err, errn, "%s", _("Large Document Format (.psb) files can't be opened; save it as a .psd in Photoshop."));
		goto fail;
	}
	if (r.bad || nch < 1 || nch > MAX_CHANNELS || !w || !h) {
		damaged(err, errn);
		goto fail;
	}
	if (w > MAX_SIDE || h > MAX_SIDE || (uint64_t)w * h > MAX_PIXELS) {
		snprintf(err, errn, "%s", _("The picture is too large to open."));
		goto fail;
	}
	if (mode != 1 && mode != 2 && mode != 3 && mode != 8) {
		snprintf(err, errn, "%s", _("Only RGB, grayscale, duotone and indexed-color Photoshop files can be opened."));
		goto fail;
	}
	if (depth != 8 && (depth != 16 || mode == 2)) {
		snprintf(err, errn, "%s", _("Only 8- and 16-bit Photoshop files can be opened."));
		goto fail;
	}
	Ctx c = {NULL, (int)w, (int)h, depth, mode, NULL, 0, err, errn};
	Rd cm = rd_sub(&r, rd_u32(&r));   /* (colour mode data: the palette of an indexed one) */
	if (mode == 2) {
		if (cm.n < 768) {
			damaged(err, errn);
			goto fail;
		}
		c.pal = cm.b;
	}
	/* the image resources: only whether the extra channels are saved selections (alpha identifiers) */
	Rd res = rd_sub(&r, rd_u32(&r));
	int saved_alphas = 0;
	while (!res.bad && res.n - res.pos >= 12) {
		const uint8_t *rs = rd_take(&res, 4);
		if (memcmp(rs, "8BIM", 4))
			break;
		unsigned id = rd_u16(&res), nl = rd_u8(&res);
		rd_take(&res, nl + !(nl & 1));   /* (the name, padded to even with its length) */
		Rd d = rd_sub(&res, rd_u32(&res));
		if (d.bad)
			break;
		if (d.n & 1)
			rd_take(&res, 1);
		if (id == 1053 && d.n >= 4) {
			saved_alphas = 1;
			while (d.n - d.pos >= 4)
				saved_alphas &= rd_u32(&d) != 0;
		}
	}
	Rd lm = rd_sub(&r, rd_u32(&r));
	if (r.bad) {
		damaged(err, errn);
		goto fail;
	}
	if (!(ci = comp_new((int)w, (int)h))) {
		snprintf(err, errn, "%s", strerror(ENOMEM));
		goto fail;
	}
	c.ci = ci;
	int count = 0, merged_alpha = 0;
	if (lm.n) {
		Rd li = rd_sub(&lm, rd_u32(&lm));
		Rd gm = rd_sub(&lm, rd_u32(&lm));   /* (the global layer mask: not used) */
		(void)gm;
		if (lm.bad) {
			damaged(err, errn);
			goto fail;
		}
		if (load_layers(&c, li, &count) < 0)
			goto fail;
		char key[4];
		Rd d;
		while (next_block(&lm, key, &d)) {   /* (16-bit files keep their layers here) */
			if (!memcmp(key, "Mtrn", 4) || !memcmp(key, "Mt16", 4) || !memcmp(key, "Mt32", 4))
				merged_alpha = 1;
			else if ((!memcmp(key, "Lr16", 4) || !memcmp(key, "Lr32", 4) || !memcmp(key, "Layr", 4)) && !count &&
			         load_layers(&c, d, &count) < 0)
				goto fail;
		}
	}
	if (!comp_count(ci)) {   /* (no layers, or none we could keep: the picture composited) */
		int extra = nch > (mode == 3 ? 3 : 1);
		merged_alpha = extra && (merged_alpha || count < 0 || (!saved_alphas && count <= 0));
		if (load_merged(&c, r, nch, merged_alpha) < 0)
			goto fail;
	}
	free(buf);
	comp_damage_all(ci);
	return ci;
fail:
	comp_free(ci);
	free(buf);
	return NULL;
}

/* ---------- writing ---------- */

typedef struct {
	uint8_t *b;
	size_t n, cap;
	int oom;
} Wb;

static uint8_t *wb_room(Wb *w, size_t k)
{
	if (w->oom)
		return NULL;
	if (k > w->cap - w->n) {
		size_t cap = w->cap ? w->cap : 4096;
		while (cap - w->n < k) {
			if (cap > SIZE_MAX / 2) {
				w->oom = 1;
				return NULL;
			}
			cap *= 2;
		}
		uint8_t *nb = realloc(w->b, cap);
		if (!nb) {
			w->oom = 1;
			return NULL;
		}
		w->b = nb, w->cap = cap;
	}
	uint8_t *p = w->b + w->n;
	w->n += k;
	return p;
}

static void put_bytes(Wb *w, const void *s, size_t k)
{
	uint8_t *p = wb_room(w, k);
	if (p && k)
		memcpy(p, s, k);
}

static void put8(Wb *w, unsigned v)
{
	uint8_t b = (uint8_t)v;
	put_bytes(w, &b, 1);
}

static void put16(Wb *w, unsigned v)
{
	uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
	put_bytes(w, b, 2);
}

static void put32(Wb *w, uint32_t v)
{
	uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
	put_bytes(w, b, 4);
}

static void patch16(Wb *w, size_t at, unsigned v)
{
	if (!w->oom)
		w->b[at] = (uint8_t)(v >> 8), w->b[at + 1] = (uint8_t)v;
}

static void patch32(Wb *w, size_t at, uint32_t v)
{
	if (!w->oom)
		w->b[at] = (uint8_t)(v >> 24), w->b[at + 1] = (uint8_t)(v >> 16), w->b[at + 2] = (uint8_t)(v >> 8),
		w->b[at + 3] = (uint8_t)v;
}

/* a row, PackBits: runs of three or more as a repeat, the rest as they are */
static void pack_bits(Wb *o, const uint8_t *s, size_t n)
{
	size_t i = 0;
	while (i < n) {
		size_t run = 1;
		while (i + run < n && run < 128 && s[i + run] == s[i])
			run++;
		if (run >= 3) {
			put8(o, (unsigned)(257 - run));
			put8(o, s[i]);
			i += run;
			continue;
		}
		size_t j = i;   /* (as they are, up to the next run of three) */
		while (j < n && j - i < 128) {
			if (j + 2 < n && s[j] == s[j + 1] && s[j] == s[j + 2])
				break;
			j++;
		}
		put8(o, (unsigned)(j - i - 1));
		put_bytes(o, s + i, j - i);
		i = j;
	}
}

/* a layer's channel: its compression, then (PackBits) its rows' counts and its rows */
static void put_channel(Wb *o, const uint8_t *plane, int w, int h)
{
	if (w <= 0 || h <= 0) {
		put16(o, 0);   /* (empty: raw, no data) */
		return;
	}
	put16(o, 1);
	size_t cnt = o->n;
	wb_room(o, (size_t)h * 2);
	for (int y = 0; y < h; y++) {
		size_t start = o->n;
		pack_bits(o, plane + (size_t)y * (size_t)w, (size_t)w);
		patch16(o, cnt + 2 * (size_t)y, (unsigned)(o->n - start));
	}
}

static inline uint32_t unpremultiply(uint32_t p)
{
	uint32_t a = p >> 24;
	if (a == 255 || !a)
		return a ? p : 0;
	uint32_t r = ((p >> 16 & 255) * 255 + a / 2) / a, g = ((p >> 8 & 255) * 255 + a / 2) / a, b = ((p & 255) * 255 + a / 2) / a;
	return a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

typedef struct {
	int top, left, bottom, right;          /* (where it has pixels) */
	int mtop, mleft, mbottom, mright;      /* (where its mask isn't its default) */
	int nch, id[5];
	Wb ch[5];
	int orphan;   /* (clipped to an adjustment layer, which isn't written: shown nowhere, as here) */
} SLayer;

/* a layer's pixels and mask, as Photoshop's channels */
static int encode_layer(CompImage *ci, CompLayer *l, SLayer *s)
{
	int W = comp_width(ci), H = comp_height(ci), tx = (W + TS - 1) / TS, ty = (H + TS - 1) / TS;
	int x0 = W, y0 = H, x1 = 0, y1 = 0;
	for (int j = 0; j < ty; j++)
		for (int i = 0; i < tx; i++) {
			const uint32_t *t = comp_tile(ci, l, i, j, 0);
			if (!t)
				continue;
			for (int y = j * TS; y < (j + 1) * TS && y < H; y++)
				for (int x = i * TS; x < (i + 1) * TS && x < W; x++)
					if (t[(y % TS) * TS + x % TS] >> 24) {
						x0 = x < x0 ? x : x0, x1 = x + 1 > x1 ? x + 1 : x1;
						y0 = y < y0 ? y : y0, y1 = y + 1 > y1 ? y + 1 : y1;
					}
		}
	if (x1 <= x0)
		x0 = y0 = x1 = y1 = 0;
	s->top = y0, s->left = x0, s->bottom = y1, s->right = x1;
	int w = x1 - x0, h = y1 - y0;
	size_t np = (size_t)w * (size_t)h;
	uint8_t *pl = malloc(np * 4 + 1);
	if (!pl)
		return -1;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint32_t p = unpremultiply(comp_get(ci, l, x0 + x, y0 + y));
			size_t k = (size_t)y * (size_t)w + (size_t)x;
			pl[k] = (uint8_t)(p >> 24), pl[np + k] = (uint8_t)(p >> 16), pl[2 * np + k] = (uint8_t)(p >> 8);
			pl[3 * np + k] = (uint8_t)p;
		}
	s->nch = 4;
	for (int c = 0; c < 4; c++) {
		s->id[c] = c - 1;   /* (transparency, red, green, blue) */
		put_channel(&s->ch[c], pl + np * (size_t)c, w, h);
	}
	free(pl);
	if (!l->mask)
		return s->ch[0].oom || s->ch[1].oom || s->ch[2].oom || s->ch[3].oom ? -1 : 0;
	x0 = W, y0 = H, x1 = 0, y1 = 0;
	for (int j = 0; j < ty; j++)
		for (int i = 0; i < tx; i++) {
			const uint8_t *t = l->mask[(size_t)j * (size_t)tx + (size_t)i];
			if (!t)
				continue;
			for (int y = j * TS; y < (j + 1) * TS && y < H; y++)
				for (int x = i * TS; x < (i + 1) * TS && x < W; x++)
					if (t[(y % TS) * TS + x % TS] != l->mask_default) {
						x0 = x < x0 ? x : x0, x1 = x + 1 > x1 ? x + 1 : x1;
						y0 = y < y0 ? y : y0, y1 = y + 1 > y1 ? y + 1 : y1;
					}
		}
	if (x1 <= x0)
		x0 = y0 = x1 = y1 = 0;
	s->mtop = y0, s->mleft = x0, s->mbottom = y1, s->mright = x1;
	w = x1 - x0, h = y1 - y0;
	uint8_t *m = malloc((size_t)w * (size_t)h + 1);
	if (!m)
		return -1;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const uint8_t *t = l->mask[(size_t)((y0 + y) / TS) * (size_t)tx + (size_t)((x0 + x) / TS)];
			m[(size_t)y * (size_t)w + (size_t)x] = t ? t[((y0 + y) % TS) * TS + (x0 + x) % TS] : l->mask_default;
		}
	s->id[4] = -2;
	s->nch = 5;
	put_channel(&s->ch[4], m, w, h);
	free(m);
	for (int c = 0; c < 5; c++)
		if (s->ch[c].oom)
			return -1;
	return 0;
}

/* the layer's record: where, its channels, mode and settings, mask, names */
static void put_record(Wb *o, const CompLayer *l, const SLayer *s)
{
	put32(o, (uint32_t)s->top), put32(o, (uint32_t)s->left), put32(o, (uint32_t)s->bottom), put32(o, (uint32_t)s->right);
	put16(o, (unsigned)s->nch);
	for (int c = 0; c < s->nch; c++) {
		put16(o, (unsigned)(s->id[c] & 0xffff));
		put32(o, (uint32_t)s->ch[c].n);
	}
	put_bytes(o, "8BIM", 4);
	put_bytes(o, blend_keys[l->blend >= 0 && l->blend < CB_COUNT ? l->blend : CB_NORMAL], 4);
	put8(o, (unsigned)(l->opacity < 0 ? 0 : l->opacity > 255 ? 255 : l->opacity));
	put8(o, l->clip && !s->orphan ? 1 : 0);
	put8(o, (l->visible && !s->orphan ? 0 : 2) | (l->lock_alpha ? 1 : 0));
	put8(o, 0);
	size_t ex = o->n;
	put32(o, 0);
	if (s->nch == 5) {
		put32(o, 20);
		put32(o, (uint32_t)s->mtop), put32(o, (uint32_t)s->mleft), put32(o, (uint32_t)s->mbottom), put32(o, (uint32_t)s->mright);
		put8(o, l->mask_default);
		put8(o, l->mask_on ? 0 : 2);
		put16(o, 0);
	} else
		put32(o, 0);
	put32(o, 40);   /* (blending ranges: everything blends, for gray and each channel) */
	for (int i = 0; i < 10; i++)
		put32(o, 0x0000ffffu);
	/* the name in Mac OS Roman (what it hasn't: '?'), padded to four with its length; then in Unicode */
	uint16_t u[256];
	char a[256];
	size_t nu = 0, na = 0;
	const unsigned char *p = (const unsigned char *)l->name;
	size_t len = strnlen(l->name, sizeof l->name);
	for (size_t i = 0; i < len && nu < 254;) {
		unsigned cp = p[i];
		int k = cp < 0x80 ? 0 : cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : cp >= 0xc0 ? 1 : 0;
		cp = k == 0 ? cp : k == 1 ? cp & 0x1f : k == 2 ? cp & 0x0f : cp & 0x07;
		i++;
		for (int j = 0; j < k && i < len && (p[i] & 0xc0) == 0x80; j++)
			cp = cp << 6 | (p[i++] & 0x3f);
		if (cp >= 0x10000 && cp < 0x110000)
			u[nu++] = (uint16_t)(0xd800 + ((cp - 0x10000) >> 10)), u[nu++] = (uint16_t)(0xdc00 + ((cp - 0x10000) & 0x3ff));
		else
			u[nu++] = (uint16_t)(cp < 0x10000 ? cp : 0xfffd);
		char ch = cp >= 0x20 && cp < 0x7f ? (char)cp : '?';
		for (int m = 0; m < 128 && cp >= 0x80; m++)
			if (mac_roman[m] == cp)
				ch = (char)(0x80 + m);
		a[na++] = ch;
	}
	put8(o, (unsigned)na);
	put_bytes(o, a, na);
	for (size_t i = (na + 1) % 4 ? 4 - (na + 1) % 4 : 0; i > 0; i--)
		put8(o, 0);
	size_t ulen = 4 + nu * 2, upad = ulen % 4 ? 4 - ulen % 4 : 0;
	put_bytes(o, "8BIMluni", 8);
	put32(o, (uint32_t)(ulen + upad));
	put32(o, (uint32_t)nu);
	for (size_t i = 0; i < nu; i++)
		put16(o, u[i]);
	for (size_t i = 0; i < upad; i++)
		put8(o, 0);
	put_bytes(o, "8BIMiOpa", 8);   /* (fill) */
	put32(o, 4);
	put8(o, (unsigned)(l->fill < 0 ? 0 : l->fill > 255 ? 255 : l->fill));
	put8(o, 0), put16(o, 0);
	patch32(o, ex, (uint32_t)(o->n - ex - 4));
}

/* the picture composited, over white where it's transparent (as Photoshop keeps it), each channel PackBits */
static int put_merged(Wb *o, CompImage *ci)
{
	int W = comp_width(ci), H = comp_height(ci);
	uint16_t *cnt = malloc(sizeof *cnt * 4 * (size_t)H);
	uint32_t *px = malloc(sizeof *px * (size_t)W * TS);
	uint8_t *row = malloc((size_t)W);
	Wb ch[4] = {{0}};
	int ret = -1;
	if (!cnt || !px || !row)
		goto out;
	for (int y0 = 0; y0 < H; y0 += TS) {
		int sh = H - y0 < TS ? H - y0 : TS;
		comp_render(ci, 0, y0, W, sh, px, W);
		for (int y = 0; y < sh; y++)
			for (int c = 0; c < 4; c++) {
				const uint32_t *p = px + (size_t)y * (size_t)W;
				for (int x = 0; x < W; x++) {
					uint32_t a = p[x] >> 24;
					row[x] = (uint8_t)(c == 3 ? a : (p[x] >> (16 - 8 * c) & 255) + 255 - a);
				}
				size_t start = ch[c].n;
				pack_bits(&ch[c], row, (size_t)W);
				cnt[(size_t)c * (size_t)H + (size_t)(y0 + y)] = (uint16_t)(ch[c].n - start);
			}
	}
	if (ch[0].oom || ch[1].oom || ch[2].oom || ch[3].oom)
		goto out;
	put16(o, 1);
	for (size_t i = 0; i < 4 * (size_t)H; i++)
		put16(o, cnt[i]);
	for (int c = 0; c < 4; c++)
		put_bytes(o, ch[c].b, ch[c].n);
	ret = o->oom ? -1 : 0;
out:
	for (int c = 0; c < 4; c++)
		free(ch[c].b);
	free(cnt);
	free(px);
	free(row);
	return ret;
}

static int write_all(int fd, const uint8_t *b, size_t n)
{
	size_t w = 0;
	while (w < n) {
		ssize_t r = write(fd, b + w, n - w);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0) {
			if (!errno)
				errno = EIO;
			return -1;
		}
		w += (size_t)r;
	}
	return 0;
}

/* beside it, then renamed over it (its permissions kept) */
static int write_file(const char *path, const uint8_t *b, size_t n, char *err, size_t errn)
{
	char real[PATH_MAX];
	const char *target = realpath(path, real) ? real : path;   /* (a link: what it points at is written) */
	char tmp[PATH_MAX + 32];
	snprintf(tmp, sizeof tmp, "%s.~psd%d", target, (int)getpid());
	struct stat st;
	int had = stat(target, &st) == 0;
	mode_t mode = had ? st.st_mode & 07777 : 0666;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	if (fd < 0 && errno == EACCES) {   /* (a folder we can't write in, a file we can: written in place) */
		fd = open(target, O_WRONLY | O_TRUNC | O_CLOEXEC);
		if (fd < 0) {
			snprintf(err, errn, "%s", strerror(errno));
			return -1;
		}
		int ok = write_all(fd, b, n) == 0;
		int e = errno;
		if (close(fd) < 0 && ok)
			ok = 0, e = errno;
		if (!ok)
			snprintf(err, errn, "%s", strerror(e ? e : EIO));
		return ok ? 0 : -1;
	}
	int ok = fd >= 0;
	if (ok && had)   /* (exactly the permissions it had, whatever the umask) */
		(void)!fchmod(fd, mode);
	if (ok && write_all(fd, b, n) < 0)
		ok = 0;
	if (ok && fsync(fd) < 0)
		ok = 0;
	if (fd >= 0 && close(fd) < 0)
		ok = 0;
	if (ok && rename(tmp, target) < 0)
		ok = 0;
	if (!ok) {
		snprintf(err, errn, "%s", strerror(errno ? errno : EIO));
		unlink(tmp);
	}
	return ok ? 0 : -1;
}

int psd_save(const char *path, CompImage *ci, char *err, size_t errn)
{
	int W = comp_width(ci), H = comp_height(ci);
	if (W > MAX_SIDE || H > MAX_SIDE) {
		snprintf(err, errn, "%s", _("Photoshop files can't be wider or taller than 30,000 pixels."));
		return -1;
	}
	int n = comp_count(ci), np = 0;
	SLayer *sl = calloc((size_t)n + 1, sizeof *sl);
	CompLayer **pl = calloc((size_t)n + 1, sizeof *pl);
	Wb o = {0};
	int ret = -1;
	if (!sl || !pl)
		goto oom;
	int base_adjust = 0;
	for (int i = 0; i < n; i++) {   /* (adjustment layers aren't written: they're in the picture composited) */
		CompLayer *l = comp_layer(ci, i);
		if (!l->clip)
			base_adjust = l->kind != CL_PIXELS;
		if (l->kind != CL_PIXELS)
			continue;
		sl[np].orphan = l->clip && base_adjust;
		pl[np] = l;
		if (encode_layer(ci, l, &sl[np++]) < 0)
			goto oom;
	}
	if (np > 32767) {
		snprintf(err, errn, "%s", _("Photoshop files can't have more than 32,767 layers."));
		goto out;
	}
	put_bytes(&o, "8BPS", 4);
	put16(&o, 1);
	put32(&o, 0), put16(&o, 0);
	put16(&o, 4);   /* (red, green, blue and the composite's transparency) */
	put32(&o, (uint32_t)H), put32(&o, (uint32_t)W);
	put16(&o, 8), put16(&o, 3);
	put32(&o, 0);   /* (no colour mode data) */
	put32(&o, 0);   /* (no image resources) */
	size_t lm = o.n;
	put32(&o, 0);
	if (np) {
		size_t li = o.n;
		put32(&o, 0);
		put16(&o, (unsigned)(-np & 0xffff));   /* (negative: the composite's first extra channel is its transparency) */
		for (int i = 0; i < np; i++)
			put_record(&o, pl[i], &sl[i]);
		for (int i = 0; i < np; i++)
			for (int c = 0; c < sl[i].nch; c++)
				put_bytes(&o, sl[i].ch[c].b, sl[i].ch[c].n);
		if ((o.n - li) & 1)
			put8(&o, 0);
		if (o.n - li - 4 > UINT32_MAX)
			goto big;
		patch32(&o, li, (uint32_t)(o.n - li - 4));
		put32(&o, 0);   /* (no global layer mask) */
	}
	if (o.n - lm - 4 > UINT32_MAX)
		goto big;
	patch32(&o, lm, (uint32_t)(o.n - lm - 4));
	for (int i = 0; i < np; i++)   /* (given back before the composite is made) */
		for (int c = 0; c < sl[i].nch; c++) {
			free(sl[i].ch[c].b);
			sl[i].ch[c].b = NULL;
		}
	if (put_merged(&o, ci) < 0 || o.oom)
		goto oom;
	ret = write_file(path, o.b, o.n, err, errn);
	goto out;
big:
	snprintf(err, errn, "%s", _("The picture is too large to save as a Photoshop file."));
	goto out;
oom:
	snprintf(err, errn, "%s", strerror(ENOMEM));
out:
	if (sl)
		for (int i = 0; i < np; i++)
			for (int c = 0; c < 5; c++)
				free(sl[i].ch[c].b);
	free(sl);
	free(pl);
	free(o.b);
	return ret;
}
