/* deskpad-magnifier: Magnifier, as Windows XP's is: a window (always on top) showing the screen around the
 * pointer, bigger (2 to 9 times), its colours inverted if wanted. The part of the screen is read every frame
 * (XGetImage) and blown up here: each pixel repeated, with SSE2, the inverting too. Pick Color (pick.c) takes a color
 * from the screen. */
#define _GNU_SOURCE
#include "config.h"
#include "i18n.h"
#include "monitors.h"
#include "pick.h"
#include "sys.h"
#include "ui.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <emmintrin.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BAR_H 30
#define FRAME_MS 33

static UiWindow *win;
static Widget *view, *zoom_l, *zoom_c, *invert_c, *follow_c, *pick_b;
static Display *dpy;
static int zoom = 2, invert;
static uint32_t *buf;   /* (the picture shown: view's size, 32 bits a pixel) */
static int bw, bh;

/* one row of n source pixels, each repeated z times; inverted when asked (the low 24 bits: the alpha's left) */
static void blow_up_row(const uint32_t *src, int n, int z, uint32_t *dst, int dn)
{
	const __m128i inv = _mm_set1_epi32(invert ? 0x00ffffff : 0);
	int o = 0, i = 0;
	if (z == 2)   /* (four pixels in, eight out: each one twice) */
		for (; i + 4 <= n && o + 8 <= dn; i += 4, o += 8) {
			__m128i v = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i)), inv);
			_mm_storeu_si128((__m128i *)(dst + o), _mm_unpacklo_epi32(v, v));
			_mm_storeu_si128((__m128i *)(dst + o + 4), _mm_unpackhi_epi32(v, v));
		}
	else if (z == 3)   /* (four pixels in, twelve out: each one three times) */
		for (; i + 4 <= n && o + 12 <= dn; i += 4, o += 12) {
			__m128i v = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i)), inv);
			_mm_storeu_si128((__m128i *)(dst + o), _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 0, 0)));
			_mm_storeu_si128((__m128i *)(dst + o + 4), _mm_shuffle_epi32(v, _MM_SHUFFLE(2, 2, 1, 1)));
			_mm_storeu_si128((__m128i *)(dst + o + 8), _mm_shuffle_epi32(v, _MM_SHUFFLE(3, 3, 3, 2)));
		}
	else if (z >= 4)   /* (one pixel, four times at once, as many times as it takes) */
		for (; i < n && o + z <= dn; i++) {
			__m128i v = _mm_xor_si128(_mm_set1_epi32((int)src[i]), inv);
			int k = 0;
			for (; k + 4 <= z; k += 4)
				_mm_storeu_si128((__m128i *)(dst + o + k), v);
			for (; k < z; k++)
				dst[o + k] = src[i] ^ (invert ? 0x00ffffffu : 0);
			o += z;
		}
	for (; i < n && o < dn; i++) {   /* (the rest: three times, or the edge) */
		uint32_t p = src[i] ^ (invert ? 0x00ffffffu : 0);
		for (int k = 0; k < z && o < dn; k++)
			dst[o++] = p;
	}
	for (; o < dn; o++)
		dst[o] = 0;
}

static void grab(void)
{
	int sw, sh;
	ui_screen_size(&sw, &sh);
	Window r, c;
	int px, py, wx, wy;
	unsigned m;
	if (!XQueryPointer(dpy, DefaultRootWindow(dpy), &r, &c, &px, &py, &wx, &wy, &m))
		return;
	int w = view->w, h = view->h;
	if (w < 1 || h < 1)
		return;
	if (w != bw || h != bh) {
		uint32_t *nb = realloc(buf, (size_t)w * (size_t)h * 4);
		if (!nb)
			return;
		memset(nb, 0, (size_t)w * (size_t)h * 4);
		buf = nb, bw = w, bh = h;
	}
	int gw = (w + zoom - 1) / zoom, gh = (h + zoom - 1) / zoom;
	if (gw > sw)
		gw = sw;
	if (gh > sh)
		gh = sh;
	int gx = px - gw / 2, gy = py - gh / 2;   /* (the pointer in the middle, the area kept on the screen) */
	gx = gx < 0 ? 0 : gx + gw > sw ? sw - gw : gx;
	gy = gy < 0 ? 0 : gy + gh > sh ? sh - gh : gy;
	XImage *img = XGetImage(dpy, DefaultRootWindow(dpy), gx, gy, (unsigned)gw, (unsigned)gh, AllPlanes, ZPixmap);
	if (!img)
		return;
	if (img->bits_per_pixel == 32)
		for (int y = 0; y < h; y++) {
			int sy = y / zoom;
			if (y % zoom && y > 0) {   /* (the same source row: the one made above, again) */
				memcpy(buf + (size_t)y * w, buf + (size_t)(y - 1) * w, (size_t)w * 4);
				continue;
			}
			if (sy >= gh) {
				memset(buf + (size_t)y * w, 0, (size_t)w * 4);
				continue;
			}
			blow_up_row((const uint32_t *)(img->data + (size_t)sy * img->bytes_per_line), gw, zoom, buf + (size_t)y * w, w);
		}
	XDestroyImage(img);
}

static void draw_view(Widget *w, Surface *s)
{
	if (!buf || bw != w->w || bh != w->h) {
		fill(s->pm, w->x, w->y, w->w, w->h, C_SHADOW);
		return;
	}
	Visual *vis = DefaultVisual(dpy, DefaultScreen(dpy));
	XImage *img = XCreateImage(dpy, vis, (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)), ZPixmap, 0, (char *)buf,
	                           (unsigned)bw, (unsigned)bh, 32, bw * 4);
	if (!img)
		return;
	XPutImage(dpy, s->pm, draw_gc(), img, 0, 0, w->x, w->y, (unsigned)bw, (unsigned)bh);
	img->data = NULL;   /* (ours: not freed with it) */
	XDestroyImage(img);
}

static void frame(void *arg)
{
	(void)arg;
	grab();
	ui_damage(view);
	ui_timer(FRAME_MS, frame, NULL);
}

static int hook(XEvent *e)   /* (minimized: nothing's read until it's back) */
{
	if ((e->type == UnmapNotify || e->type == MapNotify) && e->xany.window == win->xwin) {
		ui_timer_cancel(frame, NULL);
		if (e->type == MapNotify)
			frame(NULL);
	}
	return 0;
}

static void save_settings(void)
{
	char path[4096];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_int(c, "magnifier", "zoom", zoom);
	config_set_bool(c, "magnifier", "invert", invert);
	config_save(c, path);
	config_free(c);
}

static void zoom_changed(Widget *w)
{
	zoom = w->value + 2;
	save_settings();
}

static void invert_changed(Widget *w)
{
	invert = w->value;
	save_settings();
}

static void follow_changed(Widget *w)   /* (always on top, or an ordinary window) */
{
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = win->xwin;
	e.xclient.message_type = XInternAtom(dpy, "_NET_WM_STATE", False);
	e.xclient.format = 32;
	e.xclient.data.l[0] = w->value ? 1 : 0;
	e.xclient.data.l[1] = (long)XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
	XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(dpy);
}

static void pick_clicked(Widget *w)
{
	(void)w;
	sys_spawn((char *const[]){"deskpad-magnifier", "--pick", NULL});
}

static void layout(UiWindow *uw)
{
	BFont *f = ui_font(0);
	Widget *l = zoom_l;   /* (the bar: each as wide as its words) */
	int x = 8, lw = font_width(f, l->text, -1) + 2;
	l->x = x, l->y = 8, l->w = lw, l->h = 16;
	x += lw + 6;
	zoom_c->x = x, zoom_c->y = 5, zoom_c->w = 64, zoom_c->h = 21;
	x += 64 + 16;
	invert_c->x = x, invert_c->y = 7, invert_c->w = font_width(f, invert_c->text, -1) + 24, invert_c->h = 18;
	x += invert_c->w + 12;
	follow_c->x = x, follow_c->y = 7, follow_c->w = font_width(f, follow_c->text, -1) + 24, follow_c->h = 18;
	x += follow_c->w + 12;
	pick_b->x = x, pick_b->y = 4, pick_b->w = font_width(f, pick_b->text, -1) + 24, pick_b->h = 23;
	int vh = uw->h - BAR_H;
	view->x = 0, view->y = BAR_H, view->w = uw->w, view->h = vh > 0 ? vh : 0;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int ctrl = state & ControlMask;
	if ((sym == XK_plus || sym == XK_equal || sym == XK_KP_Add) && zoom < 9) {
		zoom_c->value = ++zoom - 2;
		ui_damage(zoom_c);
		save_settings();
		return 1;
	}
	if ((sym == XK_minus || sym == XK_KP_Subtract) && zoom > 2) {
		zoom_c->value = --zoom - 2;
		ui_damage(zoom_c);
		save_settings();
		return 1;
	}
	if (ctrl && (sym == XK_i || sym == XK_I)) {
		invert_c->value = invert = !invert;
		ui_damage(invert_c);
		save_settings();
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "--pick"))
		return pick_main();
	signal(SIGPIPE, SIG_IGN);
	ui_set_class("deskpad-magnifier");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-magnifier: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	char path[4096];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	zoom = config_int(c, "magnifier", "zoom", 2);
	zoom = zoom < 2 ? 2 : zoom > 9 ? 9 : zoom;
	invert = config_bool(c, "magnifier", "invert", 0);
	config_free(c);
	MonRect m = mon_pointer(dpy);
	win = ui_window(_("Magnifier"), dlx(m.w) * 2 / 3, dlx(m.h) / 4 + BAR_H, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-magnifier");
	Atom above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);   /* (over everything, as Windows' was) */
	XChangeProperty(dpy, win->xwin, XInternAtom(dpy, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace,
	                (unsigned char *)&above, 1);
	win->on_resize = layout;
	win->on_key = on_key;
	zoom_l = ui_add(win, UI_LABEL, 0, 0, 10, 10, _("Magnification level:"));
	zoom_c = ui_add(win, UI_COMBO, 0, 0, 10, 10, "");
	const char *const levels[] = {"2x", "3x", "4x", "5x", "6x", "7x", "8x", "9x"};
	ui_set_items(zoom_c, levels, 8);
	zoom_c->value = zoom - 2;
	zoom_c->on_change = zoom_changed;
	invert_c = ui_add(win, UI_CHECK, 0, 0, 10, 10, _("Invert colors"));
	invert_c->value = invert;
	invert_c->on_change = invert_changed;
	follow_c = ui_add(win, UI_CHECK, 0, 0, 10, 10, _("Always on top"));
	follow_c->value = 1;
	follow_c->on_change = follow_changed;
	pick_b = ui_add(win, UI_BUTTON, 0, 0, 10, 10, _("Pick Color"));
	pick_b->on_change = pick_clicked;
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = draw_view;
	view->keep_ltr = 1;   /* (the screen as it is, only bigger, in a window laid out right to left) */
	layout(win);
	XMoveWindow(dpy, win->xwin, m.x + (m.w - dpx(win->w)) / 2, m.y);
	ui_event_hook(hook);
	ui_show(win);
	ui_run();
	return 0;
}
