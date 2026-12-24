/* What's been changed, on the record (text.h): letters put in or taken out, each still there with who did it and when, till that's
 * accepted or rejected. A run's is in its look, a paragraph's end's in the paragraph. */
#include "text.h"

#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n)))
		abort();
	return p;
}

uint16_t doc_rev(Doc *d, int gone, const char *who, const char *when)
{
	Revision r = {.gone = gone != 0};
	size_t n = strnlen(who ? who : "", sizeof r.who - 1);
	while (who && who[n] && n && ((unsigned char)who[n] & 0xc0) == 0x80)   /* (no character cut) */
		n--;
	memcpy(r.who, who ? who : "", n), snprintf(r.when, sizeof r.when, "%.19s", when ? when : "");
	int hue = -1, next = 0;   /* (someone new: another colour) */
	for (int i = d->nrev - 1; i >= 0; i--) {
		const Revision *q = &d->rev[i];
		next = q->hue >= next ? q->hue + 1 : next;
		if (strcmp(q->who, r.who))
			continue;
		if (q->gone == r.gone && !strcmp(q->when, r.when))
			return (uint16_t)(i + 1);
		hue = q->hue;
	}
	r.hue = hue < 0 ? next : hue;
	if (d->nrev == 65534)
		return 0;
	d->rev = grown(d->rev, (size_t)(d->nrev + 1) * sizeof *d->rev);
	d->rev[d->nrev] = r;
	return (uint16_t)++d->nrev;
}

uint16_t look_rev(Doc *d, uint16_t look, uint16_t rev)
{
	if (rev && cells_of(d, d->look[look].drawn))   /* (a table in a cell isn't on the record, only what's in it: as with any table) */
		rev = 0;
	if (d->look[look].rev == rev)
		return look;
	Look l = d->look[look];
	l.rev = rev;
	return doc_look(d, &l);
}

const char *rev_me(void)
{
	static char me[64];
	const struct passwd *u = *me ? NULL : getpwuid(getuid());
	if (u) {
		const char *full = u->pw_gecos && *u->pw_gecos && *u->pw_gecos != ',' ? u->pw_gecos : u->pw_name;
		snprintf(me, sizeof me, "%.*s", (int)strcspn(full, ","), full);
	}
	return *me ? me : "?";
}

uint16_t rev_now(Doc *d, int gone)
{
	char t[24];
	time_t now = time(NULL);
	struct tm m;
	if (!d->tracking)
		return 0;
	strftime(t, sizeof t, "%Y-%m-%dT%H:%M:00", localtime_r(&now, &m));
	return doc_rev(d, gone, rev_me(), t);
}

static int mine(const Doc *d, uint16_t rev) { return rev && !d->rev[rev - 1].gone && !strcmp(d->rev[rev - 1].who, rev_me()); }
int rev_gone(const Doc *d, uint16_t rev) { return rev && d->rev[rev - 1].gone; }
static int goes_on(const Doc *d, const Para *a, const Para *b)   /* (b can be joined to a: they're in one cell, and neither's a table in it) */
{
	return a->table == b->table && (!a->table || (a->row == b->row && a->col == b->col)) && !para_cells(d, a) && !para_cells(d, b);
}

static void joined(Para *to, Para *p)   /* (p's text after its own; one with nothing in it is what p is) */
{
	if (!to->n)
		to->set = p->set, to->look = p->look;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end)
		para_add(to, p->t + a, p->run[r].end - a, p->run[r].look);
	to->rev = p->rev;
	para_free(p);
}

Pos rev_delete(Doc *d, int text, Pos a, Pos b)
{
	const uint16_t del = rev_now(d, 1);
	Text *t = &d->text[text];
	Para *in = grown(NULL, (size_t)(b.p - a.p + 1) * sizeof *in);
	Pos end = a;
	int m = 0, join = 0;
	for (int i = a.p; i <= b.p; i++) {
		Para p = para_copy(&t->p[i]);
		int at = i == a.p ? a.at : 0, to = i == b.p ? b.at : p.n;
		while (at < to) {
			int r = 0;
			while (p.run[r].end <= at)
				r++;
			int z = p.run[r].end < to ? p.run[r].end : to;
			const uint16_t k = p.run[r].look, was = d->look[k].rev;
			if (mine(d, was)) {   /* (what we put in ourselves is just gone) */
				para_cut(&p, at, z), to -= z - at;
				continue;
			}
			if (cells_of(d, d->look[k].drawn)) {   /* (all that's in it) */
				const int in = d->drawn[d->look[k].drawn - 1]->text, n = d->text[in].n;
				(void)rev_delete(d, in, (Pos){0, 0}, (Pos){n - 1, d->text[in].p[n - 1].n});
			} else if (!rev_gone(d, was))
				para_look(&p, at, z, look_rev(d, k, del));
			at = z;
		}
		if (join) {
			at += in[m - 1].n;
			joined(&in[m - 1], &p);
		} else
			in[m++] = p;
		end = (Pos){a.p + m - 1, at}, join = 0;
		if (i < b.p && goes_on(d, &t->p[i], &t->p[i + 1])) {
			join = mine(d, in[m - 1].rev);
			if (!join && !rev_gone(d, in[m - 1].rev))
				in[m - 1].rev = del;
		}
	}
	edit_swap(d, text, a.p, b.p - a.p + 1, in, m);
	free(in);
	return end;
}

/* the piece that begins at a place, all of one record: a run's rest, or a paragraph's end. Where it ends; its record in rev. 0: the text's over */
static int piece(const Doc *d, const Text *t, Pos at, Pos *to, uint16_t *rev)
{
	const Para *p = &t->p[at.p];
	if (at.at < p->n) {
		int r = 0;
		while (p->run[r].end <= at.at)
			r++;
		*rev = d->look[p->run[r].look].rev, *to = (Pos){at.p, p->run[r].end};
		return 1;
	}
	*rev = p->rev, *to = (Pos){at.p + 1, 0};
	return at.p + 1 < t->n;
}

static int alike(const Doc *d, uint16_t a, uint16_t b) { return a && b && d->rev[a - 1].gone == d->rev[b - 1].gone && !strcmp(d->rev[a - 1].who, d->rev[b - 1].who); }

int rev_find(const Doc *d, int text, Pos at, int by, Pos *a, Pos *b)
{
	const Text *t = &d->text[text];
	uint16_t now = 0, rev;
	Pos from = {0, 0};
	int found = 0, more;
	for (Pos p = {0, 0}, to, was = p; ; was = p = to) {
		more = piece(d, t, p, &to, &rev);
		if (now && (!more || !alike(d, now, rev))) {   /* (one ends here) */
			if (by < 0 ? pos_cmp(from, at) < 0 : by ? pos_cmp(was, at) > 0 : pos_cmp(from, at) <= 0 && pos_cmp(was, at) >= 0) {
				*a = from, *b = was, found = 1;
				if (by >= 0)
					return 1;
			}
			now = 0;
		}
		if (!more)
			return found;
		if (rev && !now)
			from = p, now = rev;
	}
}

uint16_t rev_at(const Doc *d, int text, Pos at)
{
	Pos to;
	uint16_t rev;
	return piece(d, &d->text[text], at, &to, &rev) ? rev : 0;
}

int rev_take(Doc *d, int text, Pos a, Pos b, int yes)
{
	Text *t = &d->text[text];
	int last = b.p < t->n ? b.p : t->n - 1, m = 0, some = 0, join = 0;
	for (int i = a.p; i <= last && !some; i++) {
		some = t->p[i].rev != 0;
		for (int r = 0; r < t->p[i].nrun; r++)
			some |= d->look[t->p[i].run[r].look].rev != 0;
	}
	if (!some)
		return 0;
	Para *in = grown(NULL, (size_t)(last - a.p + 1) * sizeof *in);
	for (int i = a.p; i <= last; i++) {
		Para p = para_copy(&t->p[i]);
		int at = i == a.p ? a.at : 0, to = i == b.p ? b.at : p.n;
		while (at < to) {
			int r = 0;
			while (p.run[r].end <= at)
				r++;
			int z = p.run[r].end < to ? p.run[r].end : to;
			const uint16_t k = p.run[r].look, was = d->look[k].rev;
			if (was && rev_gone(d, was) == yes) {
				para_cut(&p, at, z), to -= z - at;
				continue;
			}
			if (was)
				para_look(&p, at, z, look_rev(d, k, 0));
			at = z;
		}
		if (join)
			joined(&in[m - 1], &p);
		else
			in[m++] = p;
		join = 0;
		if (i < b.p && in[m - 1].rev) {
			join = rev_gone(d, in[m - 1].rev) == yes && i < last && goes_on(d, &t->p[i], &t->p[i + 1]);
			in[m - 1].rev = 0;
		}
	}
	for (int i = 0; i < m; i++)   /* (what's typed in one that's empty isn't on any record) */
		in[i].look = look_rev(d, in[i].look, 0);
	edit_swap(d, text, a.p, last - a.p + 1, in, m);
	free(in);
	return 1;
}

static int rev_in(const Doc *d, int text)
{
	const Text *t = &d->text[text];
	for (int i = 0; i < t->n && d->nrev; i++) {
		if (t->p[i].rev)
			return 1;
		for (int r = 0; r < t->p[i].nrun; r++)
			if (d->look[t->p[i].run[r].look].rev)
				return 1;
	}
	return 0;
}

int rev_any(const Doc *d)
{
	for (int i = 0; i < d->ntext; i++)
		if (rev_in(d, i))
			return 1;
	return 0;
}

void rev_all(Doc *d, int yes)
{
	edit_begin(d, "");
	for (int i = 0; i < d->ntext; i++)
		if (rev_in(d, i))
			(void)rev_take(d, i, (Pos){0, 0}, (Pos){d->text[i].n, 0}, yes);
	edit_end(d);
}

const char *rev_letters(const Doc *d, const Para *p)
{
	static char *t;
	static int cap;
	int some = 0;
	for (int r = 0; r < p->nrun && d->nrev; r++)
		some |= rev_gone(d, d->look[p->run[r].look].rev);
	if (!some)
		return p->t;
	if (p->n + 1 > cap)
		t = grown(t, (size_t)(cap = p->n * 2 + 64));
	memcpy(t, p->t, (size_t)p->n + 1);
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end)
		if (rev_gone(d, d->look[p->run[r].look].rev))
			memset(t + a, ' ', (size_t)(p->run[r].end - a));
	return t;
}

uint16_t rev_brought(Doc *to, const Doc *from, uint16_t rev)
{
	if (!rev || to == from)
		return rev;
	const Revision r = from->rev[rev - 1];
	return doc_rev(to, r.gone, r.who, r.when);
}
