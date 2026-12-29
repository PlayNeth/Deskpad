/* Preloaded into Deskpad: a connection to the X server opened by any thread but the first is written down in the file $OPENED
 * names. Xlib keeps a lock while it opens one: were the first thread holding the server just then, each would wait for the
 * other for ever, and the whole screen with them. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

void *XOpenDisplay(const char *name)
{
	void *(*real)(const char *) = (void *(*)(const char *))dlsym(RTLD_NEXT, "XOpenDisplay");
	const char *to = getenv("OPENED");
	FILE *f = to && syscall(SYS_gettid) != getpid() ? fopen(to, "a") : NULL;
	if (f) {
		fprintf(f, "%s: a connection to the X server opened by a thread\n", program_invocation_short_name);
		fclose(f);
	}
	return real(name);
}
