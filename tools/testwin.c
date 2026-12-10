/* testwin: an app-like window for trying Deskpad out (and for screenshots).
 * testwin [--title T] [--size WxH] [--kind notepad|dialog|grid] [--iconic] [--maximized] [--fixed] */
#include "draw.h"
#include "font.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Display *dpy;
static Window win;
static BFont *font, *bold;
static Surface buf;
static int W = 420, H = 300;
static int csd;   /* --csd: no window manager frame; its own flat title bar, like a GTK headerbar app */
static int gtkapp; /* --gtkapp: names a GtkApplication id on the window, as GTK apps do */
static char *wm_class;   /* --class NAME: its WM_CLASS (to stand in for different programs) */
static unsigned long icon_rgb;   /* --icon RRGGBB: a _NET_WM_ICON (a coloured disc, 32x32) */
static const char *kind = "notepad";
static const char *title = "Untitled - Notepad";

static void text(int x, int y, RGB c, const char *s)
{
	font_draw(font, &buf, x, y, c, s, -1);
}

static void paint(void)
{
	surface_ensure(&buf, W, H);
	Pixmap pm = buf.pm;
	fill(pm, 0, 0, W, H, C_FACE);
	if (!strcmp(kind, "dialog")) {
		/* a message box: icon, text, OK */
		fill(pm, 22, 22, 32, 32, (RGB){255, 255, 255});
		bevel(pm, 22, 22, 32, 32, BEVEL_THIN_IN);
		font_draw(bold, &buf, 34, 44, (RGB){10, 36, 106}, "i", -1);
		text(70, 36, C_TEXT, "The document has been saved.");
		text(70, 52, C_TEXT, "Deskpad draws this dialog's frame.");
		int bx = W / 2 - 37, by = H - 40;
		fill(pm, bx, by, 75, 23, C_FACE);
		line(pm, bx - 1, by - 1, bx + 75, by - 1, C_TEXT);   /* default button: black outline */
		line(pm, bx - 1, by - 1, bx - 1, by + 23, C_TEXT);
		line(pm, bx + 75, by - 1, bx + 75, by + 23, C_TEXT);
		line(pm, bx - 1, by + 23, bx + 75, by + 23, C_TEXT);
		bevel(pm, bx, by, 75, 23, BEVEL_RAISED);
		text(bx + 30, by + 16, C_TEXT, "OK");
	} else if (!strcmp(kind, "grid")) {
		/* a file manager: toolbar, address bar, icons */
		text(6, 15, C_TEXT, "File   Edit   View   Favorites   Tools   Help");
		line(pm, 0, 20, W, 20, C_SHADOW);
		line(pm, 0, 21, W, 21, C_HILIGHT);
		text(6, 38, C_TEXT, "Address");
		fill(pm, 56, 26, W - 62, 19, (RGB){255, 255, 255});
		bevel(pm, 56, 26, W - 62, 19, BEVEL_SUNKEN);
		text(61, 40, C_TEXT, "/home/user/Documents");
		fill(pm, 2, 50, W - 4, H - 72, (RGB){255, 255, 255});
		bevel(pm, 2, 50, W - 4, H - 72, BEVEL_SUNKEN);
		static const char *names[] = {"Projects", "Music", "Wine", "notes.txt", "deskpad.png", "budget.ods"};
		for (int i = 0; i < 6; i++) {
			int x = 22 + (i % 4) * 90, y = 64 + (i / 4) * 70;
			RGB folder = {235, 200, 80};
			if (i < 3) {
				fill(pm, x + 14, y + 4, 12, 4, folder);
				fill(pm, x + 14, y + 7, 32, 22, folder);
				line(pm, x + 14, y + 28, x + 45, y + 28, (RGB){160, 120, 30});
			} else {
				fill(pm, x + 18, y + 2, 24, 30, (RGB){255, 255, 255});
				bevel(pm, x + 18, y + 2, 24, 30, BEVEL_THIN_IN);
				for (int k = 0; k < 4; k++)
					line(pm, x + 22, y + 9 + k * 5, x + 37, y + 9 + k * 5, (RGB){160, 160, 160});
			}
			int tw = font_width(font, names[i], -1);
			text(x + 30 - tw / 2, y + 46, C_TEXT, names[i]);
		}
		fill(pm, 2, H - 20, W - 4, 18, C_FACE);
		bevel(pm, 2, H - 20, W - 4, 18, BEVEL_THIN_IN);
		text(8, H - 7, C_TEXT, "6 object(s)");
	} else {
		/* a text editor: menu bar, white page, status bar */
		text(6, 15, C_TEXT, "File   Edit   Format   View   Help");
		fill(pm, 0, 21, W, H - 21, (RGB){255, 255, 255});
		bevel(pm, 0, 21, W, H - 21, BEVEL_SUNKEN);
		static const char *lines[] = {
		    "Deskpad proof of concept",
		    "",
		    "- frames drawn by the window manager",
		    "- caption gradient, bevels, buttons",
		    "- taskbar with Start, tasks and clock",
		    "",
		    "Text is FreeType + XRender, no Xft.",
		};
		for (int i = 0; i < 7; i++)
			text(6, 40 + i * 15, C_TEXT, lines[i]);
	}
	if (csd) {   /* a modern-looking headerbar: flat dark gray, its own three buttons on the right */
		fill(pm, 0, 0, W, 30, (RGB){48, 48, 48});
		font_draw(bold, &buf, 10, 19, (RGB){230, 230, 230}, title, -1);
		for (int i = 0; i < 3; i++)
			fill(pm, W - 30 * (i + 1), 7, 16, 16, (RGB){90, 90, 90});
	}
	XCopyArea(dpy, pm, win, draw_gc(), 0, 0, (unsigned)W, (unsigned)H, 0, 0);
	XFlush(dpy);
}

int main(int argc, char **argv)
{
	int iconic = 0, maximized = 0, fixed = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--title") && i + 1 < argc)
			title = argv[++i];
		else if (!strcmp(argv[i], "--size") && i + 1 < argc)
			sscanf(argv[++i], "%dx%d", &W, &H);
		else if (!strcmp(argv[i], "--kind") && i + 1 < argc)
			kind = argv[++i];
		else if (!strcmp(argv[i], "--iconic"))
			iconic = 1;
		else if (!strcmp(argv[i], "--maximized"))
			maximized = 1;
		else if (!strcmp(argv[i], "--csd"))
			csd = 1;
		else if (!strcmp(argv[i], "--gtkapp"))
			gtkapp = 1;
		else if (!strcmp(argv[i], "--class") && i + 1 < argc)
			wm_class = argv[++i];
		else if (!strcmp(argv[i], "--icon") && i + 1 < argc)
			icon_rgb = strtoul(argv[++i], NULL, 16);
		else if (!strcmp(argv[i], "--fixed"))
			fixed = 1;
	}
	if (!(dpy = XOpenDisplay(NULL)))
		return 1;
	int scr = DefaultScreen(dpy);
	draw_init(dpy, scr);
	font = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=11");
	bold = font_open(dpy, "Tahoma,Liberation Sans,DejaVu Sans:pixelsize=11:bold");
	if (!font || !bold)
		return 1;
	win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, (unsigned)W, (unsigned)H, 0, 0, pixel(C_FACE));
	XSelectInput(dpy, win, ExposureMask | StructureNotifyMask | ButtonPressMask);
	if (gtkapp) {
		const char *id = "org.example.Testwin";
		XChangeProperty(dpy, win, XInternAtom(dpy, "_GTK_APPLICATION_ID", False), XInternAtom(dpy, "UTF8_STRING", False), 8, PropModeReplace,
		                (const unsigned char *)id, (int)strlen(id));
	}
	if (icon_rgb) {
		static long icon[2 + 32 * 32];
		icon[0] = icon[1] = 32;
		for (int y = 0; y < 32; y++)
			for (int x = 0; x < 32; x++) {
				int dx = x - 16, dy = y - 16, d2 = dx * dx + dy * dy;
				icon[2 + y * 32 + x] = d2 < 14 * 14 ? (long)(0xff000000UL | icon_rgb) : d2 < 15 * 15 ? 0xff000000L : 0;
			}
		XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
		                (unsigned char *)icon, 2 + 32 * 32);
	}
	if (csd) {
		long motif[5] = {2, 0, 0, 0, 0};   /* flags: decorations; decorations: none */
		Atom mh = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
		XChangeProperty(dpy, win, mh, mh, 32, PropModeReplace, (unsigned char *)motif, 5);
	}
	Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False), utf8, 8, PropModeReplace,
	                (const unsigned char *)title, (int)strlen(title));
	XStoreName(dpy, win, title);
	XClassHint ch = {wm_class ? wm_class : "testwin", wm_class ? wm_class : "Testwin"};
	XSetClassHint(dpy, win, &ch);
	Atom del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(dpy, win, &del, 1);
	XSizeHints *sh = XAllocSizeHints();
	sh->flags = PMinSize;
	sh->min_width = 160;
	sh->min_height = 90;
	if (fixed) {
		sh->flags |= PMaxSize;
		sh->min_width = sh->max_width = W;
		sh->min_height = sh->max_height = H;
	}
	XSetWMNormalHints(dpy, win, sh);
	XFree(sh);
	XWMHints *wh = XAllocWMHints();
	wh->flags = InputHint | StateHint;
	wh->input = True;
	wh->initial_state = iconic ? IconicState : NormalState;
	XSetWMHints(dpy, win, wh);
	XFree(wh);
	if (!strcmp(kind, "dialog")) {
		Atom t = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
		XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
		                (unsigned char *)&t, 1);
	}
	if (maximized) {
		Atom st[2] = {XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False),
		              XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False)};
		XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace,
		                (unsigned char *)st, 2);
	}
	XMapWindow(dpy, win);
	for (;;) {
		XEvent e;
		XNextEvent(dpy, &e);
		if (e.type == Expose && e.xexpose.count == 0)
			paint();
		else if (e.type == ConfigureNotify && (e.xconfigure.width != W || e.xconfigure.height != H)) {
			W = e.xconfigure.width;
			H = e.xconfigure.height;
			paint();
		} else if (e.type == ButtonPress && csd && e.xbutton.y < 30 && e.xbutton.x < W - 90) {
			/* dragging its own title bar: hand the move to the window manager, as GTK does */
			XUngrabPointer(dpy, CurrentTime);
			XEvent m = {0};
			m.xclient.type = ClientMessage;
			m.xclient.window = win;
			m.xclient.message_type = XInternAtom(dpy, "_NET_WM_MOVERESIZE", False);
			m.xclient.format = 32;
			m.xclient.data.l[0] = e.xbutton.x_root;
			m.xclient.data.l[1] = e.xbutton.y_root;
			m.xclient.data.l[2] = 8;   /* move */
			m.xclient.data.l[3] = (long)e.xbutton.button;
			m.xclient.data.l[4] = 1;
			XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &m);
			XFlush(dpy);
		} else if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del)
			break;
	}
	XCloseDisplay(dpy);
	return 0;
}
