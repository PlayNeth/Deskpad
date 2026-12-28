#include "zone.h"
#include "isoweek.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MOST (256 * 1024)   /* (a file's bytes: the longest there are have about 4000) */

typedef struct {
	int kind;            /* 'M': month, week, day; 'J': a day counted from 1, 29 February never; 0: from 0, with it */
	int month, week, day;
	long at;             /* (seconds after midnight, by the clock before it changes: from -167 to 167 hours) */
} Change;

struct ZoneFile {
	int nchanges, ntypes;
	int64_t *when;       /* its changes, in order, and the type each begins */
	unsigned char *to;
	struct { long off; int dst; } types[256];
	/* what goes on after the last one ("EST5EDT,M3.2.0,M11.1.0") */
	int has_rule, has_dst;
	long std_off, dst_off;
	Change start, end;
};

/* ---------- the rule at the file's end ---------- */

/* a number of at most `digits` digits, no more than most: where it ends (NULL: none there) */
static const char *number(const char *p, int digits, int most, int *out)
{
	int v = 0, n = 0;
	for (; n < digits && *p >= '0' && *p <= '9'; n++)
		v = v * 10 + *p++ - '0';
	*out = v;
	return n && v <= most ? p : NULL;
}

static const char *zone_word(const char *p)   /* ("EST", "<+0530>") */
{
	const char *s = p;
	if (*p == '<') {
		while (*++p && *p != '>')
			;
		return *p && p > s + 1 ? p + 1 : NULL;
	}
	while (isalpha((unsigned char)*p))
		p++;
	return p - s >= 3 ? p : NULL;
}

static const char *hours(const char *p, long *out)   /* ("5", "-3:30", "+167:59:59") */
{
	int sign = *p == '-' ? -1 : 1, h, m = 0, s = 0;
	if (*p == '-' || *p == '+')
		p++;
	p = number(p, 3, 167, &h);
	if (p && *p == ':' && (p = number(p + 1, 2, 59, &m)) && *p == ':')
		p = number(p + 1, 2, 59, &s);
	*out = sign * (h * 3600L + m * 60 + s);
	return p;
}

static const char *change_read(const char *p, Change *c)
{
	*c = (Change){.at = 7200};
	if (*p == 'M') {
		c->kind = 'M';
		if (!(p = number(p + 1, 2, 12, &c->month)) || *p != '.' || !(p = number(p + 1, 1, 5, &c->week)) || *p != '.' ||
		    !(p = number(p + 1, 1, 6, &c->day)) || !c->month || !c->week)
			return NULL;
	} else {
		if (*p == 'J')
			c->kind = 'J', p++;
		if (!(p = number(p, 3, 365, &c->day)) || (c->kind == 'J' && !c->day))
			return NULL;
	}
	return *p == '/' ? hours(p + 1, &c->at) : p;
}

static int rule_read(ZoneFile *z, const char *p)
{
	long west;
	if (!(p = zone_word(p)) || !(p = hours(p, &west)))
		return -1;
	z->std_off = -west;
	if (!*p)
		return 0;
	if (!(p = zone_word(p)))
		return -1;
	z->dst_off = z->std_off + 3600;
	if (*p && *p != ',') {
		if (!(p = hours(p, &west)))
			return -1;
		z->dst_off = -west;
	}
	if (!*p)
		p = ",M3.2.0,M11.1.0";   /* (none said: the United States', as the C library has it) */
	if (*p != ',' || !(p = change_read(p + 1, &z->start)) || *p != ',' || !(p = change_read(p + 1, &z->end)) || *p)
		return -1;
	z->has_dst = 1;
	return 0;
}

/* that change in year y: seconds since 1970, by the clock as it was before it */
static int64_t change_at(const Change *c, int y)
{
	static const int before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
	int leap = (y % 4 == 0 && y % 100) || y % 400 == 0;
	long epoch = day_number(1970, 1, 1), d;
	if (c->kind == 'M') {
		int m = c->month, len = m == 12 ? 31 : before[m] - before[m - 1] + (m == 2 && leap);
		long first = day_number(y, m, 1);
		int wday = (int)((first - epoch + 4) % 7);   /* (1970 began on a Thursday; years before it aren't asked for) */
		int day = (c->day - (wday + 7) % 7 + 7) % 7 + 7 * (c->week - 1);
		while (day >= len)
			day -= 7;   /* (the fifth: the last there is) */
		d = first + day;
	} else
		d = day_number(y, 1, 1) + (c->kind == 'J' ? c->day - 1 + (leap && c->day >= 60) : c->day);
	return (int64_t)(d - epoch) * 86400 + c->at;
}

static long rule_offset(const ZoneFile *z, int64_t t, int *dst)
{
	*dst = 0;
	time_t tt = (time_t)t;
	struct tm tm;
	if (!z->has_dst || !gmtime_r(&tt, &tm) || tm.tm_year < 71 || tm.tm_year > 9999)
		return z->std_off;
	/* the last change before t, the year before's and the year after's looked at too: it may be on New Year's Eve, and in
	   the south summer goes from one year into the next. (Both at once, summer that never ends: it's still summer) */
	int64_t last = INT64_MIN;
	for (int y = tm.tm_year + 1899; y <= tm.tm_year + 1901; y++) {
		int64_t s = change_at(&z->start, y) - z->std_off, e = change_at(&z->end, y) - z->dst_off;
		if (e <= t && e > last)
			last = e, *dst = 0;
		if (s <= t && s >= last)
			last = s, *dst = 1;
	}
	return *dst ? z->dst_off : z->std_off;
}

/* ---------- the file ---------- */

static int64_t big(const unsigned char *p, int bytes)   /* (big-endian, with a sign) */
{
	uint64_t v = p[0] & 0x80 ? UINT64_MAX : 0;
	for (int i = 0; i < bytes; i++)
		v = v << 8 | p[i];
	return (int64_t)v;
}

ZoneFile *zone_read(const void *data, size_t n)
{
	const unsigned char *p = data, *end = p + n;
	size_t c[6];   /* (what a part has: UT flags, standard flags, leap seconds, changes, types, letters) */
	if (n > MOST)
		return NULL;
	int version = 0, wide = 4;
	for (int part = 0; ; part++) {   /* (two parts since version 2: the first, in 32 bits, is stepped over) */
		if (end - p < 44 || memcmp(p, "TZif", 4))
			return NULL;
		if (!part)
			version = p[4];
		for (int i = 0; i < 6; i++) {
			int64_t v = big(p + 20 + 4 * i, 4);
			if (v < 0 || v > MOST)
				return NULL;
			c[i] = (size_t)v;
		}
		p += 44;
		wide = part ? 8 : 4;
		size_t size = c[3] * (size_t)(wide + 1) + c[4] * 6 + c[5] + c[2] * (size_t)(wide + 4) + c[1] + c[0];
		if ((size_t)(end - p) < size)
			return NULL;
		if (part || version < '2')
			break;
		p += size;
	}
	if (!c[4] || c[4] > 256)
		return NULL;
	ZoneFile *z = calloc(1, sizeof *z);
	if (!z)
		return NULL;
	z->nchanges = (int)c[3], z->ntypes = (int)c[4];
	z->when = calloc(c[3] + 1, sizeof *z->when);
	z->to = calloc(c[3] + 1, 1);
	int ok = z->when && z->to;
	for (int i = 0; ok && i < z->nchanges; i++) {
		z->when[i] = big(p + i * wide, wide), z->to[i] = p[c[3] * (size_t)wide + (size_t)i];
		ok = z->to[i] < z->ntypes && (!i || z->when[i] > z->when[i - 1]);
	}
	p += c[3] * (size_t)(wide + 1);
	for (int i = 0; ok && i < z->ntypes; i++, p += 6) {
		z->types[i].off = (long)big(p, 4), z->types[i].dst = p[4] != 0;
		ok = labs(z->types[i].off) < 26 * 3600;   /* (as the standard has it) */
	}
	if (ok && version >= '2') {
		p += c[5] + c[2] * (size_t)(wide + 4) + c[1] + c[0];
		char rule[128];
		const unsigned char *nl = p < end && *p == '\n' ? memchr(p + 1, '\n', (size_t)(end - p - 1)) : NULL;
		ok = nl && (size_t)(nl - p) <= sizeof rule;
		if (ok && nl > p + 1) {
			memcpy(rule, p + 1, (size_t)(nl - p - 1)), rule[nl - p - 1] = 0;
			ok = rule_read(z, rule) == 0;
			z->has_rule = 1;
		}
	}
	if (!ok) {
		zone_free(z);
		return NULL;
	}
	return z;
}

ZoneFile *zone_open(const char *name)
{
	if (!*name || *name == '/' || strstr(name, "..") || name[strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+-./")])
		return NULL;
	const char *dir = getenv("TZDIR");
	char path[512];
	if ((size_t)snprintf(path, sizeof path, "%s/%s", dir && *dir ? dir : "/usr/share/zoneinfo", name) >= sizeof path)
		return NULL;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	struct stat st;
	ZoneFile *z = NULL;
	if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= MOST) {
		unsigned char *buf = malloc((size_t)st.st_size);
		size_t n = 0;
		ssize_t got;
		while (buf && n < (size_t)st.st_size && (got = read(fd, buf + n, (size_t)st.st_size - n)) > 0)
			n += (size_t)got;
		if (buf)
			z = zone_read(buf, n);
		free(buf);
	}
	if (fd >= 0)
		close(fd);
	return z;
}

void zone_free(ZoneFile *z)
{
	if (!z)
		return;
	free(z->when), free(z->to);
	free(z);
}

/* ---------- its time ---------- */

long zone_offset(const ZoneFile *z, time_t t, int *dst)
{
	int none, type = 0, a = 0, b = z->nchanges;   /* (before its first change: the first type) */
	if (!dst)
		dst = &none;
	if (z->has_rule && (!b || t >= z->when[b - 1]))
		return rule_offset(z, t, dst);
	while (a < b) {   /* (the first change after t) */
		int m = (a + b) / 2;
		if (z->when[m] <= t)
			a = m + 1;
		else
			b = m;
	}
	if (a)
		type = z->to[a - 1];
	*dst = z->types[type].dst;
	return z->types[type].off;
}

int zone_local(const ZoneFile *z, time_t t, struct tm *out)
{
	int dst;
	long off = zone_offset(z, t, &dst);
	time_t there = t + off;
	if (!gmtime_r(&there, out))
		return -1;
	out->tm_isdst = dst;
	out->tm_gmtoff = off;
	return 0;
}

time_t zone_when(const ZoneFile *z, const struct tm *tm)
{
	struct tm u = *tm;
	time_t as_utc = timegm(&u);
	/* (its offset a day before and a day after: the time's by one of them, unless it's skipped) */
	long a = zone_offset(z, as_utc - 86400, NULL), b = zone_offset(z, as_utc + 86400, NULL);
	return zone_offset(z, as_utc - a, NULL) == a ? as_utc - a : zone_offset(z, as_utc - b, NULL) == b ? as_utc - b : as_utc - a;
}
