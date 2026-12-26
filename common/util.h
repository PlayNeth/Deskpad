/* Small things many of the programs need. */
#ifndef DESKPAD_UTIL_H
#define DESKPAD_UTIL_H

#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* milliseconds on a clock that only goes forward (never set back or ahead, as the time of day can be) */
static inline long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* the same in seconds, for playing and measuring */
static inline double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* snprintf for where being cut short is fine (a label, a column of a list): the compiler needn't warn of it */
__attribute__((format(printf, 3, 4), unused)) static void setf(char *out, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(out, n, fmt, ap);
	va_end(ap);
}

/* a text's ends' spaces taken off, in place: where it begins now */
static inline char *trimmed(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

/* a file's first line ("" when it can't be read): the kernel's small files, mostly */
static inline void first_line(const char *path, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen(path, "r");
	if (f && fgets(out, (int)n, f))
		out[strcspn(out, "\n")] = 0;
	if (f)
		fclose(f);
}

/* a character in UTF-8 (1 to 4 bytes, no 0 after them): how many */
static inline int utf8_put(uint32_t c, char *o)
{
	if (c < 0x80)
		return o[0] = (char)c, 1;
	if (c < 0x800)
		return o[0] = (char)(0xc0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
	if (c < 0x10000)
		return o[0] = (char)(0xe0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
	return o[0] = (char)(0xf0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63)), o[3] = (char)(0x80 | (c & 63)), 4;
}

/* n bytes of a text, or as many as there's room for: none of its characters cut in two */
static inline void text_whole(char *out, size_t room, const char *s, size_t n)
{
	if (n >= room)
		for (n = room - 1; n && ((unsigned char)s[n] & 0xc0) == 0x80;)
			n--;
	memcpy(out, s, n), out[n] = 0;
}

static inline int hexval(int c)   /* (-1: it isn't a hexadecimal digit) */
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* %-escaped, as addresses have it: everything but letters, digits, -_.~/ and `also`. How long it is */
static inline size_t url_escape(const char *s, char *out, size_t n, const char *also)
{
	size_t o = 0;
	for (; *s && o + 4 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if (isalnum(c) || strchr("-_.~/", c) || strchr(also, c))
			out[o++] = (char)c;
		else
			o += (size_t)snprintf(out + o, n - o, "%%%02X", c);
	}
	if (n)
		out[o] = 0;
	return o;
}

/* and back, up to the first of `ends` (a %00 is none: it stays as it's written) */
static inline size_t url_unescape(const char *s, char *out, size_t n, const char *ends)
{
	size_t o = 0;
	for (; *s && !strchr(ends, *s) && o + 1 < n; s++) {
		int hi = *s == '%' ? hexval((unsigned char)s[1]) : -1, lo = hi < 0 ? -1 : hexval((unsigned char)s[2]);
		if (lo >= 0 && hi + lo)
			out[o++] = (char)(hi * 16 + lo), s += 2;
		else
			out[o++] = *s;
	}
	if (n)
		out[o] = 0;
	return o;
}

#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))   /* (an array's: how many are in it) */

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static inline const char *path_name(const char *path)   /* (its last part) */
{
	const char *b = strrchr(path, '/');
	return b ? b + 1 : path;
}

static inline const char *env_or(const char *name, const char *fallback)   /* (an environment variable that has something in it) */
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

/* realloc and strdup for what can't go on without: there's no memory, so that's the end */
static inline void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		abort();
	return p;
}

static inline char *xstrdup(const char *s)
{
	char *d = strdup(s ? s : "");
	if (!d) {
		perror("deskpad");
		exit(1);
	}
	return d;
}

#endif
