/* A memory module's SPD (the small chip on it that says what it is and which timings it's rated for), read into
 * something to show: DDR4 with its XMP 2.0 profiles, DDR5's own (JEDEC) profile. These are what the module is
 * rated for, not what the board runs it at. */
#ifndef DESKPAD_SPD_H
#define DESKPAD_SPD_H

#include <stddef.h>

/* a profile: a speed, its voltage, and the timings for it in clock cycles (0: the SPD doesn't give it) */
typedef struct {
	char name[16];   /* "JEDEC", "XMP 1" */
	int mts;         /* DDR4-3200: 3200 */
	int millivolts;
	int cl, trcd, trp, tras;
	int trc, trfc1, trfc2, trfc4, trrd_s, trrd_l, tfaw, twr, twtr_s, twtr_l, tccd_l, trtp;
} SpdProfile;

typedef struct {
	int ddr;                    /* 4 or 5 */
	char kind[16];              /* "UDIMM", "SO-DIMM"; empty when it's another */
	char maker[32], chips[32];  /* who made the module, and its memory chips (empty: not one of those known) */
	char part[32], serial[12];
	int year, week;             /* when it was made (0: not said) */
	unsigned long long bytes;   /* (0: not worked out) */
	int ranks;
	SpdProfile prof[3];
	int nprof;
} SpdInfo;

/* 1 when it's the SPD of a kind known here, and in one piece */
int spd_decode(const unsigned char *b, size_t n, SpdInfo *out);

#endif
