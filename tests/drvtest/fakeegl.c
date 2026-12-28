/* An EGL that's made up (libEGL.so.1, found through LD_LIBRARY_PATH): FAKE_EGL says what it does, FAKE_XML is the file with
 * what the driver says of itself */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int is(const char *what)
{
	const char *f = getenv("FAKE_EGL");
	return f && !strcmp(f, what);
}

void *eglGetDisplay(void *native) { return is("nodisplay") ? NULL : (void *)&eglGetDisplay; }

unsigned eglInitialize(void *d, int *major, int *minor)
{
	/* (what a driver may say as it starts, on both) */
	puts("deskpad-driver: ok notme\n<driinfo>"), fflush(stdout);
	fputs("libEGL warning: something\n", stderr);
	if (is("crash"))
		raise(SIGSEGV);
	while (is("hang"))
		pause();
	return !is("noinit");
}

const char *eglQueryString(void *d, int name)
{
	return name == 0x3053 ? "Some\nMaker" : is("nvidia") ? "EGL_KHR_image" : "EGL_KHR_image EGL_MESA_query_driver";
}

static const char *driver_name(void *d) { return "radeonsi"; }

static char *driver_config(void *d)
{
	FILE *f = fopen(getenv("FAKE_XML"), "r");
	size_t cap = 8u << 20;
	char *t = calloc(cap, 1);
	if (f && t && fread(t, 1, cap - 1, f) > 0)
		fclose(f);
	return t;
}

void *eglGetProcAddress(const char *name)
{
	return !strcmp(name, "eglGetDisplayDriverName") ? (void *)driver_name :
	       !strcmp(name, "eglGetDisplayDriverConfig") ? (void *)driver_config : NULL;
}
