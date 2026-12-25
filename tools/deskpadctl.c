/* deskpadctl: send Deskpad a command.
 * deskpadctl start-menu | run | show-desktop | reload | minimize | maximize | close | next | next-picture |
 *            activate <title> | end-session logoff|poweroff|reboot | quit */
#include <X11/Xlib.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: deskpadctl start-menu|run|show-desktop|reload|minimize|maximize|close|next|next-picture|activate <title>|end-session logoff/poweroff/reboot|quit\n");
		return 2;
	}
	char cmd[1024] = "";
	for (int i = 1; i < argc; i++) {
		if (i > 1)
			strncat(cmd, " ", sizeof cmd - strlen(cmd) - 1);
		strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 1);
	}
	Display *dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "deskpadctl: can't open the display\n");
		return 1;
	}
	XChangeProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_DESKPAD_COMMAND", False),
	                XInternAtom(dpy, "UTF8_STRING", False), 8, PropModeReplace, (unsigned char *)cmd,
	                (int)strlen(cmd));
	XCloseDisplay(dpy);
	return 0;
}
