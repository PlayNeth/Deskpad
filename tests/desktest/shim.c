/* shim.so, preloaded into the desktop and what it starts: the screen's turning off (DPMS: Xvfb has none), the screen saver's
 * and standing by's commands only written down ($DESKTEST_LOG), not done; time gone by faster: each second left alone
 * counts as a minute, and so does each of a timer of half a minute or more ($DESKTEST_FAST); and the disks there are, and how
 * full, as two files say ($DESKTEST_MOUNTS, a mount table; $DESKTEST_SPACE, lines of "FOLDER MB-IN-ALL MB-LEFT"). What the desktop copies to
 * its windows is written down too, when that's asked for ($DESKTEST_COPIES); and time() can be some ms behind now and
 * then (every third second), as it is where the kernel tells it the time only so often ($DESKTEST_LAG). */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/extensions/sync.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

static void note(const char *fmt, ...)
{
	const char *path = getenv("DESKTEST_LOG");
	FILE *f = path ? fopen(path, "a") : NULL;
	if (!f)
		return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

static int fast(void) { return getenv("DESKTEST_FAST") != NULL; }

Bool DPMSQueryExtension(Display *d, int *e, int *r) { (void)d; *e = *r = 0; return True; }
Bool DPMSCapable(Display *d) { (void)d; return True; }
Status DPMSSetTimeouts(Display *d, unsigned short a, unsigned short b, unsigned short c) { (void)d, (void)b, (void)c; note("screen off after %d", a); return 1; }
Status DPMSEnable(Display *d) { (void)d; return 1; }
Status DPMSDisable(Display *d) { (void)d; note("screen kept on"); return 1; }

Status XSyncQueryCounter(Display *d, XSyncCounter c, XSyncValue *v)
{
	static Status (*real)(Display *, XSyncCounter, XSyncValue *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "XSyncQueryCounter");
	Status ok = real(d, c, v);
	if (ok && fast()) {
		note("left alone %u", XSyncValueLow32(*v));
		XSyncIntToValue(v, (int)XSyncValueLow32(*v) * 60);
	}
	return ok;
}

int clock_gettime(clockid_t id, struct timespec *t)
{
	static int (*real)(clockid_t, struct timespec *);
	static struct timespec first;
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "clock_gettime");
	int r = real(id, t);
	if (id == CLOCK_BOOTTIME && fast()) {
		if (!first.tv_sec)
			first = *t;
		t->tv_sec = first.tv_sec + (t->tv_sec - first.tv_sec) * 60;
	}
	return r;
}

time_t time(time_t *out)
{
	const char *lag = getenv("DESKTEST_LAG");
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	time_t t = ts.tv_sec - (lag && ts.tv_sec % 3 == 0 && ts.tv_nsec / 1000000 < atoi(lag));
	if (out)
		*out = t;
	return t;
}

void ui_timer(int ms, void (*fn)(void *arg), void *arg)
{
	static void (*real)(int, void (*)(void *), void *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "ui_timer");
	real(ms >= 30000 && fast() ? ms / 60 : ms, fn, arg);
}

FILE *fopen(const char *path, const char *mode)
{
	static FILE *(*real)(const char *, const char *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "fopen");
	const char *mounts = strcmp(path, "/proc/self/mountinfo") ? NULL : getenv("DESKTEST_MOUNTS");
	return real(mounts ? mounts : path, mode);
}

int statvfs(const char *path, struct statvfs *v)
{
	static int (*real)(const char *, struct statvfs *);
	const char *space = getenv("DESKTEST_SPACE");
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "statvfs");
	if (!space)
		return real(path, v);
	note("asked of %s", path);
	FILE *f = fopen(space, "r");
	char dir[200];
	unsigned long all, left;
	int found = -1;
	while (f && found && fscanf(f, "%199s %lu %lu", dir, &all, &left) == 3)
		if (!strcmp(dir, path)) {
			memset(v, 0, sizeof *v);
			v->f_frsize = v->f_bsize = 1 << 20, v->f_blocks = all, v->f_bfree = v->f_bavail = left;
			found = 0;
		}
	if (f)
		fclose(f);
	return found;
}

int XCopyArea(Display *d, Drawable from, Drawable to, GC gc, int sx, int sy, unsigned w, unsigned h, int x, int y)
{
	static int (*real)(Display *, Drawable, Drawable, GC, int, int, unsigned, unsigned, int, int);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "XCopyArea");
	if (getenv("DESKTEST_COPIES"))
		note("copied %ux%u", w, h);
	return real(d, from, to, gc, sx, sy, w, h, x, y);
}

int execl(const char *path, const char *arg, ...)
{
	char *argv[8] = {(char *)arg};
	va_list ap;
	va_start(ap, arg);
	for (int i = 1; i < 7 && (argv[i] = va_arg(ap, char *)); i++)
		;
	va_end(ap);
	if (argv[1] && argv[2] && (strstr(argv[2], "deskpad-lock") || strstr(argv[2], "deskpad-session"))) {
		note("run %s", argv[2]);
		_exit(0);
	}
	return execv(path, argv);
}
