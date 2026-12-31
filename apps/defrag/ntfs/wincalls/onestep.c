/* deskpad-udefrag: a change to an NTFS volume's own records, written so that there's never a moment when it's half there.
 * (Deskpad's own, as main.c is.)
 *
 * Where a file's pieces are is in its MFT record; when there are hundreds, in several, with a list of which. ntfs-3g's
 * library writes those one after another. The power cut in between, some say the old places and some the new: part of the
 * file is lost. So what the library writes is held here instead (its reads see it as written), and then put on the disk in
 * three goes, each written down (sync) before the next:
 *   1. what nobody points to yet: new records, new clusters, and the maps saying that they're taken
 *   2. the one record that changes and was in use: a disk writes it whole or not at all. Before it all is as it was, and
 *      after it all is as it's to be. ($MFTMirr's copy of it, for one that has one, goes with it)
 *   3. what nobody points to any more: old records, or what was in them, and the maps saying that they're free
 * When more than one record in use would have to change, there's no such order: nothing is written, and the file stays
 * where it is. Cut off after 1 or before 3 is done, some space is taken by nobody, no more. */
/* (ntfs-3g's headers ask what there is) */
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_TIME_H 1
#define HAVE_STDINT_H 1
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <ntfs-3g/attrib.h>
#include <ntfs-3g/device.h>
#include <ntfs-3g/inode.h>
#include <ntfs-3g/layout.h>
#include <ntfs-3g/mst.h>
#include <ntfs-3g/runlist.h>
#include <ntfs-3g/volume.h>

#include "onestep.h"

#define PIECE 512   /* (a disk's sector at its smallest) */

typedef struct { s64 at; unsigned char was[PIECE], is[PIECE]; } Piece;

static struct ntfs_device_operations *real, held_ops;
static Piece *held;
static int nheld, room, failed;
int onestep_mft_changed, onestep_stepped;
static struct { s64 lcn, count; } taken[64];   /* (a few at most) */
static int ntaken;

static Piece *piece_at(s64 at)
{
	/* (in the order of their places: the library writes few of them, but reads a lot) */
	int a = 0, b = nheld;
	while (a < b) {
		int m = (a + b) / 2;
		if (held[m].at < at)
			a = m + 1;
		else
			b = m;
	}
	return a < nheld && held[a].at == at ? &held[a] : NULL;
}

static Piece *piece_new(struct ntfs_device *dev, s64 at)
{
	if (nheld == room) {
		Piece *more = realloc(held, (size_t)(room * 2 + 64) * sizeof *held);
		if (!more)
			return NULL;
		held = more, room = room * 2 + 64;
	}
	int i = nheld;
	while (i > 0 && held[i - 1].at > at)
		i--;
	memmove(held + i + 1, held + i, (size_t)(nheld - i) * sizeof *held);
	held[i].at = at;
	if (real->pread(dev, held[i].was, PIECE, at) != PIECE) {
		memmove(held + i, held + i + 1, (size_t)(nheld - i) * sizeof *held);
		return NULL;
	}
	memcpy(held[i].is, held[i].was, PIECE);
	nheld++;
	return &held[i];
}

static s64 hold_pwrite(struct ntfs_device *dev, const void *buf, s64 n, s64 at)
{
	const unsigned char *b = buf;
	for (s64 done = 0; done < n;) {
		s64 start = (at + done) / PIECE * PIECE, off = at + done - start, k = PIECE - off;
		if (k > n - done)
			k = n - done;
		Piece *p = piece_at(start);
		if (!p && !(p = piece_new(dev, start))) {
			failed = 1, errno = EIO;
			return -1;
		}
		memcpy(p->is + off, b + done, (size_t)k);
		done += k;
	}
	return n;
}

static s64 hold_pread(struct ntfs_device *dev, void *buf, s64 n, s64 at)
{
	s64 got = real->pread(dev, buf, n, at);
	for (int i = 0; got > 0 && i < nheld; i++) {
		s64 a = held[i].at > at ? held[i].at : at, b = held[i].at + PIECE < at + got ? held[i].at + PIECE : at + got;
		if (a < b)
			memcpy((char *)buf + (a - at), held[i].is + (a - held[i].at), (size_t)(b - a));
	}
	return got;
}

/* (the library keeps to pread and pwrite once a volume's open; anything else would go past what's held) */
static s64 hold_write(struct ntfs_device *dev, const void *buf, s64 n)
{
	(void)dev, (void)buf, (void)n;
	failed = 1, errno = EIO;
	return -1;
}

static s64 hold_read(struct ntfs_device *dev, void *buf, s64 n)
{
	(void)dev, (void)buf, (void)n;
	failed = 1, errno = EIO;
	return -1;
}

static int hold_sync(struct ntfs_device *dev)
{
	(void)dev;
	return 0;
}

void onestep_begin(ntfs_volume *vol)
{
	real = vol->dev->d_ops, held_ops = *real;
	held_ops.pread = hold_pread, held_ops.pwrite = hold_pwrite, held_ops.sync = hold_sync;
	held_ops.read = hold_read, held_ops.write = hold_write;
	vol->dev->d_ops = &held_ops;
	nheld = failed = 0;
}

/* where a place on the disk is in an attribute of the volume's: from its start, or -1 */
static s64 inside(ntfs_volume *vol, const ntfs_attr *na, s64 at)
{
	s64 lcn = at >> vol->cluster_size_bits;
	for (const runlist_element *r = na ? na->rl : NULL; r && r->length; r++)
		if (r->lcn >= 0 && lcn >= r->lcn && lcn < r->lcn + r->length)
			return ((r->vcn + lcn - r->lcn) << vol->cluster_size_bits) + (at & (vol->cluster_size - 1));
	return -1;
}

/* whether a record of a file's, not its first, only lost something: all that it has now it had before */
static int only_less(const unsigned char *a, const unsigned char *b, int size)
{
	unsigned char *x = malloc((size_t)size * 2), *y = x + size;
	if (!x)
		return 0;
	memcpy(x, a, (size_t)size), memcpy(y, b, (size_t)size);
	const MFT_RECORD *was = (const void *)x, *is = (const void *)y;
	int less = !ntfs_mst_post_read_fixup((NTFS_RECORD *)x, (u32)size) && !ntfs_mst_post_read_fixup((NTFS_RECORD *)y, (u32)size) &&
	           was->base_mft_record && was->base_mft_record == is->base_mft_record && was->sequence_number == is->sequence_number;
	/* (what they have is in the same order in both) */
	u32 i = le16_to_cpu(was->attrs_offset), k = le16_to_cpu(is->attrs_offset), used = le32_to_cpu(was->bytes_in_use);
	while (less && k + 8 <= (u32)size) {
		const ATTR_RECORD *n = (const void *)(y + k);
		if (n->type == AT_END)
			break;
		u32 len = le32_to_cpu(n->length);
		int found = 0;
		while (len >= 24 && k + len <= (u32)size && !found && i + 24 <= used) {
			const ATTR_RECORD *o = (const void *)(x + i);
			u32 l = le32_to_cpu(o->length);
			if (o->type == AT_END || l < 24 || i + l > used)
				break;
			found = l == len && !memcmp(o, n, len);
			i += l;
		}
		less = found, k += len;
	}
	free(x);
	return less;
}

static int in_use(const unsigned char *rec)
{
	const MFT_RECORD *m = (const void *)rec;
	return ntfs_is_file_record(m->magic) && m->flags & MFT_RECORD_IN_USE;
}

/* the same but for the number that every writing of a record gives it, which is all over it */
static int same_record(const unsigned char *a, const unsigned char *b, int size)
{
	unsigned char *x = malloc((size_t)size * 2), *y = x + size;
	if (!x)
		return 0;
	memcpy(x, a, (size_t)size), memcpy(y, b, (size_t)size);
	int same = !ntfs_mst_post_read_fixup((NTFS_RECORD *)x, (u32)size) && !ntfs_mst_post_read_fixup((NTFS_RECORD *)y, (u32)size) &&
	           ((NTFS_RECORD *)x)->usa_ofs == ((NTFS_RECORD *)y)->usa_ofs;
	if (same) {
		int o = le16_to_cpu(((NTFS_RECORD *)x)->usa_ofs), n = 2 * le16_to_cpu(((NTFS_RECORD *)x)->usa_count);
		memset(x + o, 0, (size_t)n), memset(y + o, 0, (size_t)n);
		same = !memcmp(x, y, (size_t)size);
	}
	free(x);
	return same;
}

/* whether a cluster is free, as the disk has it now */
static int is_free(ntfs_volume *vol, s64 lcn)
{
	unsigned char b;
	return ntfs_attr_pread(vol->lcnbmp_na, lcn >> 3, 1, &b) == 1 && !(b >> (lcn & 7) & 1);
}

enum { BEFORE = 1, STEP = 2, AFTER = 4 };

/* the pieces of one go on the disk: those side by side in one writing, as a record's must be */
static int put(ntfs_volume *vol, const unsigned char *when, int go)
{
	static unsigned char b[128 * PIECE];
	for (int i = 0; i < nheld;) {
		int n = 0;
		while (i + n < nheld && n < 128 && when[i + n] & go && held[i + n].at == held[i].at + n * PIECE) {
			memcpy(b + n * PIECE, held[i + n].is, PIECE);
			if (go == BEFORE && when[i + n] & AFTER)   /* (a map with some taken and some let go) */
				for (int k = 0; k < PIECE; k++)
					b[n * PIECE + k] |= held[i + n].was[k];
			n++;
		}
		if (n && real->pwrite(vol->dev, b, (s64)n * PIECE, held[i].at) != (s64)n * PIECE)
			return 0;
		i += n ? n : 1;
	}
	return 1;
}

/* the clusters that are taken now and weren't, in a piece of the volume's map */
static void note_taken(ntfs_volume *vol, const Piece *p)
{
	s64 first = inside(vol, vol->lcnbmp_na, p->at) * 8;
	for (int k = 0; first >= 0 && k < PIECE * 8; k++) {
		if (!((p->is[k >> 3] & ~p->was[k >> 3]) >> (k & 7) & 1))
			continue;
		if (ntaken && taken[ntaken - 1].lcn + taken[ntaken - 1].count == first + k)
			taken[ntaken - 1].count++;
		else if (ntaken < (int)(sizeof taken / sizeof *taken))
			taken[ntaken].lcn = first + k, taken[ntaken++].count = 1;
	}
}

int onestep_taken(long long *lcn, long long *count)
{
	if (!ntaken)
		return 0;
	*lcn = taken[--ntaken].lcn, *count = taken[ntaken].count;
	return 1;
}

int onestep_end(ntfs_volume *vol, int undo)
{
	vol->dev->d_ops = real;
	onestep_mft_changed = onestep_stepped = 0;
	for (int i = 0; i < nheld; i++) {
		s64 o = inside(vol, vol->mft_na, held[i].at);
		if (o >= 0 && o < vol->mft_record_size && memcmp(held[i].was, held[i].is, PIECE))
			onestep_mft_changed = 1;
	}
	if (failed || undo)
		return failed ? -1 : 0;
	int rs = (int)vol->mft_record_size, per = rs / PIECE, steps = 0, ok = 1;
	s64 stepped = -1;   /* (which record) */
	/* a record of the MFT whole, though only a part of it is another */
	for (int i = 0; i < nheld; i++) {
		s64 o = inside(vol, vol->mft_na, held[i].at), start = held[i].at - (o < 0 ? 0 : o % rs);
		for (int k = 0; o >= 0 && k < per; k++) {
			s64 at = start + k * PIECE;
			if (inside(vol, vol->mft_na, at) != o - o % rs + k * PIECE)   /* (in two places: clusters of 512, no other) */
				return 0;
			if (!piece_at(at) && !piece_new(vol->dev, at))
				return -1;
		}
	}
	unsigned char *when = calloc((size_t)nheld + 1, 1), *was = malloc((size_t)rs), *is = malloc((size_t)rs);
	if (!when || !was || !is)
		ok = 0;
	for (int i = 0; ok && i < nheld; i++) {
		Piece *p = &held[i];
		if (inside(vol, vol->mft_na, p->at) >= 0) {
			for (int k = 0; k < per; k++)
				memcpy(was + k * PIECE, p[k].was, PIECE), memcpy(is + k * PIECE, p[k].is, PIECE);
			int w = same_record(was, is, rs) ? 0 : !in_use(was) ? BEFORE : !in_use(is) || only_less(was, is, rs) ? AFTER : STEP;
			if (w == STEP)
				steps++, stepped = inside(vol, vol->mft_na, p->at) / rs;
			memset(when + i, w, (size_t)per);
			i += per - 1;
		} else if (!memcmp(p->was, p->is, PIECE))
			continue;
		else if (inside(vol, vol->lcnbmp_na, p->at) >= 0 || inside(vol, vol->mftbmp_na, p->at) >= 0) {
			for (int k = 0; k < PIECE; k++)
				when[i] |= (p->is[k] & ~p->was[k] ? BEFORE : 0) | (p->was[k] & ~p->is[k] ? AFTER : 0);
		} else if (inside(vol, vol->mftmirr_na, p->at) >= 0)
			when[i] = STEP;   /* (the same as its record. Cut off between the two, it's $MFTMirr that's mended) */
		else if (is_free(vol, p->at >> vol->cluster_size_bits))
			when[i] = BEFORE;
		else
			when[i] = STEP, steps += 2;   /* (a list of records on its own, a folder's index: longer than one writing) */
	}
	/* ($MFTMirr's copy only with its record: one that was written again as it was isn't written, and nor is its copy) */
	for (int i = 0; ok && i < nheld; i++) {
		s64 o = inside(vol, vol->mftmirr_na, held[i].at);
		if (o >= 0 && o / rs != stepped)
			when[i] = 0;
	}
	if (!ok || steps > 1) {
		free(when), free(was), free(is);
		return ok ? 0 : -1;
	}
	for (int i = 0; i < nheld; i++)
		if (when[i] & BEFORE)
			note_taken(vol, &held[i]);
	for (int go = BEFORE; ok && go <= AFTER; go *= 2) {
		onestep_stepped |= go == STEP && steps;
		ok = put(vol, when, go) && (go == AFTER || !ntfs_device_sync(vol->dev));
	}
	free(when), free(was), free(is);
	return ok ? 1 : -1;
}
