/* What's known of the files, shared by the panels and the timeline: each opened once for its details, its
 * loudness worked out on a thread of its own (the waveforms), and small pictures of it made on another (the
 * timeline's strips, the media panel's cards), newest asked for first, so scrolling shows what's in view. Both are
 * found by a hash of the path: the timeline asks for every event's at each redraw. The threads tell the toolkit's
 * thread through a pipe, and changed() is called there. */
#define _GNU_SOURCE
#include "mm.h"
#include "util.h"

#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define THUMB_MAX 800    /* (pictures kept: past these, the ones not wanted lately are given up for new ones...) */
#define THUMB_MOST 8192  /* (...and more only while they're all in view, up to these) */
#define THUMB_OPEN 6
#define BUCKETS 1024

typedef struct Info {
	MediaInfo mi;         /* (what media_info gives: it stays where it is) */
	struct Info *next;    /* (its bucket's) */
} Info;

static Info **infos, *info_of[BUCKETS];   /* (in the order they came; by their paths) */
static int ninfos;
static void (*changed_cb)(void);
static int wake[2] = {-1, -1};
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t thumb_cond = PTHREAD_COND_INITIALIZER, peak_cond = PTHREAD_COND_INITIALIZER;
static pthread_t thumb_thr, peak_thr;
static int running, quitting;
static volatile int peak_cancel;

typedef struct Thumb {
	char *path;
	double t;
	int h;
	MmFrame *f;           /* (NULL while being made, or when it couldn't be) */
	int state;            /* (0 asked, 1 being made, 2 done) */
	unsigned long used;
	long long at;         /* (when that was, ms) */
	struct Thumb *next;
} Thumb;

static Thumb **thumbs, *thumb_of[BUCKETS];
static int nthumbs;
static unsigned long tick;

static unsigned bucket(const char *path)
{
	unsigned h = 2166136261u;
	for (; *path; path++)
		h = (h ^ (unsigned char)*path) * 16777619u;
	return (h ^ h >> 16) % BUCKETS;
}

static void poke(void)
{
	if (wake[1] >= 0) {
		char c = 1;
		if (write(wake[1], &c, 1) < 0) {
			/* (full: the toolkit's thread is told already) */
		}
	}
}

static int told;   /* (changed() is on its way) */

static void tell(void *arg)
{
	(void)arg;
	told = 0;
	if (changed_cb)
		changed_cb();
}

static void woken(void *arg)
{
	(void)arg;
	char buf[64];
	while (read(wake[0], buf, sizeof buf) > 0)
		;
	if (!told)   /* (once for all that come in within a moment: a project's opening brings hundreds) */
		told = 1, ui_timer(50, tell, NULL);
}

/* ---------- the details ---------- */

MediaInfo *media_info(const char *path)
{
	unsigned b = bucket(path);
	for (Info *in = info_of[b]; in; in = in->next)   /* (only this thread adds to them) */
		if (!strcmp(in->mi.path, path))
			return &in->mi;
	Info *in = calloc(1, sizeof *in);
	if (!in || !(in->mi.path = strdup(path))) {
		free(in);
		return NULL;
	}
	MediaInfo *mi = &in->mi;
	MmMedia *m = mm_open(path, 0, &mi->info, mi->err, sizeof mi->err);
	mi->ok = m != NULL;
	mm_close(m);
	pthread_mutex_lock(&lock);
	Info **more = realloc(infos, sizeof *more * (size_t)(ninfos + 1));
	if (!more) {
		pthread_mutex_unlock(&lock);
		free(mi->path);
		free(in);
		return NULL;
	}
	infos = more;
	infos[ninfos++] = in;
	in->next = info_of[b], info_of[b] = in;
	if (mi->ok && mi->info.has_audio)
		pthread_cond_signal(&peak_cond);
	pthread_mutex_unlock(&lock);
	return mi;
}

/* ---------- the loudness ---------- */

static void *peak_main(void *arg)
{
	(void)arg;
	int next = 0;   /* (the first not looked at yet) */
	pthread_mutex_lock(&lock);
	while (!quitting) {
		if (next == ninfos) {
			pthread_cond_wait(&peak_cond, &lock);
			continue;
		}
		MediaInfo *todo = &infos[next++]->mi;
		if (!todo->ok || !todo->info.has_audio)
			continue;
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
		}
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

/* ---------- the small pictures ---------- */

/* (under the lock) a place for one more, emptied: a new one while there's room, else the least lately used one's, if
   it's been out of view a while (ten seconds, two for one not made yet). They're all in view: a new one, not one of
   those, or each would push another out at every redraw, for ever. NULL: no more */
static Thumb *thumb_slot(long long now)
{
	Thumb *slot = NULL;
	for (int i = 0; nthumbs >= THUMB_MAX && i < nthumbs; i++) {
		Thumb *th = thumbs[i];
		if (th->state != 1 && now - th->at > (th->state ? 10000 : 2000) && (!slot || th->used < slot->used))
			slot = th;
	}
	if (slot) {
		Thumb **p = &thumb_of[bucket(slot->path)];
		while (*p != slot)
			p = &(*p)->next;
		*p = slot->next;
		free(slot->path);
		mm_frame_free(slot->f);
		memset(slot, 0, sizeof *slot);
		return slot;
	}
	if (nthumbs == THUMB_MOST)
		return NULL;
	if (nthumbs % 256 == 0) {
		Thumb **more = realloc(thumbs, sizeof *more * (size_t)(nthumbs + 256));
		if (!more)
			return NULL;
		thumbs = more;
	}
	if ((slot = calloc(1, sizeof *slot)))
		thumbs[nthumbs++] = slot;
	return slot;
}

const MmFrame *cache_thumb(const char *path, double t, int h)
{
	if (!running || h <= 0)
		return NULL;
	t = floor(t * 2) / 2;   /* (half a second apart at most: near enough for a strip) */
	unsigned b = bucket(path);
	long long now = now_ms();
	pthread_mutex_lock(&lock);
	for (Thumb *th = thumb_of[b]; th; th = th->next)
		if (th->h == h && th->t == t && !strcmp(th->path, path)) {
			th->used = ++tick, th->at = now;
			const MmFrame *f = th->state == 2 ? th->f : NULL;
			pthread_mutex_unlock(&lock);
			return f;
		}
	char *copy = strdup(path);
	Thumb *slot = copy ? thumb_slot(now) : NULL;
	if (slot) {   /* (asked for: made soon) */
		slot->path = copy, slot->t = t, slot->h = h, slot->used = ++tick, slot->at = now;
		slot->next = thumb_of[b], thumb_of[b] = slot;
		pthread_cond_signal(&thumb_cond);
	} else
		free(copy);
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
		for (int i = 0; i < nthumbs; i++)
			if (thumbs[i]->state == 0 && (!todo || thumbs[i]->used > todo->used))
				todo = thumbs[i];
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
	for (int i = 0; i < nthumbs; i++) {
		free(thumbs[i]->path);
		mm_frame_free(thumbs[i]->f);
		free(thumbs[i]);
	}
	for (int i = 0; i < ninfos; i++) {
		free(infos[i]->mi.path);
		free(infos[i]->mi.peaks);
		free(infos[i]);
	}
	free(thumbs), free(infos);
	thumbs = NULL, infos = NULL, nthumbs = ninfos = 0;
	memset(thumb_of, 0, sizeof thumb_of), memset(info_of, 0, sizeof info_of);
	ui_timer_cancel(tell, NULL);
	told = 0;
	if (wake[0] >= 0) {
		ui_unwatch(wake[0]);
		close(wake[0]);
		close(wake[1]);
		wake[0] = wake[1] = -1;
	}
}
