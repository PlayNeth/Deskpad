/* Playing: the sound mixed on the sound card's thread (its clock is the one everything follows), the preview's
 * pictures made on a thread of their own, always the latest moment asked for (a slow picture is skipped, not
 * queued), and a timer on the toolkit's thread that moves the cursor and asks for the next picture. Both
 * threads read a snapshot of the project, swapped for a new one after each edit. */
#define _GNU_SOURCE
#include "mm.h"
#include "util.h"

#include <fcntl.h>
#include <stdio.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TICK_MS 15

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t want_cond = PTHREAD_COND_INITIALIZER;
static Project *snap;            /* (the threads' copy; replaced, never changed) */
static int snap_refs;            /* (threads using the current one) */
static Project *old[8];          /* (replaced ones still in use: freed when let go) */
static int old_refs[8];

static void (*frame_cb)(void), (*pos_cb)(double);
static int wake[2] = {-1, -1};

/* playing */
static MmOut *out;
static Mixer *mixer;
static int playing, looping, play_gen;   /* (play_gen: each start its own: a sound still being mixed for the last one doesn't
                                            say where this one is) */
static double play_from, mix_pos;  /* (where it started; where the mixer is: the sound thread's) */
static double loop_a, loop_b;
static double started;             /* (without a sound card: the clock is the computer's) */
static float peaks[2];
static char out_err[300];   /* (why there's no sound, when there isn't) */

/* the preview's pictures */
static pthread_t thr;
static int thr_running, quitting;
static double want_t = -1;
static int want_w, want_h, want_serial, made_serial;
static uint32_t *made_px, *show_px;
static int made_w, made_h, show_w, show_h;
static double made_t, show_t;
static int hw_decode = 1;          /* (the graphics card decoding the files: Options) */

/* ---------- the snapshot ---------- */

static Project *snap_take(void)   /* (lock held) */
{
	snap_refs++;
	return snap;
}

static void snap_give(Project *p)   /* (lock held) */
{
	if (p == snap) {
		snap_refs--;
		return;
	}
	for (int i = 0; i < 8; i++)
		if (old[i] == p && --old_refs[i] == 0) {
			project_snapshot_free(p);
			old[i] = NULL;
		}
}

void play_project_changed(void)
{
	Project *n = project_snapshot();
	if (!n)
		return;
	pthread_mutex_lock(&lock);
	if (snap) {
		if (snap_refs == 0)
			project_snapshot_free(snap);
		else {
			int k = 0;
			while (k < 7 && old[k])
				k++;
			if (old[k])   /* (eight still busy: can't be; the oldest kept leaking rather than freed in use) */
				old[k] = NULL;
			old[k] = snap, old_refs[k] = snap_refs;
		}
	}
	snap = n, snap_refs = 0;
	want_serial++;   /* (the picture shown is redone) */
	pthread_cond_signal(&want_cond);
	pthread_mutex_unlock(&lock);
}

/* ---------- the sound ---------- */

static void pull(float *buf, int n, void *arg)
{
	(void)arg;
	pthread_mutex_lock(&lock);
	int on = playing, gen = play_gen, loop = looping && loop_b - loop_a >= 1.0 / MM_RATE;
	double pos = mix_pos, la = loop_a, lb = loop_b;
	Project *p = on ? snap_take() : NULL;
	pthread_mutex_unlock(&lock);
	if (!on || !p) {
		memset(buf, 0, sizeof *buf * (size_t)n * 2);
		if (p) {
			pthread_mutex_lock(&lock);
			snap_give(p);
			pthread_mutex_unlock(&lock);
		}
		return;
	}
	float pk[2] = {0, 0};
	int done = 0;
	while (done < n) {   /* (a loop's end: read up to it, then on from its start) */
		int k = n - done;
		if (loop && pos + (double)k / MM_RATE > lb) {
			k = (int)((lb - pos) * MM_RATE);
			if (k <= 0) {
				pos = la;
				continue;
			}
		}
		float p2[2];
		mix(mixer, p, pos, buf + done * 2, k, p2);
		pk[0] = p2[0] > pk[0] ? p2[0] : pk[0], pk[1] = p2[1] > pk[1] ? p2[1] : pk[1];
		pos += (double)k / MM_RATE;
		done += k;
	}
	pthread_mutex_lock(&lock);
	snap_give(p);
	if (gen == play_gen)
		mix_pos = pos;
	peaks[0] = pk[0] > peaks[0] ? pk[0] : peaks[0], peaks[1] = pk[1] > peaks[1] ? pk[1] : peaks[1];
	pthread_mutex_unlock(&lock);
}

void play_peaks(float peak[2])
{
	pthread_mutex_lock(&lock);
	peak[0] = peaks[0], peak[1] = peaks[1];
	peaks[0] = peaks[1] = 0;
	pthread_mutex_unlock(&lock);
}

/* ---------- the pictures ---------- */

static void *render_main(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&lock);
	int hw = hw_decode;
	pthread_mutex_unlock(&lock);
	Renderer *r = renderer_new(hw);
	pthread_mutex_lock(&lock);
	while (!quitting) {
		if (want_t < 0 || want_serial == made_serial || want_w <= 0 || want_h <= 0) {
			pthread_cond_wait(&want_cond, &lock);
			continue;
		}
		double t = want_t;
		int w = want_w, h = want_h, serial = want_serial;
		Project *p = snap_take();
		int hw_now = hw_decode;
		pthread_mutex_unlock(&lock);
		if (hw_now != hw) {   /* (the setting changed: the files opened again, decoded the other way) */
			renderer_free(r);
			r = renderer_new(hw = hw_now);
		}
		uint32_t *px = p && r ? malloc(sizeof *px * (size_t)w * (size_t)h) : NULL;
		if (px)
			render_frame(r, p, t, px, w, h);
		pthread_mutex_lock(&lock);
		snap_give(p);
		made_serial = serial;
		if (px) {
			free(made_px);
			made_px = px, made_w = w, made_h = h, made_t = t;
			if (wake[1] >= 0) {
				char c = 1;
				if (write(wake[1], &c, 1) < 0) {
					/* (full: the toolkit's thread is told already) */
				}
			}
		}
	}
	pthread_mutex_unlock(&lock);
	renderer_free(r);
	return NULL;
}

void play_set_hw_decode(int on)
{
	pthread_mutex_lock(&lock);
	hw_decode = on;
	pthread_mutex_unlock(&lock);
}

void preview_request(double t, int w, int h)
{
	pthread_mutex_lock(&lock);
	if (t != want_t || w != want_w || h != want_h) {
		want_t = t, want_w = w, want_h = h;
		want_serial++;
		pthread_cond_signal(&want_cond);
	}
	pthread_mutex_unlock(&lock);
}

const uint32_t *preview_pixels(int *w, int *h, double *t)
{
	pthread_mutex_lock(&lock);
	if (made_px) {   /* (the newest made becomes the one shown: kept until the next call) */
		free(show_px);
		show_px = made_px, show_w = made_w, show_h = made_h, show_t = made_t;
		made_px = NULL;
	}
	pthread_mutex_unlock(&lock);
	if (!show_px)
		return NULL;
	*w = show_w, *h = show_h;
	if (t)
		*t = show_t;
	return show_px;
}

static void woken(void *arg)
{
	(void)arg;
	char buf[64];
	while (read(wake[0], buf, sizeof buf) > 0)
		;
	if (frame_cb)
		frame_cb();
}

/* ---------- the clock ---------- */

double play_time(void)
{
	double t;
	if (out)
		t = play_from + (double)mm_out_played(out) / MM_RATE;
	else
		t = play_from + now_s() - started;
	if (looping && loop_b > loop_a && t >= loop_b)
		t = loop_a + fmod(t - loop_b, loop_b - loop_a);
	return t;
}

static void tick(void *arg)
{
	(void)arg;
	if (!playing)
		return;
	double t = play_time();
	double end = project_length();
	if (!looping && t >= end) {
		play_stop();
		if (pos_cb)
			pos_cb(end);
		return;
	}
	if (pos_cb)
		pos_cb(t);
	ui_timer(TICK_MS, tick, NULL);
}

void play_start(double from, int loop)
{
	play_stop();
	pthread_mutex_lock(&lock);
	looping = loop && P.loop_b > P.loop_a;
	loop_a = P.loop_a, loop_b = P.loop_b;
	if (looping && (from < loop_a || from >= loop_b))
		from = loop_a;
	if (!looping && from >= project_length())
		from = 0;
	play_from = mix_pos = from;
	playing = 1, play_gen++;
	pthread_mutex_unlock(&lock);
	if (out) {
		mm_out_reset(out);
		mm_out_pause(out, 0);
	}
	started = now_s();
	ui_timer(TICK_MS, tick, NULL);
}

void play_stop(void)
{
	if (!playing)
		return;
	pthread_mutex_lock(&lock);
	playing = 0;
	pthread_mutex_unlock(&lock);
	if (out)
		mm_out_pause(out, 1);
	ui_timer_cancel(tick, NULL);
}

int play_running(void) { return playing; }
const char *play_sound_error(void) { return out ? NULL : out_err; }

/* ---------- starting and stopping ---------- */

void play_init(void (*frame_ready)(void), void (*position)(double t))
{
	frame_cb = frame_ready, pos_cb = position;
	if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) == 0)
		ui_watch(wake[0], woken, NULL);
	play_project_changed();
	mixer = mixer_new();
	out = mm_out_open(pull, NULL, out_err, sizeof out_err);   /* (none: played silent, on the computer's clock) */
	if (out)
		mm_out_pause(out, 1);
	else
		fprintf(stderr, "deskpad-moviemaker: %s\n", out_err);
	quitting = 0;
	thr_running = pthread_create(&thr, NULL, render_main, NULL) == 0;
}

void play_free(void)
{
	play_stop();
	if (out)
		mm_out_close(out);
	out = NULL;
	if (thr_running) {
		pthread_mutex_lock(&lock);
		quitting = 1;
		pthread_cond_broadcast(&want_cond);
		pthread_mutex_unlock(&lock);
		pthread_join(thr, NULL);
		thr_running = 0;
	}
	mixer_free(mixer);
	mixer = NULL;
	free(made_px), free(show_px);
	made_px = show_px = NULL;
	project_snapshot_free(snap);
	snap = NULL;
	for (int i = 0; i < 8; i++)
		if (old[i]) {
			project_snapshot_free(old[i]);
			old[i] = NULL;
		}
	if (wake[0] >= 0) {
		ui_unwatch(wake[0]);
		close(wake[0]);
		close(wake[1]);
		wake[0] = wake[1] = -1;
	}
}
