/* Text (or any bytes) gathered from pieces. It begins as {0}; p is NULL till there's something, with a 0 after it then.
 * free(p) when it's done with. */
#ifndef DESKPAD_BUF_H
#define DESKPAD_BUF_H

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *p; size_t n, cap; } Buf;

static inline void buf_room(Buf *b, size_t n)   /* (for n more) */
{
	if (n < b->cap - b->n)   /* (there's always room left for the 0) */
		return;
	if (n > (size_t)-1 / 4 - b->n || !(b->p = realloc(b->p, b->cap = (b->n + n + 64) * 2)))
		abort();
}

static inline void buf_add(Buf *b, const void *s, size_t n)
{
	buf_room(b, n);
	if (n)
		memcpy(b->p + b->n, s, n);
	b->n += n, b->p[b->n] = 0;
}

static inline void buf_put(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }

__attribute__((format(printf, 2, 3), unused)) static void buf_putf(Buf *b, const char *fmt, ...)
{
	va_list a;
	buf_room(b, 128);
	va_start(a, fmt);
	int n = vsnprintf(b->p + b->n, b->cap - b->n, fmt, a);
	va_end(a);
	if (n > 0 && (size_t)n >= b->cap - b->n) {   /* (longer than was thought) */
		buf_room(b, (size_t)n);
		va_start(a, fmt);
		n = vsnprintf(b->p + b->n, b->cap - b->n, fmt, a);
		va_end(a);
	}
	b->n += n > 0 ? (size_t)n : 0, b->p[b->n] = 0;
}

static inline const char *buf_str(const Buf *b) { return b->p ? b->p : ""; }

#endif
