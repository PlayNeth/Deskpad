/* Which encoding a text file is in, and its text as UTF-8: see textenc.h. */
#include "textenc.h"
#include "util.h"

#ifdef __SSE2__
#include <emmintrin.h>
#endif

int enc_valid_utf8(const unsigned char *s, size_t n)
{
	for (size_t i = 0; i < n;) {
#ifdef __SSE2__
		while (i + 16 <= n && _mm_movemask_epi8(_mm_loadu_si128((const __m128i *)(s + i))) == 0)
			i += 16;
		if (i >= n)
			break;
#endif
		unsigned char c = s[i];
		if (c < 0x80) {
			i++;
			continue;
		}
		int k = c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 : c >= 0xf0 && c <= 0xf4 ? 3 : -1;
		if (k < 0)
			return 0;
		for (int j = 1; j <= k; j++)
			if (i + (size_t)j >= n || (s[i + (size_t)j] & 0xc0) != 0x80)
				return 0;
		i += (size_t)k + 1;
	}
	return 1;
}

int enc_guess(const unsigned char *raw, size_t n, size_t *skip)
{
	int e = ENC_UTF8;
	if (n >= 3 && raw[0] == 0xef && raw[1] == 0xbb && raw[2] == 0xbf)
		e = ENC_UTF8_BOM, *skip = 3;
	else if (n >= 2 && raw[0] == 0xff && raw[1] == 0xfe)
		e = ENC_UTF16LE, *skip = 2;
	else if (n >= 2 && raw[0] == 0xfe && raw[1] == 0xff)
		e = ENC_UTF16BE, *skip = 2;
	else if (n >= 4 && n % 2 == 0) {   /* (no mark: UTF-16 by the zeros on one side) */
		size_t z0 = 0, z1 = 0, look = n < 4096 ? n : 4096;
		for (size_t i = 0; i + 1 < look; i += 2)
			z0 += !raw[i], z1 += !raw[i + 1];
		if (z1 * 3 > look / 2 * 2 && !z0)
			e = ENC_UTF16LE;
		else if (z0 * 3 > look / 2 * 2 && !z1)
			e = ENC_UTF16BE;
	}
	if (e == ENC_UTF8 && !enc_valid_utf8(raw, n))
		e = ENC_ANSI;
	return e;
}

/* the character at *i in UTF-16, *i moved past it */
static unsigned utf16_at(const unsigned char *raw, size_t n, size_t *i, int e)
{
	size_t at = *i;
	unsigned cp = e == ENC_UTF16LE ? (unsigned)(raw[at] | raw[at + 1] << 8) : (unsigned)(raw[at] << 8 | raw[at + 1]);
	at += 2;
	if (cp >= 0xd800 && cp < 0xdc00 && at + 1 < n) {   /* (a surrogate pair) */
		unsigned lo = e == ENC_UTF16LE ? (unsigned)(raw[at] | raw[at + 1] << 8) : (unsigned)(raw[at] << 8 | raw[at + 1]);
		if (lo >= 0xdc00 && lo < 0xe000) {
			cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
			at += 2;
		}
	}
	*i = at;
	return cp;
}

size_t enc_to_utf8(const unsigned char *raw, size_t skip, size_t n, int e, char *o, int *eol)
{
	size_t on = 0, crlf = 0, lf = 0, cr = 0;
	int prev_cr = 0;
	for (size_t i = skip; i < n;) {
		unsigned cp;
		if (e == ENC_UTF16LE || e == ENC_UTF16BE) {
			if (i + 1 < n)
				cp = utf16_at(raw, n, &i, e);
			else   /* (half a character at the end: shown, not left out) */
				cp = 0xfffd, i = n;
		} else if (e == ENC_ANSI) {
			cp = cp1252_in(raw[i++]);
		} else if (e == ENC_LATIN1 || e == ENC_ASCII) {   /* (ASCII's bytes past 127 aren't its: read as Latin-1) */
			cp = raw[i++];
		} else {   /* (valid UTF-8: the bytes as they are) */
			cp = raw[i++];
			if (cp >= 0x80) {
				o[on++] = (char)cp;
				while (i < n && (raw[i] & 0xc0) == 0x80)
					o[on++] = (char)raw[i++];
				if (prev_cr)
					cr++;
				prev_cr = 0;
				continue;
			}
		}
		if (cp == '\r') {
			if (prev_cr)
				cr++;
			o[on++] = '\n';
			prev_cr = 1;
			continue;
		}
		if (cp == '\n') {
			if (prev_cr)
				crlf++;   /* (the CR's '\n' stands for both) */
			else {
				lf++;
				o[on++] = '\n';
			}
			prev_cr = 0;
			continue;
		}
		if (prev_cr)
			cr++;
		prev_cr = 0;
		if (!cp)
			cp = ' ';   /* (a NUL, as Notepad shows it) */
		on += (size_t)utf8_put(cp, o + on);
	}
	if (prev_cr)
		cr++;
	*eol = crlf >= lf && crlf >= cr && crlf ? EOL_CRLF : cr > lf ? EOL_CR : EOL_LF;
	return on;
}
