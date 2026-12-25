/* middle NAME X [TEXT]: a window as an X program of the old kind has it: a middle-click asks for what's selected (PRIMARY),
 * where TEXT is what's selected in this one. What it hears is printed, a line each: "press N", "release N", "got TEXT", "got
 * nothing", "lost" (what it had selected is let go of). Ends when it's killed. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	Display *d = XOpenDisplay(NULL);
	if (!d || argc < 3)
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	const char *text = argc > 3 ? argv[3] : NULL;
	Atom into = XInternAtom(d, "PASTED", False);
	Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), atoi(argv[2]), 150, 300, 200, 0, 0, WhitePixel(d, 0));
	Window in = XCreateSimpleWindow(d, w, 0, 0, 300, 200, 0, 0, WhitePixel(d, 0));   /* (clicked in a window of its own inside, as toolkits have them) */
	XSizeHints h = {.flags = USPosition | USSize, .x = atoi(argv[2]), .y = 150, .width = 300, .height = 200};
	XSetWMNormalHints(d, w, &h);
	XStoreName(d, w, argv[1]);
	XSelectInput(d, in, ButtonPressMask | ButtonReleaseMask | Button2MotionMask);
	XMapWindow(d, in);
	XMapWindow(d, w);
	if (text)
		XSetSelectionOwner(d, XA_PRIMARY, w, CurrentTime);
	for (;;) {
		XEvent e;
		XNextEvent(d, &e);
		switch (e.type) {
		case ButtonPress:
			printf("press %u\n", e.xbutton.button);
			if (e.xbutton.button == Button2)
				XConvertSelection(d, XA_PRIMARY, XA_STRING, into, w, e.xbutton.time);
			break;
		case ButtonRelease:
			printf("release %u\n", e.xbutton.button);
			break;
		case MotionNotify:
			printf("drag\n");
			break;
		case SelectionClear:
			printf("lost\n");
			break;
		case SelectionRequest: {
			XSelectionRequestEvent *r = &e.xselectionrequest;
			XChangeProperty(d, r->requestor, r->property, XA_STRING, 8, PropModeReplace, (const unsigned char *)text, (int)strlen(text));
			XSelectionEvent n = {.type = SelectionNotify, .requestor = r->requestor, .selection = r->selection, .target = r->target, .property = r->property, .time = r->time};
			XSendEvent(d, r->requestor, False, NoEventMask, (XEvent *)&n);
			break;
		}
		case SelectionNotify: {
			Atom type;
			int fmt;
			unsigned long n, more;
			unsigned char *p = NULL;
			if (e.xselection.property != None &&
			    XGetWindowProperty(d, w, into, 0, 256, True, AnyPropertyType, &type, &fmt, &n, &more, &p) == Success && p)
				printf("got %s\n", (char *)p);
			else
				printf("got nothing\n");
			if (p)
				XFree(p);
			break;
		}
		}
	}
}
