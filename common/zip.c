/* Zip files (see zip.h). Everything in the file is checked against its size: it may come from anywhere. */
#include "zip.h"
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_OUT (2ull << 30)   /* (an entry unpacking to more than this is a trap, not a document) */

static unsigned le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

int zip_open(Zip *z, const char *path)
{
	struct stat st;
	memset(z, 0, sizeof *z);
	if ((z->fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return -1;
	int ok = fstat(z->fd, &st) == 0 && st.st_size >= 22;
	z->size = ok ? (size_t)st.st_size : 0;
	if (ok && z->size <= (size_t)256 << 20) {   /* (read, so that another program cutting the file short does no harm; only one that's huge is mapped) */
		uint8_t *d = malloc(z->size);
		size_t n = 0;
		for (ssize_t k; d && n < z->size && (k = read(z->fd, d + n, z->size - n)) > 0;)
			n += (size_t)k;
		if (n == z->size)
			z->map = d;
		else
			free(d), ok = 0;
		close(z->fd), z->fd = -1;
	} else if (ok) {
		void *d = mmap(NULL, z->size, PROT_READ, MAP_PRIVATE, z->fd, 0);
		z->map = d, ok = d != MAP_FAILED;
	}
	if (!ok) {
		if (z->fd >= 0)
			close(z->fd);
		z->map = NULL;
		return -1;
	}
	/* (the directory's end, looked for from the back: a comment may follow it) */
	for (size_t i = z->size - 22, k = 0; k <= 65535; i--, k++) {
		if (le32(z->map + i) == 0x06054b50) {
			z->n = le16(z->map + i + 10);
			z->dir = le32(z->map + i + 16);
			if (z->dir < z->size)
				return 0;
			break;
		}
		if (!i)
			break;
	}
	zip_close(z);
	return -1;
}

void zip_close(Zip *z)
{
	if (z->map) {
		if (z->fd < 0)
			free((void *)(uintptr_t)z->map);
		else
			munmap((void *)(uintptr_t)z->map, z->size), close(z->fd);
	}
	z->map = NULL;
}

int zip_entry(const Zip *z, const char *name, ZipIn *in)
{
	size_t p = z->dir, l = strlen(name);
	memset(in, 0, sizeof *in);
	for (unsigned i = 0; i < z->n && p + 46 <= z->size && le32(z->map + p) == 0x02014b50; i++) {
		const uint8_t *e = z->map + p;
		size_t nl = le16(e + 28), next = p + 46 + nl + le16(e + 30) + le16(e + 32);
		if (nl == l && p + 46 + nl <= z->size && !memcmp(e + 46, name, l)) {
			size_t at = le32(e + 42), packed = le32(e + 20);
			if (at + 30 > z->size || le32(z->map + at) != 0x04034b50 || (le16(e + 8) & 1))   /* (encrypted: no) */
				return -1;
			at += 30 + le16(z->map + at + 26) + (size_t)le16(z->map + at + 28);
			if (at > z->size || packed > z->size - at)
				return -1;
			in->method = (int)le16(e + 10), in->in = z->map + at, in->left = packed, in->max = MAX_OUT, in->told = le32(e + 16);
			if (in->method == 8 && inflateInit2(&in->z, -15) == Z_OK)
				in->on = 1;
			return in->method == 0 || in->on ? 0 : -1;
		}
		p = next;
	}
	return -1;
}

size_t zip_read(void *arg, char *buf, size_t n)
{
	ZipIn *in = arg;
	if (in->done || in->bad)
		return 0;
	if (in->method == 0) {
		n = n < in->left ? n : in->left;
		memcpy(buf, in->in, n);
		in->in += n, in->left -= n;
		in->sum = (uint32_t)crc32(in->sum, (const Bytef *)buf, (uInt)n);
		if (!in->left)
			in->done = 1, in->bad = in->sum != in->told;
		return n;
	}
	in->z.next_out = (Bytef *)buf, in->z.avail_out = (uInt)n;
	while (in->z.avail_out && !in->done) {
		if (!in->z.avail_in && in->left) {
			uInt k = in->left > 1u << 20 ? 1u << 20 : (uInt)in->left;
			in->z.next_in = (Bytef *)in->in, in->z.avail_in = k;
			in->in += k, in->left -= k;
		}
		int r = inflate(&in->z, Z_NO_FLUSH);
		if (r == Z_STREAM_END)
			in->done = 1;
		else if (r != Z_OK) {
			in->bad = 1;
			break;
		}
	}
	size_t got = n - in->z.avail_out;
	in->sum = (uint32_t)crc32(in->sum, (const Bytef *)buf, (uInt)got);
	if ((in->out += got) > in->max || (in->done && in->sum != in->told))
		in->bad = 1;
	return got;
}

void zip_end(ZipIn *in)
{
	if (in->on)
		inflateEnd(&in->z);
	in->on = 0;
}

/* ---------- writing ---------- */

typedef struct { char *name; uint32_t crc, csize, usize, at; int method; } Entry;
struct ZipOut {
	FILE *f;
	char path[4096];
	Entry *e;
	int n, cap, bad, open;
	z_stream z;
	uint8_t buf[65536];
	size_t have;         /* (what's to be packed, gathered: many small writes) */
	uint8_t in[65536];
};

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xffff), put16(p + 2, v >> 16); }

ZipOut *zip_make(const char *path)
{
	ZipOut *z = calloc(1, sizeof *z);
	if (!z)
		return NULL;
	snprintf(z->path, sizeof z->path, "%s", path ? path : "");
	if (!(z->f = path ? fopen(path, "wbe") : tmpfile())) {
		free(z);
		return NULL;
	}
	return z;
}

static void out(ZipOut *z, const void *p, size_t n)
{
	if (n && fwrite(p, 1, n, z->f) != n)
		z->bad = 1;
}

static void flush(ZipOut *z, int last)
{
	Entry *e = &z->e[z->n - 1];
	e->crc = (uint32_t)crc32(e->crc, z->in, (uInt)z->have);
	e->usize += (uint32_t)z->have;
	if (!e->method)
		out(z, z->in, z->have), e->csize += (uint32_t)z->have;
	else {
		z->z.next_in = z->in, z->z.avail_in = (uInt)z->have;
		do {
			z->z.next_out = z->buf, z->z.avail_out = sizeof z->buf;
			if (deflate(&z->z, last ? Z_FINISH : Z_NO_FLUSH) == Z_STREAM_ERROR)
				z->bad = 1;
			size_t got = sizeof z->buf - z->z.avail_out;
			out(z, z->buf, got), e->csize += (uint32_t)got;
		} while (!z->z.avail_out && !z->bad);
	}
	z->have = 0;
}

static void finish(ZipOut *z)
{
	if (!z->open)
		return;
	Entry *e = &z->e[z->n - 1];
	flush(z, 1);
	if (e->method)
		deflateEnd(&z->z);
	uint8_t h[12];
	put32(h, e->crc), put32(h + 4, e->csize), put32(h + 8, e->usize);
	if (fseek(z->f, (long)e->at + 14, SEEK_SET) != 0)
		z->bad = 1;
	out(z, h, 12);
	if (fseek(z->f, 0, SEEK_END) != 0)
		z->bad = 1;
	z->open = 0;
}

void zip_begin(ZipOut *z, const char *name, int packed)
{
	finish(z);
	if (z->n == z->cap) {
		int k = z->cap ? z->cap * 2 : 16;
		Entry *e = realloc(z->e, (size_t)k * sizeof *e);
		if (!e) {
			z->bad = 1;
			return;
		}
		z->e = e, z->cap = k;
	}
	memset(&z->z, 0, sizeof z->z);
	z->e[z->n++] = (Entry){strdup(name), 0, 0, 0, (uint32_t)ftell(z->f), packed ? 8 : 0};
	if (packed && deflateInit2(&z->z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		z->bad = 1;
	uint8_t h[30] = {'P', 'K', 3, 4, 20};
	put16(h + 6, 0x800), put16(h + 8, packed ? 8 : 0), put16(h + 12, 0x21), put16(h + 26, (unsigned)strlen(name));
	out(z, h, 30), out(z, name, strlen(name));
	z->open = 1;
}

void zip_write(ZipOut *z, const void *data, size_t n)
{
	const uint8_t *p = data;
	while (n && z->open) {
		size_t k = sizeof z->in - z->have;
		k = k < n ? k : n;
		memcpy(z->in + z->have, p, k);
		z->have += k, p += k, n -= k;
		if (z->have == sizeof z->in)
			flush(z, 0);
	}
}

void zip_put(ZipOut *z, const char *text) { zip_write(z, text, strlen(text)); }

void zip_printf(ZipOut *z, const char *fmt, ...)
{
	char b[1024], *big = NULL;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n >= (int)sizeof b && (big = malloc((size_t)n + 1))) {   /* (longer than most) */
		va_start(ap, fmt);
		vsnprintf(big, (size_t)n + 1, fmt, ap);
		va_end(ap);
	}
	if (n < 0 || (n >= (int)sizeof b && !big))
		z->bad = 1;
	else
		zip_write(z, big ? big : b, (size_t)n);
	free(big);
}

const char *zip_letter(char c)
{
	return c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' ? "&quot;" : (unsigned char)c < 32 && c != '\n' && c != '\t' ? " " : NULL;   /* (XML has no others) */
}

void zip_text(ZipOut *z, const char *s, size_t n)
{
	for (size_t i = 0, from = 0; i <= n; i++) {
		const char *e = i == n ? "" : zip_letter(s[i]);
		if (e) {
			zip_write(z, s + from, i - from), zip_put(z, e);
			from = i + 1;
		}
	}
}

static int directory(ZipOut *z)   /* (what's in it, at its end) */
{
	finish(z);
	long at = ftell(z->f), size = 0;
	for (int i = 0; i < z->n; i++) {
		Entry *e = &z->e[i];
		uint8_t h[46] = {'P', 'K', 1, 2, 20, 3, 20};
		size_t l = e->name ? strlen(e->name) : 0;
		put16(h + 8, 0x800), put16(h + 10, (unsigned)e->method), put16(h + 14, 0x21), put32(h + 16, e->crc), put32(h + 20, e->csize);
		put32(h + 24, e->usize), put16(h + 28, (unsigned)l), put32(h + 42, e->at);
		out(z, h, 46), out(z, e->name, l), size += 46 + (long)l;
		free(e->name);
	}
	uint8_t h[22] = {'P', 'K', 5, 6};
	put16(h + 8, (unsigned)z->n), put16(h + 10, (unsigned)z->n), put32(h + 12, (uint32_t)size), put32(h + 16, (uint32_t)at);
	out(z, h, 22);
	return z->bad || at < 0 || at > 0xfffffff0L || fflush(z->f) != 0;
}

int zip_make_end(ZipOut *z)
{
	int bad = directory(z);
	if (fsync(fileno(z->f)) != 0)
		bad = 1;
	bad |= fclose(z->f) != 0;
	if (bad)
		unlink(z->path);
	free(z->e), free(z);
	return bad ? -1 : 0;
}

int zip_make_into(ZipOut *z, ZipOut *to)
{
	uint8_t b[16384];
	size_t n;
	int bad = !z || directory(z);
	if (z && !bad)
		rewind(z->f);
	while (!bad && (n = fread(b, 1, sizeof b, z->f)) > 0)
		zip_write(to, b, n);
	if (z)
		bad |= ferror(z->f) != 0, fclose(z->f), free(z->e), free(z);
	to->bad |= bad;
	return bad ? -1 : 0;
}
