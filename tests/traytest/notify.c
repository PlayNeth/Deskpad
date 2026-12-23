/* sends the update tray the window's notice: code 1, "updates installed" (as tray_notify_updated does) */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d)
		return 1;
	Atom me = XInternAtom(d, "_DESKPAD_UPDATES_TRAY", False), ctrl = XInternAtom(d, "_DESKPAD_UPDATES_CTRL", False);
	Window cur = XGetSelectionOwner(d, me);
	if (cur == None)
		return 2;
	XClientMessageEvent e = {.type = ClientMessage, .window = cur, .message_type = ctrl, .format = 32};
	e.data.l[0] = argc > 1 ? atol(argv[1]) : 1;
	XSendEvent(d, cur, False, NoEventMask, (XEvent *)&e);
	XCloseDisplay(d);
	return 0;
}
