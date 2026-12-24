/* Conditional formats: which cells they're on, and what each cell gets from them. Worked out as it's asked for (only what's
 * in sight is), and kept until something changes. */
#include "book.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const struct IconSet icon_sets[ICON_SETS] = {{"3Arrows", 3}, {"3ArrowsGray", 3}, {"3Flags", 3}, {"3TrafficLights1", 3}, {"3TrafficLights2", 3}, {"3Signs", 3}, {"3Symbols", 3}, {"3Symbols2", 3},
	{"4Arrows", 4}, {"4ArrowsGray", 4}, {"4RedToBlack", 4}, {"4Rating", 4}, {"4TrafficLights", 4}, {"5Arrows", 5}, {"5ArrowsGray", 5}, {"5Rating", 5}, {"5Quarters", 5},
	{"3Stars", 3}, {"3Triangles", 3}, {"5Boxes", 5}};

/* what's known of a format's cells: its numbers' ends and mean, and, once it's needed, all of them in order */
struct Found {
	long stamp, num;
	double lo, hi, mean, dev;
	double *v;                 /* (its numbers in order; or, for what's there twice, each value as one, in order) */
	long nv;
	double at[5];              /* (where its marks are) */
};

static void *room(void *p, size_t n)
{
	void *q = realloc(p, n ? n : 1);
	if (!q)
		abort();
	return q;
}

/* ---------- the list of them ---------- */

Cond *cond_add(Tab *t, int at)
{
	if (!(t->ncond & (t->ncond - 1)))
		t->cond = room(t->cond, (size_t)(t->ncond ? t->ncond * 2 : 1) * sizeof *t->cond);
	at = at < 0 || at > t->ncond ? t->ncond : at;
	memmove(t->cond + at + 1, t->cond + at, (size_t)(t->ncond++ - at) * sizeof *t->cond);
	t->cond[at] = (Cond){.lo = 10, .hi = 90};
	cells_stamp++;
	return &t->cond[at];
}

static void found_free(Cond *c)
{
	if (c->found)
		free(c->found->v), free(c->found), c->found = NULL;
}

void cond_free(Cond *c)
{
	found_free(c), free(c->q), free(c->text);
	*c = (Cond){0};
}

Cond cond_copy(const Cond *c)
{
	Cond n = *c;
	n.found = NULL, n.text = c->text ? strdup(c->text) : NULL;
	n.q = memcpy(room(NULL, (size_t)c->nq * sizeof *n.q), c->nq ? c->q : &(Rect){0}, (size_t)c->nq * sizeof *n.q);
	return n;
}

void conds_copy(Tab *n, const Tab *t)
{
	n->cond = NULL, n->ncond = 0;
	for (int i = 0; i < t->ncond; i++) {
		Cond *c = cond_add(n, -1);
		*c = cond_copy(&t->cond[i]);
	}
}

void conds_drop(Tab *t)
{
	for (int i = 0; i < t->ncond; i++)
		cond_free(&t->cond[i]);
	free(t->cond), t->cond = NULL, t->ncond = 0;
	cells_stamp++;
}

void conds_tidy(Tab *t)
{
	int n = 0;
	for (int i = 0; i < t->ncond; i++)
		if (t->cond[i].nq)
			t->cond[n++] = t->cond[i];
		else
			cond_free(&t->cond[i]);
	t->ncond = n;
	cells_stamp++;
}

void cond_corner(const Cond *c, int *r, int *col)
{
	*r = ROWS, *col = COLS;
	for (int i = 0; i < c->nq; i++)
		*r = c->q[i].r0 < *r ? c->q[i].r0 : *r, *col = c->q[i].c0 < *col ? c->q[i].c0 : *col;
	if (!c->nq)
		*r = *col = 0;
}

static int meet(const Rect *a, const Rect *b, Rect *o)
{
	*o = (Rect){a->r0 > b->r0 ? a->r0 : b->r0, a->c0 > b->c0 ? a->c0 : b->c0, a->r1 < b->r1 ? a->r1 : b->r1, a->c1 < b->c1 ? a->c1 : b->c1};
	return o->r1 >= o->r0 && o->c1 >= o->c0;
}

static void more(Cond *c, Rect q)
{
	c->q = room(c->q, (size_t)(c->nq + 1) * sizeof q);
	c->q[c->nq++] = q;
}

void cond_cut(Cond *c, Rect q)
{
	Rect *was = c->q, m;
	int n = c->nq, some = 0;
	for (int i = 0; i < n; i++)
		some |= meet(&was[i], &q, &m);
	if (!some)
		return;
	c->q = NULL, c->nq = 0;
	for (int i = 0; i < n; i++) {
		Rect w = was[i];
		if (!meet(&w, &q, &m)) {
			more(c, w);
			continue;
		}
		if (w.r0 < m.r0) more(c, (Rect){w.r0, w.c0, m.r0 - 1, w.c1});   /* (what's left round it) */
		if (w.c0 < m.c0) more(c, (Rect){m.r0, w.c0, m.r1, m.c0 - 1});
		if (w.c1 > m.c1) more(c, (Rect){m.r0, m.c1 + 1, m.r1, w.c1});
		if (w.r1 > m.r1) more(c, (Rect){m.r1 + 1, w.c0, w.r1, w.c1});
	}
	free(was);
	cells_stamp++;
}

void cond_join(Cond *c, Rect q)
{
	cond_cut(c, q);
	for (int again = 1; again;) {   /* (one with those it's flush with) */
		again = 0;
		for (int i = 0; i < c->nq && !again; i++) {
			const Rect *w = &c->q[i];
			if ((w->c0 == q.c0 && w->c1 == q.c1 && (w->r1 + 1 == q.r0 || q.r1 + 1 == w->r0)) || (w->r0 == q.r0 && w->r1 == q.r1 && (w->c1 + 1 == q.c0 || q.c1 + 1 == w->c0))) {
				q = (Rect){w->r0 < q.r0 ? w->r0 : q.r0, w->c0 < q.c0 ? w->c0 : q.c0, w->r1 > q.r1 ? w->r1 : q.r1, w->c1 > q.c1 ? w->c1 : q.c1};
				c->q[i] = c->q[--c->nq], again = 1;
			}
		}
	}
	more(c, q);
	cells_stamp++;
}

static uint32_t *formula_i(Cond *c, int i) { return i < 2 ? &c->f[i] : &c->mark[i - 2].f; }
enum { FORMULAS = 7 };

void conds_shift(Book *b, int slot, const Moves *m)
{
	for (int s = 0; s < b->nslot; s++) {
		Tab *t = b->tab[s];
		int noted = s == slot;   /* (the sheet itself is kept whole) */
		for (int i = 0; t && i < t->ncond; i++) {
			int r, c, nr, nc;
			cond_corner(&t->cond[i], &r, &c);
			nr = r, nc = c;
			if (s == slot) {
				Cond *o = &t->cond[i];
				int n = 0;
				for (int k = 0; k < o->nq; k++) {
					Rect q = o->q[k];
					int *a = m->rows ? &q.r0 : &q.c0, *z = m->rows ? &q.r1 : &q.c1, most = m->rows ? ROWS : COLS;
					int whole = !*a && *z == most - 1;   /* (all of a column goes on being all of it) */
					*a = moved(m, *a, AS_FIRST), *z = whole ? most - 1 : moved(m, *z, AS_LAST);
					*z = *z >= most ? most - 1 : *z;
					if (*z >= *a)
						o->q[n++] = q;
				}
				o->nq = n;
				cond_corner(o, &nr, &nc);
				if (!n)
					continue;
			}
			for (int k = 0; k < FORMULAS; k++) {
				uint32_t f = *formula_i(&t->cond[i], k);
				int64_t g = f ? formula_shift(b, f - 1, r, GC(s, c), nr, GC(s, nc), slot, m) : -1;
				if (g < 0 || (uint32_t)g + 1 == f)
					continue;
				if (!noted)
					edit_conds(b, s), noted = 1;
				*formula_i(&t->cond[i], k) = (uint32_t)g + 1;
			}
		}
		if (t && s == slot)
			conds_tidy(t);
	}
	cells_stamp++;
}

int cond_alike(const Cond *a, const Cond *b)
{
	Cond x = *a, y = *b;
	x.q = y.q = NULL, x.text = y.text = NULL, x.found = y.found = NULL, x.nq = y.nq = 0;
	return !strcmp(a->text ? a->text : "", b->text ? b->text : "") && !memcmp(&x, &y, sizeof x);
}

static int any_there(const Tab *t, Rect q)
{
	Rect m;
	for (int i = 0; i < t->ncond; i++)
		for (int k = 0; k < t->cond[i].nq; k++)
			if (meet(&t->cond[i].q[k], &q, &m))
				return 1;
	return 0;
}

int conds_clear(Book *b, int slot, Rect q)
{
	Tab *t = b->tab[slot];
	if (!any_there(t, q))
		return 0;
	edit_conds(b, slot);
	for (int i = 0; i < t->ncond; i++)
		cond_cut(&t->cond[i], q);
	conds_tidy(t);
	return 1;
}

void conds_moved(Book *b, int slot, Rect q, int dr, int dc, int to)
{
	for (int s = 0; s < b->nslot; s++) {
		Tab *t = b->tab[s];
		for (int i = 0, noted = 0; t && i < t->ncond; i++)
			for (int k = 0; k < FORMULAS; k++) {
				const Cond *c = &t->cond[i];
				uint32_t f = *formula_i(&t->cond[i], k);
				int r, col, one = c->nq == 1 && c->q->r0 == c->q->r1 && c->q->c0 == c->q->c1;
				for (int j = 0; f && !one && j < b->f[f - 1].n; j++) {   /* (what each of its cells reads another of stays as it is) */
					const Op *o = &b->f[f - 1].code[j];
					if ((o->op == O_REF || o->op == O_RANGE || o->op == O_RANGE2) && (o->fl & (ABS_R | ABS_C)) != (ABS_R | ABS_C))
						f = 0;
				}
				if (!f)
					continue;
				cond_corner(c, &r, &col);
				int64_t n = formula_move(b, f - 1, r, GC(s, col), r, GC(s, col), slot, q, dr, dc, to);
				if (n < 0 || (uint32_t)n + 1 == f)
					continue;
				if (!noted)
					edit_conds(b, s), noted = 1;
				*formula_i(&t->cond[i], k) = (uint32_t)n + 1;
			}
	}
	cells_stamp++;
}

void conds_paste(Book *b, const Tab *was, Rect q, int slot, Rect to, int turned)
{
	Tab *t = b->tab[slot];
	int h = turned ? q.c1 - q.c0 + 1 : q.r1 - q.r0 + 1, w = turned ? q.r1 - q.r0 + 1 : q.c1 - q.c0 + 1;
	Rect m;
	if (!any_there(t, to) && !any_there(was, q))
		return;
	Tab o = {0};
	conds_copy(&o, was);
	edit_conds(b, slot);
	for (int i = 0; i < t->ncond; i++)
		cond_cut(&t->cond[i], to);
	for (int i = 0; i < o.ncond; i++) {
		Cond *c = &o.cond[i], *d = NULL;
		for (int k = 0; k < t->ncond && !d; k++)   /* (one that's there already: it's there too) */
			d = cond_alike(&t->cond[k], c) ? &t->cond[k] : NULL;
		for (int k = 0; k < c->nq; k++) {
			if (!meet(&c->q[k], &q, &m))
				continue;
			m = (Rect){m.r0 - q.r0, m.c0 - q.c0, m.r1 - q.r0, m.c1 - q.c0};
			if (turned)
				m = (Rect){m.c0, m.r0, m.c1, m.r1};
			if (!d) {
				d = cond_add(t, -1);
				*d = cond_copy(c), d->nq = 0;
			}
			int fr = !m.r0 && m.r1 == h - 1, fc = !m.c0 && m.c1 == w - 1;   /* (all the way: once for all the times it's repeated) */
			for (int r = to.r0; r <= to.r1; r += fr ? to.r1 - to.r0 + 1 : h)
				for (int x = to.c0; x <= to.c1; x += fc ? to.c1 - to.c0 + 1 : w) {
					Rect g = {r + m.r0, x + m.c0, fr ? to.r1 : r + m.r1, fc ? to.c1 : x + m.c1}, in;
					if (meet(&g, &to, &in) && d->nq < 5000)   /* (enough, and what more there is would be slow) */
						cond_join(d, in);
				}
		}
	}
	conds_drop(&o), conds_tidy(t);
}

int cond_elsewhere(const Book *b, const Cond *c, int slot)
{
	for (int k = 0; k < FORMULAS; k++) {
		const Formula *f = *formula_i((Cond *)(uintptr_t)c, k) ? &b->f[*formula_i((Cond *)(uintptr_t)c, k) - 1] : NULL;
		for (int i = 0; f && i < f->n; i++)
			if ((f->code[i].op == O_REF || f->code[i].op == O_RANGE) && f->code[i].n && f->code[i].n != slot + 1)
				return 1;
	}
	return 0;
}

/* ---------- its formulas ---------- */

int cond_formula(Book *b, Cond *c, int slot, int i, const char *text, int dialect)
{
	int r, col;
	cond_corner(c, &r, &col);
	int64_t f = formula_compile(b, text, r, GC(slot, col), dialect | D_ARRAY);
	if (f < 0)
		return 0;
	*formula_i(c, i) = (uint32_t)f + 1, cells_stamp++;
	return 1;
}

char *cond_says(const Cond *c)
{
	static const char *const dates[CD_KINDS] = {"FLOOR(%s,1)=TODAY()", "FLOOR(%s,1)=TODAY()-1", "FLOOR(%s,1)=TODAY()+1", "AND(TODAY()-FLOOR(%s,1)<=6,FLOOR(%s,1)<=TODAY())",
		"AND(TODAY()-ROUNDDOWN(%s,0)<=WEEKDAY(TODAY())-1,ROUNDDOWN(%s,0)-TODAY()<=7-WEEKDAY(TODAY()))",
		"AND(TODAY()-ROUNDDOWN(%s,0)>=(WEEKDAY(TODAY())),TODAY()-ROUNDDOWN(%s,0)<(WEEKDAY(TODAY())+7))",
		"AND(ROUNDDOWN(%s,0)-TODAY()>(7-WEEKDAY(TODAY())),ROUNDDOWN(%s,0)-TODAY()<(15-WEEKDAY(TODAY())))",
		"AND(MONTH(%s)=MONTH(TODAY()),YEAR(%s)=YEAR(TODAY()))", "AND(MONTH(%s)=MONTH(EDATE(TODAY(),0-1)),YEAR(%s)=YEAR(EDATE(TODAY(),0-1)))",
		"AND(MONTH(%s)=MONTH(EDATE(TODAY(),0+1)),YEAR(%s)=YEAR(EDATE(TODAY(),0+1)))"};
	static const char *const texts[4][3] = {{"NOT(ISERROR(SEARCH(\"", "\",%s)))", ""}, {"ISERROR(SEARCH(\"", "\",%s))", ""}, {"LEFT(%s,LEN(\"", "\"))=\"", "\""}, {"RIGHT(%s,LEN(\"", "\"))=\"", "\""}};
	if (c->kind == CF_DATE)
		return strdup(dates[c->op < 0 || c->op >= CD_KINDS ? 0 : c->op]);
	if (c->kind == CF_BLANK)
		return strdup(c->op ? "LEN(TRIM(%s))>0" : "LEN(TRIM(%s))=0");
	if (c->kind == CF_ERROR)
		return strdup(c->op ? "NOT(ISERROR(%s))" : "ISERROR(%s)");
	if (c->kind != CF_TEXT || !c->text)
		return NULL;
	const char *const *t = texts[c->op & 3];
	size_t l = strlen(c->text) * 4 + 100, n;
	char *q = room(NULL, l), *o = room(NULL, l * 2 + 1);
	size_t k = 0;
	for (const char *p = c->text; *p; p++) {   /* (a " in it twice; a % too, for what puts the cell in) */
		if (*p == '"' || *p == '%')
			q[k++] = *p;
		q[k++] = *p;
	}
	q[k] = 0, n = 0;
	for (int i = 0; i < 3; i++) {
		size_t m = strlen(t[i]);
		memcpy(o + n, t[i], m), n += m;
		if (i < 2 && (!i || *t[2]))
			memcpy(o + n, q, k), n += k;
	}
	o[n] = 0;
	free(q);
	return o;
}

void cond_set_says(Book *b, Cond *c, int slot)
{
	char *w = cond_says(c), at[24], *o;
	int r, col;
	if (!w)
		return;
	cond_corner(c, &r, &col), cell_name(at, sizeof at, r, col);
	size_t n = 0, l = strlen(w) + 100;
	o = room(NULL, l);
	for (const char *p = w; *p; p++)
		if (*p == '%') {
			if (*++p == 's')
				n += (size_t)snprintf(o + n, l - n, "%s", at);
			else
				o[n++] = '%';
		} else
			o[n++] = *p;
	o[n] = 0;
	cond_formula(b, c, slot, 0, o, D_XLSX);
	free(o), free(w);
}

/* ---------- worked out ---------- */

/* a formula of its for a cell. (All it reads has been worked out already) */
static Val asked(Book *b, uint32_t f, int r, int gc)
{
	int need = 0;
	size_t was = b->nstack;
	if (!f || b->f[f - 1].opaque)
		return val_err(E_NAME);
	Val v = formula_eval(b, &b->f[f - 1], r, gc, &need);
	b->nstack = was;
	return need ? val_err(E_NA) : v;
}
static int is_so(Val v) { return v.t == T_NUM ? v.d != 0 : v.t == T_BOOL && v.s; }

static int upwards(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

/* a value as one number, the same for the same (a text's: past any that a cell has) */
static double as_one(Book *b, Val v) { return v.t == T_NUM ? v.d : v.t == T_STR ? 1e300 * (1 + val_folded(b, v.s) / 4294967296.0) : v.t == T_BOOL ? -1e300 * (1 + v.s) : -1e305 * (1 + v.s); }

static struct Found *found(Book *b, int slot, Cond *c, int all)   /* (all: in order too) */
{
	struct Found *f = c->found;
	const Tab *t = b->tab[slot];
	if (!f)
		f = c->found = calloc(1, sizeof *f);
	if (!f)
		abort();
	if (f->stamp == cells_stamp && (!all || f->v))
		return f;
	int twice = c->kind == CF_TWICE;
	long cap = 0, n = 0;
	double sum = 0, squares = 0;
	free(f->v), *f = (struct Found){.stamp = cells_stamp, .lo = INFINITY, .hi = -INFINITY};
	if (all)
		f->v = room(NULL, (size_t)(cap = 64) * sizeof *f->v);
	for (int i = 0; i < c->nq; i++)
		for (int col = c->q[i].c0; col <= c->q[i].c1 && col < t->ncol; col++)
			for (int r = c->q[i].r0; r <= c->q[i].r1 && r <= t->maxrow;) {
				const Block *k = block_at(b, r, GC(slot, col));
				int end = (r | 255) < c->q[i].r1 ? r | 255 : c->q[i].r1;
				if (!k) {
					r = end + 1;
					continue;
				}
				if (all && n + BLOCK > cap)
					f->v = room(f->v, (size_t)(cap = (cap + BLOCK) * 2) * sizeof *f->v);
				for (; r <= end; r++) {
					int j = r & 255;
					double d = k->v[j];
					if (twice && k->t[j])
						f->v[n++] = as_one(b, (Val){k->t[j], k->s ? k->s[j] : 0, d});
					if (k->t[j] != T_NUM)
						continue;
					f->lo = d < f->lo ? d : f->lo, f->hi = d > f->hi ? d : f->hi, sum += d, f->num++;
					if (all && !twice)
						f->v[n++] = d;
				}
			}
	f->mean = f->num ? sum / (double)f->num : 0;
	if (c->kind == CF_AVERAGE && c->n) {   /* (how far they are from it) */
		for (long i = 0; i < n; i++)
			squares += (f->v[i] - f->mean) * (f->v[i] - f->mean);
		f->dev = f->num > 1 ? sqrt(squares / (double)(f->num - 1)) : 0;
	} else if (all)
		qsort(f->v, (size_t)n, sizeof *f->v, upwards);
	f->nv = n;
	int r, col;
	cond_corner(c, &r, &col);
	for (int i = 0; i < c->nmark; i++) {
		const Mark *m = &c->mark[i];
		double v = m->v, p;
		if (m->f) {
			Val g = asked(b, m->f, r, GC(slot, col));
			v = g.t == T_NUM ? g.d : g.t == T_BOOL ? g.s : NAN;
		}
		if (m->kind == MK_PERCENTILE) {
			p = fmin(fmax(v, 0), 100) / 100 * (double)(n - 1);
			long at = (long)p;
			v = !n ? NAN : at + 1 < n ? f->v[at] + (f->v[at + 1] - f->v[at]) * (p - (double)at) : f->v[n - 1];
		}
		f->at[i] = !f->num ? NAN : m->kind == MK_MIN ? f->lo : m->kind == MK_MAX ? f->hi : m->kind == MK_AUTO_MIN ? fmin(f->lo, 0) : m->kind == MK_AUTO_MAX ? fmax(f->hi, 0) :
		           m->kind == MK_PERCENT ? f->lo + (f->hi - f->lo) * v / 100 : v;
	}
	return f;
}

static int sorted(const Cond *c)
{
	int p = c->kind == CF_TOP || c->kind == CF_TWICE || (c->kind == CF_AVERAGE && c->n);
	for (int i = 0; i < c->nmark; i++)
		p |= c->mark[i].kind == MK_PERCENTILE;
	return p;
}

static long times(const struct Found *f, double d)   /* (how many of them are it) */
{
	long lo = 0, hi = f->nv;
	while (lo < hi) {
		long m = (lo + hi) / 2;
		f->v[m] < d ? (lo = m + 1) : (hi = m);
	}
	long n = lo;
	while (n < f->nv && n < lo + 2 && f->v[n] == d)
		n++;
	return n - lo;
}

static uint32_t between_(uint32_t a, uint32_t b, double p)
{
	uint32_t o = 0;
	for (int s = 0; s < 24; s += 8)
		o |= (uint32_t)((a >> s & 255) + ((double)(b >> s & 255) - (double)(a >> s & 255)) * p + 0.5) << s;
	return o;
}

/* a bar, from the least of them to the most (parts of the cell) */
static void bar_of(const Cond *c, const struct Found *f, double v, CondLook *l)
{
	double lo = f->at[0], hi = f->at[1], a = c->lo / 100.0, z = c->hi / 100.0;
	if (!(hi >= lo) || z <= 0)
		return;
	l->bar = c, l->zero = -1;
	v = fmin(fmax(v, lo), hi);
	if (!c->axis || (lo >= 0 && c->axis == 1)) {   /* (all from the same side) */
		l->from = 0, l->to = hi > lo ? a + (z - a) * (v - lo) / (hi - lo) : z;
		return;
	}
	l->zero = c->axis == 2 ? 0.5 : hi <= 0 ? 1 : -lo / (hi - lo);
	double far = v < 0 ? fabs(lo) : hi, half = v < 0 ? l->zero : 1 - l->zero, len = far > 0 ? fabs(v) / far * half : 0;
	if (c->axis == 2)
		len = fmax(fabs(lo), fabs(hi)) > 0 ? fabs(v) / fmax(fabs(lo), fabs(hi)) * 0.5 : 0;
	l->from = v < 0 ? l->zero - len : l->zero, l->to = v < 0 ? l->zero : l->zero + len;
}

static int holds(Book *b, int slot, Cond *c, int r, int gc)   /* (CF_CELL to CF_TWICE: is it so for this one) */
{
	Val v = book_val(b, gc, r);
	if (c->kind == CF_CELL) {
		Val a = asked(b, c->f[0], r, gc);
		if (v.t == T_ERR || a.t == T_ERR)
			return 0;
		int x = val_compare(b, v, a);
		if (c->op > CO_OUTSIDE)
			return c->op == CO_EQ ? !x : c->op == CO_NE ? x != 0 : c->op == CO_GT ? x > 0 : c->op == CO_LT ? x < 0 : c->op == CO_GE ? x >= 0 : x <= 0;
		Val z = asked(b, c->f[1], r, gc);
		if (z.t == T_ERR)
			return 0;
		int y = val_compare(b, v, z), in = val_compare(b, a, z) <= 0 ? x >= 0 && y <= 0 : x <= 0 && y >= 0;
		return c->op == CO_BETWEEN ? in : !in;
	}
	if (c->kind < CF_TOP)
		return !(c->kind == CF_DATE && v.t != T_NUM) && is_so(asked(b, c->f[0], r, gc));
	if (c->kind == CF_TWICE)
		return v.t && (times(found(b, slot, c, 1), as_one(b, v)) > 1) != (c->op & 1);
	if (v.t != T_NUM)
		return 0;
	const struct Found *f = found(b, slot, c, sorted(c));
	if (c->kind == CF_TOP) {
		long n = c->op & CO_PERCENT ? (long)((double)f->nv * c->n / 100) : c->n;
		n = n < 1 ? 1 : n > f->nv ? f->nv : n;
		return f->nv && (c->op & CO_BOTTOM ? v.d <= f->v[n - 1] : v.d >= f->v[f->nv - n]);
	}
	double line = f->mean + (c->op & CO_BELOW ? -c->n : c->n) * f->dev;
	return c->op & CO_EVEN && v.d == line ? 1 : c->op & CO_BELOW ? v.d < line : v.d > line;
}

static void gives(Book *b, int slot, Cond *c, int r, int gc, CondLook *l, int *stop)
{
	if (c->kind < CF_SCALE) {
		if (!holds(b, slot, c, r, gc))
			return;
		unsigned now = c->has & ~l->has;   /* (what those before it have said stays) */
		l->s.flags = (uint16_t)(l->s.flags | (c->look.flags & now & 127));
		if (now & S_COLOR) l->s.color = c->look.color;
		if (now & S_FILL) l->s.fill = c->look.fill;
		if (now & HAS_FMT) l->s.fmt = c->look.fmt;
		for (int i = 0; i < 4; i++)
			if (now & (unsigned)HAS_EDGE << i)
				l->s.border[i] = c->look.border[i], l->s.bcolor[i] = c->look.bcolor[i];
		l->has |= now, *stop |= c->stop;
		return;
	}
	Val v = book_val(b, gc, r);
	if (v.t != T_NUM || (c->kind == CF_SCALE && l->has & S_FILL) || (c->kind == CF_BAR && l->bar) || (c->kind == CF_ICONS && l->icons))
		return;
	const struct Found *f = found(b, slot, c, sorted(c));
	int n = c->nmark;
	for (int i = 0; i < n; i++)
		if (isnan(f->at[i]))
			return;
	if (c->kind == CF_SCALE && n >= 2) {
		int i = 0;
		while (i + 2 < n && v.d > f->at[i + 1])
			i++;
		double w = f->at[i + 1] - f->at[i], p = w > 0 ? fmin(fmax((v.d - f->at[i]) / w, 0), 1) : v.d >= f->at[i + 1];
		l->has |= S_FILL, l->s.flags |= S_FILL, l->s.fill = between_(c->color[i], c->color[i + 1], p);
	} else if (c->kind == CF_BAR && n >= 2) {
		bar_of(c, f, v.d, l);
		l->hide |= c->hide;
	} else if (c->kind == CF_ICONS && n >= 2) {
		int i = n - 1;
		while (i > 0 && !(c->mark[i].above ? v.d > f->at[i] : v.d >= f->at[i]))
			i--;
		i = c->back ? n - 1 - i : i;
		l->icons = c, l->set = c->own[i][0] ? c->own[i][0] - 1 : c->icons, l->icon = c->own[i][0] < 0 ? -1 : c->own[i][0] ? c->own[i][1] : i;
		l->hide |= c->hide;
	}
}

const CondLook *cond_look(const Book *cb, int gc, int r)
{
	static struct { const Book *b; long stamp; int gc, r, some; CondLook l; } seen[4096];
	static int within;
	Book *b = (Book *)(uintptr_t)cb;   /* (what's found out is kept in it) */
	int slot = SLOT(gc), c = COL(gc), stop = 0;
	Tab *t = b->tab[slot];
	if (!t->ncond || within)
		return NULL;
	unsigned h = ((unsigned)r * 61u + (unsigned)c * 131u + (unsigned)slot) & 4095;
	if (seen[h].b == cb && seen[h].stamp == cells_stamp && seen[h].gc == gc && seen[h].r == r)
		return seen[h].some ? &seen[h].l : NULL;
	CondLook l = {.icon = -1};
	within = 1;
	for (int i = 0; i < t->ncond && !stop; i++) {
		Cond *k = &t->cond[i];
		for (int j = 0; j < k->nq; j++)
			if (r >= k->q[j].r0 && r <= k->q[j].r1 && c >= k->q[j].c0 && c <= k->q[j].c1) {
				gives(b, slot, k, r, gc, &l, &stop);
				break;
			}
	}
	within = 0;
	seen[h].b = cb, seen[h].stamp = cells_stamp, seen[h].gc = gc, seen[h].r = r, seen[h].l = l;
	seen[h].some = l.has || l.bar || l.icons;
	return seen[h].some ? &seen[h].l : NULL;
}
