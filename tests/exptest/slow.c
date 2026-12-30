/* slow.so, preloaded into the desktop and what it starts: a folder called "slow" that never answers, as one on a network that's
 * gone doesn't; and with SLOW_COPY set, copies that take their time */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void hold(const char *path)
{
	size_t n = path ? strlen(path) : 0;
	if (n > 5 && !strcmp(path + n - 5, "/slow"))
		sleep(20);   /* (longer than Explorer waits; gone by the end of the test) */
}

char *realpath(const char *path, char *out)
{
	static char *(*real)(const char *, char *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "realpath");
	hold(path);
	return real(path, out);
}

ssize_t copy_file_range(int in, off64_t *from, int out, off64_t *to, size_t n, unsigned flags)
{
	static ssize_t (*real)(int, off64_t *, int, off64_t *, size_t, unsigned);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "copy_file_range");
	if (getenv("SLOW_COPY"))
		usleep(150000);
	return real(in, from, out, to, n, flags);
}

char *__realpath_chk(const char *path, char *out, size_t size)   /* (the same, where programs are built with _FORTIFY_SOURCE) */
{
	(void)size;
	return realpath(path, out);
}
