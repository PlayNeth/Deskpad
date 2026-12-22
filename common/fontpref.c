/* The fonts of Deskpad's own windows, by item (see fontpref.h). */
#include "fontpref.h"
#include "config.h"
#include "i18n.h"

#include <fontconfig/fontconfig.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const keys[FP_COUNT] = {"window", "title", "menu", "icon"};
/* (title bars grow with their font, menus' rows too; the rest sit in rows measured for 8 points, so a little room) */
static const int min_pt[FP_COUNT] = {7, 7, 7, 7}, max_pt[FP_COUNT] = {10, 12, 12, 10};

int fontpref_min(FontItem it)
{
	return it < FP_COUNT ? min_pt[it] : FP_SIZE;
}

int fontpref_max(FontItem it)
{
	return it < FP_COUNT ? max_pt[it] : FP_SIZE;
}

int fontpref_px(int pt)
{
	return (pt * 96 + 36) / 72;   /* (rounded: 8 points, 11 pixels) */
}

const char *fontpref_key(FontItem it)
{
	return it < FP_COUNT ? keys[it] : "window";
}

void fontpref_get(FontItem it, FontPref *out)
{
	char path[1024], k[48];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	snprintf(k, sizeof k, "font_%s", fontpref_key(it));
	const char *fam = config_get(c, "appearance", k, "");
	snprintf(out->family, sizeof out->family, "%s", *fam ? fam : FP_FAMILY);
	snprintf(k, sizeof k, "font_%s_size", fontpref_key(it));
	int pt = config_int(c, "appearance", k, FP_SIZE);
	out->size = pt < fontpref_min(it) ? fontpref_min(it) : pt > fontpref_max(it) ? fontpref_max(it) : pt;
	out->bold = it == FP_TITLE ? config_bool(c, "appearance", "font_title_bold", 1) : 0;
	config_free(c);
}

/* (fontconfig reads - : , \ in a family's name as its own: each escaped) */
static void escaped(const char *s, char *out, size_t n)
{
	size_t o = 0;
	for (; *s && o + 2 < n; s++) {
		if (strchr("-:,\\=", *s))
			out[o++] = '\\';
		out[o++] = *s;
	}
	out[o] = 0;
}

void fontpref_pattern(const FontPref *p, int bold, char *out, size_t n)
{
	char fam[300];
	escaped(p->family, fam, sizeof fam);
	snprintf(out, n, "%s,%s:pixelsize=%d%s", fam, FP_FALLBACK, fontpref_px(p->size), bold ? ":bold" : "");
}

static int by_name(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	int c = i18n_collate(x, y);
	return c ? c : strcmp(x, y);
}

int fontpref_families(char ***out)
{
	FcPattern *p = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, NULL);
	FcFontSet *fs = p && os ? FcFontList(NULL, p, os) : NULL;
	char **v = fs ? calloc((size_t)fs->nfont + 1, sizeof *v) : NULL;
	int n = 0, k = 0;
	for (int i = 0; v && i < fs->nfont; i++) {
		FcChar8 *f;
		if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &f) == FcResultMatch && *f != '.' &&
		    (v[n] = strdup((const char *)f)))
			n++;
	}
	if (n)
		qsort(v, (size_t)n, sizeof *v, by_name);
	for (int i = 0; i < n; i++)
		if (!k || strcmp(v[k - 1], v[i]))
			v[k++] = v[i];
		else
			free(v[i]);
	if (fs)
		FcFontSetDestroy(fs);
	if (os)
		FcObjectSetDestroy(os);
	if (p)
		FcPatternDestroy(p);
	*out = v;
	return k;
}
