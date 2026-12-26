/* The timeline, as Vegas's: the time and the ruler along the top (markers, the loop region), the tracks' headers
 * on the left (name, mute and solo, a level, an audio track's pan), their events on the right, the transport
 * along the foot. Events are dragged to move them (with the ones grouped with them: a file's picture and its
 * sound), by an edge to trim them, by a top corner for a fade; where two on a track overlap, that's the
 * transition between them. Snapping: to the cursor, markers, the loop's ends and the other events' edges. */
#define _GNU_SOURCE
#include "mm.h"
#include "toolband.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HW 250           /* (the headers' width) */
#define RULER_H 32
#define SB UI_SCROLL_W
#define EV_HEAD 13       /* (an event's name strip) */
#define EDGE 5           /* (how near an edge a press trims) */
#define FADE_ZONE 10     /* (a top corner: a fade) */
#define SNAP_PX 8

static Widget *tl;
static UiWindow *uw;
static double pps = 42;          /* (pixels a second) */
static double scroll_t;          /* (the time at the lanes' left edge) */
static int scroll_y;             /* (pixels the tracks are scrolled up) */
static double cursor;
static int snapping = 1;
static void (*cursor_cb)(double), (*edit_cb)(void);
static UiBar hbar, vbar;
static int bar_held;             /* (1: the bottom bar, 2: the side one) */

enum { D_NONE, D_CURSOR, D_MOVE, D_TRIM_L, D_TRIM_R, D_FADE_IN, D_FADE_OUT, D_LOOP, D_LEVEL, D_PAN, D_ENV };
static int clicked_id;       /* (the event pressed last) */
static int press_chosen;     /* (it was one of several chosen: a click with no drag leaves it alone chosen) */
static int drag, drag_moved, drag_track, drag_id, drag_x0, drag_y0, drag_env;
static double drag_t0, drag_loop_a;
typedef struct {
	int id, track;
	double start, length, offset, fade_in, fade_out;
} Orig;
static Orig *orig;
static int norig;

enum { T_START, T_PREV, T_PLAY, T_PAUSE, T_STOP, T_NEXT, T_END, T_LOOP, T_SNAP, T_COUNT };
static int tbtn_x[T_COUNT], tbtn_hover = -1, tbtn_pressed = -1, looping;
static Widget *tbar;   /* (the transport: under the preview) */
static const char *const tbtn_icons[T_COUNT] = {"media-skip-backward", "media-seek-backward", "media-playback-start",
                                                "media-playback-pause", "media-playback-stop", "media-seek-forward",
                                                "media-skip-forward", "media-playlist-repeat", "view-grid"};
static const char *const tbtn_tips[T_COUNT] = {N_("Go to Start"), N_("Previous Frame"), N_("Play"), N_("Pause"), N_("Stop"),
                                               N_("Next Frame"), N_("Go to End"), N_("Loop Playback"), N_("Enable Snapping")};

/* ---------- where things are ---------- */

static int lane_x(void) { return tl->x + HW; }
static int lane_w(void) { return tl->w - HW - SB; }
static int lane_y(void) { return tl->y + RULER_H; }
static int lane_h(void) { return tl->h - RULER_H - SB; }
static double x_to_t(int x) { return scroll_t + (x - lane_x()) / pps; }
static int t_to_x(double t) { return lane_x() + (int)lround((t - scroll_t) * pps); }

static int track_y(int i)   /* (its top, scrolled) */
{
	int y = lane_y() - scroll_y;
	for (int k = 0; k < i && k < P.ntr; k++)
		y += P.tr[k].height;
	return y;
}

static int tracks_h(void)
{
	int h = 0;
	for (int i = 0; i < P.ntr; i++)
		h += P.tr[i].height;
	return h;
}

static int track_at(int y)
{
	int ty = lane_y() - scroll_y;
	for (int i = 0; i < P.ntr; i++) {
		if (y >= ty && y < ty + P.tr[i].height)
			return i;
		ty += P.tr[i].height;
	}
	return -1;
}

static Event *find_id(int id, int *ti, int *ei)
{
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].id == id) {
				if (ti)
					*ti = i;
				if (ei)
					*ei = k;
				return &P.tr[i].ev[k];
			}
	return NULL;
}

static double media_dur(const Event *e)   /* (how much of its file there is: INFINITY for a still, a title) */
{
	if (e->kind != EV_MEDIA || !e->path)
		return INFINITY;
	MediaInfo *mi = media_info(e->path);
	if (!mi || !mi->ok || mi->info.still || mi->info.duration <= 0)
		return INFINITY;
	return mi->info.duration;
}

/* ---------- drawing ---------- */

static void put_px(Surface *s, const uint32_t *px, int w, int h, int x, int y, int cx0, int cx1)
{
	int sx = 0;   /* (cut to cx0..cx1 sideways) */
	if (x < cx0)
		sx = cx0 - x, w -= sx, x = cx0;
	if (x + w > cx1)
		w = cx1 - x;
	if (w <= 0 || h <= 0)
		return;
	uint32_t *rows = malloc(sizeof *rows * (size_t)w * (size_t)h);
	if (!rows)
		return;
	for (int r = 0; r < h; r++)
		memcpy(rows + (size_t)r * (size_t)w, px + (size_t)r * (size_t)(w + sx) + sx, sizeof *rows * (size_t)w);
	XImage *im = XCreateImage(ui_display(), DefaultVisual(ui_display(), DefaultScreen(ui_display())), 24, ZPixmap, 0, (char *)rows,
	                          (unsigned)w, (unsigned)h, 32, w * 4);
	if (im) {
		XPutImage(ui_display(), s->pm, draw_gc(), im, 0, 0, x, y, (unsigned)w, (unsigned)h);
		im->data = NULL;
		XDestroyImage(im);
	}
	free(rows);
}

/* (the stride of px is its own w: put_px's copy works that out from the frame) */
static void put_frame(Surface *s, const MmFrame *f, int x, int y, int cx0, int cx1)
{
	int sx = x < cx0 ? cx0 - x : 0, w = f->w - sx;
	if (x + f->w > cx1)
		w = cx1 - x - sx;
	if (w <= 0)
		return;
	uint32_t *rows = malloc(sizeof *rows * (size_t)w * (size_t)f->h);
	if (!rows)
		return;
	for (int r = 0; r < f->h; r++)
		memcpy(rows + (size_t)r * (size_t)w, f->px + (size_t)r * (size_t)f->w + sx, sizeof *rows * (size_t)w);
	put_px(s, rows, w, f->h, x + sx, y, cx0, cx1);
	free(rows);
}

static void draw_text(Surface *s, int x, int y, RGB c, const char *t, int bold)
{
	BFont *f = ui_font(bold);
	font_draw(f, s, x, y + font_ascent(f), c, t, -1);
}

static void draw_ruler(Surface *s)
{
	int x0 = lane_x(), w = lane_w(), y = tl->y;
	fill(s->pm, x0, y, w, RULER_H, (RGB){244, 242, 238});
	/* (the loop region: a bar along the top) */
	if (P.loop_b > P.loop_a) {
		int a = t_to_x(P.loop_a), b = t_to_x(P.loop_b);
		a = a < x0 ? x0 : a, b = b > x0 + w ? x0 + w : b;
		if (b > a)
			fill(s->pm, a, y, b - a, 6, looping ? (RGB){64, 112, 192} : (RGB){128, 150, 190});
	}
	/* (ticks: a label every so many seconds, to fit) */
	static const double steps[] = {1.0 / 30, 0.1, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600};
	double step = 600;
	for (size_t i = 0; i < sizeof steps / sizeof *steps; i++)
		if (steps[i] * pps >= 70) {
			step = steps[i];
			break;
		}
	double minor = step / 5;
	double t = floor((scroll_t - step) / minor) * minor;   /* (from a label before the edge: its end shows) */
	char buf[32];
	draw_clip(s, x0, y, w, RULER_H);   /* (nothing past the lanes' width: the last label is cut, not spilt) */
	for (; t_to_x(t) < x0 + w; t += minor) {
		if (t < -1e-9)
			continue;
		int x = t_to_x(t);
		int big = fabs(fmod(t + step / 10, step)) < step / 5;
		line(s->pm, x, y + RULER_H - (big ? 10 : 5), x, y + RULER_H - 1, C_TEXT);
		if (big) {
			tc_format(t, buf, sizeof buf);
			draw_text(s, x + 3, y + 12, C_TEXT, buf, 0);
		}
	}
	draw_unclip(s);
	fill(s->pm, x0 + w, y, SB, RULER_H, C_FACE);   /* (over the upright bar) */
	/* (markers) */
	for (int i = 0; i < P.nmk; i++) {
		int x = t_to_x(P.mk[i].t);
		if (x < x0 - 100 || x > x0 + w)
			continue;
		char n[16];
		snprintf(n, sizeof n, "%d", i + 1);
		int nw = font_width(ui_font(1), n, -1) + 6;
		draw_clip(s, x0, y, w, RULER_H);
		fill(s->pm, x, y + 1, nw, 11, (RGB){240, 128, 0});
		XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
		XDrawRectangle(ui_display(), s->pm, draw_gc(), x, y + 1, (unsigned)nw, 11);
		BFont *bf = ui_font(1);
		font_draw(bf, s, x + 3, y + 1 + font_ascent(bf) - 1, C_TEXT, n, -1);
		draw_text(s, x + nw + 3, y, C_TEXT, P.mk[i].name, 0);
		draw_unclip(s);
	}
	/* (the cursor's head) */
	int cx = t_to_x(cursor);
	if (cx >= x0 && cx < x0 + w) {
		draw_clip(s, x0, y, w, RULER_H);
		XPoint pt[] = {{(short)(cx - 5), (short)(y + RULER_H - 11)}, {(short)(cx + 5), (short)(y + RULER_H - 11)},
		               {(short)(cx + 5), (short)(y + RULER_H - 6)}, {(short)cx, (short)(y + RULER_H - 1)},
		               {(short)(cx - 5), (short)(y + RULER_H - 6)}};
		XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 255, 255}));
		XFillPolygon(ui_display(), s->pm, draw_gc(), pt, 5, Convex, CoordModeOrigin);
		XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
		XDrawLines(ui_display(), s->pm, draw_gc(), pt, 5, CoordModeOrigin);
		XDrawLine(ui_display(), s->pm, draw_gc(), pt[4].x, pt[4].y, pt[0].x, pt[0].y);
		draw_unclip(s);
	}
	line(s->pm, x0, y + RULER_H - 1, x0 + w, y + RULER_H - 1, C_SHADOW);
	/* (the time, big, over the headers) */
	fill(s->pm, tl->x, y, HW, RULER_H, C_FACE);
	tc_format(cursor, buf, sizeof buf);
	BFont *big = ui_font(1);
	int tw = font_width(big, buf, -1) * 2;
	(void)tw;
	draw_clip(s, tl->x, y, HW, RULER_H);
	XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
	/* (twice as tall as the toolkit's text: drawn by font_draw at its size, then scaled by drawing each pixel...
	   simpler: the bold font, and a frame round it as Vegas's counter has) */
	int bw = font_width(big, buf, -1) + 16;
	fill(s->pm, tl->x + HW - bw - 10, y + 5, bw, RULER_H - 10, (RGB){0, 0, 0});
	font_draw(big, s, tl->x + HW - bw - 2, y + 5 + (RULER_H - 10 - font_height(big)) / 2 + font_ascent(big), (RGB){120, 255, 120}, buf, -1);
	draw_unclip(s);
	line(s->pm, tl->x + HW - 1, y, tl->x + HW - 1, y + RULER_H, C_SHADOW);
}

static void draw_slider(Surface *s, int x, int y, int w, const char *label, const char *value, double pos)
{
	BFont *f = ui_font(0);
	draw_text(s, x, y - 1, C_TEXT, label, 0);
	int sx = x + 62, sw = w - 62 - 52;
	fill(s->pm, sx, y + 5, sw, 4, (RGB){255, 255, 255});
	bevel(s->pm, sx, y + 5, sw, 4, BEVEL_THIN_IN);
	int kx = sx + (int)lround(pos * sw) - 4;
	fill(s->pm, kx, y, 8, 13, C_FACE);
	bevel(s->pm, kx, y, 8, 13, BEVEL_RAISED);
	font_draw(f, s, x + w - font_width(f, value, -1), y - 1 + font_ascent(f), C_TEXT, value, -1);
}

static void level_text(const Track *t, char *buf, size_t n)
{
	if (t->kind == TR_VIDEO) {
		char v[32];
		i18n_number(v, (int)sizeof v, t->level * 100, 1);
		snprintf(buf, n, "%s %%", v);
	} else if (t->level <= 0.0001)
		snprintf(buf, n, "-Inf");
	else {
		char v[32];
		i18n_number(v, (int)sizeof v, 20 * log10(t->level), 1);
		snprintf(buf, n, "%s dB", v);
	}
}

/* audio volume on the slider: -60..+12 dB, as the slider's 0..1 */
static double vol_to_pos(double lin) { return lin <= 0.001 ? 0 : (20 * log10(lin) + 60) / 72; }
static double pos_to_vol(double p) { return p <= 0.001 ? 0 : pow(10, (p * 72 - 60) / 20); }

static void hdr_buttons(const Track *t, int y, int *mx, int *sx_, int *by)
{
	*by = y + 3, *mx = tl->x + HW - 46, *sx_ = tl->x + HW - 24;
	(void)t;
}

static void draw_header(Surface *s, int i, int y)
{
	const Track *t = &P.tr[i];
	int h = t->height;
	RGB col = t->kind == TR_VIDEO ? (RGB){58, 95, 158} : (RGB){58, 122, 58};
	fill(s->pm, tl->x, y, HW, h, C_FACE);
	fill(s->pm, tl->x, y, 20, h - 1, col);
	char n[16];
	snprintf(n, sizeof n, "%d", i + 1);
	BFont *bf = ui_font(1);
	font_draw(bf, s, tl->x + (20 - font_width(bf, n, -1)) / 2, y + 3 + font_ascent(bf), (RGB){255, 255, 255}, n, -1);
	draw_clip(s, tl->x + 24, y, HW - 24 - 50, h);
	draw_text(s, tl->x + 26, y + 3, C_TEXT, t->name, 1);
	draw_unclip(s);
	int mx, sx, by;
	hdr_buttons(t, y, &mx, &sx, &by);
	/* (mute and solo: square buttons, held in while on) */
	const char *ml = "M", *sl = "S";
	for (int b = 0; b < 2; b++) {
		int bx = b ? sx : mx, on = b ? t->solo : t->mute;
		fill(s->pm, bx, by, 20, 18, on ? (RGB){255, 255, 255} : C_FACE);
		bevel(s->pm, bx, by, 20, 18, on ? BEVEL_SUNKEN : BEVEL_RAISED);
		const char *l = b ? sl : ml;
		font_draw(bf, s, bx + (20 - font_width(bf, l, -1)) / 2 + on, by + (18 - font_height(bf)) / 2 + font_ascent(bf) + on,
		          on ? (b ? (RGB){0, 110, 0} : (RGB){170, 0, 0}) : C_TEXT, l, -1);
	}
	char v[40];
	level_text(t, v, sizeof v);
	if (h >= 40)
		draw_slider(s, tl->x + 26, y + 24, HW - 36, t->kind == TR_VIDEO ? _("Level:") : _("Volume:"), v,
		            t->kind == TR_VIDEO ? t->level : vol_to_pos(t->level));
	if (t->kind == TR_AUDIO && h >= 56) {
		char p[40];
		if (fabs(t->pan) < 0.005)
			snprintf(p, sizeof p, "%s", _("Middle"));   /* (the pan: neither side; "Center" is the verb in other programs) */
		else {
			char num[16];
			i18n_number(num, (int)sizeof num, fabs(t->pan) * 100, 0);
			snprintf(p, sizeof p, t->pan < 0 ? _("%s%% L") : _("%s%% R"), num);
		}
		draw_slider(s, tl->x + 26, y + 40, HW - 36, _("Pan:"), p, (t->pan + 1) / 2);
	}
	line(s->pm, tl->x, y + h - 1, tl->x + HW, y + h - 1, C_SHADOW);
	line(s->pm, tl->x + HW - 1, y, tl->x + HW - 1, y + h, C_SHADOW);
}

static int wave_fit = 1;
void timeline_set_wave_fit(int on) { wave_fit = on; if (tl) ui_damage(tl); }
int timeline_wave_fit(void) { return wave_fit; }

static void draw_wave(Surface *s, const Event *e, int x, int y, int w, int h, int cx0, int cx1)
{
	MediaInfo *mi = e->path ? media_info(e->path) : NULL;
	int mid = y + h / 2;
	line(s->pm, x > cx0 ? x : cx0, mid, x + w < cx1 ? x + w : cx1, mid, (RGB){26, 94, 168});
	if (!mi || !mi->peaks || mi->npeaks <= 0)
		return;
	XSetForeground(ui_display(), draw_gc(), pixel((RGB){26, 94, 168}));
	int a = x < cx0 ? cx0 : x, b = x + w > cx1 ? cx1 : x + w;
	for (int px = a; px < b; px++) {
		double t0 = e->offset + (px - x) / pps, t1 = t0 + 1 / pps;
		int i0 = (int)(t0 * PEAKS_PER_SEC), i1 = (int)ceil(t1 * PEAKS_PER_SEC);
		float pk = 0;
		for (int i = i0 < 0 ? 0 : i0; i < i1 && i < mi->npeaks; i++)
			pk = mi->peaks[i] > pk ? mi->peaks[i] : pk;
		double fit = wave_fit && mi->peak_max > 0.001 ? fmin(1 / mi->peak_max, 8) : 1;   /* (quiet ones drawn bigger) */
		int hh = (int)(pk * e->level * fit * (h / 2 - 1));
		hh = hh > h / 2 - 1 ? h / 2 - 1 : hh;
		if (hh > 0)
			XDrawLine(ui_display(), s->pm, draw_gc(), px, mid - hh, px, mid + hh);
	}
}

/* an envelope's value at a height in an event's body (by, bh), and back */
static int env_y(double v, int by, int bh)
{
	return by + 2 + (int)lround((1 - v) * (bh - 5));
}

static double env_v(int y, int by, int bh)
{
	double v = 1 - (double)(y - by - 2) / (bh - 5 > 1 ? bh - 5 : 1);
	return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* a fade's curve, x to x + w, rising or falling (out): the part of it in x0..x1 (the rest may be farther than X's
   coordinates go) */
static void draw_fade(Surface *s, int x, int w, int out, int by, int bh, int x0, int x1)
{
	int a = x > x0 ? x : x0, b = x + w < x1 ? x + w : x1;
	if (b <= a)
		return;
	XPoint pts[32];
	for (int k = 0; k < 32; k++) {
		double px = a + (b - a) * k / 31.0, u = (px - x) / w;
		pts[k].x = (short)px, pts[k].y = (short)(by + bh - (out ? cos(u * M_PI / 2) : sin(u * M_PI / 2)) * bh);
	}
	XDrawLines(ui_display(), s->pm, draw_gc(), pts, 32, CoordModeOrigin);
}

static void paint_event(Surface *s, int ti, const Event *e, int y, int h)
{
	const Track *t = &P.tr[ti];
	int x = t_to_x(e->start), w = (int)lround(e->length * pps);
	int cx0 = lane_x(), cx1 = lane_x() + lane_w();
	if (x + w < cx0 || x > cx1)
		return;
	int x0 = x < cx0 - 4 ? cx0 - 4 : x, x1 = x + w > cx1 + 4 ? cx1 + 4 : x + w;
	RGB head = e->selected ? (RGB){10, 36, 106}
	         : e->kind == EV_TITLE ? (RGB){106, 58, 142}
	         : t->kind == TR_VIDEO ? (RGB){74, 111, 165} : (RGB){58, 122, 58};
	fill(s->pm, x0, y + 1, x1 - x0, h - 3, (RGB){255, 255, 255});
	fill(s->pm, x0, y + 1, x1 - x0, EV_HEAD, head);
	draw_clip(s, x0 > cx0 ? x0 : cx0, y, (x1 < cx1 ? x1 : cx1) - (x0 > cx0 ? x0 : cx0), h);
	const char *name = e->kind == EV_TITLE ? (e->text ? e->text : "") : e->kind == EV_COLOR ? _("Solid Color") : e->path;
	const char *base = e->kind == EV_MEDIA && name && strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
	char label[160];
	snprintf(label, sizeof label, "%s", base ? base : "");
	for (char *p = label; *p; p++)
		if (*p == '\n')
			*p = ' ';
	draw_text(s, (x > cx0 ? x : cx0) + 4, y + 1, (RGB){255, 255, 255}, label, 0);
	int by = y + 1 + EV_HEAD, bh = h - 3 - EV_HEAD;
	if (e->kind == EV_COLOR)
		fill(s->pm, x0, by, x1 - x0, bh, (RGB){(unsigned char)(e->color >> 16), (unsigned char)(e->color >> 8), (unsigned char)e->color});
	else if (e->kind == EV_TITLE) {
		gradient(s, x0, by, x1 - x0, bh, (RGB){42, 26, 94}, (RGB){106, 42, 142}, 0);
		char first[128];
		snprintf(first, sizeof first, "%s", e->text ? e->text : "");
		char *nl = strchr(first, '\n');
		if (nl)
			*nl = 0;
		draw_text(s, (x > cx0 ? x : cx0) + 8, by + (bh - font_height(ui_font(1))) / 2, (RGB){255, 255, 255}, first, 1);
	} else if (t->kind == TR_AUDIO)
		draw_wave(s, e, x, by, w, bh, x0, x1);
	else if (bh > 8) {   /* (a strip of pictures, each where it falls in the file) */
		MediaInfo *mi = media_info(e->path);
		int tw = mi && mi->ok && mi->info.h > 0 ? bh * mi->info.w / mi->info.h : bh * 16 / 9;
		tw = tw < 8 ? 8 : tw;
		int n0 = x0 > x ? (x0 - x) / tw : 0;
		for (int px = x + n0 * tw; px < x1; px += tw) {
			double ft = mi && mi->info.still ? 0 : e->offset + (px - x) / pps;
			const MmFrame *f = cache_thumb(e->path, ft, bh);
			if (f)
				put_frame(s, f, px, by, x0 > cx0 ? x0 : cx0, x1 < x + w ? x1 : x + w);
			else
				fill(s->pm, px, by, tw, bh, (RGB){200, 200, 210});
			line(s->pm, px + tw - 1, by, px + tw - 1, by + bh, (RGB){0, 0, 0});
		}
	}
	/* (fades: a curve and the part faded shaded) */
	XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 255, 255}));
	int fi = (int)lround(e->fade_in * pps), fo = (int)lround(e->fade_out * pps);
	if (fi > 1)
		draw_fade(s, x, fi, 0, by, bh, x0, x1);
	if (fo > 1)
		draw_fade(s, x + w - fo, fo, 1, by, bh, x0, x1);
	if (e->n_env > 0) {   /* (its envelope: a line across it, a handle at each point) */
		XPoint pts[ENV_MAX + 2];   /* (the part in view: its ends may be farther than X's coordinates go) */
		int n = 0;
		pts[n++] = (XPoint){(short)x0, (short)env_y(env_value(e, (x0 - x) / pps), by, bh)};
		for (int k = 0; k < e->n_env; k++) {
			int px = t_to_x(e->start + e->env[k].t);
			if (px >= x0 && px <= x1)
				pts[n++] = (XPoint){(short)px, (short)env_y(e->env[k].v, by, bh)};
		}
		pts[n++] = (XPoint){(short)x1, (short)env_y(env_value(e, (x1 - x) / pps), by, bh)};
		XSetForeground(ui_display(), draw_gc(), pixel((RGB){232, 120, 0}));
		XDrawLines(ui_display(), s->pm, draw_gc(), pts, n, CoordModeOrigin);
		for (int k = 1; k < n - 1; k++) {
			fill(s->pm, pts[k].x - 2, pts[k].y - 2, 5, 5, (RGB){255, 255, 255});
			XSetForeground(ui_display(), draw_gc(), pixel((RGB){232, 120, 0}));
			XDrawRectangle(ui_display(), s->pm, draw_gc(), pts[k].x - 3, pts[k].y - 3, 6, 6);
		}
	}
	draw_unclip(s);
	XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
	w = x1 - x0;   /* (what's of it in view, its ends just outside when it goes on) */
	XDrawRectangle(ui_display(), s->pm, draw_gc(), x0, y + 1, (unsigned)(w > 1 ? w - 1 : 1), (unsigned)(h - 4));
	if (e->selected) {
		XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 208, 0}));
		XDrawRectangle(ui_display(), s->pm, draw_gc(), x0 + 1, y + 2, (unsigned)(w > 3 ? w - 3 : 1), (unsigned)(h - 6));
	}
}

/* where two events on a track overlap: an X across the overlap, as Vegas marks a crossfade */
static void draw_overlaps(Surface *s, int ti, int y, int h)
{
	const Track *t = &P.tr[ti];
	XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 255, 255}));
	for (int k = 0; k + 1 < t->nev; k++) {
		const Event *a = &t->ev[k], *b = &t->ev[k + 1];
		double o1 = a->start + a->length;
		if (o1 <= b->start)
			continue;
		o1 = o1 < b->start + b->length ? o1 : b->start + b->length;
		int xa = t_to_x(b->start), xb = t_to_x(o1), top = y + 1 + EV_HEAD, bot = y + h - 3;
		if (xb < lane_x() || xa > lane_x() + lane_w())
			continue;
		fill(s->pm, xa, top, xb - xa, bot - top, (RGB){90, 90, 120});
		XDrawLine(ui_display(), s->pm, draw_gc(), xa, bot, xb, top);
		XDrawLine(ui_display(), s->pm, draw_gc(), xa, top, xb, bot);
	}
}

/* the transport, under the preview: its buttons in the middle */
static void draw_transport(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	int x = w->x + (w->w - (T_COUNT * 26 + 10)) / 2, by = w->y + (w->h - 23) / 2;
	for (int i = 0; i < T_COUNT; i++) {
		if (i == T_LOOP)
			x += 10;
		tbtn_x[i] = x;
		int on = (i == T_LOOP && looping) || (i == T_SNAP && snapping) || (i == T_PLAY && play_running());
		if (on || tbtn_hover == i)
			band_button(s, x, by, 24, 23, on || (tbtn_pressed == i && tbtn_hover == i));
		Picture p = icons_lookup(tbtn_icons[i], 16);
		if (p)
			icons_draw(s, p, x + 4, by + 3, 16);
		x += 26;
	}
}

static void draw(Widget *w, Surface *s)
{
	(void)w;
	if (bar_held == 1)   /* (a bar held on its arrow or track moves itself, repeating: the view follows it) */
		scroll_t = hbar.first / pps;
	else if (bar_held == 2)
		scroll_y = vbar.first;
	fill(s->pm, tl->x, tl->y, tl->w, tl->h, C_FACE);
	int lx = lane_x(), lw = lane_w(), ly = lane_y(), lh = lane_h();
	/* (the tracks: headers and lanes, clipped below the ruler and above the bars) */
	draw_clip(s, tl->x, ly, tl->w, lh);
	fill(s->pm, lx, ly, lw, lh, (RGB){200, 198, 192});
	for (int i = 0; i < P.ntr; i++) {
		int y = track_y(i), h = P.tr[i].height;
		if (y + h < ly || y > ly + lh)
			continue;
		draw_header(s, i, y);
		draw_clip(s, lx, y > ly ? y : ly, lw, h);
		fill(s->pm, lx, y, lw, h, P.tr[i].kind == TR_VIDEO ? (RGB){232, 232, 244} : (RGB){232, 240, 232});
		for (int k = 0; k < P.tr[i].nev; k++)
			paint_event(s, i, &P.tr[i].ev[k], y, h);
		draw_overlaps(s, i, y, h);
		line(s->pm, lx, y + h - 1, lx + lw, y + h - 1, C_SHADOW);
		draw_unclip(s);
	}
	/* (markers and the loop's ends: dotted lines down the lanes; the cursor a solid one) */
	draw_clip(s, lx, ly, lw, lh);
	for (int i = 0; i < P.nmk; i++) {
		int x = t_to_x(P.mk[i].t);
		for (int y = ly; x >= lx && x < lx + lw && y < ly + lh; y += 4)
			fill(s->pm, x, y, 1, 2, (RGB){240, 128, 0});
	}
	int cx = t_to_x(cursor);
	if (cx >= lx && cx < lx + lw)
		line(s->pm, cx, ly, cx, ly + lh, C_TEXT);
	draw_unclip(s);
	draw_unclip(s);
	draw_ruler(s);
	/* (the bars) */
	hbar.total = (int)((project_length() + 60) * pps), hbar.vis = lw, hbar.first = (int)(scroll_t * pps), hbar.line = 40;
	vbar.total = tracks_h(), vbar.vis = lh, vbar.first = scroll_y, vbar.line = 20;
	ui_hscrollbar(s->pm, lx, ly + lh, lw, hbar.first, hbar.vis, hbar.total > hbar.vis ? hbar.total : hbar.vis);
	ui_scrollbar(s->pm, lx + lw, ly, lh, vbar.first, vbar.vis, vbar.total > vbar.vis ? vbar.total : vbar.vis);
	fill(s->pm, lx + lw, ly + lh, SB, SB, C_FACE);
	fill(s->pm, tl->x, ly + lh, HW, SB, C_FACE);
}

/* ---------- snapping ---------- */

static int is_moving(int id)
{
	for (int i = 0; i < norig; i++)
		if (orig[i].id == id)
			return 1;
	return 0;
}

/* t moved to the nearest edge, marker, the cursor or a loop end within SNAP_PX (*how: how far it moved) */
static double snap(double t, double *dist)
{
	if (!snapping) {
		if (dist)
			*dist = INFINITY;
		return t;
	}
	double best = t, bd = SNAP_PX / pps + 1e-9;
	double cands[4] = {cursor, 0, P.loop_a, P.loop_b};
	for (int i = 0; i < 4; i++)
		if (fabs(cands[i] - t) < bd)
			bd = fabs(cands[i] - t), best = cands[i];
	for (int i = 0; i < P.nmk; i++)
		if (fabs(P.mk[i].t - t) < bd)
			bd = fabs(P.mk[i].t - t), best = P.mk[i].t;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			const Event *e = &P.tr[i].ev[k];
			if (is_moving(e->id))
				continue;
			double a = e->start, b = e->start + e->length;
			if (fabs(a - t) < bd)
				bd = fabs(a - t), best = a;
			if (fabs(b - t) < bd)
				bd = fabs(b - t), best = b;
		}
	if (dist)
		*dist = best == t && bd > SNAP_PX / pps ? INFINITY : fabs(best - t);
	return best;
}

/* ---------- editing ---------- */

static void changed(const char *what)
{
	(void)what;
	if (edit_cb)
		edit_cb();
	ui_damage(tl);
}

static void select_none(void)
{
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			P.tr[i].ev[k].selected = 0;
}

static void select_group(int group, int on)
{
	if (!group)
		return;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].group == group)
				P.tr[i].ev[k].selected = on;
}

int timeline_has_selection(void)
{
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].selected)
				return 1;
	return 0;
}

void timeline_select_all(void)
{
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			P.tr[i].ev[k].selected = 1;
	ui_damage(tl);
}

static void orig_take(void)   /* (the selected events as they are, before a drag changes them) */
{
	free(orig);
	orig = NULL, norig = 0;
	int n = 0;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			n += P.tr[i].ev[k].selected;
	if (!n || !(orig = malloc(sizeof *orig * (size_t)n)))
		return;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			const Event *e = &P.tr[i].ev[k];
			if (e->selected)
				orig[norig++] = (Orig){e->id, i, e->start, e->length, e->offset, e->fade_in, e->fade_out};
		}
}

/* an event moved to another track, keeping who it is */
static void move_to_track(int ti, int ei, int nt)
{
	if (nt == ti)
		return;
	Event e = P.tr[ti].ev[ei];
	int id = e.id;
	Event *n = event_add(nt, &e);   /* (strings copied: the old ones freed with it below) */
	if (!n)
		return;
	n->id = id;
	event_remove(ti, ei);
}

void timeline_delete(void)
{
	if (!timeline_has_selection())
		return;
	undo_push(_("Delete"));
	for (int i = 0; i < P.ntr; i++)
		for (int k = P.tr[i].nev - 1; k >= 0; k--)
			if (P.tr[i].ev[k].selected)
				event_remove(i, k);
	changed(_("Delete"));
}

/* the selected events under the cursor (or, with none selected, every one under it) split in two there */
void timeline_split(void)
{
	double t = frame_snap(cursor);
	int any_sel = timeline_has_selection(), done = 0;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			Event *e = &P.tr[i].ev[k];
			if ((any_sel && !e->selected) || t <= e->start + 1e-6 || t >= e->start + e->length - 1e-6)
				continue;
			if (!done)
				undo_push(_("Split"));
			done = 1;
			Event right = *e;
			double cut = t - e->start;
			right.start = t, right.length = e->length - cut, right.offset = e->offset + (e->kind == EV_MEDIA ? cut : 0);
			env_shift(&right, -cut);
			right.fade_in = 0, right.trans = TX_CROSSFADE;
			right.fade_out = e->fade_out < right.length ? e->fade_out : right.length;
			right.selected = 0;
			e->length = cut, e->fade_out = 0;
			e->fade_in = e->fade_in < cut ? e->fade_in : cut;
			if (e->group)   /* (the right halves are a group of their own, as the left ones stay one) */
				right.group = -e->group;
			event_add(i, &right);
			e = &P.tr[i].ev[k];   /* (the array may have moved) */
		}
	if (!done)
		return;
	/* (new groups for the right halves: negative marks, made positive and fresh) */
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			if (P.tr[i].ev[k].group < 0) {
				int old = P.tr[i].ev[k].group, fresh = mm_next_group++;
				for (int a = 0; a < P.ntr; a++)
					for (int b = 0; b < P.tr[a].nev; b++)
						if (P.tr[a].ev[b].group == old)
							P.tr[a].ev[b].group = fresh;
			}
	changed(_("Split"));
}

void timeline_fade(int in_out, double secs)
{
	if (!timeline_has_selection())
		return;
	undo_push(in_out ? _("Fade Out") : _("Fade In"));
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			Event *e = &P.tr[i].ev[k];
			if (!e->selected)
				continue;
			double v = secs < e->length ? secs : e->length;
			if (in_out)
				e->fade_out = v;
			else
				e->fade_in = v;
		}
	changed(_("Fade"));
}

/* ---------- copy and paste (within the program: a list of events, kept here) ---------- */

static Event *clip;
static struct { int track; TrackKind kind; } *clip_from;
static int nclip;
static double clip_t0;

void timeline_copy(int cut)
{
	for (int i = 0; i < nclip; i++)
		event_free_fields(&clip[i]);
	free(clip), free(clip_from);
	clip = NULL, clip_from = NULL, nclip = 0;
	int n = 0;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			n += P.tr[i].ev[k].selected;
	if (!n || !(clip = calloc((size_t)n, sizeof *clip)) || !(clip_from = calloc((size_t)n, sizeof *clip_from))) {
		free(clip);
		clip = NULL;
		return;
	}
	clip_t0 = INFINITY;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			const Event *e = &P.tr[i].ev[k];
			if (!e->selected)
				continue;
			clip[nclip] = *e;
			clip[nclip].path = e->path ? strdup(e->path) : NULL;
			clip[nclip].text = e->text ? strdup(e->text) : NULL;
			clip_from[nclip].track = i, clip_from[nclip++].kind = P.tr[i].kind;
			clip_t0 = e->start < clip_t0 ? e->start : clip_t0;
		}
	if (cut)
		timeline_delete();
}

static int free_track(TrackKind kind, int want, int from, double t0, double t1);

void timeline_paste(void)
{
	if (!nclip)
		return;
	undo_push(_("Paste"));
	select_none();
	int gmap_from[64], gmap_to[64], ng = 0;   /* (groups pasted get fresh numbers: they're new events) */
	double end = cursor;
	for (int i = 0; i < nclip; i++) {
		Event e = clip[i];
		e.start = cursor + (clip[i].start - clip_t0);
		e.selected = 1;
		if (e.group) {
			int k = 0;
			while (k < ng && gmap_from[k] != e.group)
				k++;
			if (k == ng && ng < 64)
				gmap_from[ng] = e.group, gmap_to[ng] = mm_next_group++, ng++;
			e.group = k < ng ? gmap_to[k] : 0;
		}
		int ti = clip_from[i].track;   /* (the track it was copied from; one put in or gone since: another of its kind) */
		if (ti >= P.ntr || P.tr[ti].kind != clip_from[i].kind)
			ti = free_track(clip_from[i].kind, -1, 0, e.start, e.start + e.length);
		event_add(ti, &e);
		end = e.start + e.length > end ? e.start + e.length : end;
	}
	cursor = end;
	if (cursor_cb)
		cursor_cb(cursor);
	changed(_("Paste"));
}

/* ---------- media dropped in ---------- */

static int track_free(int i, double t0, double t1)
{
	for (int k = 0; k < P.tr[i].nev; k++)
		if (P.tr[i].ev[k].start < t1 - 1e-6 && P.tr[i].ev[k].start + P.tr[i].ev[k].length > t0 + 1e-6)
			return 0;
	return 1;
}

/* where a new event of that kind goes: the track asked for if it's free over t0..t1, else the first such of its
   kind from `from`, else a new one (video ones after the last video track, audio ones at the end) */
static int free_track(TrackKind kind, int want, int from, double t0, double t1)
{
	if (want >= 0 && want < P.ntr && P.tr[want].kind == kind && track_free(want, t0, t1))
		return want;
	for (int i = from < 0 ? 0 : from; i < P.ntr; i++)
		if (P.tr[i].kind == kind && track_free(i, t0, t1))
			return i;
	int at = P.ntr;
	if (kind == TR_VIDEO) {
		at = 0;
		for (int i = 0; i < P.ntr; i++)
			if (P.tr[i].kind == TR_VIDEO)
				at = i + 1;
	}
	return track_add(kind, at) ? at : -1;
}

/* a track for a title or a colour from t0 to t1: in front of every video track showing something then (track 1
   is the front), the nearest free one above them, else a new one put just above them */
int timeline_overlay_track(double t0, double t1)
{
	int top = P.ntr;   /* (the frontmost video track busy then) */
	for (int i = 0; i < P.ntr && top == P.ntr; i++)
		if (P.tr[i].kind == TR_VIDEO && !track_free(i, t0, t1))
			top = i;
	if (top == P.ntr) {   /* (nothing showing then: the first video track will do) */
		for (int i = 0; i < P.ntr; i++)
			if (P.tr[i].kind == TR_VIDEO)
				return i;
		top = 0;
	}
	for (int i = top - 1; i >= 0; i--)
		if (P.tr[i].kind == TR_VIDEO && track_free(i, t0, t1))
			return i;
	return track_add(TR_VIDEO, top) ? top : -1;
}

static void ensure_visible(double t);

/* a stretch of a file (offset, len: len 0 the whole of it) put in at x, y, or at the cursor (x < 0) */
static void add_media(const char *path, int x, int y, double offset, double len)
{
	MediaInfo *mi = media_info(path);
	if (!mi || !mi->ok) {
		mm_status(mi ? mi->err : _("There isn't enough memory."));
		return;
	}
	double t = x >= 0 ? x_to_t(x) : cursor;
	t = t < 0 ? 0 : t;
	t = snap(frame_snap(t), NULL);
	int ti = y >= 0 ? track_at(y) : -1;
	if (len <= 0)
		len = mi->info.still || mi->info.duration <= 0 ? 5 : mi->info.duration, offset = 0;
	undo_push(_("Add Media"));
	select_none();
	int group = mi->info.has_video && mi->info.has_audio ? mm_next_group++ : 0;
	Event e = {.kind = EV_MEDIA, .path = (char *)path, .start = t, .length = len, .offset = offset, .level = 1, .group = group,
	           .selected = 1};
	int vt = -1, at = -1;
	if (mi->info.has_video && (vt = free_track(TR_VIDEO, ti, 0, t, t + len)) >= 0)
		event_add(vt, &e);
	if (mi->info.has_audio) {   /* (its sound: the audio track dropped on, else one free below the picture's) */
		int want = ti >= 0 && P.tr[ti].kind == TR_AUDIO ? ti : -1;
		if ((at = free_track(TR_AUDIO, want, vt + 1, t, t + len)) >= 0)
			event_add(at, &e);
	}
	media_add(path);
	cursor = t + len;
	if (cursor_cb)
		cursor_cb(cursor);
	changed(_("Add Media"));
}

void timeline_drop_media(const char *path, int x, int y)
{
	add_media(path, x, y, 0, 0);
}

void timeline_add_part(const char *path, double offset, double len)
{
	add_media(path, -1, -1, offset, len);
	ensure_visible(cursor);
}

/* ---------- the pointer ---------- */

/* an envelope under the pointer: a point's index, or -2 near its line, -1 neither */
static int env_hit(const Event *e, int ti, int x, int y)
{
	if (e->n_env <= 0)
		return -1;
	int ty = track_y(ti), by = ty + 1 + EV_HEAD, bh = P.tr[ti].height - 3 - EV_HEAD;
	for (int k = 0; k < e->n_env; k++)
		if (abs(x - t_to_x(e->start + e->env[k].t)) <= 4 && abs(y - env_y(e->env[k].v, by, bh)) <= 4)
			return k;
	return abs(y - env_y(env_value(e, x_to_t(x) - e->start), by, bh)) <= 3 ? -2 : -1;
}

static int env_menu_id, env_menu_pt;

static void env_menu_chosen(UiWindow *w, int id)
{
	(void)w;
	int ti, ei;
	Event *e = find_id(env_menu_id, &ti, &ei);
	if (!e)
		return;
	undo_push(_("Envelope"));
	e = find_id(env_menu_id, &ti, &ei);
	if (!e)
		return;
	if (id == 1 && env_menu_pt >= 0 && env_menu_pt < e->n_env) {   /* (a point gone) */
		memmove(&e->env[env_menu_pt], &e->env[env_menu_pt + 1], sizeof *e->env * (size_t)(e->n_env - env_menu_pt - 1));
		e->n_env--;
	} else if (id == 2)   /* (all of it back to full) */
		for (int k = 0; k < e->n_env; k++)
			e->env[k].v = 1;
	else if (id == 3)
		e->n_env = 0;
	changed(_("Envelope"));
}

static void env_menu(const Event *e, int pt, int xr, int yr)
{
	env_menu_id = e->id, env_menu_pt = pt;
	UiMenuItem m[] = {{.label = _("Delete Point"), .id = 1, .disabled = pt < 0 || e->n_env <= 2},
	                  {.label = _("Reset All"), .id = 2}, {.separator = 1}, {.label = _("Remove Envelope"), .id = 3}};
	ui_menu(uw, m, 4, xr, yr, env_menu_chosen);
}

static const Event *event_at(int x, int y, int *ti, int *ei)
{
	int i = track_at(y);
	if (i < 0 || x < lane_x() || x >= lane_x() + lane_w())
		return NULL;
	double t = x_to_t(x);
	const Track *tr = &P.tr[i];
	for (int k = tr->nev - 1; k >= 0; k--) {   /* (the later one first: on top where two overlap) */
		const Event *e = &tr->ev[k];
		if (t >= e->start - EDGE / pps && t < e->start + e->length + EDGE / pps) {
			*ti = i, *ei = k;
			return e;
		}
	}
	return NULL;
}

static void set_cursor(double t)
{
	cursor = t < 0 ? 0 : t;
	if (cursor_cb)
		cursor_cb(cursor);
	ui_damage(tl);
}

static void ensure_visible(double t)
{
	int lw = lane_w();
	if (lw <= 0)
		return;
	if (t < scroll_t || t > scroll_t + lw / pps) {   /* (paged along, as Vegas follows the cursor) */
		scroll_t = t - lw / pps * 0.1;
		scroll_t = scroll_t < 0 ? 0 : scroll_t;
		ui_damage(tl);
	}
}

static void context_chosen(UiWindow *w, int id);
static int ctx_id, ctx_track;   /* (the event right-clicked: 0 none) */

static void context_menu(int x_root, int y_root)
{
	static UiMenuItem tx[TX_COUNT];
	static const char *const tx_names[TX_COUNT] = {N_("Crossfade"), N_("Dip to Black"), N_("Wipe"), N_("Slide"), N_("Iris")};
	for (int i = 0; i < TX_COUNT; i++)
		tx[i] = (UiMenuItem){.label = _(tx_names[i]), .id = 100 + i};
	int sel = timeline_has_selection();
	int ti;
	const Event *ce = ctx_id ? find_id(ctx_id, &ti, NULL) : NULL;
	int video = ce && P.tr[ti].kind == TR_VIDEO, media = ce && ce->kind == EV_MEDIA;
	UiMenuItem m[] = {
	    {.label = _("Video Event Pan/Crop..."), .id = 20, .disabled = !(video && media)},
	    {.label = _("Video Event FX..."), .id = 21, .disabled = !(video && media)},
	    {.label = ce && ce->n_env ? (video ? _("Remove Opacity Envelope") : _("Remove Volume Envelope"))
	                              : (video ? _("Insert Opacity Envelope") : _("Insert Volume Envelope")),
	     .id = 22, .disabled = !ce},
	    {.separator = 1},
	    {.label = _("Split\tS"), .id = 1}, {.label = _("Delete\tDel"), .id = 2, .disabled = !sel}, {.separator = 1},
	    {.label = _("Cut\tCtrl+X"), .id = 3, .disabled = !sel}, {.label = _("Copy\tCtrl+C"), .id = 4, .disabled = !sel},
	    {.label = _("Paste\tCtrl+V"), .id = 5, .disabled = !nclip}, {.separator = 1},
	    {.label = _("Fade In (1 Second)"), .id = 6, .disabled = !sel}, {.label = _("Fade Out (1 Second)"), .id = 7, .disabled = !sel},
	    {.label = _("No Fades"), .id = 8, .disabled = !sel}, {.separator = 1},
	    {.label = _("Transition"), .sub = tx, .nsub = TX_COUNT, .disabled = !sel}, {.separator = 1},
	    {.label = _("Group\tG"), .id = 10, .disabled = !timeline_can_group(1)},
	    {.label = _("Ungroup\tU"), .id = 9, .disabled = !timeline_can_group(0)}};
	ui_menu(uw, m, (int)(sizeof m / sizeof *m), x_root, y_root, context_chosen);
}

static void context_chosen(UiWindow *w, int id)
{
	(void)w;
	switch (id) {
	case 20: case 21: event_fx_dialog(uw, ctx_id, id - 20); break;
	case 22: {   /* (an envelope: in, flat at full across the event; or out) */
		int ti, ei;
		Event *ev = find_id(ctx_id, &ti, &ei);
		if (!ev)
			break;
		const char *what = P.tr[ti].kind == TR_VIDEO ? _("Opacity Envelope") : _("Volume Envelope");
		undo_push(what);
		ev = find_id(ctx_id, &ti, &ei);
		if (!ev)
			break;
		if (ev->n_env)
			ev->n_env = 0;
		else {
			ev->env[0] = (EnvPoint){0, 1}, ev->env[1] = (EnvPoint){ev->length, 1};
			ev->n_env = 2;
		}
		changed(what);
		break;
	}
	case 1: timeline_split(); break;
	case 2: timeline_delete(); break;
	case 3: timeline_copy(1); break;
	case 4: timeline_copy(0); break;
	case 5: timeline_paste(); break;
	case 6: timeline_fade(0, 1); break;
	case 7: timeline_fade(1, 1); break;
	case 8:
		undo_push(_("No Fades"));
		for (int i = 0; i < P.ntr; i++)
			for (int k = 0; k < P.tr[i].nev; k++)
				if (P.tr[i].ev[k].selected)
					P.tr[i].ev[k].fade_in = P.tr[i].ev[k].fade_out = 0;
		changed(_("No Fades"));
		break;
	case 9: case 10: timeline_group(id == 10); break;
	default:
		if (id >= 100 && id < 100 + TX_COUNT) {
			undo_push(_("Transition"));
			for (int i = 0; i < P.ntr; i++)
				for (int k = 0; k < P.tr[i].nev; k++)
					if (P.tr[i].ev[k].selected)
						P.tr[i].ev[k].trans = (TransKind)(id - 100);
			changed(_("Transition"));
		}
	}
}

static int menu_track;

static void header_chosen(UiWindow *w, int id)
{
	(void)w;
	if (id == 1 || id == 2) {
		undo_push(id == 1 ? _("Insert Video Track") : _("Insert Audio Track"));
		track_add(id == 1 ? TR_VIDEO : TR_AUDIO, id == 1 ? menu_track : menu_track + 1);
		changed(NULL);
	} else if (id == 3 && menu_track >= 0 && menu_track < P.ntr) {
		undo_push(_("Delete Track"));
		track_remove(menu_track);
		changed(NULL);
	}
}

static void header_menu(int ti, int xr, int yr)
{
	menu_track = ti;
	UiMenuItem m[] = {{.label = _("Insert Video Track"), .id = 1}, {.label = _("Insert Audio Track"), .id = 2}, {.separator = 1},
	                  {.label = _("Delete Track"), .id = 3}};
	ui_menu(uw, m, 4, xr, yr, header_chosen);
}

static int transport_at(int x, int y)
{
	int by = tbar ? tbar->y + (tbar->h - 23) / 2 : -100;
	if (!tbar || y < by || y >= by + 23)
		return -1;
	for (int i = 0; i < T_COUNT; i++)
		if (x >= tbtn_x[i] && x < tbtn_x[i] + 24)
			return i;
	return -1;
}

static void transport(int i)
{
	double f = 1 / project_fps();
	switch (i) {
	case T_START: play_stop(); set_cursor(0); ensure_visible(0); break;
	case T_END: play_stop(); set_cursor(project_length()); ensure_visible(cursor); break;
	case T_PREV: play_stop(); set_cursor(frame_snap(cursor - f)); break;
	case T_NEXT: play_stop(); set_cursor(frame_snap(cursor + f)); break;
	case T_PLAY: if (!play_running()) mm_play(1); break;   /* (main.c's: the meters and the preview go with it) */
	case T_PAUSE: case T_STOP: if (play_running()) mm_play(0); break;
	case T_LOOP: looping = !looping; break;
	case T_SNAP: snapping = !snapping; break;
	}
	ui_damage(tl);
	ui_damage(tbar);
}

static int header_hit(int x, int y, int *ti, int *what)   /* (what: 1 mute, 2 solo, 3 level, 4 pan) */
{
	if (x >= tl->x + HW || y < lane_y() || y >= lane_y() + lane_h())
		return 0;
	int i = track_at(y);
	if (i < 0)
		return 0;
	int ty = track_y(i), mx, sx, by;
	hdr_buttons(&P.tr[i], ty, &mx, &sx, &by);
	*ti = i, *what = 0;
	if (y >= by && y < by + 18 && x >= mx && x < mx + 20)
		*what = 1;
	else if (y >= by && y < by + 18 && x >= sx && x < sx + 20)
		*what = 2;
	else if (y >= ty + 20 && y < ty + 38 && P.tr[i].height >= 40)
		*what = 3;
	else if (P.tr[i].kind == TR_AUDIO && y >= ty + 38 && y < ty + 54 && P.tr[i].height >= 56)
		*what = 4;
	return 1;
}

static double slider_pos(int x)
{
	int sx = tl->x + 26 + 62, sw = HW - 36 - 62 - 52;
	double p = (double)(x - sx) / sw;
	return p < 0 ? 0 : p > 1 ? 1 : p;
}

/* the track's level or pan, whichever is held, where the pointer is */
static void drag_slider(int x)
{
	if (drag_track >= P.ntr)   /* (undone from under it) */
		return;
	Track *t = &P.tr[drag_track];
	double p = slider_pos(x);
	if (drag == D_LEVEL)
		t->level = t->kind == TR_VIDEO ? p : pos_to_vol(p);
	else
		t->pan = fabs(p * 2 - 1) < 0.03 ? 0 : p * 2 - 1;
	changed(_("Track Level"));
}

static void press_wheel(XEvent *e)
{
	int x = e->xbutton.x;
	unsigned st = e->xbutton.state;
	int up = e->xbutton.button == Button4;
	if (st & ControlMask) {   /* (zoom about the pointer) */
		double at = x >= lane_x() ? x_to_t(x) : cursor;
		timeline_zoom(up ? 1.25 : 0.8);
		scroll_t = at - (x - lane_x()) / pps;
		scroll_t = scroll_t < 0 ? 0 : scroll_t;
	} else if (st & ShiftMask || x >= lane_x()) {
		scroll_t += (up ? -60 : 60) / pps;
		scroll_t = scroll_t < 0 ? 0 : scroll_t;
	} else {
		scroll_y += up ? -30 : 30;
	}
	int maxy = tracks_h() - lane_h();
	scroll_y = scroll_y > maxy ? maxy : scroll_y;
	scroll_y = scroll_y < 0 ? 0 : scroll_y;
	ui_damage(tl);
}

static int press_bar(XEvent *e)   /* (1: on one of the bars, and taken) */
{
	int x = e->xbutton.x, y = e->xbutton.y;
	int lx = lane_x(), ly = lane_y(), lw = lane_w(), lh = lane_h();
	if (e->xbutton.button == Button1 && y >= ly + lh && y < ly + lh + SB && x >= lx && x < lx + lw) {
		hbar.owner = tl, bar_held = 1;
		ui_bar_press(&hbar, x - lx, lw);
		scroll_t = hbar.first / pps;
		return 1;
	}
	if (e->xbutton.button == Button1 && x >= lx + lw && x < lx + lw + SB && y >= ly && y < ly + lh) {
		vbar.owner = tl, bar_held = 2;
		ui_bar_press(&vbar, y - ly, lh);
		scroll_y = vbar.first;
		return 1;
	}
	return 0;
}

/* the ruler: the cursor; its top strip: the loop region */
static void press_ruler(XEvent *e)
{
	int x = e->xbutton.x, y = e->xbutton.y;
	if (e->xbutton.button != Button1)
		return;
	if (y < tl->y + 8) {
		drag = D_LOOP, drag_moved = 0, drag_t0 = snap(frame_snap(x_to_t(x)), NULL);
		drag_loop_a = drag_t0;
		return;
	}
	play_stop();
	drag = D_CURSOR;
	set_cursor(snap(x_to_t(x), NULL));
}

static void press_header(XEvent *e, int ti, int what)
{
	int x = e->xbutton.x;
	if (e->xbutton.button == Button3) {
		header_menu(ti, e->xbutton.x_root, e->xbutton.y_root);
		return;
	}
	if (e->xbutton.button != Button1)
		return;
	Track *t = &P.tr[ti];
	if (what == 1 || what == 2) {
		undo_push(what == 1 ? _("Mute") : _("Solo"));
		if (what == 1)
			t->mute = !t->mute;
		else
			t->solo = !t->solo;
		changed(_("Mute"));
	} else if (what == 3 || what == 4) {
		undo_push(what == 3 ? (t->kind == TR_VIDEO ? _("Track Level") : _("Track Volume")) : _("Track Pan"));
		drag = what == 3 ? D_LEVEL : D_PAN, drag_track = ti;
		drag_slider(x);
	}
}

/* a point added to an event's envelope at x, on its line: which it is, -1 none */
static int env_point_add(Event *me, int x)
{
	int ti, ei;
	if (me->n_env >= ENV_MAX)
		return -1;
	undo_push(_("Envelope"));
	me = find_id(drag_id, &ti, &ei);
	if (!me)
		return -1;
	double t = x_to_t(x) - me->start;
	int k = 0;
	while (k < me->n_env && me->env[k].t <= t)
		k++;
	memmove(&me->env[k + 1], &me->env[k], sizeof *me->env * (size_t)(me->n_env - k));
	me->env[k] = (EnvPoint){t, env_value(me, t)};
	me->n_env++;
	drag_moved = 1;   /* (its undo step taken) */
	changed(_("Envelope"));
	return k;
}

static void press_event(XEvent *e, int ti, int ei)
{
	int x = e->xbutton.x, y = e->xbutton.y;
	Event *me = &P.tr[ti].ev[ei];
	static Time last_click;
	static int last_id;
	if (me->id == last_id && e->xbutton.time - last_click < 400 && me->kind == EV_TITLE) {   /* (a title: changed) */
		last_id = 0;
		title_dialog(uw, ti, me->start, me->id);
		return;
	}
	last_click = e->xbutton.time, last_id = me->id;
	clicked_id = me->id, press_chosen = me->selected && !(e->xbutton.state & ControlMask);
	if (e->xbutton.state & ControlMask) {
		int on = !me->selected;
		me->selected = on;
		select_group(me->group, on);
		ui_damage(tl);
		return;
	}
	if (!me->selected) {
		select_none();
		me->selected = 1;
		select_group(me->group, 1);
	}
	int ex = t_to_x(me->start), ew = (int)lround(me->length * pps), ty = track_y(ti);
	drag_id = me->id, drag_track = ti, drag_x0 = x, drag_y0 = y, drag_moved = 0;
	int eh = env_hit(me, ti, x, y);
	if (eh != -1 && x > ex + EDGE && x < ex + ew - EDGE && y >= ty + EV_HEAD + 2) {
		if (eh == -2 && (eh = env_point_add(me, x)) < 0)   /* (on the line: a point added there, and held) */
			return;
		drag = D_ENV, drag_env = eh;
		return;
	}
	drag_t0 = x_to_t(x);
	if (y < ty + EV_HEAD + 2 && x < ex + FADE_ZONE && x >= ex)
		drag = D_FADE_IN;
	else if (y < ty + EV_HEAD + 2 && x > ex + ew - FADE_ZONE && x <= ex + ew)
		drag = D_FADE_OUT;
	else if (x < ex + EDGE)
		drag = D_TRIM_L;
	else if (x > ex + ew - EDGE)
		drag = D_TRIM_R;
	else
		drag = D_MOVE;
	if (drag != D_FADE_IN && drag != D_FADE_OUT)
		select_group(me->group, 1);
	else {   /* (a fade: this event and its group's, alone) */
		select_none();
		me->selected = 1;
		select_group(me->group, 1);
	}
	orig_take();
	ui_damage(tl);
}

static void press_lane(XEvent *e)
{
	int x = e->xbutton.x, y = e->xbutton.y, ti, ei;
	const Event *ev = event_at(x, y, &ti, &ei);
	if (e->xbutton.button == Button3 && ev && env_hit(ev, ti, x, y) != -1) {
		int h = env_hit(ev, ti, x, y);
		env_menu(ev, h >= 0 ? h : -1, e->xbutton.x_root, e->xbutton.y_root);
		return;
	}
	if (e->xbutton.button == Button3) {
		ctx_id = ev ? ev->id : 0, ctx_track = ev ? ti : -1;
		clicked_id = ctx_id;
		if (ev && !ev->selected) {
			select_none();
			P.tr[ti].ev[ei].selected = 1;
			select_group(ev->group, 1);
		}
		ui_damage(tl);
		context_menu(e->xbutton.x_root, e->xbutton.y_root);
		return;
	}
	if (e->xbutton.button != Button1)
		return;
	if (!ev) {   /* (empty: the cursor here, nothing selected) */
		select_none();
		play_stop();
		drag = D_CURSOR;
		set_cursor(snap(x_to_t(x), NULL));
		return;
	}
	press_event(e, ti, ei);
}

static void press(XEvent *e)
{
	int x = e->xbutton.x, y = e->xbutton.y, ti, what;
	int lx = lane_x(), ly = lane_y();
	if (e->xbutton.button == Button4 || e->xbutton.button == Button5)
		press_wheel(e);
	else if ((drag || bar_held) && e->xbutton.button != Button1)   /* (another button during a drag: not heard) */
		return;
	else if (press_bar(e))
		return;
	else if (y >= tl->y && y < ly && x >= lx)
		press_ruler(e);
	else if (header_hit(x, y, &ti, &what))
		press_header(e, ti, what);
	else if (x >= lx && x < lx + lane_w() && y >= ly && y < ly + lane_h())
		press_lane(e);
}

static void motion_bar(int x, int y)
{
	if (bar_held == 1) {
		ui_bar_motion(&hbar, x - lane_x());
		scroll_t = hbar.first / pps;
	} else {
		ui_bar_motion(&vbar, y - lane_y());
		scroll_y = vbar.first;
	}
	ui_damage(tl);
}

static void motion_loop(int x)
{
	double t = snap(frame_snap(x_to_t(x)), NULL);
	P.loop_a = t < drag_loop_a ? t : drag_loop_a;
	P.loop_b = t < drag_loop_a ? drag_loop_a : t;
	drag_moved = 1;
	ui_damage(tl);
}

/* an envelope's point dragged: between its neighbours, within the event */
static void motion_env(int x, int y)
{
	int ti2, ei2;
	Event *ev = find_id(drag_id, &ti2, &ei2);
	if (!ev || drag_env < 0 || drag_env >= ev->n_env)
		return;
	if (!drag_moved) {
		if (abs(x - drag_x0) < 2 && abs(y - drag_y0) < 2)
			return;
		undo_push(_("Envelope"));
		ev = find_id(drag_id, &ti2, &ei2);
		if (!ev)
			return;
		drag_moved = 1;
	}
	double lo = drag_env > 0 ? ev->env[drag_env - 1].t : 0;
	double hi = drag_env + 1 < ev->n_env ? ev->env[drag_env + 1].t : ev->length;
	lo = lo < 0 ? 0 : lo, hi = hi > ev->length ? ev->length : hi;
	double t = x_to_t(x) - ev->start;
	int by = track_y(ti2) + 1 + EV_HEAD, bh = P.tr[ti2].height - 3 - EV_HEAD;
	ev->env[drag_env].t = t < lo ? lo : t > hi ? hi : t;
	ev->env[drag_env].v = env_v(y, by, bh);
	changed(_("Envelope"));
}

/* the events held moved by dt, od the dragged one as it was; y: the pointer's, for the track */
static void move_events(const Orig *od, double dt, int y)
{
	/* (its start or its end snapped, whichever is nearer something; else on a frame) */
	double ns = od->start + dt, d1, d2;
	double s1 = snap(ns, &d1), s2 = snap(ns + od->length, &d2) - od->length;
	if (isfinite(d1) || isfinite(d2))
		dt = (d1 <= d2 ? s1 : s2) - od->start;
	else
		dt = frame_snap(ns) - od->start;
	/* (none before 0) */
	for (int i = 0; i < norig; i++)
		if (orig[i].start + dt < 0)
			dt = -orig[i].start;
	/* (across tracks: as far as the pointer went, kinds kept, for all of them) */
	int pt = track_at(y), dtr = pt >= 0 ? pt - od->track : 0;
	for (int i = 0; i < norig && dtr; i++) {
		int nt = orig[i].track + dtr;
		if (nt < 0 || nt >= P.ntr || P.tr[nt].kind != P.tr[orig[i].track].kind)
			dtr = 0;
	}
	for (int i = 0; i < norig; i++) {
		int ti, ei;
		Event *ev = find_id(orig[i].id, &ti, &ei);
		if (!ev)
			continue;
		ev->start = orig[i].start + dt;
		int nt = orig[i].track + dtr;
		if (nt != ti)
			move_to_track(ti, ei, nt);
		else
			track_sort(&P.tr[ti]);
	}
}

/* an event's start (left) or end brought to `to`, from how it was */
static void trim_to(int ti, Event *ev, const Orig *o, int left, double to)
{
	double dur = media_dur(ev), fr = 1 / project_fps();
	if (left) {   /* (not before the file's start, nor the timeline's; a frame left at least) */
		double lo = ev->kind == EV_MEDIA && isfinite(dur) ? o->start - o->offset : 0, hi = o->start + o->length - fr;
		lo = lo < 0 ? 0 : lo;
		to = to < lo ? lo : to > hi ? hi : to;
		env_shift(ev, ev->start - to);
		ev->start = to, ev->length = o->length - (to - o->start);
		if (ev->kind == EV_MEDIA && isfinite(dur))
			ev->offset = o->offset + (to - o->start);
	} else {   /* (not past the file's end) */
		double hi = isfinite(dur) ? o->start + (dur - o->offset) : INFINITY, lo = o->start + fr;
		to = to > hi ? hi : to < lo ? lo : to;
		ev->length = to - o->start;
	}
	ev->fade_in = ev->fade_in > ev->length ? ev->length : ev->fade_in;
	ev->fade_out = ev->fade_out > ev->length ? ev->length : ev->fade_out;
	if (left)   /* (last: ev is another's place after it) */
		track_sort(&P.tr[ti]);
}

/* the dragged edge snapped first: the others, its group's, trimmed by the same amount */
static void trim_events(const Orig *od, double dt)
{
	double edge = drag == D_TRIM_L ? od->start : od->start + od->length, d;
	double sn = snap(edge + dt, &d);
	dt = (isfinite(d) ? sn : frame_snap(edge + dt)) - edge;
	for (int i = 0; i < norig; i++) {
		int ti, ei;
		Event *ev = find_id(orig[i].id, &ti, &ei);
		if (!ev)
			continue;
		trim_to(ti, ev, &orig[i], drag == D_TRIM_L, (drag == D_TRIM_L ? orig[i].start : orig[i].start + orig[i].length) + dt);
	}
}

static void fade_events(double dt)
{
	for (int i = 0; i < norig; i++) {
		Event *ev = find_id(orig[i].id, NULL, NULL);
		if (!ev)
			continue;
		double v = drag == D_FADE_IN ? orig[i].fade_in + dt : orig[i].fade_out - dt;
		v = v < 0 ? 0 : v > ev->length ? ev->length : v;
		if (drag == D_FADE_IN)
			ev->fade_in = v;
		else
			ev->fade_out = v;
	}
}

/* events dragged: moved, trimmed by an edge, or faded */
static void motion_events(int x, int y)
{
	if (!drag_moved && abs(x - drag_x0) < 3 && abs(y - drag_y0) < 3)
		return;
	if (!drag_moved) {
		const char *names[] = {"", "", _("Move"), _("Trim"), _("Trim"), _("Fade In"), _("Fade Out")};
		undo_push(names[drag]);
		drag_moved = 1;
	}
	double dt = x_to_t(x) - drag_t0;
	/* (the dragged one's edge snapped; the others go the same way) */
	int dti, dei;
	Event *de = find_id(drag_id, &dti, &dei);
	Orig *od = NULL;
	for (int i = 0; i < norig; i++)
		if (orig[i].id == drag_id)
			od = &orig[i];
	if (!de || !od)
		return;
	if (drag == D_MOVE)
		move_events(od, dt, y);
	else if (drag == D_TRIM_L || drag == D_TRIM_R)
		trim_events(od, dt);
	else
		fade_events(dt);
	changed(_("Move"));
}

static void motion(XEvent *e)
{
	int x = e->xmotion.x, y = e->xmotion.y;
	if (bar_held) {
		motion_bar(x, y);
		return;
	}
	switch (drag) {
	case D_NONE: break;
	case D_CURSOR: set_cursor(snap(x_to_t(x), NULL)); break;
	case D_LOOP: motion_loop(x); break;
	case D_LEVEL: case D_PAN: drag_slider(x); break;
	case D_ENV: motion_env(x, y); break;
	default: motion_events(x, y); break;
	}
}

static void release(void)
{
	if (bar_held) {
		ui_bar_release(bar_held == 1 ? &hbar : &vbar);
		bar_held = 0;
		return;
	}
	if (drag == D_LOOP && (!drag_moved || P.loop_b - P.loop_a < 1 / project_fps()))   /* (a click: no region) */
		P.loop_a = P.loop_b = 0;
	int ti, ei;
	Event *me = drag == D_MOVE && !drag_moved && press_chosen ? find_id(drag_id, &ti, &ei) : NULL;
	if (me) {
		select_none();
		me->selected = 1;
		select_group(me->group, 1);
	}
	drag = D_NONE;
	free(orig);
	orig = NULL, norig = 0;
	ui_damage(tl);
}

static int event(Widget *w, XEvent *e)
{
	(void)w;
	switch (e->type) {
	case ButtonPress: press(e); return 1;
	case MotionNotify: motion(e); return 1;
	case ButtonRelease: release(); return 1;
	}
	return 0;
}

static int transport_event(Widget *w, XEvent *e)
{
	(void)w;
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		tbtn_pressed = transport_at(e->xbutton.x, e->xbutton.y);
		tbtn_hover = tbtn_pressed;
		ui_damage(tbar);
	} else if (e->type == MotionNotify && tbtn_pressed >= 0) {
		int h = transport_at(e->xmotion.x, e->xmotion.y);
		if (h != tbtn_hover) {
			tbtn_hover = h;
			ui_damage(tbar);
		}
	} else if (e->type == ButtonRelease && tbtn_pressed >= 0) {
		int h = transport_at(e->xbutton.x, e->xbutton.y), was = tbtn_pressed;
		tbtn_pressed = -1;
		if (h == was)
			transport(h);
		ui_damage(tbar);
	}
	return 1;
}

/* the pointer over the timeline (not pressed): the transport's buttons lit, the cursor shape for trims */
int timeline_hover(XEvent *e)
{
	if (e->type != MotionNotify || !tl || e->xmotion.window != uw->xwin || drag || tbtn_pressed >= 0 || bar_held)
		return 0;
	int x = e->xmotion.x, y = e->xmotion.y;
	int h = tbar && x >= tbar->x && x < tbar->x + tbar->w ? transport_at(x, y) : -1;
	if (h != tbtn_hover) {
		tbtn_hover = h;
		ui_damage(tbar);
		if (h >= 0)
			mm_status(_(tbtn_tips[h]));
	}
	return 0;
}

/* ---------- what the keys do ---------- */

int timeline_can_group(int on)
{
	int n = 0;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++)
			n += P.tr[i].ev[k].selected && (on || P.tr[i].ev[k].group);
	return n > on;
}

/* the chosen events moved together from now on; or each by itself: a video's sound apart from its picture, then, and the
   one clicked last alone chosen, to be moved or deleted without the other */
void timeline_group(int on)
{
	if (!timeline_can_group(on))
		return;
	int group = on ? mm_next_group++ : 0, one = -1, several = 0, ti, ei;
	undo_push(on ? _("Group") : _("Ungroup"));
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			Event *e = &P.tr[i].ev[k];
			if (!e->selected)
				continue;
			several |= !e->group || (one >= 0 && e->group != one);
			one = e->group;
			e->group = group;
		}
	Event *me = on || several ? NULL : find_id(clicked_id, &ti, &ei);
	if (me && me->selected) {
		select_none();
		me->selected = 1;
	}
	changed(on ? _("Group") : _("Ungroup"));
}

void timeline_trim(int end)
{
	double t = frame_snap(cursor);
	orig_take();
	int done = 0;
	for (int i = 0; i < norig; i++) {
		if (t <= orig[i].start + 1e-6 || t >= orig[i].start + orig[i].length - 1e-6)   /* (the cursor isn't in it) */
			continue;
		if (!done)
			undo_push(_("Trim"));
		done = 1;
		int ti, ei;
		Event *ev = find_id(orig[i].id, &ti, &ei);
		if (ev)
			trim_to(ti, ev, &orig[i], !end, t);
	}
	free(orig);
	orig = NULL, norig = 0;
	if (done)
		changed(_("Trim"));
}

/* the chosen events moved by a frame or more, none before 0 */
static void nudge(double dt)
{
	orig_take();
	for (int i = 0; i < norig; i++)
		dt = orig[i].start + dt < 0 ? -orig[i].start : dt;
	if (norig && fabs(dt) > 1e-9) {
		undo_push(_("Move"));
		for (int i = 0; i < norig; i++) {
			int ti, ei;
			Event *ev = find_id(orig[i].id, &ti, &ei);
			if (ev)
				ev->start = orig[i].start + dt, track_sort(&P.tr[ti]);
		}
		changed(_("Move"));
	}
	free(orig);
	orig = NULL, norig = 0;
}

/* where the cursor would go: the chosen events' start or end; or the next edge of any event, before it or after */
static double edge_from(int chosen, int after)
{
	double best = NAN;
	for (int i = 0; i < P.ntr; i++)
		for (int k = 0; k < P.tr[i].nev; k++) {
			const Event *e = &P.tr[i].ev[k];
			for (int s = 0; s < 2; s++) {
				double t = s ? e->start + e->length : e->start;
				if (chosen ? !e->selected || s != after : after ? t <= cursor + 1e-6 : t >= cursor - 1e-6)
					continue;
				if (isnan(best) || (chosen == after ? t > best : t < best))
					best = t;
			}
		}
	return best;
}

static void go(double t)
{
	if (isnan(t))
		return;
	play_stop();
	set_cursor(t);
	ensure_visible(cursor);
}

static void mark(int out)   /* (the loop's start or end put at the cursor; the other end's kept, when it's on its side) */
{
	double t = frame_snap(cursor), end = project_length();
	if (out)
		P.loop_a = P.loop_a < t && P.loop_b > P.loop_a ? P.loop_a : 0, P.loop_b = t;
	else
		P.loop_b = P.loop_b > t && P.loop_b > P.loop_a ? P.loop_b : end > t ? end : t, P.loop_a = t;
	if (P.loop_b - P.loop_a < 1 / project_fps())
		P.loop_a = P.loop_b = 0;
	ui_damage(tl);
}

int timeline_snapping(void) { return snapping; }

void timeline_toggle(int snap)
{
	if (snap)
		snapping = !snapping;
	else
		looping = !looping;
	ui_damage(tbar);
}

/* ---------- keys ---------- */

int timeline_key(KeySym sym, unsigned state)
{
	int ctrl = state & ControlMask, alt = state & Mod1Mask;
	double f = 1 / project_fps();
	if (ctrl && alt) {
		if (sym != XK_Left && sym != XK_Right)
			return 0;
		go(edge_from(0, sym == XK_Right));
		return 1;
	}
	switch (sym) {
	case XK_u: case XK_U: if (!ctrl) { timeline_group(0); return 1; } break;
	case XK_g: case XK_G: if (!ctrl) { timeline_group(1); return 1; } break;
	case XK_i: case XK_I: case XK_o: case XK_O: if (!ctrl) { mark(sym == XK_o || sym == XK_O); return 1; } break;
	case XK_bracketleft: case XK_bracketright:
		if (alt)
			timeline_trim(sym == XK_bracketright);
		else if (!ctrl)
			go(edge_from(1, sym == XK_bracketright));
		return 1;
	case XK_KP_4: case XK_KP_Left: nudge(-f); return 1;
	case XK_KP_6: case XK_KP_Right: nudge(f); return 1;
	case XK_F8: timeline_toggle(1); return 1;
	case XK_Left: play_stop(); set_cursor(frame_snap(cursor - (ctrl ? 1 : f))); ensure_visible(cursor); return 1;
	case XK_Right: play_stop(); set_cursor(frame_snap(cursor + (ctrl ? 1 : f))); ensure_visible(cursor); return 1;
	case XK_Home: play_stop(); set_cursor(0); ensure_visible(0); return 1;
	case XK_End: play_stop(); set_cursor(project_length()); ensure_visible(cursor); return 1;
	case XK_Up: timeline_zoom(1.25); return 1;
	case XK_Down: timeline_zoom(0.8); return 1;
	case XK_Delete: timeline_delete(); return 1;
	case XK_s: case XK_S: if (!ctrl) { timeline_split(); return 1; } break;
	case XK_m: case XK_M:
		if (!ctrl) {
			undo_push(_("Insert Marker"));
			Marker *nm = realloc(P.mk, sizeof *nm * (size_t)(P.nmk + 1));
			if (nm) {
				P.mk = nm;
				P.mk[P.nmk].t = cursor;
				P.mk[P.nmk].name[0] = 0;
				P.nmk++;
			}
			changed(_("Insert Marker"));
			return 1;
		}
		break;
	case XK_q: case XK_Q: case XK_l: case XK_L: if (!ctrl) { timeline_toggle(0); return 1; } break;
	}
	return 0;
}

static int typed(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)w, (void)chars, (void)n;
	return timeline_key(sym, state);
}

/* ---------- the rest ---------- */

void timeline_zoom(double factor)
{
	double at = cursor;
	int cx = t_to_x(at);
	pps *= factor;
	pps = pps < 0.5 ? 0.5 : pps > 3000 ? 3000 : pps;
	if (cx >= lane_x() && cx < lane_x() + lane_w())   /* (the cursor stays where it was on the screen) */
		scroll_t = at - (cx - lane_x()) / pps;
	scroll_t = scroll_t < 0 ? 0 : scroll_t;
	ui_damage(tl);
}

void timeline_set_cursor(double t, int follow)
{
	cursor = t < 0 ? 0 : t;
	if (follow)
		ensure_visible(cursor);
	if (tl)
		ui_damage(tl);
}

double timeline_cursor(void) { return cursor; }
int timeline_looping(void) { return looping; }
void timeline_on_cursor(void (*cb)(double t)) { cursor_cb = cb; }
void timeline_on_edit(void (*cb)(void)) { edit_cb = cb; }

void timeline_changed(void)
{
	if (tl)
		ui_damage(tl);
}

void timeline_layout(int x, int y, int w, int h)
{
	tl->x = x, tl->y = y, tl->w = w, tl->h = h;
	int maxy = tracks_h() - lane_h();
	scroll_y = scroll_y > maxy ? maxy : scroll_y;
	scroll_y = scroll_y < 0 ? 0 : scroll_y;
}

Widget *transport_new(UiWindow *w)
{
	tbar = ui_add(w, UI_CUSTOM, 0, 0, 10, 28, "");
	tbar->draw = draw_transport;
	tbar->event = transport_event;
	return tbar;
}

Widget *timeline_new(UiWindow *w)
{
	uw = w;
	tl = ui_add(w, UI_CUSTOM, 0, 0, 10, 10, "");
	tl->draw = draw;
	tl->event = event;
	tl->on_text = typed;   /* (a click on it gives it the keyboard: the arrows step the cursor, not the media list) */
	tl->keep_ltr = 1;   /* (time runs left to right, as in Vegas, in a window laid out right to left too) */
	return tl;
}
