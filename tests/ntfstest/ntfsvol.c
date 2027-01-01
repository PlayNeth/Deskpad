/* ntfsvol: NTFS volumes for the test, through ntfs-3g's own library: no mounting, so no root.
 *
 *   ntfsvol fill IMAGE SEED FREE     files of every kind put on it, till FREE percent is left: plain, compressed and
 *                                    sparse ones, with streams, hard and symbolic links, long names and others' letters,
 *                                    deep and very full folders, and files in so many pieces that their map takes more
 *                                    records than one
 *   ntfsvol late IMAGE SEED          a new volume with files in pieces near the MFT's end, and free records before them
 *   ntfsvol crowd IMAGE              a folder so full that the map of its own blocks has clusters too
 *   ntfsvol scatter IMAGE            the MFT itself in many pieces
 *   ntfsvol hole IMAGE CLUSTERS      a file, "/holey": something, a hole that long, and something again
 *   ntfsvol stuff IMAGE              a file with all the free space there is
 *   ntfsvol pieces IMAGE PATH        in how many pieces a file is, and where the last one starts
 *   ntfsvol list IMAGE               a line for every attribute of every file: whose, its name, size and checksum
 *   ntfsvol mark IMAGE dirty|asleep|crossed  as Windows leaves it when it has errors, or hibernates; and with clusters
 *                                    that a file has marked free, which nothing says
 *   ntfsvol check IMAGE              whether it holds together, as chkdsk looks at it: every record of the MFT in use can be
 *                                    read, its attributes' clusters are inside the volume, each cluster is in one place
 *                                    only, and the map of what's used ($Bitmap) says the same; the first records are the
 *                                    same in $MFTMirr; and the boot sector's word for where the MFT is, and its copy at
 *                                    the end. Prints problems only (the first few of a kind) */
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
#include <ntfs-3g/bitmap.h>
#include <ntfs-3g/dir.h>
#include <ntfs-3g/index.h>
#include <ntfs-3g/inode.h>
#include <ntfs-3g/layout.h>
#include <ntfs-3g/mft.h>
#include <ntfs-3g/misc.h>
#include <ntfs-3g/mst.h>
#include <ntfs-3g/security.h>
#include <ntfs-3g/unistr.h>
#include <ntfs-3g/volume.h>

static _Noreturn void die(const char *what)
{
	printf("ntfsvol: %s: %s\n", what, strerror(errno));
	exit(1);
}

/* ----- check ----- */

static int problems, told[8];

#define SAY(kind, ...) do { problems++; if (told[kind]++ < 5) printf(__VA_ARGS__), putchar('\n'); } while (0)

/* whether a record is among those that a file's list has */
static int listed(ntfs_volume *v, MFT_REF base, MFT_REF ref)
{
	ntfs_inode *ni = ntfs_inode_open(v, base);
	int has = 0;
	for (u32 at = 0; ni && NInoAttrList(ni) && at + sizeof(ATTR_LIST_ENTRY) <= ni->attr_list_size;) {
		const ATTR_LIST_ENTRY *e = (const void *)(ni->attr_list + at);
		has |= MREF_LE(e->mft_reference) == ref;
		if (!e->length)
			break;
		at += le16_to_cpu(e->length);
	}
	if (ni)
		ntfs_inode_close(ni);
	return has;
}

static int check(ntfs_volume *v)
{
	long long clusters = v->nr_clusters, records = v->mft_na->initialized_size >> v->mft_record_size_bits;
	unsigned *owner = calloc((size_t)clusters, sizeof *owner);   /* (the record that has it, + 1) */
	unsigned char *map = calloc(1, (size_t)(clusters + 7) / 8 + 8);
	MFT_RECORD *rec = malloc(v->mft_record_size);
	if (!owner || !map || !rec)
		return puts("no memory"), 1;
	long long lone = 0;
	for (long long i = 0; i < records; i++) {
		if (ntfs_attr_pread(v->mft_na, i << v->mft_record_size_bits, v->mft_record_size, rec) != (s64)v->mft_record_size) {
			SAY(0, "MFT record %lld can't be read", i);
			continue;
		}
		if (!ntfs_is_file_record(rec->magic) || !(rec->flags & MFT_RECORD_IN_USE)) {
			if (ntfs_is_baad_record(rec->magic))
				SAY(0, "MFT record %lld is marked bad", i);
			continue;
		}
		if (ntfs_mst_post_read_fixup((NTFS_RECORD *)rec, v->mft_record_size)) {
			SAY(0, "MFT record %lld was half written", i);
			continue;
		}
		if (rec->base_mft_record && !listed(v, MREF(le64_to_cpu(rec->base_mft_record)), (MFT_REF)i)) {
			lone++;   /* (what it has isn't any file's either) */
			continue;
		}
		char *end = (char *)rec + le32_to_cpu(rec->bytes_in_use);
		for (ATTR_RECORD *a = (ATTR_RECORD *)((char *)rec + le16_to_cpu(rec->attrs_offset)); (char *)a + 8 <= end && a->type != AT_END;
		     a = (ATTR_RECORD *)((char *)a + le32_to_cpu(a->length))) {
			if (!a->length || (char *)a + le32_to_cpu(a->length) > end) {
				SAY(1, "MFT record %lld: an attribute goes past its end", i);
				break;
			}
			if (!a->non_resident)
				continue;
			runlist_element *rl = ntfs_mapping_pairs_decompress(v, a, NULL);
			if (!rl) {
				SAY(1, "MFT record %lld: attribute %x's runs can't be read", i, le32_to_cpu(a->type));
				continue;
			}
			long long next = sle64_to_cpu(a->lowest_vcn), last = sle64_to_cpu(a->highest_vcn);
			for (runlist_element *r = rl; r->length; r++) {
				if (r->lcn == LCN_RL_NOT_MAPPED)   /* (what's in the records before and after this one) */
					continue;
				if (r->vcn != next)
					SAY(1, "MFT record %lld: attribute %x: a run at %lld, not %lld", i, le32_to_cpu(a->type), (long long)r->vcn, next);
				next = r->vcn + r->length;
				/* ($BadClus' whole volume is a hole, and so are what's sparse and compressed) */
				for (long long c = r->lcn; r->lcn >= 0 && c < r->lcn + r->length; c++) {
					if (c >= clusters)
						SAY(2, "MFT record %lld: cluster %lld is past the volume's end", i, c);
					else if (owner[c])
						SAY(3, "cluster %lld is in record %u and in %lld", c, owner[c] - 1, i);
					else
						owner[c] = (unsigned)i + 1;
				}
			}
			if (last >= 0 && next != last + 1 && !(last == -1))
				SAY(1, "MFT record %lld: attribute %x ends at %lld, not %lld", i, le32_to_cpu(a->type), next - 1, last);
			free(rl);
		}
	}
	if (ntfs_attr_pread(v->lcnbmp_na, 0, (clusters + 7) / 8, map) != (clusters + 7) / 8)
		SAY(4, "the map of what's used can't be read");
	long long lost = 0;
	for (long long c = 0; c < clusters; c++) {
		int says = map[c >> 3] >> (c & 7) & 1;
		if (owner[c] && !says)
			SAY(4, "cluster %lld, record %u's, is marked free", c, owner[c] - 1);
		else if (!owner[c] && says)
			lost++;
	}
	if (lone)
		SAY(5, "%lld records are marked used and are nobody's", lone);
	if (lost)
		SAY(5, "%lld clusters are marked used and are nobody's", lost);
	/* the MFT's first records, and the boot sector's word for where they are */
	int n = (int)(v->mftmirr_size ? v->mftmirr_size : 4) * (int)v->mft_record_size;
	char *a = malloc((size_t)n), *b = malloc((size_t)n), boot[512], copy[512];
	if (a && b && (ntfs_attr_pread(v->mft_na, 0, n, a) != n || ntfs_attr_pread(v->mftmirr_na, 0, n, b) != n || memcmp(a, b, (size_t)n)))
		SAY(6, "the MFT's first records aren't the same in $MFTMirr");
	if (ntfs_pread(v->dev, 0, 512, boot) == 512) {
		const NTFS_BOOT_SECTOR *bs = (const void *)boot;
		if (sle64_to_cpu(bs->mft_lcn) != v->mft_na->rl[0].lcn)
			SAY(7, "the boot sector has the MFT at %lld, and it's at %lld", (long long)sle64_to_cpu(bs->mft_lcn), (long long)v->mft_na->rl[0].lcn);
		if (ntfs_pread(v->dev, sle64_to_cpu(bs->number_of_sectors) * v->sector_size, 512, copy) == 512 && memcmp(boot, copy, 512))
			SAY(7, "the boot sector's copy at the end isn't the same");
	}
	free(owner), free(map), free(rec), free(a), free(b);
	return problems != 0;
}

/* ----- fill ----- */

static unsigned long long rnd = 1;

static unsigned any(unsigned below)
{
	rnd ^= rnd << 13, rnd ^= rnd >> 7, rnd ^= rnd << 17;
	return (unsigned)(rnd >> 20) % below;
}

static ntfschar *utf16(const char *s, int *n)
{
	ntfschar *u = NULL;
	if ((*n = ntfs_mbstoucs(s, &u)) < 0)
		die(s);
	return u;
}

static ntfs_inode *make(ntfs_inode *dir, const char *name, mode_t type)
{
	int n;
	ntfschar *u = utf16(name, &n);
	for (int i = 0; i < n; i++)   /* (a letter from the private use area: half of a pair, which UTF-8 can't have) */
		if (u[i] == const_cpu_to_le16(0xe000))
			u[i] = const_cpu_to_le16(0xd800);
	ntfs_inode *ni = ntfs_create(dir, const_cpu_to_le32(0), u, (u8)n, type);
	if (!ni)
		die(name);
	free(u);
	return ni;
}

/* (its folder told of its size and times, through the one that's open: it can't be opened twice) */
static void done(ntfs_inode *ni, ntfs_inode *dir)
{
	if (ntfs_inode_close_in_dir(ni, dir))
		die("the last of a file");
}

/* size bytes at a place, that nothing makes smaller; or the same few over and over (words), that everything does */
static void put_at(ntfs_attr *na, long long at, int size, int words)
{
	static char b[65536];
	while (size) {
		int k = size < (int)sizeof b ? size : (int)sizeof b;
		for (int i = 0; i < k; i++)
			b[i] = words ? "the same words over and over "[i % 29] : (char)any(256);
		/* (now and then ntfs-3g's library has all of a volume marked as full where there's plenty: it's to look again) */
		if (ntfs_attr_pwrite(na, at, k, b) != k) {
			na->ni->vol->full_zones = 0;
			if (ntfs_attr_pwrite(na, at, k, b) != k)
				die("write");
		}
		at += k, size -= k;
	}
}

static void stream(ntfs_inode *ni, const char *name, int size, int words)
{
	int n = 0;
	ntfschar *u = name ? utf16(name, &n) : AT_UNNAMED;
	if (name && ntfs_attr_add(ni, AT_DATA, u, (u8)n, NULL, 0))
		die(name);
	ntfs_attr *na = ntfs_attr_open(ni, AT_DATA, u, (u32)n);
	if (!na)
		die("a file's data");
	put_at(na, 0, size, words);
	if (NAttrCompressed(na) && ntfs_attr_pclose(na))
		die("the last of a compressed file");
	ntfs_attr_close(na);
	if (name)
		free(u);
}

static void file(ntfs_inode *dir, const char *name, int size)
{
	ntfs_inode *ni = make(dir, name, S_IFREG);
	stream(ni, NULL, size, 0);
	done(ni, dir);
}

static void flag(ntfs_inode *ni, le32 what)
{
	if (ntfs_set_ntfs_attrib(ni, (const char *)&what, sizeof what, 0))
		die("a file's attributes");
}

static long long free_share(ntfs_volume *v)
{
	return ntfs_attr_get_free_bits(v->lcnbmp_na) * 100 / v->nr_clusters;
}

static void delete(ntfs_volume *v, const char *folder, const char *name)
{
	int un;
	char path[60];
	snprintf(path, sizeof path, "%s/%s", folder, name);
	ntfschar *u = utf16(name, &un);
	/* (the folder last: open twice, it's an old copy of it that the library would go on with) */
	ntfs_inode *ni = ntfs_pathname_to_inode(v, NULL, path), *d = ntfs_pathname_to_inode(v, NULL, folder);
	if (!d || !ni || ntfs_delete(v, path, ni, d, u, (u8)un))   /* (which closes them both) */
		die(path);
	free(u);
}

/* files grown in turns: in as many pieces as there are turns */
static void turns(ntfs_inode *dir, const char *const *names, int n, int pieces)
{
	ntfs_inode *t[8];
	ntfs_attr *na[8];
	for (int i = 0; i < n; i++)
		if (!(na[i] = ntfs_attr_open(t[i] = make(dir, names[i], S_IFREG), AT_DATA, AT_UNNAMED, 0)))
			die(names[i]);
	for (int k = 0; k < pieces; k++)
		for (int i = 0; i < n; i++)
			put_at(na[i], k * 4096LL, 4096, 0);
	for (int i = 0; i < n; i++)
		ntfs_attr_close(na[i]), done(t[i], dir);
}

/* names that lead to another file, when they're taken for less than they are */
static void look_alikes(ntfs_volume *v, ntfs_inode *root)
{
	ntfs_inode *one = make(root, "one", S_IFDIR), *two = make(root, "two", S_IFDIR), *ni;
	turns(one, (const char *const[]){"a", "c"}, 2, 20);
	turns(two, (const char *const[]){"a", "c"}, 2, 20);
	int un;
	ntfschar *b = utf16("b", &un);
	if (!(ni = ntfs_pathname_to_inode(v, one, "a")) || ntfs_link(ni, two, b, 1))   /* (one/a is two/b, and two/a isn't) */
		die("a link in another folder");
	done(ni, one), free(b);
	turns(two, (const char *const[]){"half", "half\356\200\200a pair"}, 2, 20);
	done(one, root), done(two, root);
}

/* streams and files with holes of every length between what's in them, made in two goes: a hole's as long as a place on
   the volume is far, now and then. (A stream's in a file that isn't said to have any) */
static void holes(ntfs_volume *v, ntfs_inode *root)
{
	enum { N = 40 };
	ntfs_inode *d = make(root, "holes", S_IFDIR), *ni[N];
	ntfs_attr *na[N];
	long long cl = v->cluster_size, hole[N];
	char name[20];
	for (int i = 0; i < N; i++) {
		snprintf(name, sizeof name, "%d", i);
		ni[i] = make(d, name, S_IFREG);
		int un = 0;
		ntfschar *u = i % 2 ? utf16("s", &un) : AT_UNNAMED;
		if (i % 2 && ntfs_attr_add(ni[i], AT_DATA, u, (u8)un, NULL, 0))
			die("a stream with holes");
		if (!i || i % 3)
			hole[i] = 1 + any((unsigned)v->nr_clusters);
		else
			hole[i] = 1 + any(200);
		if (!(na[i] = ntfs_attr_open(ni[i], AT_DATA, u, (u32)un)))
			die("holes");
		put_at(na[i], 0, (int)(cl < 8192 ? 5 * cl : cl), 0);
	}
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < N; i++)
			put_at(na[i], (5 + hole[i] + k) * cl, (int)cl, 0);
	for (int i = 0; i < N; i++)
		ntfs_attr_close(na[i]), done(ni[i], d);
	done(d, root);
}

static void hole(ntfs_volume *v, long long length)
{
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *ni = root ? make(root, "holey", S_IFREG) : NULL;
	ntfs_attr *na = ni ? ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0) : NULL;
	int cl = (int)v->cluster_size;
	if (!na)
		die("holey");
	put_at(na, 0, 10 * cl, 0);
	file(root, "between", 3 * cl);
	put_at(na, (10 + length) * cl, 10 * cl, 0);
	ntfs_attr_close(na), done(ni, root), ntfs_inode_close(root);
}

static void stuff(ntfs_volume *v)
{
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *ni = root ? make(root, "stuff", S_IFREG) : NULL;
	ntfs_attr *na = ni ? ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0) : NULL;
	char *b = calloc(1, v->cluster_size);
	if (!na || !b)
		die("stuff");
	for (long long k = 0; ntfs_attr_pwrite(na, k * v->cluster_size, v->cluster_size, b) == (s64)v->cluster_size; k++)
		;
	free(b);
	ntfs_attr_close(na), done(ni, root), ntfs_inode_close(root);
}

static void late(ntfs_volume *v)
{
	char name[40];
	int before = 20 + (int)any(300), after = (int)any(40);
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *d = root ? make(root, "before", S_IFDIR) : NULL;
	if (!d)
		die("the root folder");
	for (int i = 0; i < before; i++)
		snprintf(name, sizeof name, "%d", i), file(d, name, 10);
	done(d, root);
	turns(root, (const char *const[]){"late 1", "late 2", "late 3"}, 3, 30 + (int)any(500));
	for (int i = 0; i < after; i++)
		snprintf(name, sizeof name, "after %d", i), file(root, name, 10);
	ntfs_inode_close(root);
	for (int i = 0; i < before; i++)
		snprintf(name, sizeof name, "%d", i), delete(v, "/before", name);
}

static void scatter(ntfs_volume *v)
{
	char name[40];
	int n = 0;
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *d = root ? make(root, "full", S_IFDIR) : NULL;
	if (!d)
		die("the root folder");
	for (; ntfs_attr_get_free_bits(v->lcnbmp_na) > 100; n++)
		snprintf(name, sizeof name, "%d", n), file(d, name, 5 * (int)v->cluster_size);
	done(d, root), ntfs_inode_close(root);
	for (int i = 0; i < n; i += 2)
		snprintf(name, sizeof name, "%d", i), delete(v, "/full", name);
	if (!(root = ntfs_inode_open(v, FILE_root)))
		die("the root folder");
	d = make(root, "many", S_IFDIR);
	for (int i = 0; i < n / 2 + 1000; i++)
		snprintf(name, sizeof name, "%d", i), file(d, name, 10);
	done(d, root), ntfs_inode_close(root);
}

static void crowd(ntfs_volume *v)
{
	char name[260];
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *d = root ? make(root, "crowd", S_IFDIR) : NULL;
	if (!d)
		die("the root folder");
	for (int i = 0;; i++) {
		memset(name, 'x', 240), snprintf(name + 240, 20, "%d", i);
		file(d, name, 10);
		if (i % 1000 == 0) {
			ntfs_attr *na = ntfs_attr_open(d, AT_BITMAP, NTFS_INDEX_I30, 4);
			int out = na && NAttrNonResident(na);
			ntfs_attr_close(na);
			if (out)
				break;
		}
	}
	done(d, root), ntfs_inode_close(root);
}

static void fill(ntfs_volume *v, int left)
{
	enum { TURNS = 6, FULL = 1500 };
	char name[400];
	NVolSetCompression(v);
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *d, *ni;
	if (!root)
		die("the root folder");
	/* files in turns, every other one deleted: free space in many pieces */
	d = make(root, "fill", S_IFDIR);
	int n = 0;
	for (; free_share(v) > (left < 45 ? 45 : left); n++) {
		static const int sizes[] = {300, 5000, 40000, 150000, 400000};
		snprintf(name, sizeof name, "%d", n);
		file(d, name, sizes[any(5)]);
	}
	done(d, root), ntfs_inode_close(root);
	for (int i = 0; i < n; i += 2) {
		snprintf(name, sizeof name, "%d", i);
		delete(v, "/fill", name);
	}
	if (!(root = ntfs_inode_open(v, FILE_root)))
		die("the root folder");
	d = make(root, "comp", S_IFDIR);   /* (what's made in it is compressed too) */
	flag(d, FILE_ATTR_COMPRESSED);
	for (int i = 0; i < 6; i++) {
		snprintf(name, sizeof name, "c%d", i);
		ni = make(d, name, S_IFREG);
		stream(ni, NULL, 700000 + i, 1);
		ntfs_attr *na = ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0);
		if (!na || (v->cluster_size <= 4096 && !NAttrCompressed(na)))   /* (there's no compressing with larger ones) */
			errno = 0, die("a file isn't compressed");
		ntfs_attr_close(na), done(ni, d);
	}
	done(d, root);
	/* names */
	d = make(root, "Meus documentos \346\227\245\346\234\254\350\252\236", S_IFDIR);
	file(d, "relat\303\263rio \342\200\223 final.docx", 1333333);
	file(d, "\360\237\216\211.dat", 700000);
	done(d, root);
	memset(name, 'n', 250), strcpy(name + 250, ".bin");
	file(root, name, 500000);
	file(root, "empty", 0);
	/* grown in turns: hundreds of pieces each */
	ntfs_inode *t[TURNS];
	ntfs_attr *na[TURNS];
	for (int i = 0; i < TURNS; i++) {
		snprintf(name, sizeof name, "turns%d", i);
		if (!(na[i] = ntfs_attr_open(t[i] = make(root, name, S_IFREG), AT_DATA, AT_UNNAMED, 0)))
			die(name);
	}
	for (int k = 0; k < 500; k++)
		for (int i = 0; i < TURNS; i++)
			put_at(na[i], k * 4096LL, 4096, 0);
	for (int i = 0; i < TURNS; i++) {
		ntfs_attr_close(na[i]);
		stream(t[i], "stream", 60000, 0), stream(t[i], "second one", 50000, 0);
		if (i == 2)
			stream(t[i], "\346\227\245\346\234\254\350\252\236 \346\227\245\346\234\254\350\252\236 \346\227\245\346\234\254\350\252\236 \346\227\245\346\234\254\350\252\236 "
			       "\346\227\245\346\234\254\350\252\236 \346\227\245\346\234\254\350\252\236 \346\227\245\346\234\254\350\252\236", 70000, 0),
			stream(t[i], "\360\237\216\211\360\237\216\211", 70000, 0);
		if (i == 1) {
			int un;
			ntfschar *u = utf16("hard link", &un);
			if (ntfs_link(t[i], root, u, (u8)un))
				die("hard link");
			free(u);
		}
		done(t[i], root);
	}
	int un, tn;
	ntfschar *u = utf16("a link", &un), *to = utf16("turns1", &tn);
	if (!(ni = ntfs_create_symlink(root, const_cpu_to_le32(0), u, (u8)un, to, tn)))
		die("a link");
	free(u), free(to), done(ni, root);
	/* with holes */
	ni = make(root, "sparse", S_IFREG);
	flag(ni, FILE_ATTR_SPARSE_FILE);
	if (!(na[0] = ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0)))
		die("sparse");
	for (int i = 0; i < 40; i++)
		put_at(na[0], i * 1000000LL, 9000, 0);
	ntfs_attr_close(na[0]), done(ni, root);
	/* a folder of many index blocks, thinned out, and folders in folders */
	d = make(root, "big folder", S_IFDIR);
	for (int i = 0; i < FULL; i++) {
		snprintf(name, sizeof name, "a rather long name so that the folder takes many index blocks %d", i);
		file(d, name, (int)any(40));
	}
	done(d, root);
	d = root;
	ntfs_inode *above[18];
	for (int i = 0; i < 18; i++) {
		memset(name, 'a' + i, 24), name[24] = 0;
		above[i] = d, d = make(d, name, S_IFDIR);
	}
	file(d, "bottom.bin", 300000);
	for (int i = 17; i >= 0; d = above[i--])
		done(d, above[i]);
	look_alikes(v, root);
	holes(v, root);
	/* and as full as it's to be */
	d = make(root, "rest", S_IFDIR);
	for (n = 0; free_share(v) > left; n++) {
		snprintf(name, sizeof name, "%d", n);
		file(d, name, 200000 + (int)any(200000));
	}
	done(d, root), ntfs_inode_close(root);
}

/* ----- list ----- */

static ntfs_volume *vol;

static unsigned long long sum(unsigned long long h, const unsigned char *b, long long n)
{
	while (n-- > 0)
		h = (h ^ *b++) * 0x100000001b3ull;
	return h;
}

static void list(MFT_REF ref, const char *path);

static int entry(void *arg, const ntfschar *u, const int n, const int type, const s64 pos, const MFT_REF ref, const unsigned dt)
{
	const char *in = arg;
	char *name = NULL;
	(void)pos, (void)dt;
	if (type == FILE_NAME_DOS || MREF(ref) < FILE_first_user)
		return 0;
	if (ntfs_ucstombs(u, n, &name, 0) < 0) {   /* (one that UTF-8 can't have) */
		if (!(name = malloc(40)))
			die("a name");
		snprintf(name, 40, "(file %lld)", (long long)MREF(ref));
	}
	char *p = malloc(strlen(in) + strlen(name) + 2);
	if (!p)
		die("a path");
	if (strcmp(name, ".") && strcmp(name, "..")) {
		sprintf(p, "%s/%s", in, name);
		list(MREF(ref), p);
	}
	free(p), free(name);
	return 0;
}

static void list(MFT_REF ref, const char *path)
{
	static unsigned char b[65536];
	ntfs_inode *ni = ntfs_inode_open(vol, ref);
	if (!ni) {
		printf("%s: it can't be opened: %s\n", path, strerror(errno));
		return;
	}
	ntfs_attr_search_ctx *c = ntfs_attr_get_search_ctx(ni, NULL);
	while (c && !ntfs_attr_lookup(AT_UNUSED, NULL, 0, 0, 0, NULL, 0, c)) {
		const ATTR_RECORD *a = c->attr;
		if (a->type == AT_ATTRIBUTE_LIST || a->type == AT_INDEX_ALLOCATION || a->type == AT_INDEX_ROOT || a->type == AT_BITMAP ||
		    (a->non_resident && a->lowest_vcn))   /* (a folder's: what's in it is listed) */
			continue;
		unsigned long long h = 0xcbf29ce484222325ull;
		long long size = 0;
		char *name = NULL;
		const ntfschar *an = (const ntfschar *)((const char *)a + le16_to_cpu(a->name_offset));
		if (a->name_length && ntfs_ucstombs(an, a->name_length, &name, 0) < 0)
			die(path);
		if (a->non_resident) {
			ntfs_attr *na = ntfs_attr_open(ni, a->type, a->name_length ? (ntfschar *)an : AT_UNNAMED, a->name_length);
			size = na ? na->data_size : -1;
			for (long long at = 0; at < size;) {
				s64 k = ntfs_attr_pread(na, at, sizeof b, b);
				if (k <= 0) {
					printf("%s: it can't be read at %lld: %s\n", path, at, strerror(errno));
					break;
				}
				if (!*b && !memcmp(b, b + 1, (size_t)k - 1))   /* (holes: there are gigabytes of them) */
					h = (h ^ (unsigned long long)k) * 0x100000001b3ull;
				else
					h = sum(h, b, k);
				at += k;
			}
			ntfs_attr_close(na);
		} else {
			size = le32_to_cpu(a->value_length);
			h = sum(h, (const unsigned char *)a + le16_to_cpu(a->value_offset), size);
		}
		printf("%s:%x:%s %lld %016llx\n", path, le32_to_cpu(a->type), name ? name : "", size, h);
		free(name);
	}
	ntfs_attr_put_search_ctx(c);
	s64 pos = 0;
	if (ni->mrec->flags & MFT_RECORD_IS_DIRECTORY && ntfs_readdir(ni, &pos, (void *)path, entry))
		printf("%s: it can't be listed: %s\n", path, strerror(errno));
	ntfs_inode_close(ni);
}

static void pieces(ntfs_volume *v, const char *path)
{
	ntfs_inode *ni = ntfs_pathname_to_inode(v, NULL, path);
	ntfs_attr *na = ni ? ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0) : NULL;
	int n = 0;
	long long last = 0;
	if (!na || ntfs_attr_map_whole_runlist(na))
		die(path);
	for (const runlist_element *r = na->rl; r && r->length; r++)
		if (r->lcn >= 0)
			n++, last = r->lcn;
	printf("%d %lld\n", n, last);
	ntfs_attr_close(na), ntfs_inode_close(ni);
}

/* ----- mark ----- */

static void mark(ntfs_volume *v, const char *how)
{
	if (!strcmp(how, "crossed")) {
		ntfs_inode *ni = ntfs_pathname_to_inode(v, NULL, "/turns3");
		ntfs_attr *na = ni ? ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0) : NULL;
		if (!na || ntfs_attr_map_whole_runlist(na) || ntfs_bitmap_clear_run(v->lcnbmp_na, na->rl[2].lcn, 1))
			die("a file's clusters");
		ntfs_attr_close(na), ntfs_inode_close(ni);
		return;
	}
	if (!strcmp(how, "dirty")) {
		if (ntfs_volume_write_flags(v, v->flags | VOLUME_IS_DIRTY))
			die("the volume's flags");
		return;
	}
	ntfs_inode *root = ntfs_inode_open(v, FILE_root), *ni = root ? make(root, "hiberfil.sys", S_IFREG) : NULL;
	ntfs_attr *na = ni ? ntfs_attr_open(ni, AT_DATA, AT_UNNAMED, 0) : NULL;
	if (!na)
		die("hiberfil.sys");
	put_at(na, 0, 65536, 0);
	if (ntfs_attr_pwrite(na, 0, 4, "hibr") != 4)
		die("hiberfil.sys");
	ntfs_attr_close(na), done(ni, root), ntfs_inode_close(root);
}

int main(int argc, char **argv)
{
	const char *what = argc > 2 ? argv[1] : "";
	int looks = !strcmp(what, "check") || !strcmp(what, "list") || !strcmp(what, "pieces");
	if (!(argc == 5 && !strcmp(what, "fill")) && !(argc == 4 && (!strcmp(what, "mark") || !strcmp(what, "late") || !strcmp(what, "hole") || !strcmp(what, "pieces"))) &&
	    !(argc == 3 && ((looks && strcmp(what, "pieces")) || !strcmp(what, "crowd") || !strcmp(what, "scatter") || !strcmp(what, "stuff"))))
		return puts("usage: ntfsvol fill IMAGE SEED FREE | late IMAGE SEED | crowd IMAGE | scatter IMAGE | hole IMAGE CLUSTERS | stuff IMAGE | pieces IMAGE PATH | list IMAGE | "
		            "mark IMAGE dirty|asleep|crossed | check IMAGE"), 2;
	ntfs_volume *v = vol = ntfs_mount(argv[2], looks ? NTFS_MNT_RDONLY : 0);
	if (!v)
		return printf("it can't be opened: %s\n", strerror(errno)), 1;
	int rc = 0;
	if (argc > 3)
		rnd = strtoull(argv[3], NULL, 10) * 2654435761u + 1;
	if (!strcmp(what, "check"))
		rc = check(v);
	else if (!strcmp(what, "list"))
		list(FILE_root, "");
	else if (!strcmp(what, "mark"))
		mark(v, argv[3]);
	else if (!strcmp(what, "late"))
		late(v);
	else if (!strcmp(what, "stuff"))
		stuff(v);
	else if (!strcmp(what, "scatter"))
		scatter(v);
	else if (!strcmp(what, "hole"))
		hole(v, atoll(argv[3]));
	else if (!strcmp(what, "pieces"))
		pieces(v, argv[3]);
	else if (!strcmp(what, "crowd"))
		crowd(v);
	else
		fill(v, atoi(argv[4]));
	if (ntfs_umount(v, FALSE))
		die("closing it");
	return rc;
}
