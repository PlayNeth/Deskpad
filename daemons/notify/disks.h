/* disks.c: which disks are watched for running out of space, and when that's said (lowdisk.c says it). Nothing here
 * waits for a disk, or knows of windows. */
#ifndef DESKPAD_NOTIFY_DISKS_H
#define DESKPAD_NOTIFY_DISKS_H

#include <limits.h>
#include <stdio.h>
#include <time.h>

#define DISKS_MAX 32

typedef struct { char dir[PATH_MAX], dev[256]; } Disk;   /* (where it's mounted; its device) */

/* the disks of the computer's own that are mounted and can be written to, from the mount table (/proc/self/mountinfo),
   each once; root: where /sys is ("" for the computer's) */
int disks_read(FILE *mountinfo, const char *root, Disk *out, int max);

enum { DISK_FINE, DISK_LOW, DISK_CRITICAL };

typedef struct {
	char dir[PATH_MAX];
	int said;      /* what it's been said to be */
	time_t when;   /* and when */
} DiskState;

/* it has `avail` bytes left of `total`: what's to be said of it now (DISK_FINE: nothing), and `s` as it is from here on */
int disk_step(DiskState *s, unsigned long long total, unsigned long long avail, time_t now);

/* what's been said, kept between sessions ("LEVEL WHEN FOLDER"); it's said again in one a day later. How many were read */
int disks_load(const char *path, DiskState *s, int max, time_t now);
void disks_save(const char *path, const DiskState *s, int n);

#endif
