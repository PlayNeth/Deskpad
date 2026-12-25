/* shim.so, preloaded into the desktop and what it starts: the screen's turning off (DPMS: Xvfb has none), the screen saver's
 * and standing by's commands only written down ($DESKTEST_LOG), not done; and time gone by faster: each second left alone
 * counts as a minute, and so does each of a timer of a minute or more ($DESKTEST_FAST). */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/extensions/sync.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

void ui_timer(int ms, void (*fn)(void *arg), void *arg)
{
	static void (*real)(int, void (*)(void *), void *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "ui_timer");
	real(ms >= 60000 && fast() ? ms / 60 : ms, fn, arg);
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
