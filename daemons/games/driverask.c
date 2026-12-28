/* deskpad-run --driver-options: asks the OpenGL driver of the card in use for its options (EGL_MESA_query_driver) and
 * prints its answer, for common/drvopts.c to read: a line, "deskpad-driver: ok radeonsi", and the driver's XML as it is;
 * or "no-egl", "no-display" or "not-mesa WHOSE" in that line. It's a process of its own because it loads the driver: it may crash
 * there, or take for ever, and nobody else does. EGL is opened as it's used (no headers, no library to link with). */
#define _GNU_SOURCE
#include "driverask.h"
#include "drvopts.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SECONDS 6
#define EGL_VENDOR 0x3053
#define EGL_EXTENSIONS 0x3055

static int out;

static void put(const char *s, size_t n)
{
	while (n) {
		ssize_t w = write(out, s, n);
		if (w <= 0)
			_exit(1);
		s += w, n -= (size_t)w;
	}
}

/* its line said, and the end: at once, without the driver's own tidying up */
static void say(const char *what, const char *who, const char *xml)
{
	char line[128];
	int n = snprintf(line, sizeof line, "deskpad-driver: %s %.64s", what, who ? who : "");
	for (int i = 0; i < n; i++)
		if ((unsigned char)line[i] < ' ')
			line[i] = ' ';
	line[n++] = '\n';
	put(line, (size_t)n);
	if (xml)
		put(xml, strlen(xml));
	_exit(0);
}

void driver_ask(void)
{
	/* (it may be started with the signal blocked, or ignored) */
	sigset_t s;
	sigemptyset(&s);
	sigaddset(&s, SIGALRM);
	signal(SIGALRM, SIG_DFL);
	sigprocmask(SIG_UNBLOCK, &s, NULL);
	alarm(SECONDS);
	/* (what the driver prints isn't the answer) */
	out = fcntl(1, F_DUPFD_CLOEXEC, 3);
	int nul = open("/dev/null", O_WRONLY | O_CLOEXEC);
	if (out < 0 || nul < 0)
		_exit(1);
	dup2(nul, 1), dup2(nul, 2);

	void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!egl)
		say("no-egl", NULL, NULL);
	void *(*get_proc)(const char *);
	void *(*get_display)(void *);
	unsigned (*initialize)(void *, int *, int *);
	const char *(*query)(void *, int);
	*(void **)&get_proc = dlsym(egl, "eglGetProcAddress");
	*(void **)&get_display = dlsym(egl, "eglGetDisplay");
	*(void **)&initialize = dlsym(egl, "eglInitialize");
	*(void **)&query = dlsym(egl, "eglQueryString");
	if (!get_proc || !get_display || !initialize || !query)
		say("no-egl", NULL, NULL);
	void *dpy = get_display(NULL);
	if (!dpy || !initialize(dpy, NULL, NULL))
		say("no-display", NULL, NULL);
	const char *ext = query(dpy, EGL_EXTENSIONS), *vendor = query(dpy, EGL_VENDOR);
	const char *(*name)(void *) = NULL;
	char *(*config)(void *) = NULL;
	if (ext && strstr(ext, "EGL_MESA_query_driver")) {
		*(void **)&name = get_proc("eglGetDisplayDriverName");
		*(void **)&config = get_proc("eglGetDisplayDriverConfig");
	}
	const char *driver = name && config ? name(dpy) : NULL, *xml = driver ? config(dpy) : NULL;
	if (!xml)
		say("not-mesa", vendor, NULL);
	say("ok", driver, xml);
}
