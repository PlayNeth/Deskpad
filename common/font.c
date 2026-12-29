/* Text: fontconfig picks the font, FreeType draws the glyphs, XRender puts them on screen (what Xft does,
 * without needing it), HarfBuzz shapes what needs shaping, and FriBidi orders text that mixes directions.
 *   Every character of Unicode: one the font hasn't comes from the next font fontconfig lists that has it
 *   (other scripts, symbols), so nothing's a blank box while some font on the computer can draw it.
 *   Emoji in color, from the color emoji font (Noto Color Emoji's bitmaps, scaled to the text; a COLR font's
 *   layers), and the emoji made of several characters as one: flags, keycaps, skin tones, families (ZWJ).
 *   Text in the main font alone goes the fast way: each character's glyph and advance, cached (as before);
 *   anything else is shaped by HarfBuzz, run by run of the same font and direction.
 *   Right-to-left text, laid out as Unicode's bidirectional algorithm has it: the paragraph's direction from its
 *   first letter, the levels of what's inside it (numbers and Latin words in Arabic or Hebrew, and the other way
 *   round; brackets paired), and the runs put in the order they're read.
 * Glyphs are cached once drawn: plain ones in one XRender glyph set, color ones as pictures of their own. */
#include "font.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <X11/extensions/Xrender.h>
#include <fribidi.h>
#include <hb-ft.h>
#include <hb.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

#define MAX_FACES 32
#define MAX_TEXT 512           /* characters laid out at once (longer text: the rest isn't drawn) */
#define BMP 0x10000

typedef struct {
	FT_Face face;
	hb_font_t *hb;
	char *file;
	int index;
	double scale;              /* (a bitmap font's strike to the text's size; 1 for the others) */
	int ok;
} Face;

typedef struct {
	uint32_t key;              /* (face << 24 | glyph index) */
	uint32_t id;               /* (in the glyph set; 0: a color one, drawn from pic) */
	int16_t adv, w, h, bx, by; /* (its advance as hinted; a color one's size and bearings, in pixels) */
	Picture pic;
} Ent;

struct BFont {
	Display *dpy;
	FT_Library ft;
	GlyphSet glyphs;
	int ascent, descent, line; /* (line: from one baseline to the next, as the font would have it) */
	int exact;                 /* (only measured: see font_open_exact) */
	struct Seen *seen;         /* (what font_draw_exact has drawn: by glyph, size and part of a pixel) */
	int nseen, cseen;
	int light;                 /* (hinted lightly: see font_set_light) */
	int pct;                   /* (the drawing's scale when it was opened: its pixels are the screen's, its
	                              measurements given back in logical ones) */
	double px;
	FcFontSet *fallback;       /* (fontconfig's list for this font, the best first) */
	int sort_px;               /* (that list still to be asked for, at this size: a font file's, which may never need it) */
	int emoji;                 /* (the color emoji font's index in faces, -1: none, -2: not looked for yet) */
	Face faces[MAX_FACES];     /* (0: the font itself; then those used for what it hasn't) */
	int fb_of[MAX_FACES];      /* (each face's place in `fallback`, -1 for the others) */
	int nfaces;
	int32_t *prim;             /* (BMP characters in the main font: their entry + 1; -1 not in it; 0 not looked) */
	Ent *ents;
	int nents, cap;
	uint32_t *tab;             /* (key -> entry + 1, open addressing) */
	int tabcap;
	uint32_t next_id;
	struct { uint32_t cp; int16_t face; } *fc;   /* (other characters: which face has them) */
	int fccap, nfc;
};

static int decode(const char **p, const char *end)
{
	const unsigned char *s = (const unsigned char *)*p;
	int c = *s, n = 0;
	if (c < 0x80)
		n = 0;
	else if ((c & 0xe0) == 0xc0)
		c &= 0x1f, n = 1;
	else if ((c & 0xf0) == 0xe0)
		c &= 0x0f, n = 2;
	else if ((c & 0xf8) == 0xf0)
		c &= 0x07, n = 3;
	else {
		(*p)++;
		return '?';
	}
	if ((const char *)s + n >= end) {
		*p = end;
		return '?';
	}
	for (int i = 1; i <= n; i++) {
		if ((s[i] & 0xc0) != 0x80) {
			*p += i;
			return '?';
		}
		c = (c << 6) | (s[i] & 0x3f);
	}
	*p += n + 1;
	return c <= 0x10ffff ? c : '?';
}

/* ---------- what the characters are ---------- */

/* characters that belong with the one before (the same font, the same cluster) */
static int joins(uint32_t c)
{
	return (c >= 0x300 && c <= 0x36f) || (c >= 0x1ab0 && c <= 0x1aff) || (c >= 0x1dc0 && c <= 0x1dff) ||
	       (c >= 0x20d0 && c <= 0x20ff) || (c >= 0xfe20 && c <= 0xfe2f) || c == 0x200c || c == 0x200d ||
	       (c >= 0xfe00 && c <= 0xfe0f) || (c >= 0xe0100 && c <= 0xe01ef) || (c >= 0x1f3fb && c <= 0x1f3ff) ||
	       (c >= 0xe0020 && c <= 0xe007f);
}

/* marks that are there and not seen (spaces of no width, the direction's marks and isolates): fonts draw a box for them, so
   it's HarfBuzz that has to be told of them, which leaves them out */
static int unseen(uint32_t c)
{
	return (c >= 0x200b && c <= 0x200f) || (c >= 0x2060 && c <= 0x2069) || c == 0x61c || c == 0xfeff;
}

static int regional(uint32_t c)
{
	return c >= 0x1f1e6 && c <= 0x1f1ff;
}

/* shown as an emoji unless text presentation's asked for (U+FE0E): the pictographs' planes, and the older
   symbols Unicode gives emoji presentation (Emoji_Presentation=Yes: ⌚ ⏰ ☔ ⚡ ✅ ✨ ❌ ⭐ ...) */
static int emoji_default(uint32_t c)
{
	static const uint16_t bmp[][2] = {
	    {0x231a, 0x231b}, {0x23e9, 0x23ec}, {0x23f0, 0x23f0}, {0x23f3, 0x23f3}, {0x25fd, 0x25fe}, {0x2614, 0x2615},
	    {0x2648, 0x2653}, {0x267f, 0x267f}, {0x2693, 0x2693}, {0x26a1, 0x26a1}, {0x26aa, 0x26ab}, {0x26bd, 0x26be},
	    {0x26c4, 0x26c5}, {0x26ce, 0x26ce}, {0x26d4, 0x26d4}, {0x26ea, 0x26ea}, {0x26f2, 0x26f3}, {0x26f5, 0x26f5},
	    {0x26fa, 0x26fa}, {0x26fd, 0x26fd}, {0x2705, 0x2705}, {0x270a, 0x270b}, {0x2728, 0x2728}, {0x274c, 0x274c},
	    {0x274e, 0x274e}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797}, {0x27b0, 0x27b0}, {0x27bf, 0x27bf},
	    {0x2b1b, 0x2b1c}, {0x2b50, 0x2b50}, {0x2b55, 0x2b55}};
	if (c >= 0x231a && c <= 0x2b55)
		for (int i = 0; i < (int)(sizeof bmp / sizeof *bmp); i++)
			if (c >= bmp[i][0] && c <= bmp[i][1])
				return 1;
	return (c >= 0x1f300 && c <= 0x1faff) || (c >= 0x1f000 && c <= 0x1f2ff && c != 0x1f12f) || regional(c);
}

/* shown as an emoji when asked (U+FE0F after it): the older symbols (☀ ☎ ❤ ...), and keycaps' digits */
static int emoji_able(uint32_t c)
{
	return emoji_default(c) || (c >= 0x2600 && c <= 0x27bf) || (c >= 0x2190 && c <= 0x21ff) ||
	       (c >= 0x2300 && c <= 0x23ff) || (c >= 0x2b00 && c <= 0x2bff) || c == 0xa9 || c == 0xae ||
	       c == 0x203c || c == 0x2049 || c == 0x2122 || c == 0x2139 || c == 0x3030 || c == 0x303d ||
	       c == 0x3297 || c == 0x3299 || (c >= '0' && c <= '9') || c == '#' || c == '*' || (c >= 0x25aa && c <= 0x25fe);
}

/* ---------- faces ---------- */

static int open_face(BFont *f, Face *fa, const char *file, int index)
{
	if (FT_New_Face(f->ft, file, index, &fa->face) != 0)
		return -1;
	fa->scale = 1;
	if (FT_IS_SCALABLE(fa->face))
		FT_Set_Char_Size(fa->face, 0, (FT_F26Dot6)(f->px * 64 + 0.5), 72, 72);   /* (parts of a pixel and all) */
	else if (fa->face->num_fixed_sizes > 0) {   /* (a bitmap font: its strike nearest above the size, scaled) */
		int best = 0;
		for (int i = 1; i < fa->face->num_fixed_sizes; i++) {
			FT_Pos a = fa->face->available_sizes[i].y_ppem, b = fa->face->available_sizes[best].y_ppem;
			int a_ok = a >= f->px * 64, b_ok = b >= f->px * 64;
			if ((a_ok && (!b_ok || a < b)) || (!a_ok && !b_ok && a > b))
				best = i;
		}
		FT_Select_Size(fa->face, best);
		double ppem = fa->face->available_sizes[best].y_ppem / 64.0;
		fa->scale = ppem > 0 ? f->px / ppem : 1;
		if (!FT_HAS_COLOR(fa->face) && (fa->scale < 0.9 || fa->scale > 1.1)) {
			FT_Done_Face(fa->face);   /* (a bitmap font of another size: its letters would be the wrong size) */
			fa->face = NULL;
			return -1;
		}
	}
	fa->file = strdup(file), fa->index = index;
	fa->ok = 1;
	return 0;
}

static hb_font_t *hb_of(Face *fa, int exact)
{
	if (!fa->hb && fa->face)
		fa->hb = hb_ft_font_create_referenced(fa->face);
	if (fa->hb && exact)
		hb_ft_font_set_load_flags(fa->hb, FT_LOAD_NO_HINTING);
	return fa->hb;
}

static int has_char(Face *fa, uint32_t c)
{
	return fa->ok && FT_Get_Char_Index(fa->face, c) != 0;
}

/* the color emoji font, once: fontconfig's best color font that has a smiley */
static int emoji_face(BFont *f)
{
	if (f->emoji != -2)
		return f->emoji;
	f->emoji = -1;
	FcPattern *p = FcNameParse((const FcChar8 *)"emoji");
	FcPatternAddBool(p, FC_COLOR, FcTrue);
	FcCharSet *cs = FcCharSetCreate();
	FcCharSetAddChar(cs, 0x1f600);
	FcPatternAddCharSet(p, FC_CHARSET, cs);
	FcCharSetDestroy(cs);
	FcConfigSubstitute(NULL, p, FcMatchPattern);
	FcDefaultSubstitute(p);
	FcResult res;
	FcPattern *m = FcFontMatch(NULL, p, &res);
	FcChar8 *file = NULL;
	FcBool color = FcFalse;
	int index = 0;
	FcCharSet *mcs = NULL;
	if (m && FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch &&
	    FcPatternGetBool(m, FC_COLOR, 0, &color) == FcResultMatch && color &&
	    FcPatternGetCharSet(m, FC_CHARSET, 0, &mcs) == FcResultMatch && FcCharSetHasChar(mcs, 0x1f600) &&
	    f->nfaces < MAX_FACES) {
		FcPatternGetInteger(m, FC_INDEX, 0, &index);
		Face *fa = &f->faces[f->nfaces];
		memset(fa, 0, sizeof *fa);
		f->fb_of[f->nfaces] = -1;
		if (open_face(f, fa, (const char *)file, index) == 0)
			f->emoji = f->nfaces++;
	}
	if (m)
		FcPatternDestroy(m);
	FcPatternDestroy(p);
	return f->emoji;
}

/* a fallback font for a character the main font hasn't: fontconfig's list, the first that has it (in the list's
   order, opened or not: a font opened for something else that happens to have it too, a bitmap one with every
   script unjoined say, isn't the best for it) */
static int fallback_face(BFont *f, uint32_t c)
{
	if (f->sort_px) {   /* (as with any other font) */
		FcPattern *p = FcPatternCreate();
		FcResult res;
		FcPatternAddDouble(p, FC_PIXEL_SIZE, f->sort_px);
		FcConfigSubstitute(NULL, p, FcMatchPattern);
		FcDefaultSubstitute(p);
		f->fallback = FcFontSort(NULL, p, FcTrue, NULL, &res);
		FcPatternDestroy(p);
		f->sort_px = 0;
	}
	FcFontSet *fs = f->fallback;
	for (int k = 0; fs && k < fs->nfont; k++) {
		FcCharSet *cs;
		if (FcPatternGetCharSet(fs->fonts[k], FC_CHARSET, 0, &cs) != FcResultMatch || !FcCharSetHasChar(cs, c))
			continue;
		int opened = 0;
		for (int i = 1; i < f->nfaces && !opened; i++)
			if (f->fb_of[i] == k)
				opened = i;
		if (opened) {
			if (has_char(&f->faces[opened], c))
				return opened;
			continue;   /* (opened, and without it after all) */
		}
		if (f->nfaces >= MAX_FACES)
			break;
		FcChar8 *file;
		int index = 0;
		if (FcPatternGetString(fs->fonts[k], FC_FILE, 0, &file) != FcResultMatch)
			continue;
		FcPatternGetInteger(fs->fonts[k], FC_INDEX, 0, &index);
		Face *fa = &f->faces[f->nfaces];
		memset(fa, 0, sizeof *fa);
		f->fb_of[f->nfaces] = k;
		int i = f->nfaces++;
		if (open_face(f, fa, (const char *)file, index) == 0 && has_char(fa, c))
			return i;
	}
	for (int i = 1; i < f->nfaces; i++)   /* (no list, or it's full: one opened already) */
		if (f->fb_of[i] >= 0 && has_char(&f->faces[i], c))
			return i;
	return 0;   /* (no font has it: the main font's box) */
}

/* which face draws a character (cached for those outside the main font's BMP cache) */
static int face_for(BFont *f, uint32_t c)
{
	if (has_char(&f->faces[0], c))
		return 0;
	for (int i = 0; i < f->nfc; i++)
		if (f->fc[i].cp == c)
			return f->fc[i].face;
	int k = fallback_face(f, c);
	if (f->nfc == f->fccap) {
		int cap = f->fccap ? f->fccap * 2 : 64;
		void *n = realloc(f->fc, sizeof *f->fc * (size_t)cap);
		if (!n)
			return k;
		f->fc = n, f->fccap = cap;
	}
	f->fc[f->nfc].cp = c, f->fc[f->nfc++].face = (int16_t)k;
	return k;
}

/* ---------- glyphs ---------- */

static int tab_find(BFont *f, uint32_t key)
{
	if (!f->tabcap)
		return -1;
	for (uint32_t h = (key * 2654435761u) & (uint32_t)(f->tabcap - 1);; h = (h + 1) & (uint32_t)(f->tabcap - 1)) {
		if (!f->tab[h])
			return -1;
		if (f->ents[f->tab[h] - 1].key == key)
			return (int)f->tab[h] - 1;
	}
}

static int tab_add(BFont *f, int ent)
{
	if ((f->nents + 1) * 2 > f->tabcap) {
		int cap = f->tabcap ? f->tabcap * 2 : 256;
		uint32_t *t = calloc((size_t)cap, sizeof *t);
		if (!t)
			return -1;
		for (int i = 0; i < f->tabcap; i++)
			if (f->tab[i])
				for (uint32_t h = (f->ents[f->tab[i] - 1].key * 2654435761u) & (uint32_t)(cap - 1);; h = (h + 1) & (uint32_t)(cap - 1))
					if (!t[h]) {
						t[h] = f->tab[i];
						break;
					}
		free(f->tab);
		f->tab = t, f->tabcap = cap;
	}
	for (uint32_t h = (f->ents[ent].key * 2654435761u) & (uint32_t)(f->tabcap - 1);; h = (h + 1) & (uint32_t)(f->tabcap - 1))
		if (!f->tab[h]) {
			f->tab[h] = (uint32_t)ent + 1;
			return 0;
		}
}

/* a color bitmap (premultiplied BGRA), scaled by an area average, as a picture of its own */
static Picture color_picture(BFont *f, const FT_Bitmap *bm, double scale, int *ow, int *oh)
{
	if (!bm->buffer || bm->width == 0 || bm->rows == 0)
		return 0;
	int sw = (int)bm->width, sh = (int)bm->rows;
	int w = (int)(sw * scale + 0.5), h = (int)(sh * scale + 0.5);
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	uint32_t *px = malloc((size_t)w * (size_t)h * 4);
	if (!px)
		return 0;
#ifdef __SSE2__
	const __m128i zero = _mm_setzero_si128();
#endif
	for (int y = 0; y < h; y++) {
		int y0 = (int)((long)y * sh / h), y1 = (int)((long)(y + 1) * sh / h);
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < w; x++) {
			int x0 = (int)((long)x * sw / w), x1 = (int)((long)(x + 1) * sw / w);
			if (x1 <= x0)
				x1 = x0 + 1;
			uint32_t s[4] = {0}, n = (uint32_t)((y1 - y0) * (x1 - x0));
#ifdef __SSE2__
			__m128i acc = zero;
			for (int sy = y0; sy < y1; sy++) {
				const unsigned char *row = bm->buffer + (long)sy * bm->pitch;
				int sx = x0;
				for (; sx + 4 <= x1; sx += 4) {
					__m128i v = _mm_loadu_si128((const __m128i *)(row + sx * 4));
					__m128i lo = _mm_unpacklo_epi8(v, zero);
					__m128i hi = _mm_unpackhi_epi8(v, zero);
					__m128i sum16 = _mm_add_epi16(lo, hi);
					acc = _mm_add_epi32(acc, _mm_unpacklo_epi16(sum16, zero));
					acc = _mm_add_epi32(acc, _mm_unpackhi_epi16(sum16, zero));
				}
				for (; sx + 2 <= x1; sx += 2) {
					__m128i v = _mm_loadl_epi64((const __m128i *)(row + sx * 4));
					__m128i lo = _mm_unpacklo_epi8(v, zero);
					acc = _mm_add_epi32(acc, _mm_unpacklo_epi16(lo, zero));
					acc = _mm_add_epi32(acc, _mm_unpackhi_epi16(lo, zero));
				}
				for (; sx < x1; sx++) {
					__m128i v = _mm_cvtsi32_si128(*(const int *)(row + sx * 4));
					acc = _mm_add_epi32(acc, _mm_unpacklo_epi16(_mm_unpacklo_epi8(v, zero), zero));
				}
			}
			_mm_storeu_si128((__m128i *)s, acc);
#else
			for (int sy = y0; sy < y1; sy++) {
				const unsigned char *row = bm->buffer + (long)sy * bm->pitch;
				for (int sx = x0; sx < x1; sx++)
					for (int k = 0; k < 4; k++)
						s[k] += row[sx * 4 + k];
			}
#endif
			px[(size_t)y * w + x] = (s[3] + n / 2) / n << 24 | (s[2] + n / 2) / n << 16 | (s[1] + n / 2) / n << 8 |
			                        (s[0] + n / 2) / n;
		}
	}
	Display *dpy = f->dpy;
	Pixmap pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)w, (unsigned)h, 32);
	XImage *img = XCreateImage(dpy, NULL, 32, ZPixmap, 0, (char *)px, (unsigned)w, (unsigned)h, 32, w * 4);
	if (!img) {
		XFreePixmap(dpy, pm);
		free(px);
		return 0;
	}
	uint16_t probe = 1;
	img->byte_order = *(unsigned char *)&probe ? LSBFirst : MSBFirst;
	GC gc = XCreateGC(dpy, pm, 0, NULL);
	XPutImage(dpy, pm, gc, img, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
	XFreeGC(dpy, gc);
	XDestroyImage(img);   /* (frees px too) */
	XRenderPictureAttributes pa = {0};
	Picture p = XRenderCreatePicture(dpy, pm, XRenderFindStandardFormat(dpy, PictStandardARGB32), 0, &pa);
	XFreePixmap(dpy, pm);
	*ow = w, *oh = h;
	return p;
}

/* a glyph's entry, made (and its image sent to the X server) the first time */
static int glyph(BFont *f, int face, uint32_t gid)
{
	uint32_t key = (uint32_t)face << 24 | (gid & 0xffffff);
	int e = tab_find(f, key);
	if (e >= 0)
		return e;
	if (f->nents == f->cap) {
		int cap = f->cap ? f->cap * 2 : 256;
		Ent *n = realloc(f->ents, sizeof *n * (size_t)cap);
		if (!n)
			return -1;
		f->ents = n, f->cap = cap;
	}
	Ent *en = &f->ents[f->nents];
	memset(en, 0, sizeof *en);
	en->key = key;
	Face *fa = &f->faces[face];
	if (f->exact) {
		if (FT_Load_Glyph(fa->face, gid, FT_LOAD_NO_HINTING | (FT_HAS_COLOR(fa->face) ? FT_LOAD_COLOR : FT_LOAD_NO_BITMAP)) == 0)
			en->adv = (int16_t)(fa->face->glyph->advance.x * fa->scale / 64 + 0.5);
		return tab_add(f, f->nents) != 0 ? -1 : f->nents++;
	}
	FT_Int32 flags = FT_HAS_COLOR(fa->face) ? FT_LOAD_COLOR | FT_LOAD_RENDER
	                 : FT_LOAD_RENDER | (f->light ? FT_LOAD_TARGET_LIGHT : FT_LOAD_TARGET_NORMAL);
	if (FT_Load_Glyph(fa->face, gid, flags) == 0) {
		FT_GlyphSlot g = fa->face->glyph;
		FT_Bitmap *bm = &g->bitmap;
		en->adv = (int16_t)((g->advance.x * fa->scale + 32) / 64);
		if (bm->pixel_mode == FT_PIXEL_MODE_BGRA) {
			int w = 0, h = 0;
			en->pic = color_picture(f, bm, fa->scale, &w, &h);
			en->w = (int16_t)w, en->h = (int16_t)h;
			en->bx = (int16_t)(g->bitmap_left * fa->scale + 0.5);
			en->by = (int16_t)(g->bitmap_top * fa->scale + 0.5);
		} else {
			int stride = ((int)bm->width + 3) & ~3;   /* (XRender wants rows padded to 4 bytes) */
			size_t size = (size_t)stride * bm->rows;
			unsigned char *buf = calloc(1, size ? size : 4);
			if (buf) {
				for (unsigned r = 0; r < bm->rows; r++) {
					const unsigned char *src = bm->buffer + (long)r * bm->pitch;
					if (bm->pixel_mode == FT_PIXEL_MODE_MONO)
						for (unsigned i = 0; i < bm->width; i++)
							buf[r * stride + i] = (src[i >> 3] & (0x80 >> (i & 7))) ? 0xff : 0;
					else
						memcpy(buf + r * stride, src, bm->width);
				}
				XGlyphInfo info = {.width = (unsigned short)bm->width, .height = (unsigned short)bm->rows,
				                   .x = (short)-g->bitmap_left, .y = (short)g->bitmap_top, .xOff = en->adv};
				Glyph id = ++f->next_id;
				XRenderAddGlyphs(f->dpy, f->glyphs, &id, &info, 1, (const char *)buf, (int)size);
				en->id = (uint32_t)id;
				free(buf);
			}
		}
	}
	if (tab_add(f, f->nents) != 0)
		return -1;
	return f->nents++;
}

/* the main font's glyph for a BMP character, from the cache: its entry, or -1 when the font hasn't it */
static int prim(BFont *f, uint32_t c)
{
	if (c >= BMP)
		return -1;
	if (!f->prim && !(f->prim = calloc(BMP, sizeof *f->prim)))
		return -1;
	if (!f->prim[c]) {
		FT_UInt gid = FT_Get_Char_Index(f->faces[0].face, c);
		int e = gid ? glyph(f, 0, gid) : -1;
		f->prim[c] = e >= 0 ? e + 1 : -1;
	}
	return f->prim[c] > 0 ? f->prim[c] - 1 : -1;
}

/* ---------- laying out ---------- */

typedef struct {
	int ent, x, y, adv;
	int cluster;   /* (the byte where its character starts: cutting text happens only between clusters) */
} Placed;

/* a wrapped paragraph: its characters' levels, for its lines (the line drawn found in it from where the last one
   was: a line's measured, then drawn) */
static struct {
	int on, n, dir, from;
	char text[2048];
	int byte[MAX_TEXT + 1];      /* (each character's first byte in text) */
	FriBidiLevel level[MAX_TEXT];
} para;

void font_paragraph(const char *s, int len)
{
	para.on = 0;
	if (!s)
		return;
	if (len < 0)
		len = (int)strlen(s);
	if (len >= (int)sizeof para.text)
		len = (int)sizeof para.text - 1;
	memcpy(para.text, s, (size_t)len);
	para.text[len] = 0;
	static FriBidiChar cps[MAX_TEXT];
	static FriBidiCharType types[MAX_TEXT];
	static FriBidiBracketType brackets[MAX_TEXT];
	const char *p = para.text, *end = para.text + len;
	int n = 0;
	while (p < end && n < MAX_TEXT) {
		para.byte[n] = (int)(p - para.text);
		cps[n++] = (FriBidiChar)decode(&p, end);
	}
	para.byte[n] = (int)(p - para.text);
	FriBidiParType base = FRIBIDI_PAR_ON;
	fribidi_get_bidi_types(cps, n, types);
	fribidi_get_bracket_types(cps, n, types, brackets);
	if (!fribidi_get_par_embedding_levels_ex(types, brackets, n, &base, para.level))
		memset(para.level, 0, (size_t)n * sizeof *para.level);
	para.n = n, para.dir = base == FRIBIDI_PAR_RTL, para.from = 0, para.on = 1;
}

/* a line's levels from its paragraph's (0 when it isn't a piece of it: then only the direction's taken) */
static int para_levels(const char *s, int len, int n, FriBidiLevel *out)
{
	const char *hit = memmem(para.text + para.from, strlen(para.text + para.from), s, (size_t)len);
	if (!hit || !len)
		return 0;
	int at = (int)(hit - para.text), c = 0;
	while (c < para.n && para.byte[c] < at)
		c++;
	if (c + n > para.n || para.byte[c] != at)
		return 0;
	memcpy(out, para.level + c, (size_t)n * sizeof *out);
	para.from = at;
	return 1;
}

/* the text's glyphs and where they go (x from 0, y the offset from the baseline); returns how many, and the
   width */
static int layout(BFont *f, const char *s, int len, Placed *out, int max, int *width)
{
	const char *p = s, *end = s + (len < 0 ? (int)strlen(s) : len);
	uint32_t cps[MAX_TEXT];
	int at[MAX_TEXT], faces[MAX_TEXT], n = 0, k = 0, pen = 0;
	/* the fast way: the main font has every character, none needing shaping */
	while (p < end && n < MAX_TEXT) {
		at[n] = (int)(p - s);
		cps[n] = (uint32_t)decode(&p, end);
		n++;
	}
	int simple = !f->exact && (!para.on || !para.dir);   /* (in a right-to-left paragraph even plain text has an order to work out) */
	for (int i = 0; i < n && simple; i++)
		simple = cps[i] < 0x300 ? prim(f, cps[i]) >= 0 : 0;
	if (simple) {
		for (int i = 0; i < n && k < max; i++) {
			int e = prim(f, cps[i]);
			out[k++] = (Placed){e, pen, 0, f->ents[e].adv, at[i]};
			pen += f->ents[e].adv;
		}
		*width = pen;
		return k;
	}
	/* each character's font: emoji to the color one, what joins to the one before, the rest the main font's
	   when it has it, else a fallback's */
	int ej = -2, ri_open = 0;   /* (ri_open: a regional indicator waiting for its pair: the two are a flag) */
	for (int i = 0; i < n; i++) {
		uint32_t c = cps[i], next = i + 1 < n ? cps[i + 1] : 0;
		if (regional(c)) {
			if (ri_open && i > 0) {
				faces[i] = faces[i - 1];
				ri_open = 0;
				continue;
			}
			ri_open = 1;
		} else
			ri_open = 0;
		if (i > 0 && joins(c)) {
			faces[i] = faces[i - 1];
			continue;
		}
		int want_emoji = next != 0xfe0e && (emoji_default(c) || (next == 0xfe0f && emoji_able(c)) || next == 0x20e3);
		if (want_emoji) {
			if (ej == -2)
				ej = emoji_face(f);
			if (ej >= 0 && has_char(&f->faces[ej], c)) {
				faces[i] = ej;
				continue;
			}
		}
		faces[i] = unseen(c) ? (i > 0 ? faces[i - 1] : 0) : c < BMP && prim(f, c) >= 0 ? 0 : face_for(f, c);
	}
	/* the bidirectional algorithm's levels: even left to right, odd right to left (the paragraph's direction from
	   its first letter, left to right when it has none) */
	static FriBidiCharType types[MAX_TEXT];
	static FriBidiBracketType brackets[MAX_TEXT];
	static FriBidiLevel levels[MAX_TEXT];
	FriBidiParType base = !para.on ? FRIBIDI_PAR_ON : para.dir ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
	if (!para.on || !para_levels(s, (int)(end - s), n, levels)) {
		fribidi_get_bidi_types(cps, n, types);
		fribidi_get_bracket_types(cps, n, types, brackets);
		if (!fribidi_get_par_embedding_levels_ex(types, brackets, n, &base, levels))
			memset(levels, 0, (size_t)n * sizeof *levels);
	} else   /* (rule L1: a line's trailing spaces at the paragraph's level) */
		for (int i = n - 1; i >= 0 && (cps[i] == ' ' || cps[i] == '\t'); i--)
			levels[i] = (FriBidiLevel)para.dir;
	/* the runs: one font, one level each */
	static struct { int i, j, level; } runs[MAX_TEXT];
	int nr = 0, top = 0, low_odd = 255;
	for (int i = 0; i < n;) {
		int j = i + 1;
		while (j < n && faces[j] == faces[i] && levels[j] == levels[i])
			j++;
		runs[nr].i = i, runs[nr].j = j, runs[nr++].level = levels[i];
		if (levels[i] > top)
			top = levels[i];
		if ((levels[i] & 1) && levels[i] < low_odd)
			low_odd = levels[i];
		i = j;
	}
	/* in the order they're read (rule L2): from the highest level down to the lowest odd one, each stretch of runs
	   at that level or higher turned round (the characters inside a run: HarfBuzz's, by its direction) */
	static int order[MAX_TEXT];
	for (int r = 0; r < nr; r++)
		order[r] = r;
	for (int lv = top; lv >= low_odd && lv > 0; lv--)
		for (int r = 0; r < nr;) {
			if (runs[order[r]].level < lv) {
				r++;
				continue;
			}
			int z = r;
			while (z + 1 < nr && runs[order[z + 1]].level >= lv)
				z++;
			for (int a = r, b = z; a < b; a++, b--) {
				int t = order[a];
				order[a] = order[b], order[b] = t;
			}
			r = z + 1;
		}
	for (int o = 0; o < nr && k < max; o++) {
		int i = runs[order[o]].i, j = runs[order[o]].j, dir = runs[order[o]].level & 1, fi = faces[i];
		Face *fa = &f->faces[fi];
		int plain = fi == 0 && !dir && !f->exact;   /* (the main font's plain text: the fast way) */
		for (int q = i; q < j && plain; q++)
			plain = !joins(cps[q]) && !unseen(cps[q]) && prim(f, cps[q]) >= 0 && !(cps[q] >= 0x590 && cps[q] < 0x2000);
		if (plain) {
			for (int q = i; q < j && k < max; q++) {
				int e = prim(f, cps[q]);
				out[k++] = (Placed){e, pen, 0, f->ents[e].adv, at[q]};
				pen += f->ents[e].adv;
			}
		} else if (hb_of(fa, f->exact)) {   /* (the rest: shaped) */
			hb_buffer_t *b = hb_buffer_create();
			for (int q = i; q < j; q++)
				hb_buffer_add(b, cps[q], (unsigned)q);
			hb_buffer_set_content_type(b, HB_BUFFER_CONTENT_TYPE_UNICODE);
			hb_buffer_guess_segment_properties(b);
			hb_buffer_set_direction(b, dir > 0 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
			hb_shape(fa->hb, b, NULL, 0);
			unsigned gn = 0;
			hb_glyph_info_t *gi = hb_buffer_get_glyph_infos(b, &gn);
			hb_glyph_position_t *gp = hb_buffer_get_glyph_positions(b, &gn);
			double sc = fa->scale / 64.0, fx = pen;
			for (unsigned g = 0; g < gn && k < max; g++) {
				int e = glyph(f, fi, gi[g].codepoint);
				int adv = (int)(gp[g].x_advance * sc + 0.5);
				if (e >= 0)
					out[k++] = (Placed){e, (int)(fx + gp[g].x_offset * sc + 0.5), -(int)(gp[g].y_offset * sc + 0.5), adv,
					                    at[gi[g].cluster]};
				fx += gp[g].x_advance * sc;
			}
			pen = (int)(fx + 0.5);
			hb_buffer_destroy(b);
		}
	}
	*width = pen;
	return k;
}

int font_emoji_one(BFont *f, const char *s)
{
	int fi = emoji_face(f);
	hb_font_t *hb = fi >= 0 ? hb_of(&f->faces[fi], f->exact) : NULL;
	if (!hb)
		return 0;
	hb_buffer_t *b = hb_buffer_create();
	hb_buffer_add_utf8(b, s, -1, 0, -1);
	hb_buffer_guess_segment_properties(b);
	hb_buffer_set_direction(b, HB_DIRECTION_LTR);
	hb_shape(hb, b, NULL, 0);
	unsigned n = 0, seen = 0, missing = 0;
	hb_glyph_info_t *gi = hb_buffer_get_glyph_infos(b, &n);
	hb_glyph_position_t *gp = hb_buffer_get_glyph_positions(b, &n);
	for (unsigned i = 0; i < n; i++)
		missing += !gi[i].codepoint, seen += gp[i].x_advance > 0;
	hb_buffer_destroy(b);
	return seen == 1 && !missing;
}

/* ---------- drawing ---------- */

static void draw_placed_on(BFont *f, Picture dst, int x, int y, RGB c, const Placed *g, int n);

static void draw_placed(BFont *f, const Surface *d, int x, int y, RGB c, const Placed *g, int n)
{
	if (!d->mirror) {
		draw_placed_on(f, d->pic, x, y, c, g, n);
		return;
	}
	/* (a mirrored window's: drawn first into a picture of its own, then laid on flipped across its own width, so
	   the window's flip to the screen puts it back; a margin round it for what overhangs the advance) */
	int right = 0;
	for (int i = 0; i < n; i++) {
		const Ent *e = &f->ents[g[i].ent];
		int r = g[i].x + (e->id ? e->adv : e->bx + e->w);
		right = r > right ? r : right;
	}
	int pad = 2 + f->ascent / 3, w = right + 2 * pad, h = f->ascent + f->descent + 2 * pad;
	Picture tmp = draw_scratch(w, h);
	if (!tmp)
		return;
	draw_placed_on(f, tmp, pad, pad + f->ascent, c, g, n);
	draw_flipped(d, tmp, x - pad, y - f->ascent - pad, w, h);
}

static void draw_placed_on(BFont *f, Picture dst, int x, int y, RGB c, const Placed *g, int n)
{
	XGlyphElt32 elts[MAX_TEXT + 3];
	unsigned ids[MAX_TEXT + 3];
	int ne = 0, pen = -x, penv = -y, colors = 0;   /* (the first element's offset is where drawing starts: the
	                                                   request has no other) */
	for (int i = 0; i < n; i++) {
		const Ent *e = &f->ents[g[i].ent];
		if (!e->id) {
			colors += e->pic != 0;
			continue;
		}
		if (ne >= MAX_TEXT + 3)
			break;
		/* (one element a glyph: each where the layout put it; XRender moves on by the glyph's own advance) */
		ids[ne] = e->id;
		elts[ne] = (XGlyphElt32){f->glyphs, &ids[ne], 1, g[i].x - pen, g[i].y - penv};
		pen = g[i].x + e->adv;
		penv = g[i].y;
		ne++;
	}
	if (ne)
		XRenderCompositeText32(f->dpy, PictOpOver, solid_picture(c), dst, NULL, 0, 0, x, y, elts, ne);
	for (int i = 0; colors && i < n; i++) {   /* (color ones: as they are, over what's there) */
		const Ent *e = &f->ents[g[i].ent];
		if (!e->id && e->pic)
			XRenderComposite(f->dpy, PictOpOver, e->pic, None, dst, 0, 0, 0, 0, x + g[i].x + e->bx,
			                 y + g[i].y - e->by, (unsigned)e->w, (unsigned)e->h);
	}
}

/* ---------- where Chinese and Japanese lines may break ---------- */

static uint32_t utf8_at(const unsigned char *p, int *len)
{
	uint32_t c = p[0];
	int n = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
	if (n > 1)
		c &= 0xff >> (n + 1);
	for (int k = 1; k < n; k++) {
		if ((p[k] & 0xc0) != 0x80) {
			n = k;
			break;
		}
		c = c << 6 | (p[k] & 0x3f);
	}
	*len = n;
	return c;
}

static int is_cjk(uint32_t c)
{
	return (c >= 0x2e80 && c <= 0x33ff) || (c >= 0x3400 && c <= 0x4dbf) || (c >= 0x4e00 && c <= 0x9fff) ||
	       (c >= 0xf900 && c <= 0xfaff) || (c >= 0xfe30 && c <= 0xfe4f) || (c >= 0xff00 && c <= 0xffef) ||
	       (c >= 0x20000 && c <= 0x3ffff);
}

/* (kinsoku: what may not start a line: closing marks, small kana, the long-vowel mark; and what may not end one) */
static int no_start(uint32_t c)
{
	static const uint32_t set[] = {0x3001, 0x3002, 0xff0c, 0xff0e, 0xff1a, 0xff1b, 0xff1f, 0xff01, 0xff09, 0xff3d, 0xff5d,
	                               0x300d, 0x300f, 0x3011, 0x3015, 0x3009, 0x300b, 0x3019, 0x3017, 0x30fc, 0x30fb, 0x309d,
	                               0x309e, 0x30fd, 0x30fe, 0x3005, 0x303b, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063,
	                               0x3083, 0x3085, 0x3087, 0x308e, 0x30a1, 0x30a3, 0x30a5, 0x30a7, 0x30a9, 0x30c3, 0x30e3,
	                               0x30e5, 0x30e7, 0x30ee, 0x30f5, 0x30f6, 0x2026, 0x2025, 0x201d, 0x2019, ')', ']', '}',
	                               ',', '.', ':', ';', '?', '!', '%'};
	for (size_t i = 0; i < sizeof set / sizeof *set; i++)
		if (set[i] == c)
			return 1;
	return 0;
}

static int no_end(uint32_t c)
{
	static const uint32_t set[] = {0xff08, 0xff3b, 0xff5b, 0x300c, 0x300e, 0x3010, 0x3014, 0x3008, 0x300a, 0x3018, 0x3016,
	                               0x201c, 0x2018, '(', '[', '{'};
	for (size_t i = 0; i < sizeof set / sizeof *set; i++)
		if (set[i] == c)
			return 1;
	return 0;
}

int font_break_before(const char *s, int i)
{
	const unsigned char *u = (const unsigned char *)s;
	if (i <= 0 || !u[i] || (u[i] & 0xc0) == 0x80 || u[i] == ' ' || u[i - 1] == ' ')
		return 0;
	int j = i - 1, n;
	while (j > 0 && (u[j] & 0xc0) == 0x80)
		j--;
	uint32_t a = utf8_at(u + j, &n), b = utf8_at(u + i, &n);
	return font_break_between(a, b);
}

int font_line(BFont *f, const char *s, int len, int maxw)
{
	int fit = 0, brk = 0;
	len = len < 0 ? (int)strlen(s) : len;
	while (fit < len && s[fit] != '\n') {
		int next = fit + 1;   /* (whole characters only) */
		while (next < len && (s[next] & 0xc0) == 0x80)
			next++;
		if (font_width(f, s, next) > maxw)
			return brk && s[fit] != ' ' ? brk : fit ? fit : next;   /* (at a space, what's before it is whole) */
		if (s[fit] == ' ' || font_break_before(s, fit))
			brk = fit;
		fit = next;
	}
	return fit;
}

int font_words(BFont *f, const char *t, int maxw, char *buf, size_t n, const char **lines, int max)
{
	int k = 0;
	size_t o = 0;
	while (*t && k < max) {
		int seg = (int)strcspn(t, "\n"), take = font_line(f, t, seg, maxw);
		if (o + (size_t)take >= n)
			break;
		lines[k++] = memcpy(buf + o, t, (size_t)take);
		buf[o + (size_t)take] = 0;
		o += (size_t)take + 1;
		t += take;
		while (take < seg && *t == ' ')
			t++;
		t += *t == '\n';
	}
	return k;
}

int font_break_between(unsigned a, unsigned b)
{
	return a != ' ' && b != ' ' && (is_cjk(a) || is_cjk(b)) && !no_start(b) && !no_end(a);
}

int font_text_rtl(const char *s, int len)
{
	const unsigned char *u = (const unsigned char *)s;
	int n = len < 0 ? (int)strlen(s) : len;
	for (int i = 0; i < n;) {
		int k;
		uint32_t c = utf8_at(u + i, &k);
		FriBidiCharType t = fribidi_get_bidi_type(c);
		if (FRIBIDI_IS_LETTER(t))
			return FRIBIDI_IS_RTL(t) != 0;
		i += k > 0 ? k : 1;
	}
	return 0;
}

/* ---------- the font ---------- */

static BFont *ready(BFont *f)   /* (its first face open: its measures, and where its glyphs go) */
{
	f->fb_of[0] = -1;
	f->nfaces = 1;
	FT_Face face = f->faces[0].face;
	f->ascent = (int)(face->size->metrics.ascender >> 6);
	f->descent = (int)(-(face->size->metrics.descender >> 6));
	f->line = (int)((face->size->metrics.height + 32) >> 6);
	f->glyphs = XRenderCreateGlyphSet(f->dpy, XRenderFindStandardFormat(f->dpy, PictStandardA8));
	return f;
}

BFont *font_open(Display *dpy, const char *pattern)
{
	BFont *f = calloc(1, sizeof *f);
	if (!f)
		return NULL;
	f->dpy = dpy;
	f->emoji = -2;
	if (!FcInit() || FT_Init_FreeType(&f->ft) != 0) {
		free(f);
		return NULL;
	}
	FcPattern *p = FcNameParse((const FcChar8 *)pattern);
	FcPatternAddDouble(p, FC_DPI, 96.0);
	FcConfigSubstitute(NULL, p, FcMatchPattern);
	FcDefaultSubstitute(p);
	FcResult res;
	FcPattern *m = FcFontMatch(NULL, p, &res);
	FcChar8 *file = NULL;
	int index = 0;
	f->px = 11;
	if (m)
		FcPatternGetDouble(m, FC_PIXEL_SIZE, 0, &f->px);
	f->pct = draw_pct;
	f->px = f->px * f->pct / 100;
	/* (the fallbacks: fontconfig's order for this font, those adding characters only) */
	f->fallback = FcFontSort(NULL, p, FcTrue, NULL, &res);
	if (!m || FcPatternGetString(m, FC_FILE, 0, &file) != FcResultMatch ||
	    (FcPatternGetInteger(m, FC_INDEX, 0, &index), open_face(f, &f->faces[0], (const char *)file, index)) != 0)
		for (int k = 0; !f->faces[0].ok && f->fallback && k < f->fallback->nfont; k++)   /* (it can't be used, a bitmap one of another
		                                                                                      size say: the next best) */
			if (FcPatternGetString(f->fallback->fonts[k], FC_FILE, 0, &file) == FcResultMatch) {
				index = 0;
				FcPatternGetInteger(f->fallback->fonts[k], FC_INDEX, 0, &index);
				open_face(f, &f->faces[0], (const char *)file, index);
			}
	if (m)
		FcPatternDestroy(m);
	FcPatternDestroy(p);
	if (!f->faces[0].ok) {
		if (f->fallback)
			FcFontSetDestroy(f->fallback);
		FT_Done_FreeType(f->ft);
		free(f);
		return NULL;
	}
	return ready(f);
}

BFont *font_open_exact(Display *dpy, const char *pattern)
{
	char p[512];
	int pct = draw_pct;
	snprintf(p, sizeof p, "%.480s:pixelsize=%d", pattern, FONT_EM);
	draw_pct = 100;   /* (measured on its own, whatever the screen's scale) */
	BFont *f = font_open(dpy, p);
	draw_pct = pct;
	if (f)
		f->exact = 1;
	return f;
}

/* a font file itself, whether or not it's installed (the Fonts folder's samples) */
BFont *font_open_file(Display *dpy, const char *file, int index, int px)
{
	BFont *f = calloc(1, sizeof *f);
	if (!f)
		return NULL;
	f->dpy = dpy;
	f->emoji = -2;
	if (!FcInit() || FT_Init_FreeType(&f->ft) != 0) {
		free(f);
		return NULL;
	}
	f->pct = draw_pct;
	f->px = (double)px * f->pct / 100;
	if (open_face(f, &f->faces[0], file, index) != 0) {
		FT_Done_FreeType(f->ft);
		free(f);
		return NULL;
	}
	f->sort_px = px;   /* (what it hasn't a character for comes from the fonts that are installed) */
	return ready(f);
}

static void seen_clear(BFont *f);

void font_close(BFont *f)
{
	if (!f)
		return;
	seen_clear(f);
	XRenderFreeGlyphSet(f->dpy, f->glyphs);
	for (int i = 0; i < f->nents; i++)
		if (f->ents[i].pic)
			XRenderFreePicture(f->dpy, f->ents[i].pic);
	for (int i = 0; i < f->nfaces; i++) {
		if (f->faces[i].hb)
			hb_font_destroy(f->faces[i].hb);
		if (f->faces[i].face)
			FT_Done_Face(f->faces[i].face);
		free(f->faces[i].file);
	}
	if (f->fallback)
		FcFontSetDestroy(f->fallback);
	free(f->ents);
	free(f->tab);
	free(f->prim);
	free(f->fc);
	FT_Done_FreeType(f->ft);
	free(f);
}

static int up(const BFont *f, int v)   /* (the screen's pixels to logical ones, rounded up: nothing cut off) */
{
	return f->pct == 100 ? v : (v * 100 + f->pct - 1) / f->pct;
}

int font_ascent(const BFont *f)
{
	return f->pct == 100 ? f->ascent : (f->ascent * 100 + f->pct / 2) / f->pct;
}

int font_height(const BFont *f)
{
	return up(f, f->ascent + f->descent);
}

int font_line_height(const BFont *f)
{
	return up(f, f->line > f->ascent + f->descent ? f->line : f->ascent + f->descent);
}

void font_set_light(BFont *f, int light)
{
	f->light = light;
}

int font_glyphs(BFont *f, const char *s, int len, FontGlyph *out, int max, int *width)
{
	Placed g[MAX_TEXT];
	int n = layout(f, s, len, g, max < MAX_TEXT ? max : MAX_TEXT, width);
	for (int i = 0; i < n; i++) {
		uint32_t k = f->ents[g[i].ent].key;
		out[i] = (FontGlyph){(int)(k >> 24), g[i].x, -g[i].y, g[i].adv, g[i].cluster, k & 0xffffff};
	}
	return n;
}

const char *font_face_file(const BFont *f, int face, int *index)
{
	*index = f->faces[face].index;
	return f->faces[face].file;
}

void *font_face_ft(const BFont *f, int face) { return f->faces[face].face; }

int font_width(BFont *f, const char *s, int len)
{
	const char *end = s + (len < 0 ? (int)strlen(s) : len);
	int w = 0;
	/* (plain ASCII, the usual case: straight from the cache, without laying out) */
	const unsigned char *u = (const unsigned char *)s;
	while (!f->exact && (const char *)u < end && *u < 0x80) {
		int e = prim(f, *u);
		if (e < 0)
			break;
		w += f->ents[e].adv;
		u++;
	}
	if ((const char *)u == end)
		return up(f, w);
	Placed g[MAX_TEXT];
	layout(f, s, (int)(end - s), g, MAX_TEXT, &w);
	return up(f, w);
}

void font_draw(BFont *f, const Surface *d, int x, int y, RGB c, const char *s, int len)
{
	Placed g[MAX_TEXT];
	int w, n = layout(f, s, len, g, MAX_TEXT, &w);
	draw_placed(f, d, dpX(x), dpY(y), c, g, n);
}

/* ---------- exactly where it is ---------- */

typedef struct Seen { uint64_t key; uint32_t id; Picture pic; int16_t w, h, bx, by; } Seen;   /* (key 0: none here) */

static void seen_clear(BFont *f)
{
	for (int i = 0; i < f->cseen; i++)
		if (f->seen[i].key && f->seen[i].pic)
			XRenderFreePicture(f->dpy, f->seen[i].pic);
	free(f->seen);
	f->seen = NULL, f->nseen = f->cseen = 0;
}

static Seen *seen_at(Seen *t, int cap, uint64_t key)
{
	uint64_t h = key * 0x9e3779b97f4a7c15ull >> 20;
	while (t[h & (uint64_t)(cap - 1)].key && t[h & (uint64_t)(cap - 1)].key != key)
		h++;
	return &t[h & (uint64_t)(cap - 1)];
}

/* a glyph at a size (64ths of a pixel) and a quarter of one along */
static Seen *seen_glyph(BFont *f, int face, uint32_t gid, int size, int part)
{
	uint64_t key = 1ull << 63 | (uint64_t)face << 50 | (uint64_t)size << 26 | (uint64_t)part << 24 | (gid & 0xffffff);
	Seen *e = f->cseen ? seen_at(f->seen, f->cseen, key) : NULL;
	if (e && e->key)
		return e;
	if (f->nseen * 2 >= f->cseen) {
		int cap = f->cseen ? f->cseen * 2 : 512;
		Seen *t = calloc((size_t)cap, sizeof *t);
		if (!t)
			return NULL;
		for (int i = 0; i < f->cseen; i++)
			if (f->seen[i].key)
				*seen_at(t, cap, f->seen[i].key) = f->seen[i];
		free(f->seen);
		f->seen = t, f->cseen = cap;
	}
	e = seen_at(f->seen, f->cseen, key);
	*e = (Seen){.key = key};
	f->nseen++;
	Face *fa = &f->faces[face];
	FT_GlyphSlot g = fa->face->glyph;
	if (!FT_IS_SCALABLE(fa->face)) {   /* (a coloured strike, made the size) */
		if (FT_Load_Glyph(fa->face, gid, FT_LOAD_COLOR | FT_LOAD_RENDER) == 0 && g->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA) {
			double k = size / 64.0 / fa->face->size->metrics.y_ppem;
			int w = 0, h = 0;
			e->pic = color_picture(f, &g->bitmap, k, &w, &h);
			e->w = (int16_t)w, e->h = (int16_t)h, e->bx = (int16_t)(g->bitmap_left * k + 0.5), e->by = (int16_t)(g->bitmap_top * k + 0.5);
		}
		return e;
	}
	FT_Set_Char_Size(fa->face, 0, size, 72, 72);
	if (FT_Load_Glyph(fa->face, gid, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT) == 0) {   /* (fitted up and down only) */
		if (g->format == FT_GLYPH_FORMAT_OUTLINE)
			FT_Outline_Translate(&g->outline, part * 16, 0);
		if (FT_Render_Glyph(g, FT_RENDER_MODE_NORMAL) == 0 && g->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && g->bitmap.width) {
			const FT_Bitmap *bm = &g->bitmap;
			int stride = ((int)bm->width + 3) & ~3;
			unsigned char *buf = calloc(bm->rows, (size_t)stride);
			for (unsigned r = 0; buf && r < bm->rows; r++)
				memcpy(buf + r * (unsigned)stride, bm->buffer + (long)r * bm->pitch, bm->width);
			XGlyphInfo info = {.width = (unsigned short)bm->width, .height = (unsigned short)bm->rows, .x = (short)-g->bitmap_left, .y = (short)g->bitmap_top};
			Glyph id = ++f->next_id;
			if (buf)
				XRenderAddGlyphs(f->dpy, f->glyphs, &id, &info, 1, (const char *)buf, stride * (int)bm->rows), e->id = (uint32_t)id;
			free(buf);
		}
	}
	FT_Set_Char_Size(fa->face, 0, (FT_F26Dot6)(f->px * 64 + 0.5), 72, 72);   /* (as it's measured) */
	return e;
}

static void draw_exact_on(BFont *f, Picture dst, double x, double y, int size, RGB c, const Placed *g, int n)
{
	XGlyphElt32 elts[MAX_TEXT];
	unsigned ids[MAX_TEXT];
	int ne = 0, px = 0, py = 0, by = (int)floor(y + 0.5);
	double k = size / 64.0 / FONT_EM;
	if (f->nseen + n > 20000) {   /* (many sizes: from the start again) */
		seen_clear(f);
		XRenderFreeGlyphSet(f->dpy, f->glyphs);
		f->glyphs = XRenderCreateGlyphSet(f->dpy, XRenderFindStandardFormat(f->dpy, PictStandardA8));
	}
	for (int i = 0; i < n; i++) {
		uint32_t key = f->ents[g[i].ent].key;
		int q = (int)floor((x + g[i].x * k) * 4 + 0.5), at = q >> 2, row = by + (int)floor(g[i].y * k + 0.5);
		const Seen *e = seen_glyph(f, (int)(key >> 24), key & 0xffffff, size, q & 3);
		if (e && e->pic)
			XRenderComposite(f->dpy, PictOpOver, e->pic, None, dst, 0, 0, 0, 0, at + e->bx, row - e->by, (unsigned)e->w, (unsigned)e->h);
		if (!e || !e->id)
			continue;
		ids[ne] = e->id;
		elts[ne] = (XGlyphElt32){f->glyphs, &ids[ne], 1, at - px, row - py};
		px = at, py = row, ne++;
	}
	if (ne)
		XRenderCompositeText32(f->dpy, PictOpOver, solid_picture(c), dst, NULL, 0, 0, 0, 0, elts, ne);
}

void font_draw_exact(BFont *f, const Surface *d, double x, double y, double px, RGB c, const char *s, int len)
{
	Placed g[MAX_TEXT];
	int w, n = layout(f, s, len, g, MAX_TEXT, &w), size = (int)(px * draw_pct * 64 / 100 + 0.5);
	size = size < 64 ? 64 : size > 1000 * 64 ? 1000 * 64 : size;
	double sx = draw_ox + x * draw_pct / 100, sy = draw_oy + y * draw_pct / 100;
	if (!d->mirror) {
		draw_exact_on(f, d->pic, sx, sy, size, c, g, n);
		return;
	}
	int pad = size / 64 / 2 + 2, W = (int)(w * (size / 64.0) / FONT_EM) + 2 * pad, H = (int)((f->ascent + f->descent) * (size / 64.0) / FONT_EM) + 2 * pad, up = (int)(f->ascent * (size / 64.0) / FONT_EM);
	Picture t = draw_scratch(W, H);
	if (!t)
		return;
	draw_exact_on(f, t, pad, pad + up, size, c, g, n);
	draw_flipped(d, t, (int)floor(sx + 0.5) - pad, (int)floor(sy + 0.5) - up - pad, W, H);
}

void font_underline(BFont *f, const Surface *d, int x, int y, RGB c, const char *s, int len, int byte)
{
	Placed g[MAX_TEXT];
	int w, n = layout(f, s, len, g, MAX_TEXT, &w), at = -1;
	for (int i = 0; i < n; i++)   /* (the cluster it's in: a ligature's glyph stands for the characters it joins) */
		if (g[i].cluster <= byte && g[i].cluster > at)
			at = g[i].cluster;
	int x0 = 1 << 30, x1 = -(1 << 30), right = 0;
	for (int i = 0; i < n; i++) {
		const Ent *e = &f->ents[g[i].ent];
		int r = g[i].x + (e->id ? e->adv : e->bx + e->w);
		right = r > right ? r : right;
		if (g[i].cluster == at) {
			x0 = g[i].x < x0 ? g[i].x : x0;
			x1 = g[i].x + g[i].adv > x1 ? g[i].x + g[i].adv : x1;
		}
	}
	if (at < 0 || x1 <= x0)
		return;
	if (d->mirror) {   /* (where draw_placed's flip across the text's own width puts it) */
		int t = right - x1;
		x1 = right - x0, x0 = t;
	}
	int big = f->ascent + f->descent >= 24;   /* (thicker, and a little lower, from about 175%) */
	XSetForeground(f->dpy, draw_gc(), pixel(c));
	XFillRectangle(f->dpy, d->pm, draw_gc(), dpX(x) + x0, dpY(y) + 1 + big, (unsigned)(x1 - x0), 1u + (unsigned)big);
}

int font_draw_fit(BFont *f, const Surface *d, int x, int y, int maxw, RGB c, const char *s)
{
	Placed g[MAX_TEXT + 3];
	x = dpX(x), y = dpY(y);
	int lmaxw = maxw;
	maxw = maxw * f->pct / 100;   /* (the room, in the font's pixels) */
	int w, n = layout(f, s, -1, g, MAX_TEXT, &w);
	if (w <= maxw) {
		draw_placed(f, d, x, y, c, g, n);
		return up(f, w) < lmaxw ? up(f, w) : lmaxw;
	}
	/* as many whole clusters as fit with "..." after them */
	int dot = prim(f, '.');
	if (dot < 0)
		return 0;
	int dw = f->ents[dot].adv, dots = 3 * dw;
	if (dots > maxw)
		return 0;
	int k = 0, cut = 0;   /* (cut: the glyphs before the last cluster boundary that fits) */
	for (; k < n; k++) {
		if (g[k].x + g[k].adv + dots > maxw)
			break;
		if (k + 1 == n || g[k + 1].cluster != g[k].cluster)
			cut = k + 1;
	}
	int end = cut ? g[cut - 1].x + g[cut - 1].adv : 0;
	for (int i = 0; i < 3; i++)
		g[cut + i] = (Placed){dot, end + i * dw, 0, dw, 0};
	draw_placed(f, d, x, y, c, g, cut + 3);
	return up(f, end + dots) < lmaxw ? up(f, end + dots) : lmaxw;
}
