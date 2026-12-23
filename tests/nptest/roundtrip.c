/* Notepad's files in and out, round trip: for each encoding and each kind of line ending, a text written, read back
 * (found, and reopened in that encoding) and written again. The text must come back as it went (in what that
 * encoding can hold: the rest as '?'), its encoding and line endings found where they can be, and the second write's
 * bytes the first's. Then files made outside Notepad (by Python, in each encoding) opened and saved unchanged must
 * keep every byte. Prints one line per problem; nothing (exit 0) when all is well.
 *   roundtrip DIR     (DIR: the files Python made, see roundtrip.sh) */
#include "notepad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bad;
#define FAIL(...) (printf(__VA_ARGS__), putchar('\n'), bad = 1)

static char *slurp(const char *p, size_t *n)
{
	FILE *f = fopen(p, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long l = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *s = malloc((size_t)l + 1);
	*n = fread(s, 1, (size_t)l, f);
	fclose(f);
	return s;
}

/* what an encoding can hold of s: the rest as '?' (one for each character) */
static char *holdable(const char *s, int enc)
{
	char *o = malloc(strlen(s) + 1);
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p;) {
		unsigned cp = *p;
		int k = cp < 0x80 ? 0 : cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : 1;
		size_t len = (size_t)k + 1;
		cp = k == 0 ? cp : k == 1 ? cp & 0x1f : k == 2 ? cp & 0x0f : cp & 7;
		for (int j = 1; j <= k; j++)
			cp = cp << 6 | (p[j] & 0x3f);
		int ok = enc == ENC_ASCII ? cp < 0x80 : enc == ENC_LATIN1 ? cp < 0x100 :
		         enc == ENC_ANSI ? (cp < 0x80 || (cp >= 0xa0 && cp < 0x100) || cp == 0x20ac || cp == 0x2019) : 1;
		if (ok)
			memcpy(o + n, p, len), n += len;
		else
			o[n++] = '?';
		p += len;
	}
	o[n] = 0;
	return o;
}

int main(int argc, char **argv)
{
	static const char *const sample = "Ol\xc3\xa1, mundo! \xe2\x82\xac 100 \xe2\x80\x99 caf\xc3\xa9\n"
	                                  "\ttab \xc3\xb1 \xf0\x9f\x98\x80 \xe4\xb8\xad\n\nlast line";
	char path[256], err[256];
	for (int enc = 0; enc < NENC; enc++)
		for (int eol = 0; eol < 3; eol++) {
			snprintf(path, sizeof path, "/tmp/np-rt-%d-%d.txt", enc, eol);
			Text *t = text_new();
			char *want = holdable(sample, enc);
			text_set(t, sample, strlen(sample));
			if (file_write(path, t, enc, eol, err, sizeof err)) {
				FAIL("%s %s: write failed: %s", enc_name(enc), eol_name(eol), err);
				continue;
			}
			size_t n1;
			char *b1 = slurp(path, &n1);
			for (int force = -1; force <= 0; force++) {   /* (found, then reopened in it) */
				Text *r = text_new();
				int e = -1, l = -1;
				if (file_read_as(path, r, force ? -1 : enc, &e, &l, err, sizeof err)) {
					FAIL("%s %s: read failed: %s", enc_name(enc), eol_name(eol), err);
					text_free(r);
					continue;
				}
				char *got = text_get(r, 0, text_len(r));
				if (strcmp(got, want))
					FAIL("%s %s (%s): the text came back changed", enc_name(enc), eol_name(eol), force ? "found" : "reopened");
				if (l != eol)
					FAIL("%s %s (%s): line endings found as %s", enc_name(enc), eol_name(eol), force ? "found" : "reopened", eol_name(l));
				/* (found: what can be told from the bytes; Latin-1 and ASCII read as ANSI or UTF-8, which is right) */
				int expect = force ? (enc == ENC_LATIN1 ? ENC_ANSI : enc == ENC_ASCII ? ENC_UTF8 : enc) : enc;
				if (e != expect)
					FAIL("%s %s (%s): encoding found as %s", enc_name(enc), eol_name(eol), force ? "found" : "reopened", enc_name(e));
				if (!force) {   /* (written again as read: the same bytes) */
					char p2[300];
					snprintf(p2, sizeof p2, "%s.2", path);
					file_write(p2, r, e, l, err, sizeof err);
					size_t n2;
					char *b2 = slurp(p2, &n2);
					if (!b2 || n1 != n2 || memcmp(b1, b2, n1))
						FAIL("%s %s: written again, the bytes differ", enc_name(enc), eol_name(eol));
					free(b2);
					remove(p2);
				}
				free(got);
				text_free(r);
			}
			free(b1);
			free(want);
			text_free(t);
			remove(path);
		}
	/* files from elsewhere: opened and saved, every byte kept */
	for (int i = 2; argc > 1 && i <= argc; i++) {
		if (i == argc)
			break;
		const char *p = argv[i];
		size_t n0;
		char *b0 = slurp(p, &n0);
		Text *r = text_new();
		int e, l;
		if (!b0 || file_read(p, r, &e, &l, err, sizeof err)) {
			FAIL("%s: couldn't be read: %s", p, err);
			continue;
		}
		char out[600];
		snprintf(out, sizeof out, "%s.saved", p);
		file_write(out, r, e, l, err, sizeof err);
		size_t n1;
		char *b1 = slurp(out, &n1);
		if (!b1 || n0 != n1 || memcmp(b0, b1, n0))
			FAIL("%s: saved unchanged, its bytes changed (found as %s, %s)", strrchr(p, '/') + 1, enc_name(e), eol_name(l));
		free(b0);
		free(b1);
		remove(out);
		text_free(r);
	}
	return bad;
}
