/* Pick Color (deskpad-magnifier --pick: the Start menu's, Win+Shift+C's and Magnifier's button's): the pointer becomes a
 * cross, with what's under it bigger beside it, and its color; a click takes that, Escape or the right button gives it up.
 * The arrows move the pointer a pixel at a time, and Enter takes too. The color is the screen's own pixel, whatever's the
 * text size. Its code goes on the clipboard, and a small window has it, to copy as RGB or HSL as well.
 * A program of its own, so that unlike Magnifier it's as large as the text is set to be. */
#include "pick.h"
#include "colorfield.h"
#include "i18n.h"
#include "monitors.h"
#include "one.h"
#include "raster.h"
#include "sys.h"
#include "ui.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REACH 6                 /* (how many pixels are seen each side of the one pointed at) */
#define ACROSS (2 * REACH + 1)
#define CELL 9
#define PIC (ACROSS * CELL)
#define LW (PIC + 6)
#define LH (PIC + 30)
#define PICK "deskpad-pickcolor"   /* (its windows' class, and its entry in the Start menu) */
#define LOOK_MS 40              /* (what's there may move by itself) */

static Display *dpy;
static Window root, lens;
static Surface lens_buf;
static UiWindow *win;           /* (what's found is shown in it; it has the pointer meanwhile) */
static uint32_t seen[ACROSS * ACROSS], color;   /* (0: past the screen's edge) */
static int px, py, tries;
static char code[16], rgb_text[48], hsl_text[48];

static void look(void *arg);
static void keys(void *arg);

static int on_xerror(Display *d, XErrorEvent *e)   /* (the screen made smaller just as it's read) */
{
	(void)d, (void)e;
	return 0;
}

/* the pointer's pixel and those round it, now: 1 when anything's different */
static int read_screen(void)
{
	uint32_t now[ACROSS * ACROSS] = {0};
	Window r, c;
	int x, y, wx, wy;
	unsigned m, sw, sh, border, depth;
	if (!XGetGeometry(dpy, root, &r, &x, &y, &sw, &sh, &border, &depth) || !XQueryPointer(dpy, root, &r, &c, &x, &y, &wx, &wy, &m))
		return 0;
	int x0 = clampi(x - REACH, 0, (int)sw - 1), y0 = clampi(y - REACH, 0, (int)sh - 1);
	int x1 = clampi(x + REACH, 0, (int)sw - 1), y1 = clampi(y + REACH, 0, (int)sh - 1);
	Image im = {0};
	if (img_grab(&im, dpy, root, x0, y0, x1 - x0 + 1, y1 - y0 + 1))
		return 0;
	for (int j = y0; j <= y1; j++)
		for (int i = x0; i <= x1; i++)
			now[(j - y + REACH) * ACROSS + i - x + REACH] = im.px[(j - y0) * im.w + i - x0];
	img_free(&im);
	int same = x == px && y == py && !memcmp(now, seen, sizeof seen);
	px = x, py = y;
	memcpy(seen, now, sizeof seen);
	color = seen[REACH * ACROSS + REACH] & 0xffffff;
	snprintf(code, sizeof code, "#%06X", color);
	return !same;
}

static void lens_draw(void)
{
	surface_ensure(&lens_buf, LW, LH);
	Pixmap d = lens_buf.pm;
	fill(d, 0, 0, LW, LH, C_FACE);
	bevel(d, 0, 0, LW, LH, BEVEL_RAISED);
	for (int i = 0; i < ACROSS * ACROSS; i++)
		fill(d, 3 + i % ACROSS * CELL, 3 + i / ACROSS * CELL, CELL, CELL, seen[i] ? rgb(seen[i] & 0xffffff) : C_SHADOW);
	/* (the one that would be taken: in a frame seen on any color) */
	int at = 3 + REACH * CELL;
	XSetForeground(dpy, draw_gc(), pixel((RGB){0, 0, 0}));
	drect(d, draw_gc(), at - 1, at - 1, CELL + 1, CELL + 1);
	XSetForeground(dpy, draw_gc(), pixel((RGB){255, 255, 255}));
	drect(d, draw_gc(), at - 2, at - 2, CELL + 3, CELL + 3);
	BFont *f = ui_font(1);
	fill(d, 8, PIC + 9, 28, 15, rgb(color));
	bevel(d, 7, PIC + 8, 30, 17, BEVEL_THIN_IN);
	font_draw(f, &lens_buf, 44, PIC + 16 - font_height(f) / 2 + font_ascent(f), C_TEXT, code, -1);
	dcopy(d, lens, draw_gc(), 0, 0, LW, LH, 0, 0);
}

/* beside the pointer, on its monitor: never over what's looked at */
static void lens_place(void)
{
	MonRect m = mon_pointer(dpy);
	int w = dpx(LW), h = dpx(LH), off = dpx(16) + REACH;
	int x = px + off + w > m.x + m.w ? px - off - w : px + off, y = py + off + h > m.y + m.h ? py - off - h : py + off;
	XMoveWindow(dpy, lens, x, y);
}

static void over(void)   /* (the pointer and the keyboard given back) */
{
	ui_timer_cancel(look, NULL);
	ui_timer_cancel(keys, NULL);
	XUngrabPointer(dpy, CurrentTime);
	XUngrabKeyboard(dpy, CurrentTime);
	XDestroyWindow(dpy, lens);
	lens = None;
	surface_free(&lens_buf);
	XFlush(dpy);
}

static void look(void *arg)
{
	(void)arg;
	if (read_screen()) {
		lens_place();
		lens_draw();
	}
	ui_timer(LOOK_MS, look, NULL);
}

/* ---------- what was found ---------- */

static void swatch_draw(Widget *w, Surface *s)
{
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	fill(s->pm, w->x + 2, w->y + 2, w->w - 4, w->h - 4, rgb(color));
}

static void copy_clicked(Widget *w)
{
	ui_clip_copy_text(w->data);
}

static void again_clicked(Widget *w)
{
	(void)w;
	sys_spawn((char *const[]){"deskpad-magnifier", "--pick", NULL});
	ui_quit();
}

static void close_clicked(Widget *w)
{
	ui_close(w->win);
}

static void show_found(void)
{
	double h, s, l;
	rgb_hsl(color, &h, &s, &l);
	snprintf(rgb_text, sizeof rgb_text, "rgb(%u, %u, %u)", color >> 16, color >> 8 & 255, color & 255);
	snprintf(hsl_text, sizeof hsl_text, "hsl(%d, %d%%, %d%%)", (int)lround(h * 360) % 360, (int)lround(s * 100), (int)lround(l * 100));
	ui_clip_copy_text(code);
	one_instead("_DESKPAD_PICK_COLOR", ui_quit);   /* (what was found before goes: they'd pile up) */
	int W = win->w, cw = ui_text_w(_("Copy"), 0) + 16;
	cw = cw < 75 ? 75 : cw;
	ui_add(win, UI_CUSTOM, 12, 12, 78, 78, "")->draw = swatch_draw;
	char *const text[] = {code, rgb_text, hsl_text};
	for (int i = 0; i < 3; i++) {
		ui_add(win, UI_LABEL, 102, 16 + i * 28, W - 12 - cw - 6 - 102, 16, text[i])->value = i == 0;
		Widget *b = ui_add(win, UI_BUTTON, W - 12 - cw, 12 + i * 28, cw, 23, _("Copy"));
		b->data = text[i], b->on_change = copy_clicked;
	}
	const char *note = _("The color's code is on the clipboard.");
	int nh = ui_label_h(note, W - 24);
	ui_add(win, UI_LABEL, 12, 104, W - 24, nh, note);
	int aw = ui_text_w(_("Pick Again"), 0) + 16;
	aw = aw < 75 ? 75 : aw;
	Widget *again = ui_add(win, UI_BUTTON, W - 12 - 75 - 6 - aw, win->h - 35, aw, 23, _("Pick Again"));
	Widget *close = ui_add(win, UI_BUTTON, W - 12 - 75, win->h - 35, 75, 23, _("Close"));
	again->on_change = again_clicked;
	close->on_change = close_clicked, close->is_cancel = close->is_default = 1;
	win->focus = close;
	Atom above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);   /* (as Magnifier is, which it'd be under) */
	XChangeProperty(dpy, win->xwin, XInternAtom(dpy, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)&above, 1);
	ui_show(win);
}

/* ---------- picking ---------- */

static int hook(XEvent *e)
{
	static int taken;
	if (one_event(e))
		return 1;
	if (!lens)
		return 0;
	switch (e->type) {
	case Expose:
		if (e->xexpose.window == lens && !e->xexpose.count)
			lens_draw();
		return e->xexpose.window == lens;
	case MotionNotify:
		if (!taken) {
			ui_timer_cancel(look, NULL);
			look(NULL);
		}
		return 1;
	case ButtonPress:   /* (what's under it now; the button's going up is waited for, or it'd go to what's there) */
		if (e->xbutton.button == Button1) {
			ui_timer_cancel(look, NULL);
			read_screen();
			lens_draw();
			taken = 1;
		}
		return 1;
	case ButtonRelease:
		if (e->xbutton.button == Button1 && taken) {
			over();
			show_found();
		} else if (e->xbutton.button == Button3) {
			over();
			ui_quit();
		}
		return 1;
	case KeyPress: {
		KeySym k = XLookupKeysym(&e->xkey, 0);
		int dx = k == XK_Left ? -1 : k == XK_Right, dy = k == XK_Up ? -1 : k == XK_Down;
		if (k == XK_Escape) {
			over();
			ui_quit();
		} else if (k == XK_Return || k == XK_KP_Enter) {
			read_screen();
			over();
			show_found();
		} else if (dx || dy)
			XWarpPointer(dpy, None, None, 0, 0, 0, 0, dx, dy);
		return 1;
	}
	}
	return 0;
}

/* the keyboard: a hot key's keys have it until they're let go of, so it's asked for until then */
static void keys(void *arg)
{
	(void)arg;
	if (XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess)
		ui_timer(50, keys, NULL);
}

static void begin(void *arg)
{
	(void)arg;
	Cursor cross = XCreateFontCursor(dpy, XC_crosshair);
	int got = XGrabPointer(dpy, root, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None,
	                       cross, CurrentTime);
	XFreeCursor(dpy, cross);
	if (got != GrabSuccess && ++tries < 20) {   /* (a menu it was chosen from, still closing) */
		ui_timer(50, begin, NULL);
		return;
	}
	if (got != GrabSuccess) {
		ui_message(_("Pick Color"), _("Another program is holding the mouse. Try again in a moment."));
		ui_close(win);
		return;
	}
	keys(NULL);
	XSetWindowAttributes a = {.override_redirect = True, .event_mask = ExposureMask};
	lens = XCreateWindow(dpy, root, 0, 0, (unsigned)dpx(LW), (unsigned)dpx(LH), 0, CopyFromParent, InputOutput, CopyFromParent,
	                     CWOverrideRedirect | CWEventMask, &a);
	XClassHint ch = {"deskpad-colorlens", "Deskpad"};
	XSetClassHint(dpy, lens, &ch);
	read_screen();
	lens_place();
	XMapRaised(dpy, lens);
	lens_draw();
	ui_timer(LOOK_MS, look, NULL);
}

int pick_main(void)
{
	signal(SIGPIPE, SIG_IGN);
	unsetenv("DESKPAD_UNSCALED");   /* (Magnifier's own, when it's from there) */
	ui_set_class(PICK);
	if (ui_init()) {
		fprintf(stderr, "deskpad-magnifier: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	root = DefaultRootWindow(dpy);
	XSetErrorHandler(on_xerror);
	const char *note = _("The color's code is on the clipboard.");
	win = ui_window(_("Pick Color"), 330, 104 + ui_label_h(note, 330 - 24) + 46, 1);   /* (shown when there's one to show) */
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-tool-picker");
	ui_event_hook(hook);
	begin(NULL);
	ui_run();
	return 0;
}
