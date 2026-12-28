/* Thumbnails: Explorer's View > Thumbnails, Picture Viewer's strip of the folder's pictures. They're the
 * freedesktop.org kind, shared with other file managers: ~/.cache/thumbnails/normal/<MD5 of the file's URI>.png,
 * good while their Thumb::MTime is the file's. A missing one is made by `deskpad-media --thumbnail` in a process of
 * its own (a damaged file can't take Explorer down with it), two at a time on threads of their own; a file it
 * can't do is remembered in thumbnails/fail/deskpad, so it isn't tried again until it changes. */
#define _GNU_SOURCE
#include "thumbs.h"
#include "checksum.h"
#include "config.h"
#include "icons.h"
#include "ui.h"

#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <png.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PX 96          /* (the view's frames) */
#define WORKERS 2
#define MAX_SIDE 1024  /* (a cached thumbnail bigger than this isn't one) */
#define FAR_MAX (256LL << 20)   /* (a file bigger than this on a network share or a removable disk: not read for one) */
#define KEEP 400       /* thumbnails kept on the X server (36 KB each) besides the folder's on show: the least lately
                          shown go first */

extern char **environ;

/* the URI thumbnails are named by: file://, the path escaped as GLib escapes it (so others' are found too) */
void thumbs_uri(const char *path, char *out, size_t n)
{
	size_t k = (size_t)snprintf(out, n, "file://");
	for (const unsigned char *p = (const unsigned char *)path; *p && k + 4 < n; p++)
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
		    strchr("-_.!~*'()/&=:@+$,", *p))
			out[k++] = (char)*p;
		else
			k += (size_t)snprintf(out + k, n - k, "%%%02X", *p);
	out[k] = 0;
}

/* ---------- the cache ---------- */

static char cache_dir[4096];   /* (~/.cache/thumbnails) */

/* a cached thumbnail, if it's this file's as it is now */
static int read_thumb(const char *file, const char *uri, long long mtime, Thumb *t)
{
	*t = (Thumb){0};
	FILE *f = fopen(file, "rb");
	if (!f)
		return 0;
	png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL, end = png ? png_create_info_struct(png) : NULL;
	uint32_t *volatile px = NULL;   /* (set after setjmp, read when libpng jumps back) */
	png_bytep *volatile rows = NULL;
	if (!info || !end || setjmp(png_jmpbuf(png))) {
		free(px);
		free(rows);
		png_destroy_read_struct(&png, &info, &end);
		fclose(f);
		return 0;
	}
	png_init_io(png, f);
	png_read_info(png, info);
	png_uint_32 pw = png_get_image_width(png, info), ph = png_get_image_height(png, info);
	if (!pw || !ph || pw > MAX_SIDE || ph > MAX_SIDE)
		png_error(png, "size");
	png_set_expand(png);
	png_set_strip_16(png);
	png_set_gray_to_rgb(png);
	png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
	png_set_bgr(png);   /* (B G R A in memory: 0xAARRGGBB read as a little-endian word) */
	png_read_update_info(png, info);
	px = malloc((size_t)pw * ph * 4);
	rows = malloc(ph * sizeof *rows);
	if (!px || !rows)
		png_error(png, "memory");
	for (png_uint_32 y = 0; y < ph; y++)
		rows[y] = (png_bytep)(px + (size_t)y * pw);
	png_read_image(png, rows);
	png_read_end(png, end);
	/* (Thumb::MTime must be the file's; the URI too, when it says one) */
	int ok_time = 0, ok_uri = 1;
	png_infop infos[2] = {info, end};
	for (int k = 0; k < 2; k++) {
		png_textp text;
		int nt = 0;
		png_get_text(png, infos[k], &text, &nt);
		for (int i = 0; i < nt; i++) {
			if (!strcmp(text[i].key, "Thumb::MTime"))
				ok_time = strtoll(text[i].text, NULL, 10) == mtime;
			else if (!strcmp(text[i].key, "Thumb::URI"))
				ok_uri = !strcmp(text[i].text, uri);
			else if (!strcmp(text[i].key, "Thumb::Image::Width"))
				t->full_w = atoi(text[i].text);
			else if (!strcmp(text[i].key, "Thumb::Image::Height"))
				t->full_h = atoi(text[i].text);
			else if (!strcmp(text[i].key, "Thumb::Movie::Length"))
				t->seconds = strtod(text[i].text, NULL);
		}
	}
	free(rows);
	png_destroy_read_struct(&png, &info, &end);
	fclose(f);
	if (!ok_time || !ok_uri) {
		free(px);
		return 0;
	}
	if (t->full_w < 1 || t->full_h < 1)
		t->full_w = t->full_h = 0;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	for (size_t i = 0; i < (size_t)pw * ph; i++)
		px[i] = __builtin_bswap32(px[i]);
#endif
	t->px = px, t->w = (int)pw, t->h = (int)ph;
	return 1;
}

int thumbs_save(const char *out, const uint8_t *px, const char *path, long long mtime, const Thumb *t)
{
	FILE *f = fopen(out, "wb");
	if (!f)
		return -1;
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;
	if (!info || setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		fclose(f);
		unlink(out);
		return -1;
	}
	png_init_io(png, f);
	png_set_IHDR(png, info, (png_uint_32)t->w, (png_uint_32)t->h, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
	             PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	char uri[12288], mt[32], fw[16], fh[16], len[32];
	thumbs_uri(path, uri, sizeof uri);
	snprintf(mt, sizeof mt, "%lld", mtime);
	png_text text[6] = {{.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::URI", .text = uri},
	                    {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::MTime", .text = mt},
	                    {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Software", .text = "Deskpad"}};
	int n = 3;
	if (t->full_w > 0 && t->full_h > 0) {
		snprintf(fw, sizeof fw, "%d", t->full_w), snprintf(fh, sizeof fh, "%d", t->full_h);
		text[n++] = (png_text){.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::Image::Width", .text = fw};
		text[n++] = (png_text){.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::Image::Height", .text = fh};
	}
	if (t->seconds >= 1) {   /* (whole seconds, as the spec has it) */
		snprintf(len, sizeof len, "%.0f", t->seconds);
		text[n++] = (png_text){.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::Movie::Length", .text = len};
	}
	png_set_text(png, info, text, n);
	png_write_info(png, info);
	for (int y = 0; y < t->h; y++)
		png_write_row(png, px + (size_t)y * (size_t)t->w * 4);
	png_write_end(png, info);
	png_destroy_write_struct(&png, &info);
	return fclose(f) == 0 ? 0 : -1;
}

/* "couldn't": an empty PNG with the file's URI and time, where the spec keeps failures */
static void write_failure(const char *file, const char *uri, long long mtime)
{
	char tmp[4300];
	snprintf(tmp, sizeof tmp, "%s.%ld.tmp", file, (long)getpid());
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return;
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;
	if (!info || setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		fclose(f);
		unlink(tmp);
		return;
	}
	png_init_io(png, f);
	png_set_IHDR(png, info, 1, 1, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
	             PNG_FILTER_TYPE_DEFAULT);
	char mt[32];
	snprintf(mt, sizeof mt, "%lld", mtime);
	png_text text[2] = {{.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::URI", .text = (char *)uri},
	                    {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::MTime", .text = mt}};
	png_set_text(png, info, text, 2);
	png_write_info(png, info);
	png_byte row[4] = {0};
	png_write_row(png, row);
	png_write_end(png, info);
	png_destroy_write_struct(&png, &info);
	if (fclose(f) != 0 || rename(tmp, file) != 0)
		unlink(tmp);
}

/* on a network share, or on a disk that can be taken out: slow to read, and not the user's own */
static int far_away(const char *path)
{
	static const char *const removable[] = {"/run/media/", "/media/", "/mnt/"};
	for (size_t i = 0; i < sizeof removable / sizeof *removable; i++)
		if (!strncmp(path, removable[i], strlen(removable[i])))
			return 1;
	struct statfs fs;
	if (statfs(path, &fs) != 0)
		return 1;
	switch ((unsigned long)fs.f_type) {
	case 0x6969:       /* NFS */
	case 0xff534d42:   /* CIFS */
	case 0xfe534d42:   /* SMB2 */
	case 0x517b:       /* SMB */
	case 0x65735546:   /* FUSE (sshfs, phones, gvfs) */
	case 0x01021997:   /* 9P */
	case 0x00c36400:   /* Ceph */
	case 0x5346414f:   /* AFS */
	case 0x4d44:       /* FAT */
	case 0x2011bab0:   /* exFAT */
	case 0x5346544e:   /* NTFS */
	case 0x7366746e:   /* NTFS3 */
	case 0x9660:       /* ISO 9660 */
	case 0x15013346:   /* UDF */
		return 1;
	}
	return 0;
}

/* deskpad-media --thumbnail (or another's that makes them), given 15 seconds (a film on a slow disk, say). 0: made; 1: it
   couldn't; -1: it couldn't be tried, or wasn't wanted any more */
static int make_thumb(const char *path, const char *out, int px, const char *maker, int (*stop)(void *), void *arg)
{
	char size[16];
	snprintf(size, sizeof size, "%d", px);
	char *argv[] = {(char *)(maker ? maker : "deskpad-media"), "--thumbnail", (char *)path, (char *)out, size, NULL};
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addclosefrom_np(&fa, 3);   /* (nothing of Explorer's but those) */
	pid_t pid;
	int r = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (r != 0)
		return -1;
	int status = 0, unwanted = 0;
	for (int t = 0; t < 1500 && !(unwanted = stop && stop(arg)); t++) {
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid)
			return !WIFEXITED(status) ? 1 : WEXITSTATUS(status) == THUMBS_NOT_NOW ? -1 : WEXITSTATUS(status) != 0;
		if (w < 0 && errno != EINTR)
			return -1;
		struct timespec ts = {0, 10 * 1000000};
		nanosleep(&ts, NULL);
	}
	kill(pid, SIGKILL);
	waitpid(pid, &status, 0);
	return unwanted ? -1 : 1;
}

/* the thumbnail in the middle of a square at least PX wide (bigger ones shrink to the frame, smaller stay as they
   are): straight ARGB, transparent round it */
static uint32_t *square(const uint32_t *px, int w, int h, int *side)
{
	int s = w > h ? w : h;
	s = s < PX ? PX : s;
	uint32_t *out = calloc((size_t)s * s, 4);
	if (!out)
		return NULL;
	int ox = (s - w) / 2, oy = (s - h) / 2;
	for (int y = 0; y < h; y++)
		memcpy(out + (size_t)(oy + y) * s + ox, px + (size_t)y * w, (size_t)w * 4);
	*side = s;
	return out;
}

/* the picture as a 32-pixel icon: shrunk to fit inside a one-pixel gray frame (each pixel the average of what it
   covers), in the middle, transparent round it. Straight ARGB in, straight out */
static void framed_icon(const uint32_t *px, int w, int h, uint32_t *out)
{
	memset(out, 0, 32 * 32 * 4);
	int big = w > h ? w : h, room = 30;
	double k = big > room ? (double)room / big : 1.0;
	int tw = (int)(w * k + 0.5), th = (int)(h * k + 0.5);
	tw = tw < 1 ? 1 : tw, th = th < 1 ? 1 : th;
	int ox = (32 - tw) / 2, oy = (32 - th) / 2;
	for (int y = 0; y < th; y++) {
		int y0 = y * h / th, y1 = (y + 1) * h / th;
		y1 = y1 > y0 ? y1 : y0 + 1;
		for (int x = 0; x < tw; x++) {
			int x0 = x * w / tw, x1 = (x + 1) * w / tw;
			x1 = x1 > x0 ? x1 : x0 + 1;
			/* (premultiplied while summed: transparent pixels don't darken their neighbours. A block is at most
			   35 x 35 pixels of a cached thumbnail (1024 at most): its sums fit 32 bits) */
			unsigned long long a = 0, r = 0, g = 0, b = 0, n = (unsigned long long)(y1 - y0) * (unsigned long long)(x1 - x0);
#ifdef __SSE2__
			const __m128i zero = _mm_setzero_si128();
			const __m128i alpha_lane = _mm_set_epi16(-1, 0, 0, 0, -1, 0, 0, 0), ones = _mm_set1_epi16(1);
			__m128i acc = zero;   /* (b, g, r, a: each times its alpha but alpha itself) */
			for (int sy = y0; sy < y1; sy++) {
				const uint32_t *row = px + (size_t)sy * w;
				int sx = x0;
				for (; sx + 2 <= x1; sx += 2) {
					__m128i v = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(row + sx)), zero);
					__m128i m = _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0xff), 0xff);
					m = _mm_or_si128(_mm_andnot_si128(alpha_lane, m), _mm_and_si128(alpha_lane, ones));
					__m128i pr = _mm_mullo_epi16(v, m);
					acc = _mm_add_epi32(acc, _mm_unpacklo_epi16(pr, zero));
					acc = _mm_add_epi32(acc, _mm_unpackhi_epi16(pr, zero));
				}
				for (; sx < x1; sx++) {
					__m128i v = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)row[sx]), zero);
					__m128i m = _mm_shufflelo_epi16(v, 0xff);
					m = _mm_or_si128(_mm_andnot_si128(alpha_lane, m), _mm_and_si128(alpha_lane, ones));
					acc = _mm_add_epi32(acc, _mm_unpacklo_epi16(_mm_mullo_epi16(v, m), zero));
				}
			}
			uint32_t sum[4];
			_mm_storeu_si128((__m128i *)sum, acc);
			b = sum[0], g = sum[1], r = sum[2], a = sum[3];
#else
			for (int sy = y0; sy < y1; sy++)
				for (int sx = x0; sx < x1; sx++) {
					uint32_t p = px[(size_t)sy * w + sx], pa = p >> 24;
					a += pa, r += ((p >> 16) & 255) * pa, g += ((p >> 8) & 255) * pa, b += (p & 255) * pa;
				}
#endif
			uint32_t A = (uint32_t)(a / n);
			out[(oy + y) * 32 + ox + x] = !a ? 0
			    : A << 24 | (uint32_t)(r / a) << 16 | (uint32_t)(g / a) << 8 | (uint32_t)(b / a);
		}
	}
	const uint32_t edge = 0xff808080;
	for (int x = ox - 1; x <= ox + tw; x++)
		out[(oy - 1) * 32 + x] = out[(oy + th) * 32 + x] = edge;
	for (int y = oy - 1; y <= oy + th; y++)
		out[y * 32 + ox - 1] = out[y * 32 + ox + tw] = edge;
}

/* ---------- the threads ---------- */

typedef struct Job {
	char *path;
	long long mtime;
	uint32_t *px;   /* (the result: side x side) */
	int side;
	uint32_t small[32 * 32];   /* (and as an icon: in a thin frame, for Large Icons) */
	struct Job *next;
} Job;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static Job *todo, *done;
static int wake_fd[2] = {-1, -1}, started;
static void (*arrived)(void);

int thumbs_read(const char *path, long long mtime, int size, const char *maker, int (*stop)(void *), void *arg, Thumb *t)
{
	char uri[12288], name[SUM_HEX], file[4200], fail[4200];
	*t = (Thumb){0};
	if (!*cache_dir)
		return 0;
	thumbs_uri(path, uri, sizeof uri);
	Sum md5;
	sum_start(&md5, SUM_MD5), sum_add(&md5, uri, strlen(uri)), sum_end(&md5, name);
	const char *sub = size <= 128 ? "normal" : size <= 256 ? "large" : size <= 512 ? "x-large" : "xx-large";
	snprintf(file, sizeof file, "%s/%s/%s.png", cache_dir, sub, name);
	snprintf(fail, sizeof fail, "%s/fail/deskpad/%s.png", cache_dir, name);
	if (read_thumb(file, uri, mtime, t))
		return 1;
	if (read_thumb(fail, uri, mtime, t)) {   /* (tried before, as it is now: no) */
		free(t->px);
		*t = (Thumb){0};
		return 0;
	}
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_size > FAR_MAX && far_away(path)))
		return 0;
	char dir[4200], tmp[4300];
	snprintf(dir, sizeof dir, "%s/%s", cache_dir, sub);
	config_make_dirs(dir, 0700, 0700);
	snprintf(tmp, sizeof tmp, "%s.%ld.%lx.tmp", file, (long)getpid(), (unsigned long)pthread_self());
	int r = make_thumb(path, tmp, size, maker, stop, arg), have = 0;
	if (r == 0 && (rename(tmp, file) == 0))
		have = read_thumb(file, uri, mtime, t);
	else
		unlink(tmp);
	if (!have && r == 1) {   /* (it ran and couldn't: remembered; not when it couldn't be run at all) */
		snprintf(dir, sizeof dir, "%s/fail/deskpad", cache_dir);
		config_make_dirs(dir, 0700, 0700);
		write_failure(fail, uri, mtime);
	}
	return have;
}

static void work(Job *j)
{
	Thumb t;
	if (thumbs_read(j->path, j->mtime, 128, NULL, NULL, NULL, &t)) {
		j->px = square(t.px, t.w, t.h, &j->side);
		framed_icon(t.px, t.w, t.h, j->small);
		free(t.px);
	}
}

static void *worker(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&lock);
		while (!todo)
			pthread_cond_wait(&cond, &lock);
		Job *j = todo;
		todo = j->next;
		pthread_mutex_unlock(&lock);
		work(j);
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

/* the files asked about: their key (registered with the icon cache when it has a thumbnail), or none */
typedef struct { char *path, *key; long long mtime; int state; unsigned used, folder; } Known;
/* (state: 0 asked, 1 has one, 2 none; used: when it was last asked about; folder: in which folder shown) */
static Known *known;
static int nknown, cknown, nregistered;
static unsigned use_clock, folder = 1;

/* past KEEP: the ones shown least lately let go (asked for again, from the disk's cache, if they're wanted) */
static void evict(void)
{
	int showing = 0;
	for (int i = 0; i < nknown; i++)
		showing += known[i].state == 1 && known[i].folder == folder;
	while (nregistered - showing > KEEP) {   /* (the folder on show keeps all of its own) */
		Known *old = NULL;
		for (int i = 0; i < nknown; i++)
			if (known[i].state == 1 && known[i].folder != folder && (!old || known[i].used < old->used))
				old = &known[i];
		if (!old)
			break;
		icons_forget(old->key);
		old->state = 0;
		old->mtime = -1;
		nregistered--;
	}
}

static Known *find(const char *path)
{
	for (int i = nknown - 1; i >= 0; i--)
		if (!strcmp(known[i].path, path))
			return &known[i];
	return NULL;
}

static void results(void *arg)
{
	(void)arg;
	char buf[256];
	while (read(wake_fd[0], buf, sizeof buf) > 0) {
	}
	pthread_mutex_lock(&lock);
	Job *j = done;
	done = NULL;
	pthread_mutex_unlock(&lock);
	int any = 0;
	while (j) {
		Job *next = j->next;
		Known *k = find(j->path);
		if (k && k->mtime == j->mtime) {
			if (j->px) {   /* (the frames' size, and the icons' for Large Icons) */
				icons_register(k->key, PX, j->px, j->side, j->side);
				icons_register(k->key, 32, j->small, 32, 32);
			}
			nregistered += j->px && k->state != 1;
			if (!j->px)
				icons_forget(k->key);   /* (one it had before it changed: gone) */
			k->state = j->px ? 1 : 2;
			any |= j->px != NULL;
		}
		free(j->px);
		free(j->path);
		free(j);
		j = next;
	}
	evict();
	if (any && arrived)
		arrived();
}

void thumbs_init(void (*on_arrived)(void))
{
	arrived = on_arrived;
	config_cache_path(cache_dir, sizeof cache_dir, "thumbnails");
}

static void start(void)
{
	if (started || pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) != 0)
		return;
	started = 1;
	ui_watch(wake_fd[0], results, NULL);
	for (int i = 0; i < WORKERS; i++) {
		pthread_t t;
		if (pthread_create(&t, NULL, worker, NULL) == 0)
			pthread_detach(t);
	}
}

const char *thumbs_get(const char *path)
{
	struct stat st;
	if (!*cache_dir || stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return NULL;
	long long mtime = (long long)st.st_mtime;
	Known *k = find(path);
	if (k)
		k->used = ++use_clock, k->folder = folder;
	if (k && k->mtime == mtime)
		return k->state == 1 ? k->key : NULL;
	if (!k) {
		if (nknown == cknown) {
			int c = cknown ? cknown * 2 : 64;
			Known *nk = realloc(known, (size_t)c * sizeof *nk);
			if (!nk)
				return NULL;
			known = nk;
			cknown = c;
		}
		char *p = strdup(path), *key = NULL;
		if (!p || asprintf(&key, "#thumb/%d", nknown) < 0) {
			free(p);
			return NULL;
		}
		k = &known[nknown++];
		*k = (Known){p, key, mtime, 0, ++use_clock, folder};
	}
	k->mtime = mtime;   /* (changed since: made again) */
	if (k->state == 1)
		nregistered--;   /* (its picture is replaced when the new one comes) */
	k->state = 0;
	start();
	Job *j = calloc(1, sizeof *j);
	if (!j || !(j->path = strdup(path))) {
		free(j);
		return NULL;
	}
	j->mtime = mtime;
	pthread_mutex_lock(&lock);
	Job **tail = &todo;   /* (in the order asked: the folder's first ones first) */
	while (*tail)
		tail = &(*tail)->next;
	*tail = j;
	pthread_cond_signal(&cond);
	pthread_mutex_unlock(&lock);
	return NULL;
}

void thumbs_forget_pending(void)
{
	folder++;
	pthread_mutex_lock(&lock);
	while (todo) {
		Job *j = todo;
		todo = j->next;
		Known *k = find(j->path);
		if (k && k->state == 0)
			k->mtime = -1;   /* (asked again, when its folder is shown again) */
		free(j->path);
		free(j);
	}
	pthread_mutex_unlock(&lock);
}
