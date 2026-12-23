/* The thread that makes pages' pictures and finds their words, so the window never waits for a slow page (source.h). */
#define _GNU_SOURCE
#include "source.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t more = PTHREAD_COND_INITIALIZER, idle = PTHREAD_COND_INITIALIZER;
static pthread_t thread;
static Work *todo, *ready, **ready_end = &ready;
static const Source *src;
static int busy, stop, on, gen, held, pipe_[2] = {-1, -1};
static void (*done_)(Work *w);

void pagetext_free(PageText *t)
{
	if (t)
		free(t->t), free(t->g), free(t);
}

static void work_free(Work *w) { free(w->px), free(w->data), pagetext_free(w->text), free(w); }

void tinted(uint32_t *px, size_t n, int mode)
{
	static const int lo[3][3] = {{0}, {0x1c, 0x1c, 0x1e}, {0x43, 0x33, 0x22}}, hi[3][3] = {{0}, {0xd8, 0xd8, 0xd4}, {0xfb, 0xf1, 0xdc}};
	if (mode == LIGHT)
		return;
	uint8_t m[3][256];
	for (int c = 0; c < 3; c++)
		for (int v = 0; v < 256; v++)
			m[c][v] = (uint8_t)(lo[mode][c] + v * (hi[mode][c] - lo[mode][c]) / 255);
	uint32_t was = 0, is = 0;
	int have = 0;
	for (size_t i = 0; i < n; i++) {
		if (have && px[i] == was) {   /* (most of a page is one colour) */
			px[i] = is;
			continue;
		}
		int r = px[i] >> 16 & 255, g = px[i] >> 8 & 255, b = px[i] & 255;
		was = px[i];
		if (mode == DARK) {   /* (light for dark, each colour still itself) */
			int a = r > g ? r : g, z = r < g ? r : g, k;
			a = a > b ? a : b, z = z < b ? z : b, k = 255 - a - z;
			r += k, g += k, b += k;
		}
		is = 0xff000000u | (uint32_t)m[0][r] << 16 | (uint32_t)m[1][g] << 8 | m[2][b], have = 1;
		px[i] = is;
	}
}

static uint32_t *turned(const uint32_t *p, int w, int h, int turn)   /* (w, h: before) */
{
	uint32_t *q = malloc((size_t)w * (size_t)h * 4 + 4);
	if (!q)
		return NULL;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			size_t to = turn == 1 ? (size_t)x * (size_t)h + (size_t)(h - 1 - y) : turn == 2 ? (size_t)(h - 1 - y) * (size_t)w + (size_t)(w - 1 - x) : (size_t)(w - 1 - x) * (size_t)h + (size_t)y;
			q[to] = p[(size_t)y * (size_t)w + (size_t)x];
		}
	return q;
}

static void one(Work *w, const Source *s)
{
	if (w->what == JOB_LOAD) {
		uint8_t *d = w->data;
		w->data = NULL;
		pop_load(d, w->n, w->password);
	} else if (w->what == JOB_TEXT)
		w->text = s->text ? s->text(w->page) : NULL;
	else if (w->w > 0 && w->h > 0) {
		if (w->turn) {   /* (which part of the page, before it's turned) */
			int W = w->fw, H = w->fh, x, y, a = w->turn & 1 ? w->h : w->w, b = w->turn & 1 ? w->w : w->h;
			x = w->turn == 1 ? w->y : w->turn == 2 ? W - w->x - w->w : W - w->y - w->h;
			y = w->turn == 1 ? H - w->x - w->w : w->turn == 2 ? H - w->y - w->h : w->x;
			uint32_t *p = s->render(w->page, w->scale, x, y, a, b);
			w->px = p ? turned(p, a, b, w->turn) : NULL;
			free(p);
		} else
			w->px = s->render(w->page, w->scale, w->x, w->y, w->w, w->h);
		if (w->px)
			tinted(w->px, (size_t)w->w * (size_t)w->h, w->mode);
	}
}

static void *run(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&lock);
	while (!stop) {
		Work **best = NULL;
		for (Work **p = &todo; *p; p = &(*p)->next)   /* (a new document first; then by rank, the last asked for before the others) */
			if (!best || (*p)->rank <= (*best)->rank)
				best = p;
		if (!best || held) {
			pthread_cond_wait(&more, &lock);
			continue;
		}
		Work *w = *best;
		const Source *s = src;
		*best = w->next, w->next = NULL, busy = 1;
		pthread_mutex_unlock(&lock);
		if (s)
			one(w, s);
		pthread_mutex_lock(&lock);
		busy = 0;
		if (w->gen == gen && !stop) {
			*ready_end = w, ready_end = &w->next;
			while (write(pipe_[1], "", 1) < 0 && errno == EINTR)
				;
		} else
			work_free(w);
		pthread_cond_broadcast(&idle);
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

static void told(void *arg)
{
	char t[256];
	(void)arg;
	while (read(pipe_[0], t, sizeof t) > 0)
		;
	for (;;) {
		pthread_mutex_lock(&lock);
		Work *w = ready;
		if (w && !(ready = w->next))
			ready_end = &ready;
		pthread_mutex_unlock(&lock);
		if (!w)
			return;
		if (w->gen == gen)
			done_(w);
		work_free(w);
	}
}

void work_start(void (*done)(Work *w))
{
	done_ = done;
	if (pipe2(pipe_, O_CLOEXEC | O_NONBLOCK) != 0)
		return;
	ui_watch(pipe_[0], told, NULL);
	on = pthread_create(&thread, NULL, run, NULL) == 0;
}

static void emptied(void)
{
	while (todo) {
		Work *w = todo;
		todo = w->next, work_free(w);
	}
}

void work_source(const Source *s)
{
	pthread_mutex_lock(&lock);
	emptied();
	gen++;
	while (busy)
		pthread_cond_wait(&idle, &lock);
	src = s;
	pthread_mutex_unlock(&lock);
}

void work_hold(int hold)
{
	pthread_mutex_lock(&lock);
	if (hold)
		for (;;) {   /* (a document that's waiting to be read first) */
			int load = 0;
			for (const Work *w = todo; w; w = w->next)
				load |= w->what == JOB_LOAD;
			if (!busy && (!load || !on))
				break;
			pthread_cond_wait(&idle, &lock);
		}
	held = hold;
	pthread_cond_signal(&more);
	pthread_mutex_unlock(&lock);
}

void work_ask(Work w)
{
	Work *p = malloc(sizeof *p);
	if (!p)
		abort();
	*p = w;
	pthread_mutex_lock(&lock);
	p->gen = gen;
	Work **e = &todo;
	while (*e)
		e = &(*e)->next;
	p->next = NULL, *e = p;
	pthread_cond_signal(&more);
	pthread_mutex_unlock(&lock);
}

void work_drop(int what, int tag)
{
	pthread_mutex_lock(&lock);
	for (Work **p = &todo; *p;) {
		Work *w = *p;
		if (w->what == what && w->tag == tag)
			*p = w->next, work_free(w);
		else
			p = &w->next;
	}
	pthread_mutex_unlock(&lock);
}

void work_stop(void)
{
	pthread_mutex_lock(&lock);
	stop = 1, emptied();
	pthread_cond_signal(&more);
	pthread_mutex_unlock(&lock);
	if (on)
		pthread_join(thread, NULL);
	on = 0;
	while (ready) {
		Work *w = ready;
		ready = w->next, work_free(w);
	}
}
