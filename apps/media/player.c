/* Media Player, as Windows 2000's (Windows Media Player 6.4): the picture (or, for sound alone, the visualization
 * or the album's cover), the seek bar, the transport buttons with the volume beside them, the status bar; File,
 * View, Play and Help menus; a playlist; full screen; subtitles and sound tracks to choose from. Each frame is
 * shown when the clock reaches it (the engine's), late ones skipped. */
#define _GNU_SOURCE
#include "media.h"
#include "browse.h"
#include "config.h"
#include "version.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MENU_H 20
#define SEEK_H 20
#define CTRL_H 30
#define STATUS_H 22

static UiWindow *win;
static Widget *menubar, *video, *seekbar, *controls, *volume, *status;
static Media *m;
static VideoOut vo;
static Surface stage;
static int wake_fds[2] = {-1, -1};
static int shown_serial = -1, have_frame;
static int full, stopped = 1, dragging;
static double drag_frac;
static char error_text[256];

/* settings: [media] in deskpad.conf */
static int vol = 80, muted, repeat, shuffle, hw = 1, viz_on = 1, viz_style, statusbar = 1;

/* ---- the playlist ---- */
static char **list;
static int nlist, cur = -1;

static UiWindow *pl_win;
static Widget *pl_list;

static void open_item(int i);
static void layout(UiWindow *uw);
static void show_now(void);
static void update_status(void);
static void playlist_fill(void);

static void save_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	config_set_int(c, "media", "volume", vol);
	config_set_bool(c, "media", "mute", muted);
	config_set_bool(c, "media", "repeat", repeat);
	config_set_bool(c, "media", "shuffle", shuffle);
	config_set_bool(c, "media", "hardware_decoding", hw);
	config_set_bool(c, "media", "visualization", viz_on);
	config_set_int(c, "media", "visualization_style", viz_style);
	config_set_bool(c, "media", "status_bar", statusbar);
	config_save(c, path);
	config_free(c);
}

static void load_settings(void)
{
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	vol = config_int(c, "media", "volume", 80);
	vol = vol < 0 ? 0 : vol > 100 ? 100 : vol;
	muted = config_bool(c, "media", "mute", 0);
	repeat = config_bool(c, "media", "repeat", 0);
	shuffle = config_bool(c, "media", "shuffle", 0);
	hw = config_bool(c, "media", "hardware_decoding", 1);
	viz_on = config_bool(c, "media", "visualization", 1);
	viz_style = config_int(c, "media", "visualization_style", 0);
	if (viz_style < 0 || viz_style >= VIZ_STYLES)
		viz_style = 0;
	statusbar = config_bool(c, "media", "status_bar", 1);
	config_free(c);
}

static void list_add(const char *path)
{
	char **nl = realloc(list, (size_t)(nlist + 1) * sizeof *list);
	if (!nl)
		return;
	list = nl;
	char full_path[PATH_MAX];
	list[nlist] = strdup(realpath(path, full_path) ? full_path : path);
	if (list[nlist])
		nlist++;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

/* ---------- the picture ---------- */

/* the picture's place in the video area: as big as fits, its shape kept */
static void video_rect(int *x, int *y, int *w, int *h)
{
	const MediaInfo *in = media_info(m);
	double aspect = in->aspect > 0 ? in->aspect : (double)in->w / in->h;
	if (in->orient >= 5)
		aspect = 1 / aspect;
	int W = video->w, H = video->h;
	*w = W, *h = (int)lround(W / aspect);
	if (*h > H)
		*h = H, *w = (int)lround(H * aspect);
	*x = (W - *w) / 2, *y = (H - *h) / 2;
}

static BFont *sub_font;
static int sub_font_px;

static void draw_text_subs(const MediaSub *const *subs, int n, int rx, int ry, int rw, int rh)
{
	int px = rh / 16 < 16 ? 16 : rh / 16;
	if (!sub_font || px != sub_font_px) {
		if (sub_font)
			font_close(sub_font);
		char pat[128];
		snprintf(pat, sizeof pat, "Tahoma,Liberation Sans,DejaVu Sans:bold:pixelsize=%d", px);
		sub_font = font_open(dpy, pat);
		sub_font_px = px;
	}
	if (!sub_font)
		return;
	int lh = font_height(sub_font), base = ry + rh - px;
	char lines[16][256];
	int nl = 0;
	for (int i = 0; i < n && nl < 16; i++) {
		if (!subs[i]->text)
			continue;
		for (const char *p = subs[i]->text; *p && nl < 16;) {
			size_t k = strcspn(p, "\n");
			snprintf(lines[nl++], sizeof lines[0], "%.*s", (int)(k < 255 ? k : 255), p);
			p += k + (p[k] == '\n');
		}
	}
	for (int i = nl - 1, y = base; i >= 0; i--, y -= lh) {
		int tw = font_width(sub_font, lines[i], -1), tx = rx + (rw - tw) / 2;
		for (int dy = -2; dy <= 2; dy++)   /* (a black edge all round, to read on any picture) */
			for (int dx = -2; dx <= 2; dx++)
				if (dx || dy)
					font_draw(sub_font, &stage, tx + dx, y + dy, (RGB){0, 0, 0}, lines[i], -1);
		font_draw(sub_font, &stage, tx, y, (RGB){255, 255, 255}, lines[i], -1);
	}
}

/* a picture subtitle (DVD's, Blu-ray's): uploaded once, drawn scaled as the film is */
static const MediaSub *bmp_sub;
static Pixmap bmp_pm;
static Picture bmp_pic;

static void draw_bitmap_sub(const MediaSub *s, int rx, int ry, int rw, int rh)
{
	if (s != bmp_sub) {
		if (bmp_pic)
			XRenderFreePicture(dpy, bmp_pic);
		if (bmp_pm)
			XFreePixmap(dpy, bmp_pm);
		bmp_pic = 0, bmp_pm = 0, bmp_sub = NULL;
		XRenderPictFormat *argb = XRenderFindStandardFormat(dpy, PictStandardARGB32);
		bmp_pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)s->w, (unsigned)s->h, 32);
		bmp_pic = XRenderCreatePicture(dpy, bmp_pm, argb, 0, NULL);
		XImage *im = XCreateImage(dpy, DefaultVisual(dpy, DefaultScreen(dpy)), 32, ZPixmap, 0, (char *)s->px,
		                          (unsigned)s->w, (unsigned)s->h, 32, s->w * 4);
		if (!im)
			return;
		im->byte_order = LSBFirst;
		GC gc = XCreateGC(dpy, bmp_pm, 0, NULL);
		XPutImage(dpy, bmp_pm, gc, im, 0, 0, 0, 0, (unsigned)s->w, (unsigned)s->h);
		XFreeGC(dpy, gc);
		im->data = NULL;
		XDestroyImage(im);
		bmp_sub = s;
	}
	if (s->cw <= 0 || s->ch <= 0)
		return;
	double k = (double)rw / s->cw, kh = (double)rh / s->ch;
	int dx = rx + (int)(s->x * k), dy = ry + (int)(s->y * kh), dw = (int)(s->w * k), dh = (int)(s->h * kh);
	if (dw <= 0 || dh <= 0)
		return;
	XTransform t = {{{XDoubleToFixed((double)s->w / dw), 0, 0}, {0, XDoubleToFixed((double)s->h / dh), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(dpy, bmp_pic, &t);
	XRenderSetPictureFilter(dpy, bmp_pic, FilterBilinear, NULL, 0);
	XRenderComposite(dpy, PictOpOver, bmp_pic, None, stage.pic, 0, 0, 0, 0, dx, dy, (unsigned)dw, (unsigned)dh);
}

/* a note: what's shown for sound with no cover and no visualization (or nothing open) */
static void draw_logo(int W, int H)
{
	int s = (W < H ? W : H) / 3;
	if (s < 24)
		return;
	int cx = W / 2, cy = H / 2;
	RGB c = {0, 96, 160};
	for (int i = 0; i < s / 4; i++) {   /* (two notes on a beam) */
		fill(stage.pm, cx - s / 2 + i / 2, cy + s / 4 - s / 10 + i / 3, s / 4 - i, 1, c);
		fill(stage.pm, cx + s / 4 + i / 2, cy + s / 6 - s / 10 + i / 3, s / 4 - i, 1, c);
	}
	fill(stage.pm, cx - s / 2 + s / 4 - 3, cy - s / 2, 4, s * 3 / 4, c);
	fill(stage.pm, cx + s / 2 - 3, cy - s / 2 - s / 12, 4, s * 3 / 4, c);
	for (int i = 0; i < s / 8; i++)
		line(stage.pm, cx - s / 2 + s / 4 - 3, cy - s / 2 + i, cx + s / 2, cy - s / 2 - s / 12 + i, c);
}

static uint32_t *cover_uploaded;
static Pixmap cover_pm;
static Picture cover_pic;

static void draw_cover(const MediaInfo *in, int W, int H)
{
	if (cover_uploaded != in->cover) {
		if (cover_pic)
			XRenderFreePicture(dpy, cover_pic);
		if (cover_pm)
			XFreePixmap(dpy, cover_pm);
		cover_pic = 0, cover_pm = 0;
		int scr = DefaultScreen(dpy);
		cover_pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)in->cover_w, (unsigned)in->cover_h,
		                         (unsigned)DefaultDepth(dpy, scr));
		cover_pic = XRenderCreatePicture(dpy, cover_pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, scr)), 0, NULL);
		XImage *im = XCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr), ZPixmap, 0,
		                          (char *)in->cover, (unsigned)in->cover_w, (unsigned)in->cover_h, 32, in->cover_w * 4);
		if (im) {
			im->byte_order = LSBFirst;
			XPutImage(dpy, cover_pm, plain_gc(), im, 0, 0, 0, 0, (unsigned)in->cover_w, (unsigned)in->cover_h);
			im->data = NULL;
			XDestroyImage(im);
		}
		cover_uploaded = in->cover;
	}
	int side = (W < H ? W : H) - 16;
	if (side <= 0)
		return;
	double k = (double)side / (in->cover_w > in->cover_h ? in->cover_w : in->cover_h);
	int dw = (int)(in->cover_w * k), dh = (int)(in->cover_h * k);
	if (dw <= 0 || dh <= 0)
		return;
	XTransform t = {{{XDoubleToFixed(1 / k), 0, 0}, {0, XDoubleToFixed(1 / k), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(dpy, cover_pic, &t);
	XRenderSetPictureFilter(dpy, cover_pic, FilterBilinear, NULL, 0);
	XRenderComposite(dpy, PictOpSrc, cover_pic, None, stage.pic, 0, 0, 0, 0, (W - dw) / 2, (H - dh) / 2, (unsigned)dw, (unsigned)dh);
}

static void compose(void)
{
	int W = video->w, H = video->h;
	if (W <= 0 || H <= 0)
		return;
	surface_ensure(&stage, W, H);
	fill(stage.pm, 0, 0, W, H, (RGB){0, 0, 0});
	if (!m) {
		draw_logo(W, H);
		return;
	}
	const MediaInfo *in = media_info(m);
	if (in->has_video) {
		if (!have_frame)
			return;
		int x, y, w, h;
		video_rect(&x, &y, &w, &h);
		XRectangle all = {0, 0, (unsigned short)W, (unsigned short)H};
		video_out_draw(&vo, stage.pic, &all, x, y, w, h, in->orient, 1);
		const MediaSub *subs[8] = {0};
		int n = media_subs_at(m, media_clock(m), subs, 8);
		draw_text_subs(subs, n, x, y, w, h);
		for (int i = 0; i < n; i++)
			if (subs[i]->px)
				draw_bitmap_sub(subs[i], x, y, w, h);
		return;
	}
	if (viz_on) {
		static float samples[1024];
		int n = media_samples(m, samples, 1024);
		viz_draw(&stage, 0, 0, W, H, samples, n, viz_style);
	} else if (in->cover)
		draw_cover(in, W, H);
	else
		draw_logo(W, H);
}

static void show_now(void)
{
	if (!video || video->hidden || video->w <= 0 || video->h <= 0)
		return;
	compose();
	/* (a window laid out right to left: the picture goes the same distance from its right, as it is, and into the
	   window's copy flipped, as everything there is until it's shown) */
	int sx = win->buf.mirror ? win->w - video->x - video->w : video->x;
	XCopyArea(dpy, stage.pm, win->xwin, plain_gc(), 0, 0, (unsigned)video->w, (unsigned)video->h, sx, video->y);
	/* (and into the window's own copy: what goes back up when a menu closes over it, not a frame from long ago) */
	if (win->buf.mirror)
		draw_flipped(&win->buf, stage.pic, video->x, video->y, video->w, video->h);
	else
		XCopyArea(dpy, stage.pm, win->buf.pm, plain_gc(), 0, 0, (unsigned)video->w, (unsigned)video->h, video->x, video->y);
	ui_drawn_under_menus(win, stage.pm, 0, 0, video->w, video->h, sx, video->y);
	XFlush(dpy);
}

static void draw_video(Widget *wd, Surface *s)
{
	compose();
	if (stage.pm)
		XCopyArea(dpy, stage.pm, s->pm, draw_gc(), 0, 0, (unsigned)wd->w, (unsigned)wd->h, wd->x, wd->y);
}

/* the frames: the newest one the clock has reached is shown; the next one's time sets when to look again */
static void present(void *arg);

static void present_after(int ms)
{
	ui_timer_cancel(present, NULL);
	ui_timer(ms < 1 ? 1 : ms, present, NULL);
}

static void present(void *arg)
{
	(void)arg;
	for (int iter = 0; iter < 4 && m && media_info(m)->has_video; iter++) {
		MediaFrame fr[MEDIA_SLOTS];
		int n = media_frames(m, fr, MEDIA_SLOTS);
		if (!n)
			return;   /* (the wake-up pipe says when there's one) */
		double t = media_clock(m);
		int serial = media_serial(m), pick = -1;
		for (int i = 0; i < n; i++)
			if (fr[i].pts <= t + 0.003)
				pick = i;
		if (pick < 0 && shown_serial != serial)   /* (just after a seek: its first frame at once, playing or not) */
			pick = 0;
		if (pick >= 0) {
			media_take(m, &fr[pick]);
			struct AVFrame *hw = media_slot_hw(m, fr[pick].slot);
			int ok = hw ? video_out_put_hw(&vo, fr[pick].slot, hw) : video_out_put(&vo, fr[pick].slot);
			if (hw && ok < 0)
				media_zero_copy_off(m);   /* (DRI3 can't take VA-API's surfaces here: copies from the next frame) */
			if (ok == 0) {
				have_frame = 1;
				shown_serial = serial;
				show_now();
			}
			if (pick + 1 < n) {
				present_after((int)((fr[pick + 1].pts - t) * 1000));
				return;
			}
			continue;   /* (one more may have come meanwhile) */
		}
		if (media_playing(m))
			present_after((int)((fr[0].pts - t) * 1000));
		return;
	}
}

static void woke(void *arg)
{
	(void)arg;
	wake_drain(wake_fds[0]);
	present(NULL);
}

/* the visualization: 30 times a second while sound plays */
static void viz_tick(void *arg)
{
	(void)arg;
	ui_timer_cancel(viz_tick, NULL);   /* (one chain of them: started again, not doubled) */
	if (!m || media_info(m)->has_video || !viz_on)
		return;
	show_now();
	if (media_playing(m))
		ui_timer(33, viz_tick, NULL);
}

/* ---------- playing ---------- */

static void set_title(void)
{
	char t[600];
	if (m)
		snprintf(t, sizeof t, _("%s - Media Player"), media_info(m)->title);
	else
		snprintf(t, sizeof t, "%s", _("Media Player"));
	XStoreName(dpy, win->xwin, t);
	XChangeProperty(dpy, win->xwin, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

static void play(int on)
{
	if (!m)
		return;
	double d = media_info(m)->duration;
	if (on && stopped && (media_ended(m) || (d > 0 && media_clock(m) >= d - 0.1)))   /* (at the end: from the start) */
		media_seek(m, 0);
	stopped = 0;
	media_play(m, on);
	if (on) {
		present(NULL);
		viz_reset();
		viz_tick(NULL);
	}
	update_status();
	ui_damage(controls);
	mpris_update();
}

static void stop(void)
{
	if (!m)
		return;
	media_play(m, 0);
	media_seek(m, 0);   /* (back to the start, as Windows Media Player went) */
	stopped = 1;
	present_after(30);
	show_now();
	update_status();
	ui_damage(controls);
	mpris_update();
}

static void close_media(void)
{
	if (!m)
		return;
	ui_timer_cancel(present, NULL);
	media_play(m, 0);
	video_out_free(&vo);
	media_close(m);
	m = NULL;
	have_frame = 0;
	shown_serial = -1;
	bmp_sub = NULL;
	cover_uploaded = NULL;
}

/* the window fitted to a film's picture (as big as it is, or less to fit the screen) */
static void fit_window(double zoom)
{
	if (!m || full)
		return;
	const MediaInfo *in = media_info(m);
	int vw = 360, vh = 200;
	if (in->has_video) {
		double aspect = in->aspect > 0 ? in->aspect : (double)in->w / in->h;
		vh = in->h, vw = (int)lround(in->h * aspect);
		if (in->orient >= 5) {
			int t = vw;
			vw = vh, vh = t;
		}
		vw = (int)(vw * zoom), vh = (int)(vh * zoom);
		if (vw < 1) vw = 1;
		if (vh < 1) vh = 1;
		int sw, sh;
		ui_screen_size(&sw, &sh);
		double k = fmin(1.0, fmin(sw * 0.85 / vw, (sh * 0.85 - 100) / vh));
		vw = (int)(vw * k), vh = (int)(vh * k);
		if (vw < 1) vw = 1;
		if (vh < 1) vh = 1;
	}
	int W = vw < 380 ? 380 : vw, H = MENU_H + vh + SEEK_H + CTRL_H + (statusbar ? STATUS_H : 0);
	XResizeWindow(dpy, win->xwin, (unsigned)W, (unsigned)H);
}

static void open_item(int i)
{
	if (i < 0 || i >= nlist)
		return;
	close_media();
	cur = i;
	char err[256] = "";
	/* (VA-API's surfaces shown as they are when the X server can import them: DRI3) */
	m = media_open(list[i], hw ? MEDIA_HW | (video_out_dri3() ? MEDIA_ZERO_COPY : 0) : 0, wake_fds[1], err, sizeof err);
	if (!m) {
		snprintf(error_text, sizeof error_text, "%s", err);
		char t[1400];
		snprintf(t, sizeof t, _("%s can't be played.\n\n%s"), base_name(list[i]), err);
		ui_message(_("Media Player"), t);
		stopped = 1;
		set_title();
		update_status();
		ui_redraw(win);
		return;
	}
	*error_text = 0;
	video_out_init(&vo, m);
	media_set_volume(m, vol / 100.0, muted);
	set_title();
	fit_window(1);
	playlist_fill();
	play(1);
	ui_redraw(win);
}

static int next_index(int dir)
{
	if (nlist <= 0)
		return -1;
	if (shuffle && nlist > 1) {
		int r;
		do
			r = rand() % nlist;
		while (r == cur);
		return r;
	}
	int n = cur + dir;
	if (n >= nlist || n < 0)
		return repeat ? (n + nlist) % nlist : -1;
	return n;
}

static void skip(int dir)
{
	if (dir < 0 && m && media_clock(m) > 3) {   /* (Previous: to this one's start first, as players do) */
		media_seek(m, 0);
		present_after(1);
		return;
	}
	int n = next_index(dir);
	if (n >= 0)
		open_item(n);
}

static void seek_by(double s)
{
	if (!m || media_info(m)->duration <= 0)
		return;
	media_seek(m, media_clock(m) + s);
	present_after(1);
	ui_damage(seekbar);
}

/* every quarter of a second: the time, the seek bar, the end */
static void tick(void *arg)
{
	(void)arg;
	ui_timer(250, tick, NULL);
	mpris_update();
	if (!m)
		return;
	update_status();
	if (!dragging)
		ui_damage(seekbar);
	if (media_playing(m) && media_info(m)->has_video) {
		static time_t last;
		if (time(NULL) - last >= 30) {   /* (a film playing: the screen saver and the power settings wait) */
			reset_idle();
			last = time(NULL);
		}
	}
	if (media_playing(m) && media_ended(m)) {
		int n = next_index(1);
		if (n >= 0 && (n != cur || nlist > 1 || repeat)) {
			if (n == cur) {
				media_seek(m, 0);
				present_after(1);
			} else
				open_item(n);
		} else {
			media_play(m, 0);
			stopped = 1;
			update_status();
			ui_damage(controls);
		}
	}
}

/* ---------- the seek bar ---------- */

static double position_frac(void)
{
	if (dragging)
		return drag_frac;
	if (!m || media_info(m)->duration <= 0)
		return 0;
	double f = media_clock(m) / media_info(m)->duration;
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

static void draw_seek(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	int x0 = wd->x + 10, x1 = wd->x + wd->w - 10, cy = wd->y + wd->h / 2;
	bevel(s->pm, x0 - 2, cy - 2, x1 - x0 + 4, 4, BEVEL_SUNKEN);
	if (!m || media_info(m)->duration <= 0)
		return;
	int tx = x0 + (int)(position_frac() * (x1 - x0)) - 5;
	fill(s->pm, tx, wd->y + 2, 11, wd->h - 4, C_FACE);
	bevel(s->pm, tx, wd->y + 2, 11, wd->h - 4, BEVEL_RAISED);
}

static double frac_at(Widget *wd, int x)
{
	int x0 = wd->x + 10, x1 = wd->x + wd->w - 10;
	double f = (double)(x - x0) / (x1 - x0);
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

static int seek_event(Widget *wd, XEvent *e)
{
	if (!m || media_info(m)->duration <= 0)
		return 0;
	static double last_scrub;
	double d = media_info(m)->duration;
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		dragging = 1;
		drag_frac = frac_at(wd, e->xbutton.x);
		ui_damage(wd);
		return 1;
	}
	if (e->type == MotionNotify && dragging) {
		drag_frac = frac_at(wd, e->xmotion.x);
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		double now = ts.tv_sec + ts.tv_nsec / 1e9;
		if (now - last_scrub > 0.15) {   /* (the picture follows, a few times a second) */
			media_seek(m, drag_frac * d);
			present_after(1);
			last_scrub = now;
		}
		ui_damage(wd);
		return 1;
	}
	if (e->type == ButtonRelease && dragging) {
		dragging = 0;
		media_seek(m, frac_at(wd, e->xbutton.x) * d);
		present_after(1);
		ui_damage(wd);
		update_status();
		return 1;
	}
	return 0;
}

/* ---------- the transport buttons ---------- */

enum { B_PLAY, B_PAUSE, B_STOP, B_PREV, B_REW, B_FF, B_NEXT, B_FULL, B_LIST, B_MUTE, NB };
static int btn_pressed = -1, btn_inside;

static void button_rect(Widget *wd, int b, int *x, int *y, int *w, int *h)
{
	static const int gap_before[NB] = {0, 0, 0, 8, 0, 0, 0, 8, 0, 0};
	int bx = wd->x + 6;
	for (int i = 0; i < b; i++)
		bx += 25 + gap_before[i + 1];
	if (b == B_MUTE)   /* (beside the volume, on the right) */
		bx = volume->x - 28;
	*x = bx, *y = wd->y + 4, *w = 25, *h = 22;
}

static int button_enabled(int b)
{
	if (b == B_LIST || b == B_MUTE)
		return 1;
	if (!m)
		return 0;
	int playing = media_playing(m);
	switch (b) {
	case B_PLAY: return !playing;
	case B_PAUSE: return playing;
	case B_STOP: return !stopped;
	case B_REW: case B_FF: return media_info(m)->duration > 0;
	case B_PREV: return 1;
	case B_NEXT: return next_index(1) >= 0;
	case B_FULL: return media_info(m)->has_video;
	}
	return 1;
}

static void tri(Drawable d, int x, int y, int h, int right, RGB c)   /* a solid triangle, h tall, pointing sideways */
{
	for (int i = 0; i < h; i++) {
		int len = i < h / 2 ? i + 1 : h - i;
		if (right)
			fill(d, x, y + i, len, 1, c);
		else
			fill(d, x + h / 2 - len + 1, y + i, len, 1, c);
	}
}

static void glyph(Drawable d, int b, int x, int y, RGB c)   /* in a 25 x 22 button */
{
	int cx = x + 12, cy = y + 11;
	switch (b) {
	case B_PLAY: tri(d, cx - 3, cy - 5, 11, 1, c); break;
	case B_PAUSE: fill(d, cx - 4, cy - 5, 3, 10, c), fill(d, cx + 1, cy - 5, 3, 10, c); break;
	case B_STOP: fill(d, cx - 4, cy - 4, 9, 9, c); break;
	case B_PREV: fill(d, cx - 5, cy - 4, 2, 9, c), tri(d, cx - 3, cy - 4, 9, 0, c), tri(d, cx + 1, cy - 4, 9, 0, c); break;
	case B_REW: tri(d, cx - 6, cy - 4, 9, 0, c), tri(d, cx - 1, cy - 4, 9, 0, c); break;
	case B_FF: tri(d, cx - 4, cy - 4, 9, 1, c), tri(d, cx + 1, cy - 4, 9, 1, c); break;
	case B_NEXT: tri(d, cx - 5, cy - 4, 9, 1, c), tri(d, cx - 1, cy - 4, 9, 1, c), fill(d, cx + 4, cy - 4, 2, 9, c); break;
	case B_FULL:
		line(d, cx - 6, cy - 5, cx + 6, cy - 5, c), line(d, cx - 6, cy + 4, cx + 6, cy + 4, c);
		line(d, cx - 6, cy - 5, cx - 6, cy + 4, c), line(d, cx + 6, cy - 5, cx + 6, cy + 4, c);
		fill(d, cx - 4, cy - 3, 9, 6, c);
		break;
	case B_LIST:
		for (int i = 0; i < 4; i++)
			fill(d, cx - 5, cy - 4 + i * 3, 2, 2, c), fill(d, cx - 2, cy - 4 + i * 3, 8, 2, c);
		break;
	case B_MUTE:
		fill(d, cx - 6, cy - 2, 3, 5, c);
		tri(d, cx - 4, cy - 5, 11, 0, c);
		fill(d, cx - 3, cy - 5, 2, 11, c);
		if (muted) {
			line(d, cx + 2, cy - 3, cx + 7, cy + 3, (RGB){192, 0, 0});
			line(d, cx + 2, cy + 3, cx + 7, cy - 3, (RGB){192, 0, 0});
		} else {
			line(d, cx + 2, cy - 2, cx + 2, cy + 2, c);
			line(d, cx + 4, cy - 4, cx + 4, cy + 4, c);
		}
		break;
	}
}

static void draw_controls(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	for (int b = 0; b < NB; b++) {
		int x, y, w, h;
		button_rect(wd, b, &x, &y, &w, &h);
		int on = button_enabled(b), down = b == btn_pressed && btn_inside;
		int lit = (b == B_PLAY && m && media_playing(m)) || (b == B_PAUSE && m && !media_playing(m) && !stopped) ||
		          (b == B_STOP && stopped && m) || (b == B_FULL && full) || (b == B_LIST && pl_win) || (b == B_MUTE && muted);
		bevel(s->pm, x, y, w, h, down || lit ? BEVEL_PRESSED : BEVEL_RAISED);
		if (lit && !down)
			dither(s->pm, x + 2, y + 2, w - 4, h - 4);
		int o = down || lit ? 1 : 0;
		if (on)
			glyph(s->pm, b, x + o, y + o, C_TEXT);
		else {
			glyph(s->pm, b, x + 1, y + 1, C_HILIGHT);
			glyph(s->pm, b, x, y, C_SHADOW);
		}
	}
}

static void button_clicked(int b);

static int button_at(Widget *wd, int px, int py)
{
	for (int b = 0; b < NB; b++) {
		int x, y, w, h;
		button_rect(wd, b, &x, &y, &w, &h);
		if (px >= x && px < x + w && py >= y && py < y + h)
			return b;
	}
	return -1;
}

static int controls_event(Widget *wd, XEvent *e)
{
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		int b = button_at(wd, e->xbutton.x, e->xbutton.y);
		if (b < 0 || !button_enabled(b))
			return 0;
		btn_pressed = b, btn_inside = 1;
		ui_damage(wd);
		return 1;
	}
	if (e->type == MotionNotify && btn_pressed >= 0) {
		int in = button_at(wd, e->xmotion.x, e->xmotion.y) == btn_pressed;
		if (in != btn_inside) {
			btn_inside = in;
			ui_damage(wd);
		}
		return 1;
	}
	if (e->type == ButtonRelease && btn_pressed >= 0) {
		int b = btn_pressed, go = btn_inside;
		btn_pressed = -1;
		ui_damage(wd);
		if (go)
			button_clicked(b);
		return 1;
	}
	return 0;
}

static void volume_changed(Widget *w)
{
	vol = w->value;
	if (m)
		media_set_volume(m, vol / 100.0, muted);
	save_settings();
	mpris_update();
}

static void set_mute(int on)
{
	muted = on;
	if (m)
		media_set_volume(m, vol / 100.0, muted);
	save_settings();
	ui_damage(controls);
}

static void volume_by(int d)
{
	vol = vol + d < 0 ? 0 : vol + d > 100 ? 100 : vol + d;
	volume->value = vol;
	ui_damage(volume);
	if (m)
		media_set_volume(m, vol / 100.0, muted);
	save_settings();
	mpris_update();
}

/* ---------- the status bar ---------- */

static void draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	char state[64], tm[72], a[32], b[32];
	const char *st = !m ? (*error_text ? _("Error") : _("Ready")) : stopped ? _("Stopped") : media_playing(m) ? _("Playing")
	                                                                                                       : _("Paused");
	snprintf(state, sizeof state, "%s", st);
	*tm = 0;
	if (m) {
		time_text(a, sizeof a, dragging ? drag_frac * media_info(m)->duration : media_clock(m));
		if (media_info(m)->duration > 0) {
			time_text(b, sizeof b, media_info(m)->duration);
			snprintf(tm, sizeof tm, "%s / %s", a, b);
		} else
			snprintf(tm, sizeof tm, "%s", a);
	}
	BFont *f = ui_font(0);
	int tw = font_width(f, "00:00:00 / 00:00:00", -1) + 12, sw = 90;
	int y = wd->y + 2, h = wd->h - 3, base = y + (h + font_ascent(f)) / 2 - 1;
	int x1 = wd->x + 2, x2 = x1 + sw + 2, x3 = wd->x + wd->w - 2 - tw;
	if (x3 < x2 + 2)
		x3 = x2 + 2;
	bevel(s->pm, x1, y, sw, h, BEVEL_THIN_IN);
	font_draw_fit(f, s, x1 + 4, base, sw - 8, C_TEXT, state);
	if (x3 - x2 - 2 > 0) {
		bevel(s->pm, x2, y, x3 - x2 - 2, h, BEVEL_THIN_IN);
		if (x3 - x2 - 10 > 0) {
			if (m) {
				const MediaInfo *in = media_info(m);
				char t[600];
				if (*in->artist)
					snprintf(t, sizeof t, "%s - %s", in->artist, in->title);
				else
					snprintf(t, sizeof t, "%s", in->title);
				font_draw_fit(f, s, x2 + 4, base, x3 - x2 - 10, C_TEXT, t);
			} else if (*error_text)
				font_draw_fit(f, s, x2 + 4, base, x3 - x2 - 10, C_TEXT, error_text);
		}
	}
	if (wd->x + wd->w - 2 - x3 > 0) {
		bevel(s->pm, x3, y, tw, h, BEVEL_THIN_IN);
		font_draw_fit(f, s, x3 + 4, base, tw - 8, C_TEXT, tm);
	}
}

static void update_status(void)
{
	if (status && !status->hidden)
		ui_damage(status);
}

/* ---------- full screen ---------- */

static void pointer_hide(void *arg)
{
	(void)arg;
	if (full)
		hide_pointer(win->xwin, 1);
}

static void toggle_full(void)
{
	if (!full && (!m || !media_info(m)->has_video))
		return;
	full = !full;
	set_fullscreen(win, full);
	if (!full) {
		ui_timer_cancel(pointer_hide, NULL);
		hide_pointer(win->xwin, 0);
	} else
		ui_timer(2000, pointer_hide, NULL);
	layout(win);
	ui_redraw(win);
}

/* ---------- menus ---------- */

enum {
	M_OPEN = 1, M_ADD, M_CLOSE, M_PROPS, M_EXIT, M_FULL, M_ZOOM50, M_ZOOM100, M_ZOOM200, M_VIZ, M_LIST, M_STATUS, M_HW,
	M_PLAYPAUSE, M_STOP, M_PREV, M_NEXT, M_REW, M_FF, M_VOLUP, M_VOLDOWN, M_MUTE, M_REPEAT, M_SHUFFLE, M_ABOUT,
	M_AUDIO = 100, M_SUB = 200, M_SUB_OFF = 299, M_VIZ_STYLE = 300,
};

static const char *const media_exts[] = {".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".wmv", ".asf", ".mpg", ".mpeg",
                                         ".ts", ".m2ts", ".mts", ".ogv", ".flv", ".3gp", ".vob", ".mp3", ".ogg", ".oga",
                                         ".opus", ".flac", ".wav", ".m4a", ".aac", ".wma", ".mka", ".ac3", ".dts", ".aiff",
                                         ".aif", ".ape", ".wv", ".mid", ".m3u", NULL};

static void picked_open(const char *path)
{
	for (int i = 0; i < nlist; i++)
		free(list[i]);
	nlist = 0;
	list_add(path);
	open_item(0);
}

static void picked_add(const char *path)
{
	list_add(path);
	playlist_fill();
	if (!m)
		open_item(nlist - 1);
	ui_damage(controls);
}

static void browse(void (*cb)(const char *))
{
	file_browse(win, cur >= 0 && cur < nlist ? list[cur] : NULL, media_exts, "audio-x-generic", cb);
}

static void properties(void)
{
	if (!m)
		return;
	const MediaInfo *in = media_info(m);
	char t[2400], len[32] = "", v[200] = "", a[128] = "";
	if (in->duration > 0)
		time_text(len, sizeof len, in->duration);
	if (in->has_video)
		snprintf(v, sizeof v, _("Video: %s, %d x %d, %.3g frames a second%s\n"), in->video_codec, in->w, in->h, in->fps,
		         in->hw ? _(" (hardware decoding)") : "");
	if (in->has_audio)
		snprintf(a, sizeof a, _("Audio: %s\n"), in->audio_codec);
	snprintf(t, sizeof t, _("%s\n\nLocation: %s\nLength: %s\n%s%s%s%s"), in->title, cur >= 0 ? list[cur] : "",
	         *len ? len : _("Unknown"), v, a, *in->artist ? _("Artist: ") : "", in->artist);
	if (*in->album) {
		size_t k = strlen(t);
		snprintf(t + k, sizeof t - k, _("\nAlbum: %s"), in->album);
	}
	ui_message(_("Properties"), t);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (id >= M_AUDIO && id < M_AUDIO + MEDIA_TRACKS && m) {
		media_set_audio(m, id - M_AUDIO);
		present_after(1);
		return;
	}
	if (id >= M_SUB && id < M_SUB + MEDIA_TRACKS && m) {
		media_set_sub(m, id - M_SUB);
		show_now();
		return;
	}
	if (id >= M_VIZ_STYLE && id < M_VIZ_STYLE + VIZ_STYLES) {   /* (a visualization: on, and that one) */
		viz_on = 1;
		if (viz_style != id - M_VIZ_STYLE)
			viz_reset();
		viz_style = id - M_VIZ_STYLE;
		save_settings();
		viz_tick(NULL);
		show_now();
		return;
	}
	switch (id) {
	case M_SUB_OFF: if (m) media_set_sub(m, -1), show_now(); break;
	case M_OPEN: browse(picked_open); break;
	case M_ADD: browse(picked_add); break;
	case M_CLOSE: close_media(); stopped = 1; set_title(); ui_redraw(win); break;
	case M_PROPS: properties(); break;
	case M_EXIT: ui_close(win); break;
	case M_FULL: toggle_full(); break;
	case M_ZOOM50: fit_window(0.5); break;
	case M_ZOOM100: fit_window(1); break;
	case M_ZOOM200: fit_window(2); break;
	case M_VIZ: viz_on = 0, save_settings(), show_now(); break;   /* (None) */
	case M_STATUS: statusbar = !statusbar, save_settings(), layout(win), ui_redraw(win); break;
	case M_HW: hw = !hw, save_settings(); break;
	case M_LIST: button_clicked(B_LIST); break;
	case M_PLAYPAUSE: if (m) play(!media_playing(m)); break;
	case M_STOP: stop(); break;
	case M_PREV: skip(-1); break;
	case M_NEXT: skip(1); break;
	case M_REW: seek_by(-10); break;
	case M_FF: seek_by(10); break;
	case M_VOLUP: volume_by(5); break;
	case M_VOLDOWN: volume_by(-5); break;
	case M_MUTE: set_mute(!muted); break;
	case M_REPEAT: repeat = !repeat, save_settings(); break;
	case M_SHUFFLE: shuffle = !shuffle, save_settings(); break;
	case M_ABOUT: {
		char t[200];
		snprintf(t, sizeof t, _("Deskpad Media Player\nVersion %s"), DESKPAD_VERSION);
		ui_message(_("About Media Player"), t);
		break;
	}
	}
	ui_damage(controls);
}

/* Play's submenus: the sound tracks and the subtitles (static: the menu keeps pointers to them) */
static UiMenuItem audio_items[MEDIA_TRACKS], sub_items[MEDIA_TRACKS + 1], vol_items[3];

static int track_menus(void)
{
	const MediaInfo *in = m ? media_info(m) : NULL;
	int na = in ? in->naudio : 0, ns = in ? in->nsubs : 0, a = m ? media_audio(m) : -1, s = m ? media_sub(m) : -1;
	for (int i = 0; i < na; i++)
		audio_items[i] = (UiMenuItem){.label = in->audio_names[i], .id = M_AUDIO + i, .radio = 1, .checked = i == a};
	sub_items[0] = (UiMenuItem){.label = _("Off"), .id = M_SUB_OFF, .radio = 1, .checked = s < 0};
	for (int i = 0; i < ns; i++)
		sub_items[i + 1] = (UiMenuItem){.label = in->sub_names[i], .id = M_SUB + i, .radio = 1, .checked = i == s};
	vol_items[0] = (UiMenuItem){.label = _("Up\tUp Arrow"), .id = M_VOLUP};
	vol_items[1] = (UiMenuItem){.label = _("Down\tDown Arrow"), .id = M_VOLDOWN};
	vol_items[2] = (UiMenuItem){.label = _("Mute\tM"), .id = M_MUTE, .checked = muted};
	return na;
}

static int play_menu(UiMenuItem *it)
{
	int na = track_menus(), playing = m && media_playing(m), n = 0;
	const MediaInfo *in = m ? media_info(m) : NULL;
	it[n++] = (UiMenuItem){.label = playing ? _("Pause\tSpace") : _("Play\tSpace"), .id = M_PLAYPAUSE, .disabled = !m};
	it[n++] = (UiMenuItem){.label = _("Stop\tPeriod"), .id = M_STOP, .disabled = !m || stopped};
	it[n++] = (UiMenuItem){.separator = 1};
	it[n++] = (UiMenuItem){.label = _("Previous\tPage Up"), .id = M_PREV, .disabled = !m};
	it[n++] = (UiMenuItem){.label = _("Next\tPage Down"), .id = M_NEXT, .disabled = next_index(1) < 0};
	it[n++] = (UiMenuItem){.label = _("Rewind\tLeft Arrow"), .id = M_REW, .disabled = !in || in->duration <= 0};
	it[n++] = (UiMenuItem){.label = _("Fast Forward\tRight Arrow"), .id = M_FF, .disabled = !in || in->duration <= 0};
	it[n++] = (UiMenuItem){.separator = 1};
	it[n++] = (UiMenuItem){.label = _("Audio Track"), .sub = audio_items, .nsub = na, .disabled = na < 2};
	it[n++] = (UiMenuItem){.label = _("Subtitles"), .sub = sub_items, .nsub = (in ? in->nsubs : 0) + 1,
	                       .disabled = !in || !in->nsubs};
	it[n++] = (UiMenuItem){.label = _("Volume"), .sub = vol_items, .nsub = 3};
	it[n++] = (UiMenuItem){.separator = 1};
	it[n++] = (UiMenuItem){.label = _("Repeat"), .id = M_REPEAT, .checked = repeat};
	it[n++] = (UiMenuItem){.label = _("Shuffle"), .id = M_SHUFFLE, .checked = shuffle};
	return n;
}

static void menubar_clicked(Widget *w)
{
	UiMenuItem it[16];
	int n = 0;
	switch (w->value) {
	case 0:
		it[n++] = (UiMenuItem){.label = _("Open...\tCtrl+O"), .id = M_OPEN};
		it[n++] = (UiMenuItem){.label = _("Add to Playlist..."), .id = M_ADD};
		it[n++] = (UiMenuItem){.label = _("Close\tCtrl+W"), .id = M_CLOSE, .disabled = !m};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS, .disabled = !m};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Exit"), .id = M_EXIT};
		break;
	case 1: {
		const MediaInfo *in = m ? media_info(m) : NULL;
		int vid = in && in->has_video;
		it[n++] = (UiMenuItem){.label = _("Full Screen\tAlt+Enter"), .id = M_FULL, .disabled = !vid, .checked = full};
		it[n++] = (UiMenuItem){.label = _("Zoom 50%"), .id = M_ZOOM50, .disabled = !vid};
		it[n++] = (UiMenuItem){.label = _("Zoom 100%"), .id = M_ZOOM100, .disabled = !vid};
		it[n++] = (UiMenuItem){.label = _("Zoom 200%"), .id = M_ZOOM200, .disabled = !vid};
		it[n++] = (UiMenuItem){.separator = 1};
		static UiMenuItem vz[1 + VIZ_STYLES];   /* (None, then each kind: one chosen) */
		vz[0] = (UiMenuItem){.label = _("None"), .id = M_VIZ, .radio = 1, .checked = !viz_on};
		for (int i = 0; i < VIZ_STYLES; i++)
			vz[1 + i] = (UiMenuItem){.label = _(viz_names[i]), .id = M_VIZ_STYLE + i, .radio = 1,
			                         .checked = viz_on && viz_style == i};
		it[n++] = (UiMenuItem){.label = _("Visualization"), .sub = vz, .nsub = 1 + VIZ_STYLES};
		it[n++] = (UiMenuItem){.label = _("Playlist\tCtrl+L"), .id = M_LIST, .checked = pl_win != NULL};
		it[n++] = (UiMenuItem){.label = _("Status Bar"), .id = M_STATUS, .checked = statusbar};
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Hardware Acceleration"), .id = M_HW, .checked = hw};
		break;
	}
	case 2:
		n = play_menu(it);
		break;
	default:
		it[n++] = (UiMenuItem){.label = _("About Media Player"), .id = M_ABOUT};
	}
	ui_menubar_open(w, it, n, menu_chosen);
}

/* ---------- the video area: double-click for full screen, right-click for a menu, the wheel for the volume ---- */

static int video_event(Widget *wd, XEvent *e)
{
	(void)wd;
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		static Time last;
		if (e->xbutton.time - last < 400) {
			toggle_full();
			last = 0;
		} else
			last = e->xbutton.time;
		return 1;
	}
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {
		volume_by(e->xbutton.button == Button4 ? 5 : -5);
		return 1;
	}
	if (e->type == ButtonPress && e->xbutton.button == Button3) {
		UiMenuItem it[20];
		int n = play_menu(it);
		it[n++] = (UiMenuItem){.separator = 1};
		it[n++] = (UiMenuItem){.label = _("Full Screen\tAlt+Enter"), .id = M_FULL, .checked = full,
		                       .disabled = !m || !media_info(m)->has_video};
		it[n++] = (UiMenuItem){.label = _("Properties"), .id = M_PROPS, .disabled = !m};
		ui_menu(win, it, n, e->xbutton.x_root, e->xbutton.y_root, menu_chosen);
		return 1;
	}
	return 0;
}

/* ---------- the playlist window ---------- */

static void playlist_fill(void)
{
	if (!pl_win)
		return;
	const char **items = calloc((size_t)(nlist ? nlist : 1), sizeof *items);
	char (*rows)[300] = calloc((size_t)(nlist ? nlist : 1), sizeof *rows);
	if (!items || !rows) {
		free(items);
		free(rows);
		return;
	}
	for (int i = 0; i < nlist; i++) {
		snprintf(rows[i], sizeof rows[i], "%s%s", i == cur ? "\xe2\x96\xb6 " : "", base_name(list[i]));
		items[i] = rows[i];
	}
	int sel = pl_list->value;
	ui_set_items(pl_list, items, nlist);
	pl_list->value = sel >= 0 && sel < nlist ? sel : cur;
	free(items);
	free(rows);
	ui_redraw(pl_win);
}

static void pl_activate(Widget *w)
{
	if (w->value >= 0)
		open_item(w->value);
}

static void pl_remove(Widget *w)
{
	(void)w;
	int i = pl_list->value;
	if (i < 0 || i >= nlist)
		return;
	if (i == cur) {
		close_media();
		stopped = 1;
		cur = -1;
		set_title();
		ui_redraw(win);
	} else if (i < cur)
		cur--;
	free(list[i]);
	memmove(list + i, list + i + 1, (size_t)(nlist - i - 1) * sizeof *list);
	nlist--;
	playlist_fill();
}

static void pl_move(int d)
{
	int i = pl_list->value, j = i + d;
	if (i < 0 || j < 0 || i >= nlist || j >= nlist)
		return;
	char *t = list[i];
	list[i] = list[j], list[j] = t;
	if (cur == i)
		cur = j;
	else if (cur == j)
		cur = i;
	pl_list->value = j;
	playlist_fill();
}

static void pl_up(Widget *w) { (void)w; pl_move(-1); }
static void pl_down(Widget *w) { (void)w; pl_move(1); }
static void pl_add(Widget *w) { (void)w; browse(picked_add); }
static void pl_close(Widget *w) { ui_close(w->win); }

static void pl_gone(UiWindow *uw)
{
	(void)uw;
	pl_win = NULL;
	pl_list = NULL;
	ui_damage(controls);
}

static void pl_layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	for (Widget *w = uw->first; w; w = w->next)
		if (w == pl_list)
			w->x = 8, w->y = 8, w->w = W - 16, w->h = H - 16 - 31;
		else if (w->type == UI_BUTTON)
			w->y = H - 31;
	Widget *c = uw->last;
	if (c)
		c->x = W - 8 - 75;
}

static void playlist_open(void)
{
	if (pl_win) {
		ui_close(pl_win);
		return;
	}
	pl_win = ui_window(_("Playlist"), 320, 360, 0);
	if (!pl_win)
		return;
	pl_win->on_destroy = pl_gone;
	pl_win->on_resize = pl_layout;
	pl_list = ui_add(pl_win, UI_LIST, 8, 8, 304, 313, "");
	pl_list->view = UI_VIEW_DETAILS;
	const char *const cols[] = {_("Title")};
	const int widths[] = {280}, right[] = {0};
	ui_list_columns(pl_list, cols, widths, right, 1);
	pl_list->full_row = 1;
	pl_list->sort_col = -1;
	pl_list->on_activate = pl_activate;
	int y = 360 - 31;
	int aw = ui_text_w(_("Add..."), 0) + 16, rw = ui_text_w(_("Remove"), 0) + 16;
	aw = aw < 54 ? 54 : aw, rw = rw < 60 ? 60 : rw;
	Widget *b = ui_add(pl_win, UI_BUTTON, 8, y, aw, 23, _("Add..."));
	b->on_change = pl_add;
	b = ui_add(pl_win, UI_BUTTON, 8 + aw + 4, y, rw, 23, _("Remove"));
	b->on_change = pl_remove;
	int ux = 8 + aw + 4 + rw + 8;   /* (after Remove, however long it is in the language) */
	b = ui_add(pl_win, UI_BUTTON, ux, y, 30, 23, "\xe2\x86\x91");
	b->on_change = pl_up;
	b = ui_add(pl_win, UI_BUTTON, ux + 34, y, 30, 23, "\xe2\x86\x93");
	b->on_change = pl_down;
	b = ui_add(pl_win, UI_BUTTON, 320 - 8 - 75, y, 75, 23, _("Close"));
	b->is_cancel = 1;
	b->on_change = pl_close;
	ui_show(pl_win);
	playlist_fill();
	ui_damage(controls);
}

static void button_clicked(int b)
{
	switch (b) {
	case B_PLAY: play(1); break;
	case B_PAUSE: play(0); break;
	case B_STOP: stop(); break;
	case B_PREV: skip(-1); break;
	case B_REW: seek_by(-10); break;
	case B_FF: seek_by(10); break;
	case B_NEXT: skip(1); break;
	case B_FULL: toggle_full(); break;
	case B_LIST: playlist_open(); break;
	case B_MUTE: set_mute(!muted); break;
	}
	ui_damage(controls);
}

/* ---------- the window ---------- */

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	menubar->hidden = seekbar->hidden = controls->hidden = volume->hidden = full;
	status->hidden = full || !statusbar;
	if (full) {
		video->x = 0, video->y = 0, video->w = W, video->h = H;
		return;
	}
	int sh = statusbar ? STATUS_H : 0;
	menubar->x = 0, menubar->y = 0, menubar->w = W, menubar->h = MENU_H;
	status->x = 0, status->y = H - sh, status->w = W, status->h = sh;
	controls->x = 0, controls->y = H - sh - CTRL_H, controls->w = W, controls->h = CTRL_H;
	seekbar->x = 0, seekbar->y = controls->y - SEEK_H, seekbar->w = W, seekbar->h = SEEK_H;
	int vh = seekbar->y - MENU_H;
	video->x = 0, video->y = MENU_H, video->w = W, video->h = vh > 0 ? vh : 0;
	volume->x = W - 8 - 90, volume->y = controls->y + 3, volume->w = 90, volume->h = 24;
}

static int on_key(UiWindow *uw, KeySym k, unsigned state)
{
	(void)uw;
	KeySym lo, hi;
	XConvertCase(k, &lo, &hi);
	k = lo;
	int ctrl = state & ControlMask, alt = state & Mod1Mask;
	if (ctrl && k == XK_o) {
		browse(picked_open);
		return 1;
	}
	if (ctrl && k == XK_w) {
		menu_chosen(win, M_CLOSE);
		return 1;
	}
	if (ctrl && k == XK_l) {
		playlist_open();
		return 1;
	}
	if ((alt && k == XK_Return) || (!ctrl && !alt && k == XK_f) || k == XK_F11) {
		toggle_full();
		return 1;
	}
	if (ctrl || alt)
		return 0;
	switch (k) {
	case XK_space: case XK_p: if (m) play(!media_playing(m)); return 1;
	case XK_period: stop(); return 1;
	case XK_Escape: if (full) toggle_full(); return 1;
	case XK_Left: seek_by(state & ShiftMask ? -60 : -10); return 1;
	case XK_Right: seek_by(state & ShiftMask ? 60 : 10); return 1;
	case XK_Up: volume_by(5); return 1;
	case XK_Down: volume_by(-5); return 1;
	case XK_m: set_mute(!muted); return 1;
	case XK_Prior: skip(-1); return 1;
	case XK_Next: skip(1); return 1;
	}
	return 0;
}

/* ---------- one Media Player: files opened while it runs go to its playlist ---------- */

static Window ipc;          /* (owns _DESKPAD_MEDIA; others append paths to its _DESKPAD_MEDIA_ADD) */
static Atom a_add;

static void raise_window(void)
{
	XMapRaised(dpy, win->xwin);
	XEvent ev = {0};
	ev.xclient.type = ClientMessage;
	ev.xclient.window = win->xwin;
	ev.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = 2;
	XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	XFlush(dpy);
}

/* the files to the Media Player running (0: sent, this one's done); else this one becomes the one others send
   to. The server held while it's decided: two started at once don't both become it */
static int send_to_running(int argc, char **argv)
{
	/* paths, each ending in a NUL (none: just shown); made before the server's held (a slow disk can't stall it) */
	char buf[65536];
	size_t n = 0;
	for (int i = 1; i < argc; i++) {
		char real[PATH_MAX];
		const char *p = argv[i];
		if (!strcmp(p, "--"))
			continue;
		if (realpath(p, real))
			p = real;
		else if (p[0] != '/' && !strstr(p, "://")) {   /* (made absolute here, where it was meant) */
			char cwd[PATH_MAX];
			if (getcwd(cwd, sizeof cwd))
				snprintf(real, sizeof real, "%.2000s/%.2000s", cwd, p), p = real;
		}
		size_t l = strlen(p) + 1;
		if (n + l > sizeof buf)
			break;
		memcpy(buf + n, p, l);
		n += l;
	}
	Atom me = XInternAtom(dpy, "_DESKPAD_MEDIA", False);
	a_add = XInternAtom(dpy, "_DESKPAD_MEDIA_ADD", False);
	XGrabServer(dpy);
	Window owner = XGetSelectionOwner(dpy, me);
	if (owner == None) {
		XSetWindowAttributes a = {.event_mask = PropertyChangeMask};
		ipc = XCreateWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent, CWEventMask, &a);
		XSetSelectionOwner(dpy, me, ipc, CurrentTime);
		XUngrabServer(dpy);
		XFlush(dpy);
		return -1;
	}
	XChangeProperty(dpy, owner, a_add, XA_STRING, 8, PropModeAppend, (unsigned char *)buf, (int)n);
	XUngrabServer(dpy);
	XSync(dpy, False);
	return 0;
}

/* files sent here: added to the playlist; played straight away when nothing is (paused: it waits its turn) */
static int ipc_event(XEvent *e)
{
	if (e->type != PropertyNotify || e->xproperty.window != ipc || e->xproperty.atom != a_add ||
	    e->xproperty.state != PropertyNewValue)
		return 0;
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *p = NULL;
	if (XGetWindowProperty(dpy, ipc, a_add, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &after, &p) != Success ||
	    !p)
		return 1;
	int first = nlist, idle = !m || stopped;
	for (unsigned long i = 0; i < n;) {
		const char *s = (const char *)p + i;
		size_t l = strnlen(s, n - i);
		if (l)
			list_add(s);
		i += l + 1;
	}
	XFree(p);
	playlist_fill();
	if (idle && nlist > first) {
		open_item(first);
		raise_window();
	} else if (nlist == first)   /* (started again without files: shown) */
		raise_window();
	mpris_update();
	ui_damage(controls);
	return 1;
}

static int hook(XEvent *e)
{
	if (ipc_event(e))
		return 1;
	if (video_out_event(&vo, e))
		return 1;
	if (e->type == MotionNotify && full && e->xmotion.window == win->xwin) {
		hide_pointer(win->xwin, 0);
		ui_timer_cancel(pointer_hide, NULL);
		ui_timer(2000, pointer_hide, NULL);
	}
	return 0;
}

static void closed(UiWindow *uw)
{
	close_media();
	if (pl_win)
		ui_close(pl_win);
	ui_close(uw);
	ui_quit();
}

/* ---------- MPRIS (mpris.c) ---------- */

void player_mpris_state(MprisState *st)
{
	st->status = !m || stopped ? 0 : media_playing(m) ? 1 : 2;
	st->path = m && cur >= 0 && cur < nlist ? list[cur] : NULL;
	st->info = m ? media_info(m) : NULL;
	st->track = cur;
	st->position = m ? media_clock(m) : 0;
	st->volume = vol / 100.0;
	st->can_next = shuffle ? nlist > 1 : repeat ? nlist > 0 : cur + 1 < nlist;
	st->can_prev = m != NULL || cur > 0;
	st->can_play = m != NULL || nlist > 0;
	st->can_seek = m && media_info(m)->duration > 0;
}

void player_mpris_do(int what)
{
	switch (what) {
	case MPRIS_PLAY:
	case MPRIS_PLAY_PAUSE:
		if (!m)
			open_item(cur >= 0 && cur < nlist ? cur : 0);
		else
			play(what == MPRIS_PLAY || stopped || !media_playing(m));
		break;
	case MPRIS_PAUSE:
		if (m && !stopped)
			play(0);
		break;
	case MPRIS_STOP: stop(); break;
	case MPRIS_NEXT: skip(1); break;
	case MPRIS_PREVIOUS: skip(-1); break;
	case MPRIS_RAISE: raise_window(); break;
	case MPRIS_QUIT: closed(win); return;   /* (the window's gone: nothing to draw) */
	}
	ui_damage(controls);
}

void player_mpris_seek(double t)
{
	if (!m || media_info(m)->duration <= 0)
		return;
	media_seek(m, t);
	present_after(1);
	ui_damage(seekbar);
}

void player_mpris_volume(double v)
{
	vol = (int)lround(v * 100);
	volume->value = vol;
	ui_damage(volume);
	if (m)
		media_set_volume(m, vol / 100.0, muted);
	save_settings();
}

static void draw_icon(Drawable d, int x, int y, int arg)
{
	(void)arg;
	fill(d, x + 3, y + 5, 26, 20, C_FACE);
	bevel(d, x + 3, y + 5, 26, 20, BEVEL_RAISED);
	fill(d, x + 6, y + 8, 20, 12, (RGB){0, 0, 0});
	tri(d, x + 13, y + 9, 9, 1, (RGB){0, 200, 0});
	fill(d, x + 6, y + 22, 20, 1, C_SHADOW);
}

int player_main(int argc, char **argv)
{
	srand((unsigned)time(NULL));
	ui_set_class("deskpad-media");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-media: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	if (send_to_running(argc, argv) == 0)
		return 0;
	load_settings();
	for (int i = 1; i < argc; i++)
		if (strcmp(argv[i], "--"))
			list_add(argv[i]);
	if (wake_pipe(wake_fds) != 0)
		return 1;
	win = ui_window(_("Media Player"), 380, MENU_H + 200 + SEEK_H + CTRL_H + STATUS_H, 0);
	if (!win)
		return 1;
	ui_window_icon(win, draw_icon, 0);
	win->on_close = closed;
	win->on_resize = layout;
	win->on_key = on_key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 0, 0, "");
	const char *const menus[] = {_("File"), _("View"), _("Play"), _("Help")};
	ui_set_items(menubar, menus, 4);
	menubar->on_change = menubar_clicked;
	video = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	video->draw = draw_video;
	video->event = video_event;
	video->keep_ltr = 1;   /* (the film, its subtitles and the visualizations as they are, in a window laid out right to left) */
	seekbar = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	seekbar->draw = draw_seek;
	seekbar->event = seek_event;
	controls = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	controls->draw = draw_controls;
	controls->event = controls_event;
	volume = ui_add(win, UI_TRACKBAR, 0, 0, 90, 24, "");
	volume->min = 0, volume->max = 100, volume->step = 5, volume->value = vol;
	volume->on_change = volume_changed;
	status = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	status->draw = draw_status;
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {
		hints->flags = PMinSize;
		hints->min_width = 380;
		hints->min_height = MENU_H + 60 + SEEK_H + CTRL_H + STATUS_H;
		ui_set_size_hints(win, hints);
		XFree(hints);
	}
	layout(win);
	ui_watch(wake_fds[0], woke, NULL);
	ui_event_hook(hook);
	ui_show(win);
	set_title();
	mpris_start();
	ui_timer(250, tick, NULL);
	if (nlist)
		open_item(0);
	ui_run();
	close_media();
	return 0;
}
