/* What's known of the files, shared by the panels and the timeline: each opened once for its details, its
 * loudness worked out on a thread of its own (the waveforms), and small pictures of it made on another (the
 * timeline's strips, the media panel's cards), newest asked for first, so scrolling shows what's in view. The
 * threads tell the toolkit's thread through a pipe, and changed() is called there. */
#define _GNU_SOURCE
#include "mm.h"

#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define INFO_MAX 512
#define THUMB_MAX 800
#define QUEUE_MAX 64
#define THUMB_OPEN 6

static MediaInfo *infos[INFO_MAX];
static int ninfos;
static void (*changed_cb)(void);
static int wake[2] = {-1, -1};
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t thumb_cond = PTHREAD_COND_INITIALIZER, peak_cond = PTHREAD_COND_INITIALIZER;
static pthread_t thumb_thr, peak_thr;
static int running, quitting;
static volatile int peak_cancel;

typedef struct {
	char *path;
	double t;
	int h;
	MmFrame *f;           /* (NULL while being made, or when it couldn't be) */
	int state;            /* (0 asked, 1 being made, 2 done) */
	unsigned long used;
} Thumb;

static Thumb thumbs[THUMB_MAX];
static unsigned long tick;

static void poke(void)
{
	if (wake[1] >= 0) {
		char c = 1;
		if (write(wake[1], &c, 1) < 0) {
			/* (full: the toolkit's thread is told already) */
		}
	}
}

static void woken(void *arg)
{
	(void)arg;
	char buf[64];
	while (read(wake[0], buf, sizeof buf) > 0)
		;
	if (changed_cb)
		changed_cb();
}

/* ---------- the details ---------- */

MediaInfo *media_info(const char *path)
{
	pthread_mutex_lock(&lock);
	for (int i = 0; i < ninfos; i++)
		if (!strcmp(infos[i]->path, path)) {
			MediaInfo *mi = infos[i];
			pthread_mutex_unlock(&lock);
			return mi;
		}
	pthread_mutex_unlock(&lock);
	MediaInfo *mi = calloc(1, sizeof *mi);
	if (!mi || !(mi->path = strdup(path))) {
		free(mi);
		return NULL;
	}
	MmMedia *m = mm_open(path, 0, &mi->info, mi->err, sizeof mi->err);
	mi->ok = m != NULL;
	mm_close(m);
	pthread_mutex_lock(&lock);
	if (ninfos == INFO_MAX) {   /* (a great many: the oldest forgotten, unless its loudness is being worked out) */
		pthread_mutex_unlock(&lock);
		return mi;   /* (kept by no one: a small leak only past 512 files, rather than freeing what's in use) */
	}
	infos[ninfos++] = mi;
	if (mi->ok && mi->info.has_audio)
		pthread_cond_signal(&peak_cond);
	pthread_mutex_unlock(&lock);
	return mi;
}

/* ---------- the loudness ---------- */

static void *peak_main(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&lock);
	while (!quitting) {
		MediaInfo *todo = NULL;
		for (int i = 0; i < ninfos && !todo; i++)
			if (infos[i]->ok && infos[i]->info.has_audio && !infos[i]->peaks && !infos[i]->peaks_busy)
				todo = infos[i];
		if (!todo) {
			pthread_cond_wait(&peak_cond, &lock);
			continue;
		}
		todo->peaks_busy = 1;
		char *path = strdup(todo->path);
		pthread_mutex_unlock(&lock);
		float *pk = NULL;
		int n = 0;
		char err[256];
		MmInfo info;
		MmMedia *m = path ? mm_open(path, 0, &info, err, sizeof err) : NULL;
		if (m && mm_peaks(m, PEAKS_PER_SEC, &pk, &n, &peak_cancel) < 0)
			pk = NULL, n = 0;
		float top = 0;
		for (int i = 0; i < n; i++)
			top = pk[i] > top ? pk[i] : top;
		mm_close(m);
		free(path);
		pthread_mutex_lock(&lock);
		if (pk) {
			todo->peaks = pk, todo->npeaks = n, todo->peak_max = top;
			poke();
		} else
			todo->peaks = calloc(1, sizeof *todo->peaks), todo->npeaks = 0;   /* (none to be had: not tried again) */
		todo->peaks_busy = 0;
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

/* ---------- the small pictures ---------- */

const MmFrame *cache_thumb(const char *path, double t, int h)
{
	if (!running || h <= 0)
		return NULL;
	t = floor(t * 2) / 2;   /* (half a second apart at most: near enough for a strip) */
	pthread_mutex_lock(&lock);
	Thumb *slot = NULL;
	for (int i = 0; i < THUMB_MAX; i++) {
		Thumb *th = &thumbs[i];
		if (th->path && th->h == h && th->t == t && !strcmp(th->path, path)) {
			th->used = ++tick;
			const MmFrame *f = th->state == 2 ? th->f : NULL;
			pthread_mutex_unlock(&lock);
			return f;
		}
		if (!th->path) {   /* (a free one first; else the least lately used, not one being made) */
			if (!slot || slot->path)
				slot = th;
		} else if (th->state != 1 && (!slot || (slot->path && th->used < slot->used)))
			slot = th;
	}
	if (slot) {   /* (asked for: made soon, the least lately used one given up for it) */
		free(slot->path);
		mm_frame_free(slot->f);
		memset(slot, 0, sizeof *slot);
		if ((slot->path = strdup(path))) {
			slot->t = t, slot->h = h, slot->used = ++tick;
			pthread_cond_signal(&thumb_cond);
		}
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

static void *thumb_main(void *arg)
{
	(void)arg;
	struct {
		char *path;
		MmMedia *m;
		unsigned long used;
	} open[THUMB_OPEN] = {{0}};
	unsigned long otick = 0;
	pthread_mutex_lock(&lock);
	while (!quitting) {
		Thumb *todo = NULL;   /* (the newest asked for first: what's in view now) */
		for (int i = 0; i < THUMB_MAX; i++)
			if (thumbs[i].path && thumbs[i].state == 0 && (!todo || thumbs[i].used > todo->used))
				todo = &thumbs[i];
		if (!todo) {
			pthread_cond_wait(&thumb_cond, &lock);
			continue;
		}
		todo->state = 1;
		char *path = strdup(todo->path);
		double t = todo->t;
		int h = todo->h;
		pthread_mutex_unlock(&lock);
		MmFrame *f = NULL;
		if (path) {
			int k = -1, old = 0;
			for (int i = 0; i < THUMB_OPEN; i++) {
				if (open[i].path && !strcmp(open[i].path, path))
					k = i;
				if (open[i].used < open[old].used)
					old = i;
			}
			if (k < 0) {
				k = old;
				mm_close(open[k].m);
				free(open[k].path);
				char err[256];
				MmInfo info;
				open[k].path = strdup(path);
				open[k].m = mm_open(path, 0, &info, err, sizeof err);
			}
			open[k].used = ++otick;
			if (open[k].m)
				f = mm_frame(open[k].m, t, h * 4, h);
		}
		free(path);
		pthread_mutex_lock(&lock);
		todo->f = f;   /* (the slot isn't reused while being made: state 1) */
		todo->state = 2;
		poke();
	}
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < THUMB_OPEN; i++) {
		mm_close(open[i].m);
		free(open[i].path);
	}
	return NULL;
}

/* ---------- starting and stopping ---------- */

void cache_init(void (*changed)(void))
{
	changed_cb = changed;
	if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) < 0)
		wake[0] = wake[1] = -1;
	else
		ui_watch(wake[0], woken, NULL);
	quitting = 0;
	if (pthread_create(&thumb_thr, NULL, thumb_main, NULL) == 0) {
		if (pthread_create(&peak_thr, NULL, peak_main, NULL) == 0)
			running = 1;
		else {
			pthread_mutex_lock(&lock);
			quitting = 1;
			pthread_cond_broadcast(&thumb_cond);
			pthread_mutex_unlock(&lock);
			pthread_join(thumb_thr, NULL);
		}
	}
}

void cache_free(void)
{
	if (running) {
		pthread_mutex_lock(&lock);
		quitting = 1;
		peak_cancel = 1;
		pthread_cond_broadcast(&thumb_cond);
		pthread_cond_broadcast(&peak_cond);
		pthread_mutex_unlock(&lock);
		pthread_join(thumb_thr, NULL);
		pthread_join(peak_thr, NULL);
		running = 0;
	}
	for (int i = 0; i < THUMB_MAX; i++) {
		free(thumbs[i].path);
		mm_frame_free(thumbs[i].f);
		memset(&thumbs[i], 0, sizeof thumbs[i]);
	}
	for (int i = 0; i < ninfos; i++) {
		free(infos[i]->path);
		free(infos[i]->peaks);
		free(infos[i]);
	}
	ninfos = 0;
	if (wake[0] >= 0) {
		ui_unwatch(wake[0]);
		close(wake[0]);
		close(wake[1]);
		wake[0] = wake[1] = -1;
	}
}
