/* typed: a window that prints what's typed in it, a line for each key: the text it makes, in UTF-8 (nothing for a key that makes none) */
#include <X11/Xlib.h>
#include <X11/Xlocale.h>
#include <X11/Xutil.h>
#include <locale.h>
#include <stdio.h>

int main(void)
{
	setlocale(LC_ALL, "");
	Display *d = XOpenDisplay(NULL);
	if (!d)
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 60, 60, 300, 200, 0, 0, WhitePixel(d, 0));
	XStoreName(d, w, "typed");
	XSetLocaleModifiers("@im=none");
	XIM im = XOpenIM(d, NULL, NULL, NULL);
	XIC ic = im ? XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, w, XNFocusWindow, w, NULL) : NULL;
	if (!ic)
		return 1;
	XSelectInput(d, w, KeyPressMask | FocusChangeMask);
	XMapWindow(d, w);
	for (;;) {
		XEvent e;
		XNextEvent(d, &e);
		if (e.type == MappingNotify)
			XRefreshKeyboardMapping(&e.xmapping);
		if (XFilterEvent(&e, None))
			continue;
		if (e.type == FocusIn)
			XSetICFocus(ic);
		if (e.type != KeyPress)
			continue;
		char t[64];
		KeySym sym;
		Status st;
		int n = Xutf8LookupString(ic, &e.xkey, t, sizeof t - 1, &sym, &st);
		printf("%.*s\n", st == XLookupChars || st == XLookupBoth ? n : 0, t);
	}
}
