/* Old ZIP files' names: written in the zipper's own code page (Shift-JIS from a Japanese Windows, GBK from a
 * Chinese one...) and not marked as such, so whatever reads them guesses, and gets them wrong (unzip -O CP932 is
 * the guess said by hand). The central directory is read here: names marked UTF-8, or that are valid UTF-8 anyway,
 * are left alone; for the rest each code page is tried, and the one they all decode with, reading as real text
 * (kana and kanji, hangul, Cyrillic...), is the archive's. bsdtar then lists and extracts it with that code page
 * (7-Zip can't: its -mcp is for making archives). */
#define _GNU_SOURCE
#include "archive.h"
#include "i18n.h"

#include <iconv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const ZipCharset zip_charsets[NZIP_CHARSETS] = {
    {"CP932", N_("Japanese (Shift-JIS)")},     {"GBK", N_("Chinese, simplified (GBK)")},
    {"BIG5", N_("Chinese, traditional (Big5)")}, {"CP949", N_("Korean")},
    {"CP866", N_("Cyrillic (DOS)")},             {"CP850", N_("Western (DOS)")},
};

static unsigned le16(const unsigned char *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int utf8_valid(const unsigned char *s, size_t n)
{
	for (size_t i = 0; i < n;) {
		unsigned c = s[i];
		size_t k = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 9;
		if (k == 9 || (k == 1 && c < 0xc2) || i + k >= n + (k ? 0 : 1))
			return 0;
		uint32_t cp = k ? c & (0x3f >> k) : c;
		for (size_t j = 1; j <= k; j++) {
			if ((s[i + j] & 0xc0) != 0x80)
				return 0;
			cp = cp << 6 | (s[i + j] & 0x3f);
		}
		if ((k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff))
			return 0;
		i += k + 1;
	}
	return 1;
}

/* how much a decoded name looks like text in the script its code page is for (INT32_MIN: it isn't text) */
static long score_utf8(const char *cs, const unsigned char *s, size_t n)
{
	long sc = 0;
	int prev = 0, prev2 = 0;   /* the last two characters' kinds: 'L' a Latin letter, 'A' an accented one, 'c'/'C' a
	                              small/capital Cyrillic one, 'I' an ideograph, 'K' kana, 'H' half-width kana */
	for (size_t i = 0; i < n;) {
		unsigned c = s[i];
		uint32_t cp;
		size_t k;
		if (c < 0x80)
			cp = c, k = 1;
		else if ((c & 0xe0) == 0xc0 && i + 1 < n)
			cp = (c & 0x1f) << 6 | (s[i + 1] & 0x3f), k = 2;
		else if ((c & 0xf0) == 0xe0 && i + 2 < n)
			cp = (c & 0x0f) << 12 | (uint32_t)(s[i + 1] & 0x3f) << 6 | (s[i + 2] & 0x3f), k = 3;
		else if (i + 3 < n)
			cp = (c & 0x07) << 18 | (uint32_t)(s[i + 1] & 0x3f) << 12 | (uint32_t)(s[i + 2] & 0x3f) << 6 | (s[i + 3] & 0x3f), k = 4;
		else
			return INT32_MIN;
		i += k;
		if (cp < 0x20 || cp == 0x7f || cp == 0xfffd || (cp >= 0x80 && cp < 0xa0))
			return INT32_MIN;   /* (control characters: not a name anyone typed) */
		/* Latin and Cyrillic letters side by side, or a capital after a small one: a single-byte code page read
		   where a double-byte one's bytes are (or the other way round) */
		int cur = (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ? 'L' : cp >= 0xc0 && cp <= 0x17f ? 'A'
		          : cp >= 0x410 && cp <= 0x42f ? 'C' : (cp >= 0x430 && cp <= 0x44f) || cp == 0x451 || cp == 0x401 ? 'c'
		          : cp >= 0x4e00 && cp <= 0x9fff ? 'I' : cp >= 0x3040 && cp <= 0x30ff ? 'K'
		          : cp >= 0xff61 && cp <= 0xff9f ? 'H' : 0;
		int lat = cur == 'L' || cur == 'A', plat = prev == 'L' || prev == 'A', cyr = cur == 'c' || cur == 'C',
		    pcyr = prev == 'c' || prev == 'C';
		if ((lat && pcyr) || (cyr && plat))
			sc -= 3;
		else if (cur == 'C' && prev == 'c')
			sc -= 1;
		if (lat && prev == 'I' && prev2 == 'L')   /* (an ideograph inside a Latin word: two bytes of one read as one) */
			sc -= 3;
		if ((cur == 'A' && prev == 'L') || (cur == 'L' && prev == 'A'))   /* (an accent in a word: Western) */
			sc += 1;
		if (cur == 'H')   /* half-width kana: a name of them, or what a double-byte code page's bytes come out as */
			sc += prev == 'H' || prev == 0 || prev == 'L' ? 1 : -3;
		else if ((cur == 'I' || cur == 'K') && prev == 'H')
			sc -= 3;
		prev2 = prev, prev = cur;
		if (cp < 0x80)
			continue;
		int ja = !strcmp(cs, "CP932"), zh = !strcmp(cs, "GBK") || !strcmp(cs, "BIG5"), ko = !strcmp(cs, "CP949");
		if (cp >= 0x3040 && cp <= 0x30ff)              /* kana */
			sc += ja ? 4 : -2;
		else if (cp >= 0x4e00 && cp <= 0x9fff)         /* the common CJK ideographs */
			sc += ja || zh ? 2 : -1;
		else if (cp >= 0xac00 && cp <= 0xd7a3)         /* hangul */
			sc += ko ? 3 : -2;
		else if (cp >= 0x0400 && cp <= 0x04ff)         /* Cyrillic */
			sc += !strcmp(cs, "CP866") ? 2 : -1;
		else if (cp >= 0xc0 && cp <= 0x17f)            /* accented Latin */
			sc += !strcmp(cs, "CP850") ? 1 : -1;
		else if (cp >= 0x3000 && cp <= 0x303f)         /* CJK punctuation */
			sc += ja || zh || ko ? 1 : -1;
		else if (cp >= 0xff01 && cp <= 0xff5e)         /* full-width ASCII */
			sc += ja || zh || ko ? 1 : -1;
		else if (cp >= 0x3400 && cp <= 0x4dbf)         /* rare ideographs */
			sc -= 1;
		else if ((cp >= 0xe000 && cp <= 0xf8ff) || cp >= 0xf0000)   /* private use */
			sc -= 4;
		else if (cp >= 0x2500 && cp <= 0x259f)         /* box drawing: DOS's, from bytes that weren't */
			sc -= 1;
	}
	return sc;
}

static long score_charset(iconv_t cd, const char *cs, char *const *names, const size_t *lens, int n)
{
	long total = 0;
	char out[2048];
	for (int i = 0; i < n; i++) {
		iconv(cd, NULL, NULL, NULL, NULL);
		char *in = names[i], *o = out;
		size_t il = lens[i], ol = sizeof out;
		if (iconv(cd, &in, &il, &o, &ol) == (size_t)-1 || il)
			return INT32_MIN;
		long s = score_utf8(cs, (unsigned char *)out, sizeof out - ol);
		if (s == INT32_MIN)
			return INT32_MIN;
		total += s;
	}
	return total;
}

/* the names in the central directory that aren't UTF-8 (unmarked, and not valid as it); how many */
static int legacy_names(const char *file, char ***names_out, size_t **lens_out)
{
	*names_out = NULL, *lens_out = NULL;
	FILE *f = fopen(file, "rb");
	if (!f)
		return 0;
	unsigned char tail[65536 + 22];
	long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
	long from = size > (long)sizeof tail ? size - (long)sizeof tail : 0;
	size_t got = size >= 22 && fseek(f, from, SEEK_SET) == 0 ? fread(tail, 1, (size_t)(size - from), f) : 0;
	long eocd = -1;
	for (long i = (long)got - 22; i >= 0 && eocd < 0; i--)   /* (the end record: last, with up to 64 KB of comment) */
		if (le32(tail + i) == 0x06054b50)
			eocd = i;
	int n = 0;
	if (eocd >= 0) {
		unsigned count = le16(tail + eocd + 10);
		uint32_t cdsize = le32(tail + eocd + 12), cdoff = le32(tail + eocd + 16);
		/* (ZIP64's markers: such an archive is newer than the zippers this is about) */
		if (count && count != 0xffff && cdoff != 0xffffffffu && cdsize <= 64u << 20 &&
		    (long)cdoff + (long)cdsize <= size) {
			unsigned char *cd = malloc(cdsize ? cdsize : 1);
			char **names = calloc(count, sizeof *names);
			size_t *lens = calloc(count, sizeof *lens);
			if (cd && names && lens && fseek(f, (long)cdoff, SEEK_SET) == 0 && fread(cd, 1, cdsize, f) == cdsize) {
				for (size_t p = 0; p + 46 <= cdsize && le32(cd + p) == 0x02014b50;) {
					unsigned flags = le16(cd + p + 8), nl = le16(cd + p + 28), xl = le16(cd + p + 30),
					         cl = le16(cd + p + 32);
					if (p + 46 + nl > cdsize)
						break;
					const unsigned char *nm = cd + p + 46;
					int ascii = 1;
					for (unsigned k = 0; k < nl && ascii; k++)
						ascii = nm[k] < 0x80;
					if (!(flags & 0x800) && !ascii && !utf8_valid(nm, nl) && n < (int)count && nl < 1024 &&
					    (names[n] = malloc(nl ? nl : 1))) {
						memcpy(names[n], nm, nl);
						lens[n++] = nl;
					}
					p += 46 + (size_t)nl + xl + cl;
				}
			}
			free(cd);
			if (n) {
				*names_out = names, *lens_out = lens;
			} else {
				free(names);
				free(lens);
			}
		}
	}
	fclose(f);
	return n;
}

int zip_guess_charset(const char *file, char *cs, size_t csn)
{
	char **names;
	size_t *lens;
	int n = legacy_names(file, &names, &lens);
	if (!n)
		return 0;
	long best = INT32_MIN;
	int at = -1;
	for (int i = 0; i < NZIP_CHARSETS; i++) {
		/* (Korean is tried as EUC-KR, its common syllables: what CP949 adds is rare, and what other code pages'
		   bytes come out as) */
		iconv_t cd = iconv_open("UTF-8", !strcmp(zip_charsets[i].name, "CP949") ? "EUC-KR" : zip_charsets[i].name);
		if (cd == (iconv_t)-1)
			continue;
		long s = score_charset(cd, zip_charsets[i].name, names, lens, n);
		iconv_close(cd);
		if (s > best)   /* (a tie: the earlier one, in the order above) */
			best = s, at = i;
	}
	for (int i = 0; i < n; i++)
		free(names[i]);
	free(names);
	free(lens);
	if (at < 0)
		at = NZIP_CHARSETS - 1;   /* (DOS's decodes anything) */
	snprintf(cs, csn, "%s", zip_charsets[at].name);
	return 1;
}
