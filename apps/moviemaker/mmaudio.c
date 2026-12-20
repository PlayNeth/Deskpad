/* Movie Maker's sound played (mmio.h): a PulseAudio stream (the simple API) fed by a thread of its own, 10 ms at a
 * time from the editor's pull. Every call to PulseAudio is made on that thread; pausing and jumping are asked of
 * it and done between two writes. What's been heard is what's been written less PulseAudio's latency, measured
 * after each write and carried on by the clock between them (never past what was written, never backwards). */
#define _GNU_SOURCE
#include "mmio.h"
#include "i18n.h"

#include <pulse/error.h>
#include <pulse/simple.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHUNK (MM_RATE / 100)   /* frames pulled and written at a time: 10 ms (pauses and jumps are noticed between) */
#define TARGET_MS 50            /* PulseAudio's buffer: short, so a jump is heard soon */

struct MmOut {
	pa_simple *pa;          /* (NULL once PulseAudio has gone: the clock is the wall's from then) */
	void (*pull)(float *out, int n, void *arg);
	void *arg;
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	int quit, paused, flush, gen;
	int64_t written;        /* (frames written since the last reset, less any dropped) */
	int64_t heard;          /* (at the last measure: written less the latency) */
	double heard_at;        /* (when that was, monotonic seconds) */
	int64_t last;           /* (the last answer: never goes back) */
	int running;            /* (sound is going out: the clock carries on between measures) */
};

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* (under the lock) what's been heard by now: the last measure, carried on by the clock for at most two writes'
   worth, and never more than has been written */
static int64_t heard_now(MmOut *o)
{
	int64_t h = o->heard;
	if (o->running) {
		double more = (now_s() - o->heard_at) * MM_RATE;
		if (more > 2 * CHUNK)
			more = 2 * CHUNK;
		if (more > 0)
			h += (int64_t)more;
	}
	if (h > o->written)
		h = o->written;
	return h < 0 ? 0 : h;
}

static void measure(MmOut *o, pa_usec_t lat)
{
	o->heard = o->written - (int64_t)((double)lat * MM_RATE / 1e6);
	if (o->heard < 0)
		o->heard = 0;
	o->heard_at = now_s();
}

static void *out_thread(void *arg)
{
	MmOut *o = arg;
	float *buf = malloc(CHUNK * MM_CHANNELS * sizeof *buf);
	int err;
	pthread_mutex_lock(&o->lock);
	while (buf && !o->quit) {
		if (o->flush || o->paused) {
			if (o->flush || o->running) {   /* (what was queued dropped: what's been heard, as mm_out_pause left it, is all
			                                   that counts) */
				if (!o->flush)
					o->written = o->heard;
				o->flush = 0;
				o->running = 0;
				pa_simple *pa = o->pa;
				pthread_mutex_unlock(&o->lock);
				if (pa)
					pa_simple_flush(pa, &err);
				pthread_mutex_lock(&o->lock);
				continue;
			}
			pthread_cond_wait(&o->cond, &o->lock);
			continue;
		}
		int gen = o->gen;
		pa_simple *pa = o->pa;
		pthread_mutex_unlock(&o->lock);
		o->pull(buf, CHUNK, o->arg);
		pa_usec_t lat = 0;
		if (pa) {
			if (pa_simple_write(pa, buf, sizeof(float) * CHUNK * MM_CHANNELS, &err) < 0) {
				pa_simple_free(pa);   /* (PulseAudio gone: carried on by the wall's clock) */
				pa = NULL;
			} else {
				pa_usec_t l = pa_simple_get_latency(pa, &err);
				lat = l == (pa_usec_t)-1 ? 0 : l;
			}
		}
		if (!pa) {
			struct timespec ts = {0, 1000000000L / (MM_RATE / CHUNK)};
			nanosleep(&ts, NULL);
		}
		pthread_mutex_lock(&o->lock);
		o->pa = pa;
		if (gen == o->gen && !o->flush && !o->paused) {   /* (a jump or a pause while it was being written: it's dropped) */
			o->written += CHUNK;
			measure(o, lat);
			o->running = 1;
		}
	}
	pthread_mutex_unlock(&o->lock);
	free(buf);
	return NULL;
}

MmOut *mm_out_open(void (*pull)(float *out, int n, void *arg), void *arg, char *err, size_t errn)
{
	MmOut *o = calloc(1, sizeof *o);
	if (!o) {
		snprintf(err, errn, "%s", _("There isn't enough memory."));
		return NULL;
	}
	o->pull = pull;
	o->arg = arg;
	pa_sample_spec ss = {.format = PA_SAMPLE_FLOAT32LE, .rate = MM_RATE, .channels = MM_CHANNELS};
	pa_buffer_attr attr = {.maxlength = (uint32_t)-1, .tlength = MM_RATE * MM_CHANNELS * 4 / 1000 * TARGET_MS,
	                       .prebuf = (uint32_t)-1, .minreq = (uint32_t)-1, .fragsize = (uint32_t)-1};
	int e;
	o->pa = pa_simple_new(NULL, "Deskpad Movie Maker", PA_STREAM_PLAYBACK, NULL, "Movie", &ss, NULL, &attr, &e);
	if (!o->pa) {   /* (PulseAudio's own words after ours: what to look into) */
		snprintf(err, errn, "%s (%s)", _("The sound can't be played."), pa_strerror(e));
		free(o);
		return NULL;
	}
	pthread_mutex_init(&o->lock, NULL);
	pthread_cond_init(&o->cond, NULL);
	if (pthread_create(&o->thread, NULL, out_thread, o) != 0) {
		snprintf(err, errn, "%s", _("There isn't enough memory."));
		pa_simple_free(o->pa);
		pthread_mutex_destroy(&o->lock);
		pthread_cond_destroy(&o->cond);
		free(o);
		return NULL;
	}
	return o;
}

void mm_out_close(MmOut *o)
{
	if (!o)
		return;
	pthread_mutex_lock(&o->lock);
	o->quit = 1;
	pthread_cond_broadcast(&o->cond);
	pthread_mutex_unlock(&o->lock);
	pthread_join(o->thread, NULL);
	if (o->pa)
		pa_simple_free(o->pa);
	pthread_mutex_destroy(&o->lock);
	pthread_cond_destroy(&o->cond);
	free(o);
}

void mm_out_pause(MmOut *o, int paused)
{
	if (!o)
		return;
	pthread_mutex_lock(&o->lock);
	if (paused && !o->paused) {   /* (the count stops where the sound did) */
		o->heard = heard_now(o);
		o->heard_at = now_s();
		if (o->heard > o->last)
			o->last = o->heard;
	}
	o->paused = paused != 0;
	pthread_cond_broadcast(&o->cond);
	pthread_mutex_unlock(&o->lock);
}

int64_t mm_out_played(MmOut *o)
{
	if (!o)
		return 0;
	pthread_mutex_lock(&o->lock);
	int64_t h = o->paused ? o->heard : heard_now(o);
	if (h < o->last)
		h = o->last;
	o->last = h;
	pthread_mutex_unlock(&o->lock);
	return h;
}

void mm_out_reset(MmOut *o)
{
	if (!o)
		return;
	pthread_mutex_lock(&o->lock);
	o->gen++;
	o->flush = 1;
	o->written = o->heard = o->last = 0;
	o->heard_at = now_s();
	o->running = 0;
	pthread_cond_broadcast(&o->cond);
	pthread_mutex_unlock(&o->lock);
}
