/* Small things many of the programs need. */
#ifndef DESKPAD_UTIL_H
#define DESKPAD_UTIL_H

#include <stdarg.h>
#include <stdio.h>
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

#endif
