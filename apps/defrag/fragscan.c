/* deskpad-fragscan: how fragmented a mounted volume's files are, read from the file system itself (FIEMAP: where
 * each file's pieces lie on the disk). No windows: Disk Defragmenter runs it (as root through its helper, to see
 * every file; as the user otherwise, for the files the user can read) and reads what it prints:
 *
 *   P <files so far> <path>          now and then, while it walks
 *   S files=N fragmented=N bytes=N fragbytes=N extents=N dirs=N total=N
 *   M <one character a cell>         the disk as a strip of cells: 0 free, 1 contiguous, 2 fragmented, 3 folders
 *   T <pieces> <bytes> <path>        the most fragmented files, worst first
 *
 * A file counts as fragmented when it's in more pieces than its size needs (file systems cut big files into
 * pieces of their own accord: ext4 every 128 MB). */
#define _GNU_SOURCE
#include <fcntl.h>
#include <ftw.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define MAX_CELLS 4096
#define TOP 40
#define BATCH 256
#define NATURAL (128ull << 20)   /* a piece this big isn't fragmentation */

static unsigned char cells[MAX_CELLS];
static int ncells = 1000;
static uint64_t disk_bytes, cell_step;
static unsigned long long files, fragmented, bytes, fragbytes, extents, dirs;
static struct { unsigned long long pieces, size; char *path; } top[TOP];
static int ntop;
static struct { uint64_t start, len; } *ext_buf;
static size_t ext_cap;

static void mark(uint64_t start, uint64_t len, int kind)
{
	if (!disk_bytes || !len)
		return;
	/* (what a file system says isn't trusted: an extent that runs past the end of the numbers stops there) */
	uint64_t a = start / cell_step, b = (len - 1 > UINT64_MAX - start ? UINT64_MAX : start + len - 1) / cell_step;
	if (a >= (uint64_t)ncells)
		return;
	if (b >= (uint64_t)ncells)
		b = (uint64_t)ncells - 1;
	if (kind == 2) {   /* (highest rank: overwrites everything) */
		memset(cells + a, 2, (size_t)(b - a + 1));
		return;
	}
	static const int rank[4] = {0, 1, 3, 2};   /* (a cell shows the worst of what's in it: fragmented, then folders) */
	int rk = rank[kind];
	for (uint64_t c = a; c <= b; c++)
		if (rk > rank[cells[c]])
			cells[c] = (unsigned char)kind;
}

static void top_add(unsigned long long pieces, unsigned long long size, const char *path)
{
	int at = ntop;
	while (at > 0 && top[at - 1].pieces < pieces)
		at--;
	if (at >= TOP)
		return;
	char *copy = strdup(path);
	if (!copy)
		return;
	if (ntop == TOP)
		free(top[--ntop].path);
	memmove(top + at + 1, top + at, sizeof *top * (size_t)(ntop - at));
	top[at].pieces = pieces, top[at].size = size, top[at].path = copy;
	ntop++;
}

/* a path on a line of its own: a name's line feeds and the like aren't let break it */
static void put_path(const char *path)
{
	for (const unsigned char *c = (const unsigned char *)path; *c; c++)
		putchar(*c < 32 || *c == 127 ? '?' : *c);
	putchar('\n');
}

static int visit(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)ftw;
	int dir = flag == FTW_D || flag == FTW_DP;
	if (!dir && !(flag == FTW_F && S_ISREG(st->st_mode)))
		return 0;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOATIME | O_CLOEXEC);
	if (fd < 0)
		fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);   /* (O_NOATIME is the owner's alone) */
	struct stat fs;   /* (and still what was walked: something else put there since isn't opened as root again) */
	if (fd < 0 || fstat(fd, &fs) != 0 || (dir ? !S_ISDIR(fs.st_mode) : !S_ISREG(fs.st_mode))) {
		if (fd >= 0)
			close(fd);
		return 0;
	}
	union { struct fiemap fm; char buf[sizeof(struct fiemap) + BATCH * sizeof(struct fiemap_extent)]; } u;
	/* two passes: how many pieces it's in (pieces that touch count as one), then its cells, known which colour */
	size_t next = 0;
	uint64_t pos = 0, last_end = 0;
	unsigned long long pieces = 0;
	for (int done = 0; !done;) {
		memset(&u.fm, 0, sizeof u.fm);
		u.fm.fm_start = pos, u.fm.fm_length = ~0ull - pos, u.fm.fm_extent_count = BATCH;
		if (ioctl(fd, FS_IOC_FIEMAP, &u.fm) < 0 || !u.fm.fm_mapped_extents)
			break;
		uint64_t asked = pos;
		for (unsigned i = 0; i < u.fm.fm_mapped_extents && i < BATCH; i++) {
			const struct fiemap_extent *e = &u.fm.fm_extents[i];
			pos = e->fe_logical + e->fe_length;
			if (e->fe_flags & FIEMAP_EXTENT_LAST)
				done = 1;
			if (e->fe_flags & (FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_DELALLOC | FIEMAP_EXTENT_DATA_INLINE | FIEMAP_EXTENT_DATA_TAIL))
				continue;   /* (not at a place of its own on the disk) */
			if (!pieces || e->fe_physical != last_end)
				pieces++;
			last_end = e->fe_physical + e->fe_length;
			if (next == ext_cap) {
				size_t c = ext_cap ? ext_cap * 2 : 64;
				void *n = realloc(ext_buf, c * sizeof *ext_buf);
				if (!n) {
					done = 1;
					break;
				}
				ext_buf = n, ext_cap = c;
			}
			ext_buf[next].start = e->fe_physical, ext_buf[next++].len = e->fe_length;
		}
		if (u.fm.fm_mapped_extents < BATCH || pos <= asked)   /* (nothing further asked of a batch that didn't move on) */
			break;
	}
	close(fd);
	if (pieces) {
		unsigned long long size = (unsigned long long)st->st_size, natural = size / NATURAL + 1;
		int frag = !dir && pieces > natural;
		for (size_t i = 0; i < next; i++)
			mark(ext_buf[i].start, ext_buf[i].len, dir ? 3 : frag ? 2 : 1);
		if (dir)
			dirs++;
		else {
			files++, bytes += size, extents += pieces;
			if (frag) {
				fragmented++, fragbytes += size;
				top_add(pieces, size, path);
			}
			if (files % 2000 == 0) {
				printf("P %llu ", files);
				put_path(path);
				fflush(stdout);
			}
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: deskpad-fragscan MOUNTPOINT [CELLS]\n");
		return 2;
	}
	if (argc > 2) {
		char *end;
		long n = strtol(argv[2], &end, 10);
		ncells = *end || n > MAX_CELLS ? 0 : (int)n;
	}
	if (ncells < 10 || ncells > MAX_CELLS)
		ncells = 1000;
	struct statvfs v;
	if (statvfs(argv[1], &v) != 0) {
		perror(argv[1]);
		return 1;
	}
	disk_bytes = (uint64_t)v.f_blocks * v.f_frsize;
	cell_step = disk_bytes / (uint64_t)ncells + 1;
	nftw(argv[1], visit, 64, FTW_PHYS | FTW_MOUNT);
	free(ext_buf);
	printf("S files=%llu fragmented=%llu bytes=%llu fragbytes=%llu extents=%llu dirs=%llu total=%llu\n", files, fragmented,
	       bytes, fragbytes, extents, dirs, (unsigned long long)disk_bytes);
	fputs("M ", stdout);
	for (int i = 0; i < ncells; i++)
		putchar('0' + cells[i]);
	putchar('\n');
	for (int i = 0; i < ntop; i++) {
		printf("T %llu %llu ", top[i].pieces, top[i].size);
		put_path(top[i].path);
	}
	return 0;
}
