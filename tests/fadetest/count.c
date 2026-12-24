/* Preloaded into the window manager: writes down how many colours it has had XRender make, which is one for each frame
   of a menu fading in (effects.c). In $FADECOUNT.PID, as a 32-bit number. */
#define _GNU_SOURCE
#include <X11/extensions/Xrender.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

Picture XRenderCreateSolidFill(Display *dpy, const XRenderColor *c)
{
	static Picture (*real)(Display *, const XRenderColor *);
	static uint32_t *n;
	if (!real) {
		const char *at = getenv("FADECOUNT");
		char p[4096];
		int fd;
		real = (Picture (*)(Display *, const XRenderColor *))dlsym(RTLD_NEXT, "XRenderCreateSolidFill");
		snprintf(p, sizeof p, "%s.%d", at ? at : "/dev/null", (int)getpid());
		if (at && (fd = open(p, O_RDWR | O_CREAT, 0600)) >= 0 && ftruncate(fd, 4) == 0) {
			void *m = mmap(NULL, 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			n = m == MAP_FAILED ? NULL : m;
			close(fd);
		}
	}
	if (n)
		++*n;
	return real(dpy, c);
}
