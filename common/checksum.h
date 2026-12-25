/* A file's checksums: MD5, SHA-1 and SHA-256, a piece at a time; and one that was written down somewhere, read. */
#ifndef DESKPAD_CHECKSUM_H
#define DESKPAD_CHECKSUM_H

#include <stddef.h>
#include <stdint.h>

enum { SUM_MD5, SUM_SHA1, SUM_SHA256, NSUMS };
#define SUM_HEX 65   /* (the longest, and its 0) */

typedef struct {
	int kind;
	uint32_t h[8];
	uint64_t len;
	uint8_t rest[64];    /* (what's come of the next block) */
} Sum;

extern const char *const sum_names[NSUMS];

void sum_start(Sum *s, int kind);
void sum_add(Sum *s, const void *data, size_t n);
void sum_end(Sum *s, char *hex);   /* (SUM_HEX; small letters) */

/* a checksum as it's found on a page or in a file: in either case, with spaces in it or about it, "sha256:" before it, a
   file's name after it (sha256sum's lines) or before it (BSD's): into hex, and which it is by its length; -1: none of these */
int sum_read(const char *text, char *hex);

#endif
