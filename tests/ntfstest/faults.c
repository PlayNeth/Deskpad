/* faults.so (LD_PRELOAD): a disk and a memory that fail. FAIL_WRITE=n: the n-th write; with FAIL_ALL every one after it
 * too; FAIL_MALLOC=n: the n-th request of memory, FAIL_SIZE=n: every one of n bytes; CUT=n: the power cut before the n-th
 * write, and of those since the disk was last told to write everything down (fsync) only some are on it: any of them, as
 * LOSE (a number) has it */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void *__libc_malloc(size_t);

static long asked(const char *name)
{
	const char *v = getenv(name);
	return v ? atol(v) : 0;
}

static int fails(void)
{
	static long which = -1, n;
	if (which < 0)
		which = asked("FAIL_WRITE");
	n++;
	return which && (n == which || (n > which && getenv("FAIL_ALL")));
}

static ssize_t (*real)(int, const void *, size_t, off_t);

/* what was written since the last fsync: where, what was there and what is */
typedef struct { off_t at; size_t n; char *was, *is; } Written;
static Written *w;
static size_t nw;

static void cut(int fd)
{
	unsigned long r = (unsigned long)asked("LOSE") * 2654435761u + 1;
	for (size_t i = nw; i-- > 0;)
		real(fd, w[i].was, w[i].n, w[i].at);
	for (size_t i = 0; i < nw; i++) {
		r ^= r << 13, r ^= r >> 7, r ^= r << 17;
		if (r >> 30 & 1)
			real(fd, w[i].is, w[i].n, w[i].at);
	}
	_exit(137);
}

static void keep(int fd, const void *b, size_t n, off_t at)
{
	static long which = -1, count;
	if (which < 0)
		which = asked("CUT");
	if (!which)
		return;
	if (++count == which)
		cut(fd);
	Written *more = realloc(w, (nw + 1) * sizeof *w), k = {at, n, malloc(n), malloc(n)};
	if (!more || !k.was || !k.is || pread(fd, k.was, n, at) != (ssize_t)n)
		_exit(99);
	memcpy(k.is, b, n);
	w = more, w[nw++] = k;
}

int fsync(int fd)
{
	static int (*down)(int);
	if (!down)
		*(void **)&down = dlsym(RTLD_NEXT, "fsync");
	while (nw)
		nw--, free(w[nw].was), free(w[nw].is);
	return asked("CUT") ? 0 : down(fd);
}

ssize_t pwrite(int fd, const void *b, size_t n, off_t at)
{
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "pwrite");
	if (fails())
		return errno = EIO, -1;
	keep(fd, b, n, at);
	return real(fd, b, n, at);
}

ssize_t pwrite64(int fd, const void *b, size_t n, off_t at)
{
	return pwrite(fd, b, n, at);
}

void *malloc(size_t size)
{
	static long which = -1, n, of;
	if (which < 0)
		which = 0, of = asked("FAIL_SIZE"), which = asked("FAIL_MALLOC");
	if ((which && ++n == which) || (of && size == (size_t)of))
		return errno = ENOMEM, NULL;
	return __libc_malloc(size);
}
