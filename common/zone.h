/* Another time zone's time, whatever the program's own is. It's read from the system's files (TZif, RFC 9636) here: with the
 * C library's own way, TZ set and put back round a localtime(), the program's clock, its threads and what it starts meanwhile
 * could get the wrong one; and a zone that's gone from the system would be UTC without a word. */
#ifndef DESKPAD_ZONE_H
#define DESKPAD_ZONE_H

#include <time.h>

typedef struct ZoneFile ZoneFile;

/* "Asia/Kolkata", from $TZDIR or /usr/share/zoneinfo. NULL: there's none of that name, or its file is broken */
ZoneFile *zone_open(const char *name);
ZoneFile *zone_read(const void *data, size_t n);   /* (from a file's bytes) */
void zone_free(ZoneFile *z);
/* how far it is from UTC at t, in seconds east; *dst (or NULL): whether it's its daylight saving time */
long zone_offset(const ZoneFile *z, time_t t, int *dst);
/* t as its clocks and calendars have it: 0 on success */
int zone_local(const ZoneFile *z, time_t t, struct tm *out);
/* the other way: when it is that time there (one that comes twice: the first; one that's skipped: as far past the skip) */
time_t zone_when(const ZoneFile *z, const struct tm *tm);

#endif
