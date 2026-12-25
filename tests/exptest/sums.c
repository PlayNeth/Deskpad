/* sums FOLDER: common/checksum.c against md5sum, sha1sum and sha256sum: every length from 0 to 300 bytes and some long ones,
 * given in pieces of every size; and checksums as they're written on pages and in files, read. Prints problems only */
#include "checksum.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SAY(...) (printf(__VA_ARGS__), bad++)
static int bad;

int main(int argc, char **argv)
{
	static const char *const tools[NSUMS] = {"md5sum", "sha1sum", "sha256sum"};
	static const size_t longer[] = {1000, 4095, 4096, 65535, 65537, 1000003, (3u << 20) + 7, 20u << 20};
	enum { SMALL = 301, ALL = SMALL + sizeof longer / sizeof *longer };
	const char *dir = argc > 1 ? argv[1] : ".";
	uint8_t *data = malloc(20u << 20);
	unsigned x = 2463534242u;
	for (size_t i = 0; i < 20u << 20; i++)
		x ^= x << 13, x ^= x >> 17, x ^= x << 5, data[i] = (uint8_t)x;
	char path[1024], line[1200], hex[SUM_HEX], got[SUM_HEX];
	for (int i = 0; i < ALL; i++) {
		size_t n = i < SMALL ? (size_t)i : longer[i - SMALL];
		snprintf(path, sizeof path, "%s/%04d", dir, i);
		FILE *f = fopen(path, "wb");
		if (!f || fwrite(data + i, 1, n - (n == 20u << 20 ? (size_t)i : 0), f) == (size_t)-1)
			SAY("%s couldn't be written\n", path);
		if (f)
			fclose(f);
	}
	for (int k = 0; k < NSUMS; k++) {
		snprintf(line, sizeof line, "cd '%s' && %s [0-9]*", dir, tools[k]);
		FILE *p = popen(line, "r");
		int i = 0;
		for (; p && i < ALL && fgets(line, sizeof line, p); i++) {
			size_t n = i < SMALL ? (size_t)i : longer[i - SMALL];
			n -= n == 20u << 20 ? (size_t)i : 0;
			for (int how = 0; how < (i < SMALL ? 4 : 2); how++) {   /* (whole; by the byte; in odd pieces; none among them) */
				Sum s;
				sum_start(&s, k);
				size_t step = how == 0 ? n + 1 : how == 1 && i < SMALL ? 1 : how == 1 ? 40961 : how == 2 ? 63 : 64;
				for (size_t at = 0; at < n; at += step) {
					sum_add(&s, data + i + at, n - at < step ? n - at : step);
					sum_add(&s, data, 0);
				}
				sum_end(&s, hex);
				if (strncmp(line, hex, strlen(hex)) || line[strlen(hex)] != ' ')
					SAY("%s of %zu bytes (%d): %s, not %.*s\n", sum_names[k], n, how, hex, (int)strcspn(line, " "), line);
			}
			line[strcspn(line, "\n")] = 0;
			if (sum_read(line, got) != k || strcmp(got, hex))   /* (their own lines) */
				SAY("not read: %s\n", line);
		}
		if (i != ALL)
			SAY("%s: %d lines, not %d\n", tools[k], i, ALL);
		if (p)
			pclose(p);
	}
#define A "0123456789ABCDEF0123456789abcdef"
	static const struct { const char *text; int kind; const char *hex; } t[] = {
		{A, SUM_MD5, A}, {"  " A " \n", SUM_MD5, A}, {"md5:" A, SUM_MD5, A}, {"MD5: " A, SUM_MD5, A},
		{"sha256:" A A, SUM_SHA256, A A}, {"SHA-256 = " A A, SUM_SHA256, A A}, {"SHA256 (my: file = 1.iso) = " A A, SUM_SHA256, A A},
		{A "01234567", SUM_SHA1, A "01234567"}, {"01234567 89abcdef 01234567 89abcdef", SUM_MD5, A}, {"sha256: 01234567 89abcdef 01234567 89abcdef " A, SUM_SHA256, A A},
		{A A " *file.iso", SUM_SHA256, A A}, {A A "  a: b.iso", SUM_SHA256, A A}, {A A "  a=b", SUM_SHA256, A A}, {"sha1:" A "01234567  file.iso", SUM_SHA1, A "01234567"},
		{"", -1, ""}, {"   ", -1, ""}, {"sha256:", -1, ""}, {A "0", -1, ""}, {A A A A, -1, ""}, {"sha512:" A A A A, -1, ""}, {A A "g", -1, ""}, {"file.iso", -1, ""},
		{"0123456789abcdef0123456789abcdeg", -1, ""}, {"\xc3\xa9", -1, ""}, {":=:=", -1, ""}};
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		int k = sum_read(t[i].text, got);
		if (k != t[i].kind || strcasecmp(got, t[i].hex))
			SAY("\"%s\" was read as %d, %s\n", t[i].text, k, got);
	}
	free(data);
	return bad != 0;
}
