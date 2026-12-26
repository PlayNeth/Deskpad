/* The project's sound at a moment: each audio track's events read, faded, crossfaded where two overlap (equal
 * power: no dip in the middle), then the track's volume and pan, mute and solo, all added together. The files
 * are kept open between calls, one for each place being read, so playing on reads on without seeking. */
#define _GNU_SOURCE
#include "mm.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define OPEN_MAX 32
#define CHUNK 4096   /* (frames mixed at a time) */

typedef struct {
	char *path;
	MmMedia *m;
	MmInfo info;
	double next;          /* (where the last read ended, in the file) */
	unsigned long used;
	int busy;             /* (read already in this call) */
} Open;

struct Mixer {
	Open open[OPEN_MAX];
	unsigned long tick;
	char *lost;           /* (mixer_lost) */
	float buf[CHUNK * 2];
};

Mixer *mixer_new(void) { return calloc(1, sizeof(Mixer)); }

void mixer_free(Mixer *m)
{
	if (!m)
		return;
	for (int i = 0; i < OPEN_MAX; i++)
		if (m->open[i].path) {
			mm_close(m->open[i].m);
			free(m->open[i].path);
		}
	free(m->lost);
	free(m);
}

const char *mixer_lost(const Mixer *m) { return m->lost; }

/* a file open for reading at pos: one that ended just there if there is one (no seek), else any not busy */
static Open *get(Mixer *mx, const char *path, double pos)
{
	Open *best = NULL, *free_slot = NULL, *oldest = NULL;
	for (int i = 0; i < OPEN_MAX; i++) {
		Open *o = &mx->open[i];
		if (!o->path) {
			if (!free_slot)
				free_slot = o;
			continue;
		}
		if (!o->busy && (!oldest || o->used < oldest->used))
			oldest = o;
		if (o->busy || strcmp(o->path, path))
			continue;
		if (fabs(o->next - pos) < 1.0 / MM_RATE) {
			best = o;
			break;
		}
		if (!best)
			best = o;
	}
	if (!best) {
		best = free_slot ? free_slot : oldest;
		if (!best)
			return NULL;
		if (best->path) {
			mm_close(best->m);
			free(best->path);
			memset(best, 0, sizeof *best);
		}
		char err[256];
		if (!(best->path = strdup(path)))
			return NULL;
		best->m = mm_open(path, 0, &best->info, err, sizeof err);
	}
	best->used = ++mx->tick;
	best->busy = 1;
	if (!best->m && !mx->lost)
		mx->lost = strdup(path);
	return best->m && best->info.has_audio ? best : NULL;
}

/* an event's gain at a moment from its level and fades (an overlap's crossfade is the caller's) */
static double ev_gain(const Event *e, double t)
{
	double g = e->level, in = t - e->start, out = e->start + e->length - t;
	if (e->fade_in > 0 && in < e->fade_in)
		g *= sin(in / e->fade_in * M_PI / 2);
	if (e->fade_out > 0 && out < e->fade_out)
		g *= sin(out / e->fade_out * M_PI / 2);
	return g < 0 ? 0 : g;
}

static void mix_chunk(Mixer *mx, const Project *p, double t, float *out, int n)
{
	memset(out, 0, sizeof *out * (size_t)n * 2);
	for (int i = 0; i < OPEN_MAX; i++)
		mx->open[i].busy = 0;
	int any_solo = 0;
	for (int i = 0; i < p->ntr; i++)
		any_solo |= p->tr[i].kind == TR_AUDIO && p->tr[i].solo;
	double t1 = t + (double)n / MM_RATE;
	for (int i = 0; i < p->ntr; i++) {
		const Track *tr = &p->tr[i];
		if (tr->kind != TR_AUDIO || tr->mute || (any_solo && !tr->solo) || tr->level <= 0)
			continue;
		double lg = tr->level * (tr->pan > 0 ? 1 - tr->pan : 1), rg = tr->level * (tr->pan < 0 ? 1 + tr->pan : 1);
		for (int k = 0; k < tr->nev; k++) {
			const Event *e = &tr->ev[k];
			double e0 = e->start, e1 = e->start + e->length;
			if (e1 <= t || e0 >= t1 || e->kind != EV_MEDIA || !e->path)
				continue;
			/* (the part of the chunk it covers) */
			int s0 = e0 > t ? (int)lround((e0 - t) * MM_RATE) : 0, s1 = e1 < t1 ? (int)lround((e1 - t) * MM_RATE) : n;
			s0 = s0 < 0 ? 0 : s0 > n ? n : s0, s1 = s1 < s0 ? s0 : s1 > n ? n : s1;
			if (s1 <= s0)
				continue;
			double pos = e->offset + (t + (double)s0 / MM_RATE - e->start);
			Open *o = get(mx, e->path, pos);
			if (!o)
				continue;
			int m = s1 - s0, bad = mm_audio(o->m, pos, mx->buf, m) < 0;
			if (mm_broken(o->m) && !mx->lost)
				mx->lost = strdup(e->path);
			if (bad)
				continue;
			o->next = pos + (double)m / MM_RATE;
			/* (overlaps with the events before and after it on this track: crossfaded across them) */
			const Event *prev = k > 0 && tr->ev[k - 1].start + tr->ev[k - 1].length > e0 ? &tr->ev[k - 1] : NULL;
			const Event *next = k + 1 < tr->nev && tr->ev[k + 1].start < e1 ? &tr->ev[k + 1] : NULL;
			for (int s = 0; s < m; s++) {
				double ts = t + (double)(s0 + s) / MM_RATE, g = ev_gain(e, ts);
				if (prev) {   /* (coming in over the one before) */
					double o1 = prev->start + prev->length < e1 ? prev->start + prev->length : e1;
					if (ts < o1)
						g = e->level * sin((ts - e0) / (o1 - e0) * M_PI / 2);
				}
				if (next && ts >= next->start) {   /* (going out under the one after) */
					double o1 = e1 < next->start + next->length ? e1 : next->start + next->length;
					if (ts < o1)   /* (one over the middle of this: as it was once it's gone by) */
						g = e->level * cos((ts - next->start) / (o1 - next->start) * M_PI / 2);
				}
				if (e->n_env)   /* (its volume envelope, on top of the rest) */
					g *= env_value(e, ts - e0);
				out[(s0 + s) * 2] += (float)(mx->buf[s * 2] * g * lg);
				out[(s0 + s) * 2 + 1] += (float)(mx->buf[s * 2 + 1] * g * rg);
			}
		}
	}
}

void mix(Mixer *mx, const Project *p, double t, float *out, int n, float peak[2])
{
	float pl = 0, pr = 0;
	for (int done = 0; done < n;) {
		int k = n - done > CHUNK ? CHUNK : n - done;
		mix_chunk(mx, p, t + (double)done / MM_RATE, out + done * 2, k);
		done += k;
	}
	for (int i = 0; i < n; i++) {
		float l = fabsf(out[i * 2]), r = fabsf(out[i * 2 + 1]);
		pl = l > pl ? l : pl, pr = r > pr ? r : pr;
	}
	if (peak)
		peak[0] = pl, peak[1] = pr;
}
