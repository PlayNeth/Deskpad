/* Visual Alt+Tab window switcher: a centred row of tiles (rows, when there are many), each with a preview of its
 * window and its icon at the corner, the chosen one in a navy frame, and the sunken title readout below, in the
 * Windows 2000 colours. Holds the keyboard grab while open, activates the chosen window on Alt release or Return.
 *
 * The previews are snapshots, not live: Deskpad has no compositor (games go straight to the screen), so a window's
 * contents can only be read while they're on the screen, and are taken at the moments they surely are (it's
 * leaving the top, being minimized, or is the active one as the switcher opens): a few XRender scalings of what's
 * there into a small picture of its own. One whose picture can't be had that way (partly off the screen or under the
 * taskbar, sized since, covered when it was left) is drawn off the screen for as long as the switcher's open: the X
 * server has its program draw it whole, and the preview follows in a moment. A window never taken shows its icon. */
#include "deskpad.h"
#include "util.h"

#include <X11/extensions/Xcomposite.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <string.h>

#define ICON_SZ 32
#define PAD 12
#define TPAD 8           /* (around a tile's preview: room for its frame, and for the icon to stand over its corner) */
#define THUMB_W 200      /* (the biggest preview, logical: what's kept, and a tile's at most) */
#define THUMB_H 150
#define THUMB_MIN 40     /* (the smallest a tile's preview gets, with many windows or a small screen) */
#define TITLE_BAR_H 24
#define MARGIN 24        /* (kept clear around it on its monitor) */
#define SETTLE_MS 300    /* (what's just come to show is left this long to be drawn by its program) */
#define STALE_MS (15 * 60 * 1000L)   /* (a preview older than this is no picture of the window any more) */

static void switcher_draw(void);
static Window swin;
static Surface sbuf;
static Client *items[64];
static int nitems, sel, cols, rows, win_w, win_h;
static int tw, th, tile_w, tile_h, ox;   /* (the previews' box, a tile, the grid's left: logical) */
static long uncovered_at;
#define MAX_AWAY 24
static Client *away[MAX_AWAY];   /* (the windows being drawn off the screen for their previews) */
static int naway, looks;
static long look_at;             /* (when to take them next; 0: done) */

void switcher_uncovered(void)
{
	uncovered_at = now_ms();
}

void switcher_drop_snap(Client *c)
{
	if (c->thumb)
		XRenderFreePicture(dpy, c->thumb);
	if (c->thumb_pm)
		XFreePixmap(dpy, c->thumb_pm);
	c->thumb = 0;
	c->thumb_pm = 0;
	c->thumb_w = c->thumb_h = 0;
}

/* src's (sx, sy, sw x sh) scaled onto all of dst (dw x dh), bilinear; src's transform left as it was */
static void scale_onto(Picture src, int sx, int sy, int sw, int sh, Picture dst, int dw, int dh)
{
	XTransform tr = {{{XDoubleToFixed((double)sw / dw), 0, XDoubleToFixed(sx)},
	                  {0, XDoubleToFixed((double)sh / dh), XDoubleToFixed(sy)},
	                  {0, 0, XDoubleToFixed(1)}}};
	XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(dpy, src, &tr);
	XRenderSetPictureFilter(dpy, src, FilterBilinear, NULL, 0);
	XRenderComposite(dpy, PictOpSrc, src, None, dst, 0, 0, 0, 0, 0, 0, (unsigned)dw, (unsigned)dh);
	XRenderSetPictureTransform(dpy, src, &id);
}

/* src's (sx, sy, cw x ch) halved while it's more than twice pw x ph: bilinear at exactly half samples between four
   pixels, so each halving averages them (text shrunk five times doesn't go to noise), and it's all the X server's
   plain bilinear scaling, which GPU-accelerated servers do themselves (no reading the screen back). Returns the
   picture to scale the rest of the way from (src, or a new one of its own in *pm, to free; sx, sy, cw, ch its) */
static Picture halve(Picture src, int *sx, int *sy, int *cw, int *ch, int pw, int ph, Pixmap *pm)
{
	XRenderPictFormat *fmt = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen));
	Picture cur = src;
	*pm = None;
	while (*cw > 2 * pw || *ch > 2 * ph) {
		int nw = (*cw + 1) / 2 > pw ? (*cw + 1) / 2 : pw, nh = (*ch + 1) / 2 > ph ? (*ch + 1) / 2 : ph;
		Pixmap npm = XCreatePixmap(dpy, root, (unsigned)nw, (unsigned)nh, (unsigned)DefaultDepth(dpy, screen));
		XRenderPictureAttributes ra = {.repeat = RepeatPad};   /* (no dark edge when it's scaled again) */
		Picture dst = XRenderCreatePicture(dpy, npm, fmt, CPRepeat, &ra);
		scale_onto(cur, *sx, *sy, *cw, *ch, dst, nw, nh);
		if (cur != src)
			XRenderFreePicture(dpy, cur);
		if (*pm)
			XFreePixmap(dpy, *pm);
		cur = dst, *pm = npm, *sx = *sy = 0, *cw = nw, *ch = nh;
	}
	return cur;
}

/* the part (x, y, w x h) of its contents into its preview */
static void take(Client *c, int x, int y, int w, int h)
{
	int mw = wm_px(THUMB_W), mh = wm_px(THUMB_H), pw = w, ph = h;
	if (pw > mw)
		ph = (int)((long)ph * mw / pw), pw = mw;
	if (ph > mh)
		pw = (int)((long)pw * mh / ph), ph = mh;
	pw = pw < 1 ? 1 : pw, ph = ph < 1 ? 1 : ph;
	XRenderPictFormat *fmt = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen));
	if (!fmt)
		return;
	if (!c->thumb || c->thumb_w != pw || c->thumb_h != ph) {
		switcher_drop_snap(c);
		c->thumb_pm = XCreatePixmap(dpy, root, (unsigned)pw, (unsigned)ph, (unsigned)DefaultDepth(dpy, screen));
		XRenderPictureAttributes ra = {.repeat = RepeatPad};   /* (scaled again to its tile: no dark edge) */
		c->thumb = XRenderCreatePicture(dpy, c->thumb_pm, fmt, CPRepeat, &ra);
		c->thumb_w = pw, c->thumb_h = ph;
	}
	/* (what's on the screen in its frame, the client's window and its children too, whatever their depth: copied as it
	   is, then scaled from the copy. Scaled straight from a window, glamor (the X server's drawing through OpenGL, what
	   AMD's and Intel's drivers use) counts the window's place on the screen twice, and gives what's beside it) */
	XRenderPictureAttributes pa = {.subwindow_mode = IncludeInferiors}, ra = {.repeat = RepeatPad};
	Picture win = XRenderCreatePicture(dpy, c->frame, fmt, CPSubwindowMode, &pa);
	Pixmap copy = XCreatePixmap(dpy, root, (unsigned)w, (unsigned)h, (unsigned)DefaultDepth(dpy, screen)), hpm = None;
	Picture src = XRenderCreatePicture(dpy, copy, fmt, CPRepeat, &ra);
	int l, r, t, b, sx = 0, sy = 0, cw = w, ch = h;
	frame_extents(c, &l, &r, &t, &b);
	XRenderComposite(dpy, PictOpSrc, win, None, src, x - c->x + l, y - c->y + t, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
	XRenderFreePicture(dpy, win);
	Picture half = halve(src, &sx, &sy, &cw, &ch, pw, ph, &hpm);
	scale_onto(half, sx, sy, cw, ch, c->thumb, pw, ph);
	XRenderFreePicture(dpy, half);
	if (hpm)
		XFreePixmap(dpy, hpm);
	if (half != src)
		XRenderFreePicture(dpy, src);
	XFreePixmap(dpy, copy);
	c->thumb_cw = c->w, c->thumb_ch = c->h;
	c->thumb_at = now_ms();
	c->thumb_part = w < c->w || h < c->h, c->thumb_old = 0;
}

void switcher_snap(Client *c)
{
	if (!c || swin)
		return;
	long now = now_ms();
	if (c->thumb && now - c->thumb_at < SETTLE_MS && c->thumb_cw == c->w && c->thumb_ch == c->h)
		return;   /* (just taken: losing the focus right after it's raised over) */
	int x, y, w, h;
	/* (our own popups lie over the windows where we don't keep track: none of it taken then; a window mostly off the
	   screen or under the taskbar isn't worth a picture of its corner) */
	if (menu_is_open() || calendar_is_open() || now - uncovered_at < SETTLE_MS ||
	    !client_visible_part(c, &x, &y, &w, &h, swin) || w * 2 < c->w || h * 2 < c->h || w < 8 || h < 8 ||
	    ((w < c->w || h < c->h) && c->thumb && !c->thumb_part && c->thumb_cw == c->w && c->thumb_ch == c->h)) {
		c->thumb_old = 1;   /* (one of the whole of it is better than a newer one of a part) */
		return;
	}
	take(c, x, y, w, h);
}

/* ---- the windows without a good preview, drawn off the screen while the switcher's open ---- */

static void away_start(void)
{
	int ev, er, maj = 0, min = 0;
	naway = looks = 0, look_at = 0;
	if (!XCompositeQueryExtension(dpy, &ev, &er) || !XCompositeQueryVersion(dpy, &maj, &min) || (!maj && min < 2))
		return;
	for (int i = 0; i < nitems && naway < MAX_AWAY; i++) {
		Client *c = items[i];   /* (not a full-screen game, straight on the screen; nor one that isn't answering; nor one many
		                           times the screen, whose picture the X server might have no memory for) */
		if (c->iconic || c->fullscreen || c->ping_at || !client_on_desktop(c, cur_desktop) || (long)c->w * c->h > 4L * sw * sh ||
		    (c->thumb && !c->thumb_part && !c->thumb_old && c->thumb_cw == c->w && c->thumb_ch == c->h))
			continue;
		XCompositeRedirectWindow(dpy, c->frame, CompositeRedirectAutomatic);
		away[naway++] = c;
	}
	if (naway)
		look_at = now_ms() + 70;
}

static void away_end(int i)
{
	XCompositeUnredirectWindow(dpy, away[i]->frame, CompositeRedirectAutomatic);
	away[i] = away[--naway];
}

int switcher_tick(void)
{
	static const int then[] = {130, 300};   /* (three looks, for a program slow to draw) */
	if (!swin || !look_at)
		return -1;
	long left = look_at - now_ms();
	if (left > 0)
		return (int)left;
	for (int i = 0; i < naway; i++)
		if (away[i]->w >= 8 && away[i]->h >= 8)
			take(away[i], away[i]->x, away[i]->y, away[i]->w, away[i]->h);
	look_at = looks < 2 ? now_ms() + then[looks] : 0;
	looks++;
	switcher_draw();
	return look_at ? (int)(look_at - now_ms()) : -1;
}

/* its preview, if it's still a picture of it: not from long ago, and not of a window since sized much */
static int snap_usable(Client *c)
{
	if (!c->thumb)
		return 0;
	int dw = c->w - c->thumb_cw, dh = c->h - c->thumb_ch;
	if (now_ms() - c->thumb_at > STALE_MS || (dw < 0 ? -dw : dw) * 4 > c->thumb_cw ||
	    (dh < 0 ? -dh : dh) * 4 > c->thumb_ch) {
		switcher_drop_snap(c);
		return 0;
	}
	return 1;
}

/* its icon, size 32 or 16 (a 16 one in the middle of 32's place when it has no bigger) */
static void draw_icon(Client *c, int x, int y, int size)
{
	Picture big = c->icon32 ? c->icon32 : c->theme_icon32, small = c->icon ? c->icon : c->theme_icon;
	if (size == ICON_SZ && big) {
		icons_draw(&sbuf, big, x, y, ICON_SZ);
		return;
	}
	if (small) {
		int o = (size - 16) / 2;
		icons_draw(&sbuf, small, x + o, y + o, 16);
		return;
	}
	if (size < ICON_SZ)
		return;
	/* classic mini window fallback icon */
	fill(sbuf.pm, x + 3, y + 5, 26, 22, C_WINDOW);
	bevel(sbuf.pm, x + 3, y + 5, 26, 22, BEVEL_THIN_OUT);
	fill(sbuf.pm, x + 4, y + 6, 24, 5, C_ACTIVE1);
}

static void draw_tile(Client *c, int x, int y, int selected)
{
	Pixmap pm = sbuf.pm;
	if (selected) {   /* 2px classic navy focus box around the chosen tile */
		fill(pm, x, y, tile_w, 2, C_ACTIVE1);
		fill(pm, x, y + tile_h - 2, tile_w, 2, C_ACTIVE1);
		fill(pm, x, y, 2, tile_h, C_ACTIVE1);
		fill(pm, x + tile_w - 2, y, 2, tile_h, C_ACTIVE1);
	}
	int bx = x + TPAD, by = y + TPAD;
	if (!snap_usable(c) || tw < THUMB_MIN) {   /* (no picture, or tiles for icons only) */
		draw_icon(c, bx + (tw - ICON_SZ) / 2, by + (th - ICON_SZ) / 2, ICON_SZ);
		return;
	}
	int iw = tw, ih = (int)((long)tw * c->thumb_h / c->thumb_w);   /* (its own shape, as big as the box allows) */
	if (ih > th)
		ih = th, iw = (int)((long)th * c->thumb_w / c->thumb_h);
	iw = iw < 1 ? 1 : iw, ih = ih < 1 ? 1 : ih;
	int ix = bx + (tw - iw) / 2, iy = by + (th - ih) / 2;
	bevel(pm, ix - 1, iy - 1, iw + 2, ih + 2, BEVEL_THIN_IN);
	/* (scaled to its place in the screen's pixels, halved first on a small tile; the right way round in a mirrored
	   switcher) */
	int pw = dpw(ix, iw), ph = dpw(iy, ih), sx = 0, sy = 0, cw = c->thumb_w, ch = c->thumb_h;
	Pixmap hpm = None;
	Picture src = halve(c->thumb, &sx, &sy, &cw, &ch, pw, ph, &hpm);
	XTransform tr = {{{XDoubleToFixed((double)cw / pw), 0, 0},
	                  {0, XDoubleToFixed((double)ch / ph), 0},
	                  {0, 0, XDoubleToFixed(1)}}};
	XTransform id = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(dpy, src, &tr);
	XRenderSetPictureFilter(dpy, src, FilterBilinear, NULL, 0);
	draw_composite_upright(&sbuf, src, None, ix, iy, iw, ih);
	XRenderSetPictureTransform(dpy, src, &id);
	if (src != c->thumb) {
		XRenderFreePicture(dpy, src);
		XFreePixmap(dpy, hpm);
	}
	/* (over its corner, standing out a little; a small one on a small tile, if it has one) */
	int isz = tw >= 120 || !(c->icon || c->theme_icon) ? ICON_SZ : 16;
	draw_icon(c, ix + iw - isz * 3 / 4, iy + ih - isz * 3 / 4, isz);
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

	for (int i = 0; i < nitems; i++)
		draw_tile(items[i], ox + i % cols * tile_w, PAD + i / cols * tile_h, i == sel);

	int by = PAD + rows * tile_h + 8, bw = win_w - 2 * PAD;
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

/* the window's size and the grid's for the windows there are now, cols and rows fixed */
static void size_window(void)
{
	int grid_w = cols * tile_w;
	win_w = PAD * 2 + grid_w;
	if (win_w < 260)
		win_w = 260;
	ox = (win_w - grid_w) / 2;
	win_h = PAD * 2 + rows * tile_h + 8 + TITLE_BAR_H;
}

/* the biggest tiles that fit aw x ah (logical): all in one row while they can be big enough, then in rows */
static void lay_out(int aw, int ah)
{
	for (int one_row = 1; one_row >= 0; one_row--)
		for (int w = THUMB_W; w >= THUMB_MIN; w -= 4) {
			if (one_row && w < 120)
				break;
			tw = w, th = w * THUMB_H / THUMB_W;
			tile_w = tw + 2 * TPAD, tile_h = th + 2 * TPAD;
			cols = aw / tile_w;
			if (cols < 1)
				continue;
			cols = cols > nitems ? nitems : cols;
			rows = (nitems + cols - 1) / cols;
			if ((!one_row || rows == 1) && rows * tile_h <= ah)
				return;
		}
	/* (a screen too small even for the smallest previews: icons only, as the classic switcher had, as many across as
	   fit) */
	tw = th = ICON_SZ;
	tile_w = tw + 2 * TPAD, tile_h = th + 2 * TPAD;
	cols = aw / tile_w;
	cols = cols < 1 ? 1 : cols > nitems ? nitems : cols;
	rows = (nitems + cols - 1) / cols;
}

void switcher_close(int activate)
{
	if (!swin)
		return;
	Client *chosen = (activate && sel >= 0 && sel < nitems && client_alive(items[sel])) ? items[sel] : NULL;
	XUngrabKeyboard(dpy, CurrentTime);
	while (naway)
		away_end(naway - 1);
	XDestroyWindow(dpy, swin);
	swin = None;
	switcher_uncovered();   /* (the windows under it aren't drawn again yet: the one left isn't to be taken now) */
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
		if (active)
			switcher_snap(active);   /* (as it is now, before the switcher's over it) */
		/* on the active window's monitor, else the pointer's */
		int m = 0;
		if (active)
			m = monitor_of(active);
		else {
			Window rw, cw;
			int px, py, wx, wy;
			unsigned mask;
			if (XQueryPointer(dpy, root, &rw, &cw, &px, &py, &wx, &wy, &mask))
				m = monitor_at(px, py);
		}
		int mx, my, mw, mh;
		monitor_rect(m, &mx, &my, &mw, &mh);
		lay_out(mw * 100 / wm_pct - 2 * (PAD + MARGIN), mh * 100 / wm_pct - 2 * (PAD + MARGIN) - 8 - TITLE_BAR_H);
		size_window();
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
		away_start();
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
	for (int i = naway - 1; i >= 0; i--)
		if (away[i] == c)
			away_end(i);
	for (int i = 0; i < nitems; i++) {
		if (items[i] == c) {
			memmove(items + i, items + i + 1, (size_t)(nitems - i - 1) * sizeof *items);
			nitems--;
			if (nitems == 0) {
				switcher_close(0);
				return;
			}
			if (cols > nitems)   /* (the tiles stay as they are, in the same window) */
				cols = nitems;
			rows = (nitems + cols - 1) / cols;
			ox = (win_w - cols * tile_w) / 2;
			if (i < sel || sel >= nitems)   /* (the same one chosen still) */
				sel--;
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
		if (e->xbutton.button != Button1)
			return 1;
		int lx = wm_lx(wm_flip(e->xbutton.x, wm_px(win_w))), ly = wm_lx(e->xbutton.y);   /* (logical, as it's drawn) */
		int col = (lx - ox) / tile_w, row = (ly - PAD) / tile_h;
		if (lx >= ox && ly >= PAD && col >= 0 && col < cols && row >= 0 && row < rows) {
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
		sym = wm_arrow(sym);   /* (mirrored: the next one is to the left) */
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
