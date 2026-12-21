/* Visual Alt+Tab window switcher: classic Windows 2000 centered icon grid with navy selection frame and
 * sunken title readout below. Holds keyboard grab while open, activates chosen window on Alt release or Return. */
#include "deskpad.h"

#include <X11/keysym.h>
#include <stdio.h>
#include <string.h>

#define TILE 44
#define ICON_SZ 32
#define COLS_MAX 7
#define PAD 12
#define TITLE_BAR_H 24

static Window swin;
static Surface sbuf;
static Client *items[64];
static int nitems, sel, cols, rows, win_w, win_h;

int switcher_is_open(void)
{
	return swin != None;
}

static int client_alive(const Client *c)
{
	for (const Client *k = clients; k; k = k->next)
		if (k == c)
			return 1;
	return 0;
}

static void draw_tile_icon(Client *c, int x, int y)
{
	Picture p = c->icon32 ? c->icon32 : c->theme_icon32;
	if (p) {
		icons_draw(&sbuf, p, x, y, ICON_SZ);
		return;
	}
	if (c->icon || c->theme_icon) {
		icons_draw(&sbuf, c->icon ? c->icon : c->theme_icon, x + 8, y + 8, 16);
		return;
	}
	/* classic mini window fallback icon */
	fill(sbuf.pm, x + 3, y + 5, 26, 22, C_WINDOW);
	bevel(sbuf.pm, x + 3, y + 5, 26, 22, BEVEL_THIN_OUT);
	fill(sbuf.pm, x + 4, y + 6, 24, 5, C_ACTIVE1);
}

static void switcher_draw(void)
{
	if (!swin || !nitems)
		return;
	draw_at(0, 0, wm_pct);   /* (logical pixels: the text size's) */
	surface_ensure(&sbuf, win_w, win_h);
	sbuf.mirror = wm_rtl;   /* (right to left: the windows from the right, the title at the right) */
	Pixmap pm = sbuf.pm;
	fill(pm, 0, 0, win_w, win_h, C_FACE);
	bevel(pm, 0, 0, win_w, win_h, BEVEL_WINDOW);

	for (int i = 0; i < nitems; i++) {
		int col = i % cols, row = i / cols;
		int tx = PAD + col * TILE, ty = PAD + row * TILE;
		if (i == sel) {
			/* 2px classic navy focus box around the selected icon */
			fill(pm, tx, ty, TILE, 2, C_ACTIVE1);
			fill(pm, tx, ty + TILE - 2, TILE, 2, C_ACTIVE1);
			fill(pm, tx, ty, 2, TILE, C_ACTIVE1);
			fill(pm, tx + TILE - 2, ty, 2, TILE, C_ACTIVE1);
		}
		draw_tile_icon(items[i], tx + (TILE - ICON_SZ) / 2, ty + (TILE - ICON_SZ) / 2);
	}

	int by = PAD + rows * TILE + 8, bw = win_w - 2 * PAD;
	bevel(pm, PAD, by, bw, TITLE_BAR_H, BEVEL_THIN_IN);
	if (sel >= 0 && sel < nitems) {
		const char *title = items[sel]->title;
		int ty = by + (TITLE_BAR_H - font_height(font_bold)) / 2 + font_ascent(font_bold);
		font_draw_fit(font_bold, &sbuf, PAD + 6, ty, bw - 12, C_TEXT, title);
	}
	draw_at_end();
	wm_present(&sbuf, swin, wm_px(win_w), wm_px(win_h));
	XFlush(dpy);
}

void switcher_close(int activate)
{
	if (!swin)
		return;
	Client *chosen = (activate && sel >= 0 && sel < nitems && client_alive(items[sel])) ? items[sel] : NULL;
	XUngrabKeyboard(dpy, CurrentTime);
	XDestroyWindow(dpy, swin);
	swin = None;
	surface_free(&sbuf);
	nitems = 0;
	sel = 0;
	if (chosen)
		client_activate(chosen);
}

static void collect_items(void)
{
	nitems = 0;
	for (int i = 0; i < nstack && nitems < 64; i++)
		if (client_on_desktop(stack[i], cur_desktop))
			items[nitems++] = stack[i];
}

void switcher_step(int dir)
{
	if (!swin) {
		collect_items();
		if (nitems == 0)
			return;
		if (nitems == 1) {
			if (items[0]->iconic || active != items[0])
				client_activate(items[0]);
			nitems = 0;
			return;
		}
		int top_active = active && items[0] == active;
		sel = dir > 0 ? (top_active ? 1 : 0) : nitems - 1;
		cols = nitems < COLS_MAX ? nitems : COLS_MAX;
		rows = (nitems + cols - 1) / cols;
		win_w = PAD * 2 + cols * TILE;
		if (win_w < 260)
			win_w = 260;
		win_h = PAD * 2 + rows * TILE + 8 + TITLE_BAR_H;
		int mx, my, mw, mh;
		monitor_rect(active ? monitor_of(active) : 0, &mx, &my, &mw, &mh);
		int x = mx + (mw - wm_px(win_w)) / 2, y = my + (mh - wm_px(win_h)) / 2;
		XSetWindowAttributes a = {
		    .override_redirect = True,
		    .background_pixel = pixel(C_FACE),
		    .event_mask = ExposureMask | ButtonPressMask,
		};
		swin = XCreateWindow(dpy, root, x, y, (unsigned)wm_px(win_w), (unsigned)wm_px(win_h), 0, CopyFromParent, InputOutput,
		                     CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
		XMapRaised(dpy, swin);
		if (XGrabKeyboard(dpy, root, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) {
			XDestroyWindow(dpy, swin);
			swin = None;
			nitems = 0;
			return;
		}
		switcher_draw();
		return;
	}
	if (nitems > 0) {
		sel = ((sel + dir) % nitems + nitems) % nitems;
		switcher_draw();
	}
}

void switcher_forget(Client *c)
{
	if (!swin)
		return;
	for (int i = 0; i < nitems; i++) {
		if (items[i] == c) {
			memmove(items + i, items + i + 1, (size_t)(nitems - i - 1) * sizeof *items);
			nitems--;
			if (nitems == 0) {
				switcher_close(0);
				return;
			}
			cols = nitems < COLS_MAX ? nitems : COLS_MAX;
			rows = (nitems + cols - 1) / cols;
			if (sel >= nitems)
				sel = nitems - 1;
			switcher_draw();
			return;
		}
	}
}

int switcher_handle(XEvent *e)
{
	if (!swin)
		return 0;
	if (e->type == Expose && e->xexpose.window == swin) {
		if (!e->xexpose.count)
			switcher_draw();
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.window == swin) {
		int lx = wm_lx(wm_flip(e->xbutton.x, wm_px(win_w))), ly = wm_lx(e->xbutton.y);   /* (logical, as it's drawn) */
		int col = (lx - PAD) / TILE, row = (ly - PAD) / TILE;
		if (lx >= PAD && ly >= PAD && col >= 0 && col < cols && row >= 0 && row < rows) {
			int idx = row * cols + col;
			if (idx >= 0 && idx < nitems) {
				sel = idx;
				switcher_close(1);
				return 1;
			}
		}
		switcher_close(0);
		return 1;
	}
	if (e->type == KeyPress) {
		KeySym sym = XLookupKeysym(&e->xkey, 0);
		if (wm_rtl && (sym == XK_Left || sym == XK_Right))   /* (mirrored: the next one is to the left) */
			sym = sym == XK_Left ? XK_Right : XK_Left;
		if (sym == XK_Escape) {
			switcher_close(0);
			return 1;
		}
		if (sym == XK_Return || sym == XK_KP_Enter) {
			switcher_close(1);
			return 1;
		}
		if (sym == XK_Tab || sym == XK_ISO_Left_Tab) {
			switcher_step((e->xkey.state & ShiftMask) || sym == XK_ISO_Left_Tab ? -1 : 1);
			return 1;
		}
		if (sym == XK_Right || sym == XK_Down) {
			switcher_step(sym == XK_Down ? cols : 1);
			return 1;
		}
		if (sym == XK_Left || sym == XK_Up) {
			switcher_step(sym == XK_Up ? -cols : -1);
			return 1;
		}
		return 1;
	}
	if (e->type == KeyRelease) {
		KeySym sym = XLookupKeysym(&e->xkey, 0);
		if (sym == XK_Alt_L || sym == XK_Alt_R || sym == XK_Meta_L || sym == XK_Meta_R ||
		    sym == XK_Super_L || sym == XK_Super_R) {
			switcher_close(1);
			return 1;
		}
	}
	return 0;
}
