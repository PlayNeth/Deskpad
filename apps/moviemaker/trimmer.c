/* The Trimmer, as Vegas's: one file in a window of its own, its picture (or, for sound alone, its waveform) over a
 * strip with the whole file's waveform and a ruler, where a click moves the playhead and a drag marks a part; Set
 * In and Set Out mark it at the playhead, and Add to Timeline puts that part in at the timeline's cursor, as a
 * drop from Project Media would. It plays the file on its own: the sound through a sound card stream of its own
 * (its clock the one the pictures follow, the computer's when there's no sound), the pictures made on a thread of
 * their own, always the latest moment asked for, as play.c's are. */
#define _GNU_SOURCE
#include "mm.h"
#include "config.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define M 6              /* (the margins) */
#define RULER_H 18
#define WAVE_H 56
#define INFO_H 22
#define BTN_H 23
#define TICK_MS 15

static UiWindow *tw;
static Widget *pic, *strip, *info, *b_play, *b_in, *b_out, *b_add;
static char path[PATH_MAX];
static MmInfo inf;
static int ok, missing;
static double dur, pos, sel_in, sel_out;
static int marked;       /* (a part chosen: else Add to Timeline adds the whole file) */
static int drag_on, drag_x0, drag_sel;
static double drag_t0;

/* playing */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t alock = PTHREAD_MUTEX_INITIALIZER;   /* (the sound's MmMedia: the sound thread's while it plays) */
static MmOut *out;
static int out_tried;
static MmMedia *am;
static char am_path[PATH_MAX];
static int playing, play_gen;
static double play_from, apos;
static struct timespec started;

/* the pictures */
static pthread_cond_t want_cond = PTHREAD_COND_INITIALIZER;
static pthread_t thr;
static int thr_running, quitting;
static char want_path[PATH_MAX];
static double want_t;
static int want_w, want_h, want_serial, made_serial, file_serial, made_file;
static MmFrame *made, *shown;
static int wake[2] = {-1, -1};

static int has_picture(void) { return ok && !missing && inf.has_video; }

/* ---------- the picture thread ---------- */

static void *pic_main(void *arg)
{
	(void)arg;
	MmMedia *vm = NULL;
	char vpath[PATH_MAX] = "", p[PATH_MAX];
	pthread_mutex_lock(&lock);
	while (!quitting) {
		if (want_serial == made_serial) {
			pthread_cond_wait(&want_cond, &lock);
			continue;
		}
		snprintf(p, sizeof p, "%s", want_path);
		double t = want_t;
		int w = want_w, h = want_h, serial = want_serial, fs = file_serial;
		pthread_mutex_unlock(&lock);
		if (strcmp(p, vpath)) {   /* (another file, or none: the window closed) */
			mm_close(vm);
			vm = NULL;
			snprintf(vpath, sizeof vpath, "%s", p);
			MmInfo i;
			char err[256];
			if (*p)
				vm = mm_open(p, 0, &i, err, sizeof err);
		}
		MmFrame *f = vm && w > 0 && h > 0 ? mm_frame(vm, t, w, h) : NULL;
		pthread_mutex_lock(&lock);
		made_serial = serial;
		if (f) {
			mm_frame_free(made);
			made = f, made_file = fs;
			if (wake[1] >= 0) {
				char c = 1;
				if (write(wake[1], &c, 1) < 0) {
					/* (full: the toolkit's thread is told already) */
				}
			}
		}
	}
	pthread_mutex_unlock(&lock);
	mm_close(vm);
	return NULL;
}

/* where the picture goes, black round it */
static void pic_area(int *x, int *y, int *w, int *h)
{
	*x = pic->x + 2, *y = pic->y + 2, *w = pic->w - 4, *h = pic->h - 4;
	*w = *w < 2 ? 2 : *w, *h = *h < 2 ? 2 : *h;
}

static void ask_picture(double t)
{
	if (!thr_running || !pic)
		return;
	int x, y, w, h;
	pic_area(&x, &y, &w, &h);
	pthread_mutex_lock(&lock);
	snprintf(want_path, sizeof want_path, "%s", has_picture() ? path : "");
	want_t = inf.still ? 0 : t, want_w = w, want_h = h;
	want_serial++;
	pthread_cond_signal(&want_cond);
	pthread_mutex_unlock(&lock);
}

static void woken(void *arg)
{
	(void)arg;
	char buf[64];
	while (read(wake[0], buf, sizeof buf) > 0)
		;
	pthread_mutex_lock(&lock);
	MmFrame *f = made;
	int fs = made_file;
	made = NULL;
	int cur = file_serial;
	pthread_mutex_unlock(&lock);
	if (!f)
		return;
	if (fs != cur || !tw) {   /* (the file shown before) */
		mm_frame_free(f);
		return;
	}
	mm_frame_free(shown);
	shown = f;
	ui_damage(pic);
}

/* ---------- the sound and the clock ---------- */

static void pull(float *buf, int n, void *arg)
{
	(void)arg;
	pthread_mutex_lock(&lock);
	int on = playing, gen = play_gen;
	double t = apos;
	pthread_mutex_unlock(&lock);
	if (!on) {
		memset(buf, 0, sizeof *buf * (size_t)n * MM_CHANNELS);
		return;
	}
	pthread_mutex_lock(&alock);
	if (!am || mm_audio(am, t, buf, n) < 0)
		memset(buf, 0, sizeof *buf * (size_t)n * MM_CHANNELS);
	pthread_mutex_unlock(&alock);
	pthread_mutex_lock(&lock);
	if (gen == play_gen)   /* (not started again from somewhere else meanwhile) */
		apos = t + (double)n / MM_RATE;
	pthread_mutex_unlock(&lock);
}

static double clock_now(void)
{
	if (out)
		return play_from + (double)mm_out_played(out) / MM_RATE;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return play_from + (now.tv_sec - started.tv_sec) + (now.tv_nsec - started.tv_nsec) / 1e9;
}

static void redraw_all(void)
{
	if (!tw)
		return;
	ui_damage(strip);
	ui_damage(info);
	if (!has_picture())
		ui_damage(pic);   /* (sound alone: its waveform's playhead) */
}

static void tick(void *arg);

void trimmer_stop(void)
{
	if (!playing)
		return;
	pthread_mutex_lock(&lock);
	playing = 0;
	play_gen++;
	pthread_mutex_unlock(&lock);
	if (out)
		mm_out_pause(out, 1);
	ui_timer_cancel(tick, NULL);
	if (b_play) {
		ui_set_text(b_play, _("Play"));
		ui_damage(b_play);
	}
}

static void tick(void *arg)
{
	(void)arg;
	if (!playing)
		return;
	double t = clock_now();
	if (t >= dur) {
		trimmer_stop();
		pos = dur;
	} else {
		pos = t;
		ui_timer(TICK_MS, tick, NULL);
	}
	ask_picture(pos);
	redraw_all();
}

static void trim_play(void)
{
	if (!ok || missing || inf.still || dur <= 0)
		return;
	if (play_running())   /* (one thing heard at a time) */
		mm_play(0);
	if (pos >= dur - 1e-3)
		pos = 0;
	if (strcmp(am_path, path)) {
		pthread_mutex_lock(&alock);
		mm_close(am);
		MmInfo i;
		char err[256];
		am = inf.has_audio ? mm_open(path, 0, &i, err, sizeof err) : NULL;
		snprintf(am_path, sizeof am_path, "%s", path);
		pthread_mutex_unlock(&alock);
	}
	if (!out_tried) {   /* (none: played silent, on the computer's clock) */
		char err[300];
		out_tried = 1;
		out = mm_out_open(pull, NULL, err, sizeof err);
		if (out)
			mm_out_pause(out, 1);
		else
			mm_status(err);
	}
	pthread_mutex_lock(&lock);
	play_from = apos = pos;
	playing = 1;
	play_gen++;
	pthread_mutex_unlock(&lock);
	if (out) {
		mm_out_reset(out);
		mm_out_pause(out, 0);
	}
	clock_gettime(CLOCK_MONOTONIC, &started);
	ui_timer(TICK_MS, tick, NULL);
	ui_set_text(b_play, _("Pause"));
	ui_damage(b_play);
}

/* ---------- the playhead and the marks ---------- */

static double fit_t(double t)
{
	return t < 0 ? 0 : t > dur ? dur : t;
}

static void seek(double t)
{
	trimmer_stop();
	pos = fit_t(t);
	ask_picture(pos);
	redraw_all();
}

static void set_in(void)
{
	if (!ok || missing)
		return;
	double t = fit_t(frame_snap(pos));
	if (t >= dur - 1e-6)   /* (nothing after it) */
		return;
	if (!marked || sel_out <= t)
		sel_out = dur;
	sel_in = t, marked = 1;
	redraw_all();
}

static void set_out(void)
{
	if (!ok || missing)
		return;
	double t = fit_t(frame_snap(pos));
	if (t <= 1e-6)
		return;
	if (!marked || sel_in >= t)
		sel_in = 0;
	sel_out = t, marked = 1;
	redraw_all();
}

static void add_part(void)
{
	if (!ok || missing)
		return;
	double a = marked ? sel_in : 0, b = marked ? sel_out : dur;
	if (b - a < 0.5 / project_fps())   /* (nothing chosen: the whole of it) */
		a = 0, b = 0;
	timeline_add_part(path, inf.still ? 0 : a, b - a);
}

/* ---------- drawing ---------- */

static void put_frame(Surface *s, const MmFrame *f, int x, int y)
{
	XImage *im = XCreateImage(ui_display(), DefaultVisual(ui_display(), DefaultScreen(ui_display())), 24, ZPixmap, 0,
	                          (char *)f->px, (unsigned)f->w, (unsigned)f->h, 32, f->w * 4);
	if (!im)
		return;
	XPutImage(ui_display(), s->pm, draw_gc(), im, 0, 0, x, y, (unsigned)f->w, (unsigned)f->h);
	im->data = NULL;
	XDestroyImage(im);
}

static int t_to_x(double t, int x, int w) { return dur > 0 ? x + (int)lround(t / dur * (w - 1)) : x; }

/* the file's loudness from x to x + w, the part chosen behind it, and the playhead */
static void draw_wave(Surface *s, int x, int y, int w, int h, RGB back, RGB sel, RGB wave)
{
	fill(s->pm, x, y, w, h, back);
	if (marked && dur > 0) {
		int a = t_to_x(sel_in, x, w), b = t_to_x(sel_out, x, w);
		fill(s->pm, a, y, b - a + 1, h, sel);
	}
	int mid = y + h / 2;
	line(s->pm, x, mid, x + w - 1, mid, wave);
	MediaInfo *mi = ok ? media_info(path) : NULL;
	if (mi && mi->peaks && mi->npeaks > 0 && dur > 0) {
		XSetForeground(ui_display(), draw_gc(), pixel(wave));
		for (int px = 0; px < w; px++) {
			double t0 = px * dur / w, t1 = (px + 1) * dur / w;
			int i0 = (int)(t0 * PEAKS_PER_SEC), i1 = (int)ceil(t1 * PEAKS_PER_SEC);
			float pk = 0;
			for (int i = i0; i < i1 && i < mi->npeaks; i++)
				pk = mi->peaks[i] > pk ? mi->peaks[i] : pk;
			int hh = (int)(pk * (h / 2 - 1));
			if (hh > 0)
				XDrawLine(ui_display(), s->pm, draw_gc(), x + px, mid - hh, x + px, mid + hh);
		}
	}
	if (ok && dur > 0) {
		int px = t_to_x(pos, x, w);
		line(s->pm, px, y, px, y + h - 1, back.r < 128 ? (RGB){255, 255, 255} : (RGB){0, 0, 0});
	}
}

static void draw_pic(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int x, y, aw, ah;
	pic_area(&x, &y, &aw, &ah);
	fill(s->pm, x, y, aw, ah, (RGB){0, 0, 0});
	BFont *f = ui_font(0);
	const char *say = !*path ? NULL : missing ? _("The file can't be found.") : !ok ? _("This file can't be opened.") : NULL;
	if (say) {
		draw_clip(s, x, y, aw, ah);
		font_draw(f, s, x + (aw - font_width(f, say, -1)) / 2, y + (ah - font_height(f)) / 2 + font_ascent(f),
		          (RGB){255, 255, 255}, say, -1);
		draw_unclip(s);
		return;
	}
	if (!ok)
		return;
	if (inf.has_video) {
		if (shown && shown->w <= aw && shown->h <= ah)
			put_frame(s, shown, x + (aw - shown->w) / 2, y + (ah - shown->h) / 2);
		return;
	}
	/* (sound alone: its waveform, big, and what it is in the corner) */
	draw_wave(s, x + 8, y + 8, aw - 16, ah - 16, (RGB){0, 0, 0}, (RGB){40, 64, 110}, (RGB){90, 200, 110});
	Picture p = icons_lookup("audio-x-generic", 32);
	if (p)
		icons_draw(s, p, x + 8, y + 8, 32);
}

static void draw_strip(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int x = w->x + 2, y = w->y + 2, sw = w->w - 4, sh = w->h - 4;
	draw_clip(s, x, y, sw, sh);
	fill(s->pm, x, y, sw, RULER_H, (RGB){244, 242, 238});
	BFont *f = ui_font(0);
	char buf[32];
	if (ok && dur > 0) {
		/* (ticks: a label every so many seconds, to fit) */
		double pps = (sw - 1) / dur;
		int lw = font_width(f, tc_format(0, buf, sizeof buf), -1) + 12;
		static const double steps[] = {1.0 / 30, 0.1, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600};
		double step = 3600;
		for (size_t i = 0; i < sizeof steps / sizeof *steps; i++)
			if (steps[i] * pps >= lw) {
				step = steps[i];
				break;
			}
		double minor = step / 5;
		for (int k = 0; k * minor <= dur + 1e-9; k++) {
			double t = k * minor;
			int tx = t_to_x(t, x, sw), big = k % 5 == 0;
			line(s->pm, tx, y + RULER_H - (big ? 8 : 4), tx, y + RULER_H - 1, C_TEXT);
			if (big)
				font_draw(f, s, tx + 3, y + 1 + font_ascent(f), C_TEXT, tc_format(t, buf, sizeof buf), -1);
		}
		/* (the marks: a bracket at each end of the part) */
		if (marked) {
			int a = t_to_x(sel_in, x, sw), b = t_to_x(sel_out, x, sw);
			fill(s->pm, a, y + RULER_H - 5, b - a + 1, 4, (RGB){64, 112, 192});
		}
		/* (the playhead's head) */
		int cx = t_to_x(pos, x, sw);
		XPoint pt[] = {{(short)(cx - 5), (short)(y + RULER_H - 10)}, {(short)(cx + 5), (short)(y + RULER_H - 10)},
		               {(short)cx, (short)(y + RULER_H - 1)}};
		XSetForeground(ui_display(), draw_gc(), pixel((RGB){255, 255, 255}));
		XFillPolygon(ui_display(), s->pm, draw_gc(), pt, 3, Convex, CoordModeOrigin);
		XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
		XDrawLines(ui_display(), s->pm, draw_gc(), pt, 3, CoordModeOrigin);
		XDrawLine(ui_display(), s->pm, draw_gc(), pt[2].x, pt[2].y, pt[0].x, pt[0].y);
	}
	line(s->pm, x, y + RULER_H - 1, x + sw, y + RULER_H - 1, C_SHADOW);
	draw_wave(s, x, y + RULER_H, sw, sh - RULER_H, (RGB){255, 255, 255}, (RGB){184, 206, 236}, (RGB){26, 94, 168});
	draw_unclip(s);
}

/* a time in a sunken box after its label; the next one's x */
static int readout(Surface *s, int x, int y, const char *label, double t)
{
	BFont *f = ui_font(0);
	char buf[32];
	int ty = y + (INFO_H - font_height(f)) / 2 + font_ascent(f);
	font_draw(f, s, x, ty, C_TEXT, label, -1);
	x += font_width(f, label, -1) + 4;
	int bw = font_width(f, "00:00:00;00", -1) + 10;
	fill(s->pm, x, y, bw, INFO_H, C_WINDOW);
	bevel(s->pm, x, y, bw, INFO_H, BEVEL_SUNKEN);
	font_draw(f, s, x + 5, ty, C_TEXT, tc_format(t, buf, sizeof buf), -1);
	return x + bw + 12;
}

static void draw_info(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	draw_clip(s, w->x, w->y, w->w, w->h);
	double a = marked ? sel_in : 0, b = marked ? sel_out : dur;
	int x = readout(s, w->x, w->y, _("In:"), a);
	x = readout(s, x, w->y, _("Out:"), b);
	readout(s, x, w->y, _("Length:"), b - a);
	/* (the playhead's time, as the timeline's counter has it) */
	char buf[32];
	BFont *big = ui_font(1);
	tc_format(pos, buf, sizeof buf);
	int bw = font_width(big, buf, -1) + 16;
	fill(s->pm, w->x + w->w - bw, w->y, bw, INFO_H, (RGB){0, 0, 0});
	font_draw(big, s, w->x + w->w - bw + 8, w->y + (INFO_H - font_height(big)) / 2 + font_ascent(big), (RGB){120, 255, 120},
	          buf, -1);
	draw_unclip(s);
}

/* ---------- the pointer and the keys ---------- */

static double strip_t(int x)
{
	int sx = strip->x + 2, sw = strip->w - 4;
	return sw > 1 && dur > 0 ? fit_t((double)(x - sx) / (sw - 1) * dur) : 0;
}

static int strip_event(Widget *w, XEvent *e)
{
	(void)w;
	if (!ok || missing || dur <= 0)
		return 1;
	if (e->type == ButtonPress && (e->xbutton.button == Button4 || e->xbutton.button == Button5)) {   /* (a frame a notch) */
		seek(frame_snap(pos) + (e->xbutton.button == Button4 ? -1 : 1) / project_fps());
	} else if (e->type == ButtonPress && e->xbutton.button == Button1) {
		drag_on = 1, drag_sel = 0, drag_x0 = e->xbutton.x;
		drag_t0 = frame_snap(strip_t(e->xbutton.x));
		seek(drag_t0);
	} else if (e->type == MotionNotify && drag_on) {
		double t = fit_t(frame_snap(strip_t(e->xmotion.x)));
		if (!drag_sel && abs(e->xmotion.x - drag_x0) > 3)   /* (dragged: a part chosen, from where it was pressed) */
			drag_sel = 1;
		if (drag_sel && fabs(t - drag_t0) > 1e-6) {
			sel_in = fmin(drag_t0, t), sel_out = fmax(drag_t0, t), marked = 1;
		}
		seek(t);
	} else if (e->type == ButtonRelease)
		drag_on = 0;
	return 1;
}

static void toggle_play(void)
{
	if (playing)
		trimmer_stop();
	else
		trim_play();
	redraw_all();
}

static void play_clicked(Widget *w) { (void)w; toggle_play(); }
static void in_clicked(Widget *w) { (void)w; set_in(); }
static void out_clicked(Widget *w) { (void)w; set_out(); }
static void add_clicked(Widget *w) { (void)w; add_part(); }

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (state & (ControlMask | Mod1Mask))   /* (Ctrl+Z, Ctrl+S...: the editor's, wherever the keyboard is) */
		return mm_shortcut(sym, state);
	double fr = 1 / project_fps();
	switch (sym) {
	case XK_space: toggle_play(); return 1;
	case XK_i: case XK_I: set_in(); return 1;
	case XK_o: case XK_O: set_out(); return 1;
	case XK_a: case XK_A: case XK_Return: case XK_KP_Enter: add_part(); return 1;   /* (Enter too, whichever button has the keyboard) */
	case XK_Left: case XK_KP_Left: if (ok) seek(frame_snap(pos) - fr); return 1;
	case XK_Right: case XK_KP_Right: if (ok) seek(frame_snap(pos) + fr); return 1;
	case XK_Home: case XK_KP_Home: if (ok) seek(0); return 1;
	case XK_End: case XK_KP_End: if (ok) seek(dur); return 1;
	}
	return 0;
}

/* ---------- the window ---------- */

static void layout(UiWindow *uw)
{
	int W = uw->w, H = uw->h;
	int by = H - M - BTN_H, iy = by - M - INFO_H, sy = iy - M - (RULER_H + WAVE_H + 4);
	pic->x = M, pic->y = M, pic->w = W - 2 * M, pic->h = sy - M - M;
	pic->h = pic->h < 20 ? 20 : pic->h;
	strip->x = M, strip->y = sy, strip->w = W - 2 * M, strip->h = RULER_H + WAVE_H + 4;
	info->x = M, info->y = iy, info->w = W - 2 * M, info->h = INFO_H;
	int pw = ui_text_w(_("Play"), 0), qw = ui_text_w(_("Pause"), 0);
	int bw = (pw > qw ? pw : qw) + 16;
	b_play->x = M, b_play->y = by, b_play->w = bw < 75 ? 75 : bw, b_play->h = BTN_H;
	bw = ui_text_w(_("Set In"), 0) + 16;
	b_in->x = b_play->x + b_play->w + 6, b_in->y = by, b_in->w = bw < 75 ? 75 : bw, b_in->h = BTN_H;
	bw = ui_text_w(_("Set Out"), 0) + 16;
	b_out->x = b_in->x + b_in->w + 6, b_out->y = by, b_out->w = bw < 75 ? 75 : bw, b_out->h = BTN_H;
	bw = ui_text_w(_("Add to Timeline"), 0) + 16;
	b_add->w = bw < 75 ? 75 : bw, b_add->h = BTN_H, b_add->x = W - M - b_add->w, b_add->y = by;
	ui_redraw(uw);
	if (has_picture())
		ask_picture(pos);   /* (made again at the new size) */
}

static void conf_path(char *p, size_t n) { config_path(p, n, "moviemaker.conf"); }

/* where it is and how big, for the next time (its frame's corner, as the window manager places it) */
static void save_place(void)
{
	if (!tw)
		return;
	Display *dp = ui_display();
	int x = 0, y = 0;
	Window child;
	if (!XTranslateCoordinates(dp, tw->xwin, DefaultRootWindow(dp), 0, 0, &x, &y, &child))
		return;
	Atom type;
	int fmt;
	unsigned long n = 0, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dp, tw->xwin, XInternAtom(dp, "_NET_FRAME_EXTENTS", False), 0, 4, False, XA_CARDINAL, &type, &fmt,
	                       &n, &after, &data) == Success && data && n == 4 && fmt == 32) {
		long *ext = (long *)data;   /* (left, right, top, bottom) */
		x -= (int)ext[0], y -= (int)ext[2];
	}
	if (data)
		XFree(data);
	char p[PATH_MAX];
	conf_path(p, sizeof p);
	Config *c = config_load(p);
	config_set_int(c, "Trimmer", "x", x);
	config_set_int(c, "Trimmer", "y", y);
	config_set_int(c, "Trimmer", "w", tw->w);
	config_set_int(c, "Trimmer", "h", tw->h);
	config_save(c, p);
	config_free(c);
}

static void check_tick(void *arg)
{
	(void)arg;
	trimmer_check();
	if (tw)
		ui_timer(1000, check_tick, NULL);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	trimmer_stop();
	ui_timer_cancel(check_tick, NULL);
	tw = NULL;
	pic = strip = info = b_play = b_in = b_out = b_add = NULL;
	*path = 0;
	ok = 0;
	mm_frame_free(shown);
	shown = NULL;
	pthread_mutex_lock(&lock);   /* (the picture thread lets go of the file) */
	file_serial++;
	*want_path = 0;
	want_serial++;
	pthread_cond_signal(&want_cond);
	pthread_mutex_unlock(&lock);
	pthread_mutex_lock(&alock);
	mm_close(am);
	am = NULL;
	*am_path = 0;
	pthread_mutex_unlock(&alock);
	if (out)   /* (the sound card's stream given back until it plays again) */
		mm_out_close(out);
	out = NULL, out_tried = 0;
}

void trimmer_close(void)
{
	if (!tw)
		return;
	save_place();
	ui_close(tw);
}

static void closed(UiWindow *uw)
{
	(void)uw;
	trimmer_close();
}

static void set_title(void)
{
	const char *b = strrchr(path, '/');
	char t[PATH_MAX + 64];
	snprintf(t, sizeof t, _("Trimmer - %s"), b ? b + 1 : path);
	Display *dp = ui_display();
	XStoreName(dp, tw->xwin, t);
	XChangeProperty(dp, tw->xwin, XInternAtom(dp, "_NET_WM_NAME", False), XInternAtom(dp, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

static void make_window(void)
{
	char p[PATH_MAX];
	conf_path(p, sizeof p);
	Config *c = config_load(p);
	int x = config_int(c, "Trimmer", "x", -1), y = config_int(c, "Trimmer", "y", -1);
	int w = config_int(c, "Trimmer", "w", 640), h = config_int(c, "Trimmer", "h", 520);
	config_free(c);
	int sw, sh;
	ui_screen_size(&sw, &sh);
	w = w < 480 ? 480 : w > sw ? sw : w, h = h < 320 ? 320 : h > sh ? sh : h;
	tw = ui_window(_("Trimmer"), w, h, 0);
	if (!tw)
		return;
	ui_window_icon_named(tw, "applications-multimedia");
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {
		hints->flags = PMinSize;
		hints->min_width = 480, hints->min_height = 320;
		if (x >= 0 && y >= 0 && x < sw - 40 && y < sh - 40) {   /* (where it was, if that's still on the screen) */
			hints->flags |= USPosition | PPosition;
			hints->x = x, hints->y = y;
		}
		ui_set_size_hints(tw, hints);
		if (hints->flags & USPosition)
			XMoveWindow(ui_display(), tw->xwin, x, y);
		XFree(hints);
	}
	tw->on_close = closed;
	tw->on_resize = layout;
	tw->on_destroy = gone;
	tw->on_key = on_key;
	pic = ui_add(tw, UI_CUSTOM, 0, 0, 10, 10, "");
	pic->draw = draw_pic;
	pic->keep_ltr = 1;   /* (the frame, or a sound's wave, as it runs: left to right in a window laid out right to left) */
	strip = ui_add(tw, UI_CUSTOM, 0, 0, 10, 10, "");
	strip->draw = draw_strip, strip->event = strip_event;
	strip->keep_ltr = 1;   /* (its time too) */
	info = ui_add(tw, UI_CUSTOM, 0, 0, 10, INFO_H, "");
	info->draw = draw_info;
	b_play = ui_add(tw, UI_BUTTON, 0, 0, 75, BTN_H, _("Play"));
	b_play->on_change = play_clicked;
	b_in = ui_add(tw, UI_BUTTON, 0, 0, 75, BTN_H, _("Set In"));
	b_in->on_change = in_clicked;
	b_out = ui_add(tw, UI_BUTTON, 0, 0, 75, BTN_H, _("Set Out"));
	b_out->on_change = out_clicked;
	b_add = ui_add(tw, UI_BUTTON, 0, 0, 75, BTN_H, _("Add to Timeline"));
	b_add->is_default = 1, b_add->on_change = add_clicked;
	tw->focus = b_add;
	ui_timer(1000, check_tick, NULL);
}

static void enable_buttons(void)
{
	int can = ok && !missing;
	b_play->disabled = !can || inf.still || dur <= 0;
	b_in->disabled = b_out->disabled = b_add->disabled = !can;
}

void trimmer_open(const char *file)
{
	if (!thr_running) {
		if (wake[0] < 0 && pipe2(wake, O_CLOEXEC | O_NONBLOCK) == 0)
			ui_watch(wake[0], woken, NULL);
		quitting = 0;
		thr_running = pthread_create(&thr, NULL, pic_main, NULL) == 0;
	}
	trimmer_stop();
	int fresh = !tw;
	if (!tw)
		make_window();
	if (!tw)
		return;
	snprintf(path, sizeof path, "%s", file);
	MediaInfo *mi = media_info(path);
	ok = mi && mi->ok;
	missing = access(path, F_OK) != 0;
	memset(&inf, 0, sizeof inf);
	if (ok)
		inf = mi->info;
	dur = !ok ? 0 : inf.still || inf.duration <= 0 ? 5 : inf.duration;   /* (a picture: as long as it's put in for) */
	pos = 0, sel_in = 0, sel_out = dur, marked = 0, drag_on = 0;
	mm_frame_free(shown);
	shown = NULL;
	pthread_mutex_lock(&lock);
	file_serial++;
	pthread_mutex_unlock(&lock);
	set_title();
	enable_buttons();
	if (fresh) {
		layout(tw);
		ui_show(tw);
	} else {
		XMapRaised(ui_display(), tw->xwin);
		ui_redraw(tw);
	}
	ask_picture(0);
}

void trimmer_check(void)
{
	if (!tw || !*path)
		return;
	if (media_find(path) < 0) {   /* (taken out of the project, or another project opened) */
		trimmer_close();
		return;
	}
	int m = access(path, F_OK) != 0;
	if (m != missing) {   /* (gone from the disk, or back) */
		missing = m;
		if (missing)
			trimmer_stop();
		enable_buttons();
		ask_picture(pos);
		ui_redraw(tw);
	}
}

void trimmer_redraw(void)
{
	if (tw)
		redraw_all();
}

void trimmer_free(void)
{
	trimmer_close();
	if (thr_running) {
		pthread_mutex_lock(&lock);
		quitting = 1;
		pthread_cond_broadcast(&want_cond);
		pthread_mutex_unlock(&lock);
		pthread_join(thr, NULL);
		thr_running = 0;
	}
	mm_frame_free(made);
	made = NULL;
	if (wake[0] >= 0) {
		ui_unwatch(wake[0]);
		close(wake[0]);
		close(wake[1]);
		wake[0] = wake[1] = -1;
	}
}
