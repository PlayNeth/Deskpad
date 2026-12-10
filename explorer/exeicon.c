/* The icons inside Windows programs (.exe): read from the program's resources by a thread of their own,
 * so a folder of games opens at once with the plain icon, and each program's own icon takes its place as
 * it comes. What's found is kept in ~/.cache/deskpad/exe-icons, by the program's path, size and time
 * (a program that changes is read again), so the next time no program is opened at all.
 *
 * A program's icon: its resource directory (the PE file's data directory 2) holds icon groups
 * (RT_GROUP_ICON); the first group is the program's icon, a list of images of several sizes and colour
 * depths, each an RT_ICON resource: a PNG, or a DIB (a BMP without its file header, twice as tall: the
 * colours, then a 1-bit transparency mask). Everything read from the file is checked against its size:
 * a damaged or hostile program only ends up without an icon. */
#define _GNU_SOURCE
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include "explorer.h"
#include "icons.h"

#include <errno.h>
#include <fcntl.h>
#include <png.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define RT_ICON 3
#define RT_GROUP_ICON 14
#define MAX_IMAGE 256          /* (icons are 256x256 at most) */
#define MAX_RES_ENTRIES 4096   /* (entries read in one resource directory, at most) */

static const int sizes[2] = {16, 32};   /* (the list's small and large icons) */

/* ---------- reading the program ---------- */

typedef struct {
	int fd;
	off_t size;
	struct { uint32_t va, vsize, raw, rawsize; } sec[96];
	int nsec;
	uint32_t res_rva, res_size;
} Pe;

static int rd(const Pe *pe, off_t at, void *buf, size_t n)
{
	if (at < 0 || (off_t)n > pe->size || at > pe->size - (off_t)n)
		return -1;
	return pread(pe->fd, buf, n, at) == (ssize_t)n ? 0 : -1;
}

static uint16_t u16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* an address in the loaded program (RVA) to where it is in the file; -1 when it's in no section */
static off_t rva_to_off(const Pe *pe, uint32_t rva, uint32_t len)
{
	for (int i = 0; i < pe->nsec; i++) {
		uint32_t span = pe->sec[i].vsize > pe->sec[i].rawsize ? pe->sec[i].vsize : pe->sec[i].rawsize;
		if (rva >= pe->sec[i].va && rva - pe->sec[i].va < span) {
			uint32_t in = rva - pe->sec[i].va;
			if (in > pe->sec[i].rawsize || len > pe->sec[i].rawsize - in)   /* (not all of it in the file) */
				return -1;
			return (off_t)pe->sec[i].raw + in;
		}
	}
	return -1;
}

static int pe_open(Pe *pe, const char *path)
{
	memset(pe, 0, sizeof *pe);
	pe->fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);   /* (O_NONBLOCK: a FIFO named .exe doesn't hang it) */
	if (pe->fd < 0)
		return -1;
	struct stat st;
	unsigned char h[64], coff[24], opt[240];
	if (fstat(pe->fd, &st) != 0 || !S_ISREG(st.st_mode))
		return -1;
	pe->size = st.st_size;
	if (rd(pe, 0, h, 64) || h[0] != 'M' || h[1] != 'Z')
		return -1;
	uint32_t lfanew = u32(h + 0x3c);
	if (rd(pe, lfanew, coff, 24) || memcmp(coff, "PE\0\0", 4))
		return -1;
	int nsec = u16(coff + 6), optsize = u16(coff + 20);
	if (optsize < 96 || optsize > (int)sizeof opt || rd(pe, (off_t)lfanew + 24, opt, (size_t)optsize))
		return -1;
	int magic = u16(opt), dd;   /* the data directories: after 96 (PE32) or 112 (PE32+) bytes */
	if (magic == 0x10b)
		dd = 96;
	else if (magic == 0x20b)
		dd = 112;
	else
		return -1;
	uint32_t ndirs = u32(opt + dd - 4);
	if (ndirs < 3 || dd + 3 * 8 > optsize)
		return -1;
	pe->res_rva = u32(opt + dd + 16);
	pe->res_size = u32(opt + dd + 20);
	if (!pe->res_rva || !pe->res_size)
		return -1;
	off_t st_at = (off_t)lfanew + 24 + optsize;
	for (int i = 0; i < nsec && pe->nsec < (int)(sizeof pe->sec / sizeof *pe->sec); i++) {
		unsigned char s[40];
		if (rd(pe, st_at + (off_t)i * 40, s, 40))
			return -1;
		pe->sec[pe->nsec].vsize = u32(s + 8);
		pe->sec[pe->nsec].va = u32(s + 12);
		pe->sec[pe->nsec].rawsize = u32(s + 16);
		pe->sec[pe->nsec].raw = u32(s + 20);
		pe->nsec++;
	}
	return 0;
}

/* the resource directory at `off` (from the resource section's start): the entry for `id` (or the first
 * entry, id < 0); its offset in *out (to a subdirectory when the high bit is set). 0 when found. */
static int res_find(const Pe *pe, uint32_t off, long id, uint32_t *out)
{
	unsigned char d[16];
	off_t at = rva_to_off(pe, pe->res_rva + off, 16);
	if (off >= pe->res_size || at < 0 || rd(pe, at, d, 16))
		return -1;
	int n = u16(d + 12) + u16(d + 14);
	if (n > MAX_RES_ENTRIES)
		n = MAX_RES_ENTRIES;
	for (int i = 0; i < n; i++) {
		unsigned char e[8];
		off_t eat = rva_to_off(pe, pe->res_rva + off + 16 + (uint32_t)i * 8, 8);
		if (eat < 0 || rd(pe, eat, e, 8))
			return -1;
		uint32_t name = u32(e);
		if (id < 0 || (!(name & 0x80000000u) && (long)name == id)) {
			*out = u32(e + 4);
			return 0;
		}
	}
	return -1;
}

/* the data of the resource type/id (id < 0: the first), its first language: malloc'd, its size in *len */
static unsigned char *res_data(const Pe *pe, int type, long id, uint32_t *len)
{
	uint32_t a, b, c;
	if (res_find(pe, 0, type, &a) || !(a & 0x80000000u) || res_find(pe, a & 0x7fffffffu, id, &b) || !(b & 0x80000000u) ||
	    res_find(pe, b & 0x7fffffffu, -1, &c) || (c & 0x80000000u))
		return NULL;
	unsigned char leaf[16];
	off_t at = rva_to_off(pe, pe->res_rva + c, 16);
	if (c >= pe->res_size || at < 0 || rd(pe, at, leaf, 16))
		return NULL;
	uint32_t rva = u32(leaf), size = u32(leaf + 4);
	if (!size || size > 4u << 20)   /* (no icon image is megabytes big) */
		return NULL;
	off_t dat = rva_to_off(pe, rva, size);
	unsigned char *buf = dat < 0 ? NULL : malloc(size);
	if (buf && rd(pe, dat, buf, size)) {
		free(buf);
		buf = NULL;
	}
	*len = size;
	return buf;
}

/* ---------- the images ---------- */

/* a PNG in memory to straight ARGB */
static uint32_t *decode_png(const unsigned char *p, size_t n, int *w, int *h)
{
	png_image img;
	memset(&img, 0, sizeof img);
	img.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_memory(&img, p, n))
		return NULL;
	img.format = PNG_FORMAT_BGRA;
	if (!img.width || !img.height || img.width > MAX_IMAGE || img.height > MAX_IMAGE) {
		png_image_free(&img);
		return NULL;
	}
	uint32_t *px = malloc(PNG_IMAGE_SIZE(img));
	if (!px || !png_image_finish_read(&img, NULL, px, 0, NULL)) {
		free(px);
		png_image_free(&img);
		return NULL;
	}
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	for (size_t i = 0; i < (size_t)img.width * img.height; i++)
		px[i] = __builtin_bswap32(px[i]);
#endif
	*w = (int)img.width;
	*h = (int)img.height;
	return px;
}

/* a DIB (BITMAPINFOHEADER, palette, the colours bottom-up, then the AND mask) to straight ARGB */
static uint32_t *decode_dib(const unsigned char *p, size_t n, int *w, int *h)
{
	if (n < 40 || u32(p) < 40 || u32(p) > n)
		return NULL;
	int32_t bw = (int32_t)u32(p + 4), bh2 = (int32_t)u32(p + 8);
	int bpp = u16(p + 14);
	uint32_t comp = u32(p + 16), used = u32(p + 32);
	int bh = bh2 / 2;
	if (bw <= 0 || bw > MAX_IMAGE || bh <= 0 || bh > MAX_IMAGE || comp != 0 ||
	    (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32))
		return NULL;
	size_t ncol = bpp <= 8 ? (used && used <= (1u << bpp) ? used : 1u << bpp) : 0;
	size_t pal = u32(p), stride = ((size_t)bw * (size_t)bpp + 31) / 32 * 4, mstride = ((size_t)bw + 31) / 32 * 4;
	size_t px_at = pal + ncol * 4, mask_at = px_at + stride * (size_t)bh;
	int have_mask = mask_at + mstride * (size_t)bh <= n;
	if (px_at + stride * (size_t)bh > n)
		return NULL;
	uint32_t *out = malloc((size_t)bw * (size_t)bh * 4);
	if (!out)
		return NULL;
	int any_alpha = 0;
	for (int y = 0; y < bh; y++) {
		const unsigned char *row = p + px_at + stride * (size_t)(bh - 1 - y);   /* (bottom-up) */
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
		if (bpp == 32) {   /* (BGRA bytes: the words as they are; any alpha at all, looked for 4 pixels at a time) */
			uint32_t *o = out + (size_t)y * (size_t)bw;
			memcpy(o, row, (size_t)bw * 4);
			int x = 0;
#ifdef __SSE2__
			__m128i any = _mm_setzero_si128();
			for (; x + 4 <= bw; x += 4)
				any = _mm_or_si128(any, _mm_loadu_si128((const __m128i *)(o + x)));
			any_alpha |= _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_srli_epi32(any, 24), _mm_setzero_si128())) != 0xffff;
#endif
			for (; x < bw; x++)
				any_alpha |= (o[x] >> 24) != 0;
			continue;
		}
#endif
		for (int x = 0; x < bw; x++) {
			uint32_t c;
			if (bpp == 32) {
				c = (uint32_t)row[x * 4 + 3] << 24 | (uint32_t)row[x * 4 + 2] << 16 | (uint32_t)row[x * 4 + 1] << 8 | row[x * 4];
				any_alpha |= row[x * 4 + 3] != 0;
			} else if (bpp == 24)
				c = 0xff000000u | (uint32_t)row[x * 3 + 2] << 16 | (uint32_t)row[x * 3 + 1] << 8 | row[x * 3];
			else {
				size_t idx = bpp == 8 ? row[x] : bpp == 4 ? (size_t)(row[x / 2] >> (x % 2 ? 0 : 4) & 15)
				                                         : (size_t)(row[x / 8] >> (7 - x % 8) & 1);
				const unsigned char *q = idx < ncol ? p + pal + idx * 4 : NULL;
				c = q ? 0xff000000u | (uint32_t)q[2] << 16 | (uint32_t)q[1] << 8 | q[0] : 0xff000000u;
			}
			out[(size_t)y * (size_t)bw + (size_t)x] = c;
		}
	}
	/* the mask: where its bit is set, see-through (32-bit images carry their own alpha, when they have any) */
	if (bpp == 32 && !any_alpha) {
		size_t total = (size_t)bw * (size_t)bh, i = 0;
#ifdef __SSE2__
		const __m128i opaque = _mm_set1_epi32((int)0xff000000u);
		for (; i + 4 <= total; i += 4)
			_mm_storeu_si128((__m128i *)(out + i), _mm_or_si128(_mm_loadu_si128((const __m128i *)(out + i)), opaque));
#endif
		for (; i < total; i++)
			out[i] |= 0xff000000u;
	}
	if (!(bpp == 32 && any_alpha) && have_mask)
		for (int y = 0; y < bh; y++) {
			const unsigned char *row = p + mask_at + mstride * (size_t)(bh - 1 - y);
			for (int x = 0; x < bw; x++)
				if (row[x / 8] >> (7 - x % 8) & 1)
					out[(size_t)y * (size_t)bw + (size_t)x] = 0;
		}
	*w = bw;
	*h = bh;
	return out;
}

typedef struct { uint32_t *px; int w, h; } Image;

/* the program's icon: for each of `sizes`, the group's best image (that size, else the nearest bigger one,
 * else the biggest; the most colours among those). 0 when it has one. */
static int extract(const char *path, Image out[2])
{
	memset(out, 0, 2 * sizeof *out);
	Pe pe;
	if (pe_open(&pe, path)) {
		if (pe.fd >= 0)
			close(pe.fd);
		return -1;
	}
	uint32_t glen = 0;
	unsigned char *g = res_data(&pe, RT_GROUP_ICON, -1, &glen);
	int count = g && glen >= 6 && u16(g + 2) == 1 ? u16(g + 4) : 0;
	if (count > (int)((glen - 6) / 14))
		count = (int)((glen - 6) / 14);
	int chosen[2] = {-1, -1};
	for (int k = 0; k < 2; k++) {
		int best = -1, bdim = 0, bbits = 0;
		for (int i = 0; i < count; i++) {
			const unsigned char *e = g + 6 + i * 14;
			int dim = e[0] ? e[0] : 256, bits = u16(e + 6) ? u16(e + 6) : 8;
			int want = sizes[k];
			/* better: the right size; else bigger beats smaller, and nearer beats farther */
			int better = best < 0;
			if (!better) {
				int fit = dim >= want, bfit = bdim >= want;
				if (dim == bdim)
					better = bits > bbits;
				else if (fit != bfit)
					better = fit;
				else
					better = fit ? dim < bdim : dim > bdim;
			}
			if (better)
				best = i, bdim = dim, bbits = bits;
		}
		if (best < 0)
			break;
		chosen[k] = best;
		if (k == 1 && best == chosen[0] && out[0].px) {   /* (the same image for both: decoded once) */
			size_t bytes = (size_t)out[0].w * (size_t)out[0].h * 4;
			if ((out[1].px = malloc(bytes))) {
				memcpy(out[1].px, out[0].px, bytes);
				out[1].w = out[0].w, out[1].h = out[0].h;
			}
			break;
		}
		uint32_t len = 0;
		unsigned char *data = res_data(&pe, RT_ICON, u16(g + 6 + best * 14 + 12), &len);
		if (!data)
			continue;
		if (len > 8 && !memcmp(data, "\x89PNG", 4))
			out[k].px = decode_png(data, len, &out[k].w, &out[k].h);
		else
			out[k].px = decode_dib(data, len, &out[k].w, &out[k].h);
		free(data);
	}
	free(g);
	close(pe.fd);
	return out[0].px || out[1].px ? 0 : -1;
}

/* ---------- the cache on disk ---------- */

static char cache_dir[4096];

static void cache_name(char *out, size_t n, const char *key, int size)
{
	snprintf(out, n, "%s/%s-%d.png", cache_dir, key + 5, size);   /* (key: "#exe/<hash>") */
}

static int cache_read(const char *key, Image out[2])
{
	char p[4200];
	memset(out, 0, 2 * sizeof *out);
	snprintf(p, sizeof p, "%s/%s.none", cache_dir, key + 5);
	if (access(p, F_OK) == 0)
		return 1;   /* (known: no icon in it) */
	for (int k = 0; k < 2; k++) {
		cache_name(p, sizeof p, key, sizes[k]);
		png_image img;
		memset(&img, 0, sizeof img);
		img.version = PNG_IMAGE_VERSION;
		if (!png_image_begin_read_from_file(&img, p))
			break;
		img.format = PNG_FORMAT_BGRA;
		if (!img.width || !img.height || img.width > MAX_IMAGE || img.height > MAX_IMAGE) {
			png_image_free(&img);
			break;
		}
		out[k].px = malloc(PNG_IMAGE_SIZE(img));
		if (!out[k].px || !png_image_finish_read(&img, NULL, out[k].px, 0, NULL)) {
			free(out[k].px);
			out[k].px = NULL;
			png_image_free(&img);
			break;
		}
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
		for (size_t i = 0; i < (size_t)img.width * img.height; i++)
			out[k].px[i] = __builtin_bswap32(out[k].px[i]);
#endif
		out[k].w = (int)img.width;
		out[k].h = (int)img.height;
	}
	if (out[0].px && out[1].px)
		return 1;
	free(out[0].px);
	free(out[1].px);
	memset(out, 0, 2 * sizeof *out);
	return 0;
}

static void cache_write(const char *key, Image img[2])
{
	char p[4200], tmp[4300];
	if (!*cache_dir)
		return;
	for (char *s = cache_dir + 1; *s; s++)   /* (made as needed) */
		if (*s == '/') {
			*s = 0;
			mkdir(cache_dir, 0700);
			*s = '/';
		}
	mkdir(cache_dir, 0700);
	if (!img[0].px || !img[1].px) {   /* (no icon: remembered too, so the program isn't read again) */
		snprintf(p, sizeof p, "%s/%s.none", cache_dir, key + 5);
		int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd >= 0)
			close(fd);
		return;
	}
	for (int k = 0; k < 2; k++) {
		cache_name(p, sizeof p, key, sizes[k]);
		snprintf(tmp, sizeof tmp, "%s.%ld.tmp", p, (long)getpid());
		png_image out;
		memset(&out, 0, sizeof out);
		out.version = PNG_IMAGE_VERSION;
		out.width = (png_uint_32)img[k].w;
		out.height = (png_uint_32)img[k].h;
		out.format = PNG_FORMAT_BGRA;
		uint32_t *px = img[k].px;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
		uint32_t *sw = malloc((size_t)img[k].w * (size_t)img[k].h * 4);
		if (!sw)
			return;
		for (size_t i = 0; i < (size_t)img[k].w * (size_t)img[k].h; i++)
			sw[i] = __builtin_bswap32(px[i]);
		px = sw;
#endif
		int ok = png_image_write_to_file(&out, tmp, 0, px, 0, NULL);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
		free(sw);
#endif
		if (!ok || rename(tmp, p) != 0)
			unlink(tmp);
	}
}

/* ---------- the thread ---------- */

typedef struct Job {
	char *path, *key;
	Image img[2];
	int found;
	struct Job *next;
} Job;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static Job *todo, *done;
static int wake_fd[2] = {-1, -1}, started;
static void (*arrived)(void);

static void *worker(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&lock);
		while (!todo)
			pthread_cond_wait(&wake, &lock);
		Job *j = todo;
		todo = j->next;
		pthread_mutex_unlock(&lock);
		if (cache_read(j->key, j->img))
			j->found = j->img[0].px != NULL;
		else {
			j->found = extract(j->path, j->img) == 0;
			if (j->found && (!j->img[0].px || !j->img[1].px)) {   /* (one size only: it stands in for the other) */
				int have = j->img[0].px ? 0 : 1;
				size_t bytes = (size_t)j->img[have].w * (size_t)j->img[have].h * 4;
				j->img[!have] = j->img[have];
				j->img[!have].px = malloc(bytes);
				if (j->img[!have].px)
					memcpy(j->img[!have].px, j->img[have].px, bytes);
				else
					j->found = 0;
			}
			cache_write(j->key, j->img);
		}
		pthread_mutex_lock(&lock);
		j->next = done;
		done = j;
		pthread_mutex_unlock(&lock);
		char c = 1;
		if (write(wake_fd[1], &c, 1) < 0) {
			/* (the pipe is full: the main loop already has something to read) */
		}
	}
	return NULL;
}

/* known keys: with an icon (registered with the icon cache), or without */
typedef struct { char *key; int has; } Known;
static Known *known;
static int nknown, cknown;

static Known *find_known(const char *key)
{
	for (int i = 0; i < nknown; i++)
		if (!strcmp(known[i].key, key))
			return &known[i];
	return NULL;
}

static void add_known(char *key, int has)
{
	if (nknown == cknown) {
		int c = cknown ? cknown * 2 : 64;
		Known *nk = realloc(known, (size_t)c * sizeof *nk);
		if (!nk) {
			free(key);
			return;
		}
		known = nk;
		cknown = c;
	}
	known[nknown++] = (Known){key, has};
}

static void results(void *arg)
{
	(void)arg;
	char buf[256];
	while (read(wake_fd[0], buf, sizeof buf) > 0)
		;
	pthread_mutex_lock(&lock);
	Job *j = done;
	done = NULL;
	pthread_mutex_unlock(&lock);
	int any = 0;
	while (j) {
		Job *next = j->next;
		if (j->found)
			for (int k = 0; k < 2; k++)
				icons_register(j->key, sizes[k], j->img[k].px, j->img[k].w, j->img[k].h);
		if (!find_known(j->key)) {
			add_known(j->key, j->found);
			j->key = NULL;
		}
		any = 1;
		free(j->img[0].px);
		free(j->img[1].px);
		free(j->path);
		free(j->key);
		free(j);
		j = next;
	}
	if (any && arrived)
		arrived();
}

void exeicon_init(void (*on_arrived)(void))
{
	arrived = on_arrived;
	const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	if (c && *c == '/')
		snprintf(cache_dir, sizeof cache_dir, "%s/deskpad/exe-icons", c);
	else if (home && *home)
		snprintf(cache_dir, sizeof cache_dir, "%s/.cache/deskpad/exe-icons", home);
}

/* the key a program's icon goes by: "#exe/" and a hash of its path, size and time */
static void make_key(const char *path, const struct stat *st, char *out, size_t n)
{
	uint64_t h = 1469598103934665603ull;   /* (FNV-1a) */
	for (const unsigned char *s = (const unsigned char *)path; *s; s++)
		h = (h ^ *s) * 1099511628211ull;
	uint64_t parts[3] = {(uint64_t)st->st_size, (uint64_t)st->st_mtim.tv_sec, (uint64_t)st->st_mtim.tv_nsec};
	for (int i = 0; i < 3; i++)
		for (int b = 0; b < 8; b++)
			h = (h ^ (parts[i] >> (b * 8) & 0xff)) * 1099511628211ull;
	snprintf(out, n, "#exe/%016llx", (unsigned long long)h);
}

const char *exeicon_get(const char *path)
{
	struct stat st;
	char key[64];
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return NULL;
	make_key(path, &st, key, sizeof key);
	Known *k = find_known(key);
	if (k)
		return k->has ? k->key : NULL;
	if (!started) {
		pthread_t t;
		pthread_attr_t a;
		if (pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) != 0)
			return NULL;
		pthread_attr_init(&a);
		pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
		int r = pthread_create(&t, &a, worker, NULL);
		pthread_attr_destroy(&a);
		if (r != 0) {
			close(wake_fd[0]);
			close(wake_fd[1]);
			wake_fd[0] = wake_fd[1] = -1;
			return NULL;
		}
		ui_watch(wake_fd[0], results, NULL);
		started = 1;
	}
	pthread_mutex_lock(&lock);
	for (Job *j = todo; j; j = j->next)   /* (asked for already) */
		if (!strcmp(j->key, key)) {
			pthread_mutex_unlock(&lock);
			return NULL;
		}
	Job *j = calloc(1, sizeof *j);
	if (j && (j->path = strdup(path)) && (j->key = strdup(key))) {
		Job **pp = &todo;   /* (in the order asked: the list's order, top first) */
		while (*pp)
			pp = &(*pp)->next;
		*pp = j;
		pthread_cond_signal(&wake);
	} else if (j) {
		free(j->path);
		free(j);
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

void exeicon_forget_pending(void)
{
	pthread_mutex_lock(&lock);
	while (todo) {
		Job *j = todo;
		todo = j->next;
		free(j->path);
		free(j->key);
		free(j);
	}
	pthread_mutex_unlock(&lock);
}
