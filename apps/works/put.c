/* A file written whole, or not at all (put.h). */
#include "put.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

int put_file(const char *path, int (*make)(const char *tmp, void *arg), void *arg)
{
	char tmp[PATH_MAX + 16], real[PATH_MAX];
	struct stat st;
	const char *to = realpath(path, real) ? real : path;
	int had = stat(to, &st) == 0;
	if (had && access(to, W_OK) != 0)
		return -1;
	snprintf(tmp, sizeof tmp, "%s.XXXXXX", to);
	int fd = mkstemp(tmp), ok;
	if (fd < 0)
		return -1;
	close(fd), errno = 0;
	ok = make(tmp, arg) == 0;
	if (ok && (fd = open(tmp, O_RDWR | O_CLOEXEC)) >= 0) {   /* (opened again: it may have been made anew) */
		if (had)
			(void)!fchown(fd, st.st_uid, st.st_gid), (void)fchmod(fd, st.st_mode & 07777);
		else {
			mode_t m = umask(022);
			umask(m), (void)fchmod(fd, 0666 & ~m);
		}
		ok = fsync(fd) == 0;
		ok = close(fd) == 0 && ok;
	} else
		ok = 0;
	if (!ok || rename(tmp, to) != 0) {
		int e = errno ? errno : EIO;
		unlink(tmp), errno = e;
		return -1;
	}
	return 0;
}

typedef struct { const void *data; size_t n; } Bytes;
static int bytes_made(const char *tmp, void *arg)
{
	const Bytes *b = arg;
	FILE *f = fopen(tmp, "we");
	int ok = f && fwrite(b->data, 1, b->n, f) == b->n;
	return f && fclose(f) == 0 && ok ? 0 : -1;
}
int put_bytes(const char *path, const void *data, size_t n) { return put_file(path, bytes_made, &(Bytes){data, n}); }
