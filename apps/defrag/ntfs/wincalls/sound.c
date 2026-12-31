/* Whether a volume holds together, looked at before UltraDefrag is let near it, for reading only: every record of the MFT in
 * use can be read and what's in it stays inside it, each file's clusters are inside the volume and are no other file's,
 * and the map of what's used ($Bitmap) has them all. UltraDefrag and ntfs-3g go by that map alone for where there's room:
 * where it's wrong, a file would be put on top of another. (What the map has as used and is nobody's does no harm) */
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_TIME_H 1
#define HAVE_STDINT_H 1
#include <stdarg.h>
#include <stdlib.h>

#include <ntfs-3g/attrib.h>
#include <ntfs-3g/inode.h>
#include <ntfs-3g/layout.h>
#include <ntfs-3g/mst.h>
#include <ntfs-3g/runlist.h>
#include <ntfs-3g/volume.h>

#include "sound.h"

/* whether a file's list has a record of its (one that it hasn't was left by something cut off: what's in it isn't anyone's) */
static int listed(ntfs_volume *v, MFT_REF file, MFT_REF record)
{
	ntfs_inode *ni = ntfs_inode_open(v, file);
	int has = 0;
	for (u32 at = 0; ni && NInoAttrList(ni) && !has && at + offsetof(ATTR_LIST_ENTRY, name) <= ni->attr_list_size;) {
		const ATTR_LIST_ENTRY *e = (const void *)(ni->attr_list + at);
		has = MREF_LE(e->mft_reference) == record;
		if (!e->length)
			break;
		at += le16_to_cpu(e->length);
	}
	if (ni)
		ntfs_inode_close(ni);
	return has;
}

/* n clusters taken, when they're inside the volume and nobody has them yet */
static int take(unsigned char *used, s64 clusters, s64 at, s64 n)
{
	if (at >= clusters || n > clusters - at)
		return 0;
	for (; n; at++, n--) {
		if (used[at >> 3] >> (at & 7) & 1)
			return 0;
		used[at >> 3] |= (unsigned char)(1 << (at & 7));
	}
	return 1;
}

/* an attribute's own offsets, and its clusters */
static int attribute(ntfs_volume *v, const ATTR_RECORD *a, unsigned char *used)
{
	u32 length = le32_to_cpu(a->length);
	if (a->name_length && (le16_to_cpu(a->name_offset) & 1 || le16_to_cpu(a->name_offset) + 2u * a->name_length > length))
		return 0;
	if (!a->non_resident)
		return le16_to_cpu(a->value_offset) <= length && le32_to_cpu(a->value_length) <= length - le16_to_cpu(a->value_offset);
	if (length < offsetof(ATTR_RECORD, compressed_size) || le16_to_cpu(a->mapping_pairs_offset) >= length)
		return 0;
	runlist_element *rl = ntfs_mapping_pairs_decompress(v, a, NULL);
	int good = rl != NULL;
	for (runlist_element *r = rl; good && r->length; r++)
		good = r->lcn < 0 || take(used, v->nr_clusters, r->lcn, r->length);
	free(rl);
	return good;
}

static int record(ntfs_volume *v, MFT_RECORD *m, s64 number, unsigned char *used)
{
	if (!ntfs_is_file_record(m->magic) && !ntfs_is_baad_record(m->magic))
		return 1;   /* (never used) */
	if (!(m->flags & MFT_RECORD_IN_USE))
		return 1;
	if (ntfs_is_baad_record(m->magic) || ntfs_mst_post_read_fixup((NTFS_RECORD *)m, v->mft_record_size))
		return 0;
	u32 at = le16_to_cpu(m->attrs_offset), end = le32_to_cpu(m->bytes_in_use);
	if (end > v->mft_record_size)
		return 0;
	if (m->base_mft_record && !listed(v, MREF(le64_to_cpu(m->base_mft_record)), (MFT_REF)number))
		return 1;
	for (;;) {
		const ATTR_RECORD *a = (const void *)((const char *)m + at);
		if (at & 7 || at + 4 > end)
			return 0;
		if (a->type == AT_END)
			return 1;
		if (at + offsetof(ATTR_RECORD, resident_end) > end || le32_to_cpu(a->length) < offsetof(ATTR_RECORD, resident_end) ||
		    le32_to_cpu(a->length) > end - at || !attribute(v, a, used))
			return 0;
		at += le32_to_cpu(a->length);
	}
}

int volume_sound(void *h, int (*stopped)(void *))
{
	enum { CHUNK = 1 << 18 };
	ntfs_volume *v = h;
	s64 bytes = (v->nr_clusters + 7) / 8, size = v->mft_na->initialized_size, rs = v->mft_record_size;
	unsigned char *used = calloc(1, (size_t)bytes);
	char *b = malloc(CHUNK);   /* (a whole number of records, and more than the largest) */
	int r = used && b ? 1 : -1;
	for (s64 at = 0; r > 0 && at + rs <= size;) {
		s64 n = size - at < CHUNK ? size - at : CHUNK;
		n -= n % rs;
		if (ntfs_attr_pread(v->mft_na, at, n, b) != n)
			r = 0;
		for (s64 k = 0; r > 0 && k < n; k += rs)
			r = record(v, (MFT_RECORD *)(b + k), (at + k) / rs, used);
		at += n;
		if (r > 0 && stopped(NULL))
			r = -2;
	}
	for (s64 at = 0; r > 0 && at < bytes;) {
		s64 n = bytes - at < CHUNK ? bytes - at : CHUNK;
		if (ntfs_attr_pread(v->lcnbmp_na, at, n, b) != n)
			r = 0;
		for (s64 k = 0; r > 0 && k < n; k++)
			if (used[at + k] & ~(unsigned char)b[k])
				r = 0;
		at += n;
	}
	free(used), free(b);
	return r;
}
