/* Formulas run: a stack of values, cells and ranges, and what the functions do with them. */
#include "book.h"
#include "functions.h"
#include "util.h"

#include <ctype.h>
#include <emmintrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>

enum { K_VAL, K_REF, K_RANGE, K_ARR };   /* one value; one cell (and its value); a range, as it is; values worked out for each */
typedef struct { Val v; int k, slot, r0, c0, r1, c1; Val *a; int all; } Item;   /* (all: worked out for whole columns (1) or rows (2), as far as there's anything) */
typedef struct { Book *b; int r, gc, *need; } Ctx;

static Item value(Val v) { return (Item){.v = v}; }
#define ERR(e) value(val_err(e))
#define NUM(d) value(val_num(d))

/* what's worked out for each cell is kept until the formula's done */
static void *held[256];
static int nheld;
static size_t held_size;
static Val *hold(size_t n)
{
	if (nheld == 256 || n > 4u << 20 || held_size + n > 32u << 20)   /* (more than anyone means to) */
		return NULL;
	Val *v = calloc(n ? n : 1, sizeof *v);
	if (v)
		held[nheld++] = v, held_size += n;
	return v;
}
static void let_go(void)
{
	while (nheld)
		free(held[--nheld]);
	held_size = 0;
}

static int high(const Item *q) { return q->r1 - q->r0 + 1; }
static int wide(const Item *q) { return q->c1 - q->c0 + 1; }
static int many(const Item *q) { return q->k >= K_RANGE; }
static int full_h(const Item *q) { return q->all & 1 ? ROWS : high(q); }
static int full_w(const Item *q) { return q->all & 2 ? COLS : wide(q); }

static Val at(const Book *b, const Item *q, int i, int j)
{
	if (q->k < K_RANGE)
		return q->v;
	int h = high(q), w = wide(q);
	i = h == 1 ? 0 : i, j = w == 1 ? 0 : j;   /* (one row or column goes with each of the other's) */
	if (i >= h || j >= w)
		return (i >= h && !(q->all & 1)) || (j >= w && !(q->all & 2)) ? val_err(E_NA) : (Val){0};
	return q->k == K_ARR ? q->a[(size_t)i * (size_t)w + (size_t)j] : book_val(b, GC(q->slot, q->c0 + j), q->r0 + i);
}

/* as far down and across as there's anything in it */
static void used(const Book *b, const Item *q, int *h, int *w)
{
	*h = high(q), *w = wide(q);
	if (q->k != K_RANGE)
		return;
	const Tab *t = b->tab[q->slot];
	if (q->r0 + *h - 1 > t->maxrow)
		*h = t->maxrow - q->r0 + 1 > 1 ? t->maxrow - q->r0 + 1 : 1;
	if (q->c0 + *w - 1 > t->maxcol)
		*w = t->maxcol - q->c0 + 1 > 1 ? t->maxcol - q->c0 + 1 : 1;
}

/* ---------- one kind of value from another ---------- */

static int to_num(Book *b, Val v, double *d, Val *e)   /* (1: it's one) */
{
	*d = v.t == T_NUM ? v.d : v.t == T_BOOL ? v.s : 0;
	if (v.t == T_ERR) {
		*e = v;
		return 0;
	}
	if (v.t == T_STR) {
		char f[80];
		Val n;
		if (!parse_typed(b, b->str[v.s], &n, f, sizeof f) || n.t != T_NUM) {
			*e = val_err(E_VALUE);
			return 0;
		}
		*d = n.d;
	}
	return 1;
}

static const char *to_text(const Book *b, Val v, char *o, size_t *n)   /* (o: 40 bytes) */
{
	if (v.t == T_STR) {
		*n = b->slen[v.s];
		return b->str[v.s];
	}
	*n = v.t == T_NUM ? (size_t)fmt_general(v.d, o, 40, loc_dec(), 15) : v.t == T_BOOL ? (size_t)snprintf(o, 40, "%s", bool_text((int)v.s, 1)) : 0;
	return o;
}

int letter_at(const char *s, const char *end, int *cp)
{
	const unsigned char *p = (const unsigned char *)s;
	long left = end - s;
	int n = *p < 0x80 ? 1 : *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4;
	if (n > left || (*p >= 0x80 && *p < 0xc2)) {
		*cp = *p;
		return 1;
	}
	*cp = n == 1 ? *p : *p & (0xff >> (n + 1));
	for (int i = 1; i < n; i++) {
		if ((p[i] & 0xc0) != 0x80) {
			*cp = *p;
			return 1;
		}
		*cp = *cp << 6 | (p[i] & 0x3f);
	}
	return n;
}

static int bare(int c)   /* (a small letter without its accent) */
{
	static const char of[] = "aaaaaaaceeeeiiiidnooooo\367ouuuuypy";   /* (from à to ÿ; ÷ is itself) */
	return c >= 0xe0 && c < 0x100 ? (unsigned char)of[c - 0xe0] : c;
}

static int text_cmp(const char *a, size_t na, const char *b, size_t nb)   /* (capitals or not; accents only where nothing else tells them apart: Água before Banana) */
{
	const char *ea = a + na, *eb = b + nb;
	int near = 0;
	while (a < ea && b < eb) {
		int x, y;
		a += letter_at(a, ea, &x), b += letter_at(b, eb, &y);
		if (x != y) {
			x = x < 128 ? tolower(x) : (int)towlower((wint_t)x), y = y < 128 ? tolower(y) : (int)towlower((wint_t)y);
			if (bare(x) != bare(y))
				return bare(x) < bare(y) ? -1 : 1;
			near = near ? near : (x > y) - (x < y);
		}
	}
	return a < ea ? 1 : b < eb ? -1 : near;
}

static int near_same(double a, double b) { return a == b || fabs(a - b) < fabs(a) * 3.6e-15; }   /* (0.1 + 0.2 is 0.3) */

static int compare(const Book *b, Val x, Val y)   /* (numbers before texts before true and false) */
{
	if (x.t == T_EMPTY) x = y.t == T_STR ? (Val){T_STR, UINT32_MAX, 0} : y.t == T_BOOL ? val_bool(0) : val_num(0);
	if (y.t == T_EMPTY) y = x.t == T_STR ? (Val){T_STR, UINT32_MAX, 0} : x.t == T_BOOL ? val_bool(0) : val_num(0);
	if (x.t != y.t)
		return x.t < y.t ? -1 : 1;
	if (x.t == T_NUM)
		return near_same(x.d, y.d) ? 0 : x.d > y.d ? 1 : -1;
	if (x.t == T_STR)
		return x.s == y.s ? 0 : text_cmp(x.s == UINT32_MAX ? "" : b->str[x.s], x.s == UINT32_MAX ? 0 : b->slen[x.s], y.s == UINT32_MAX ? "" : b->str[y.s],
		                                 y.s == UINT32_MAX ? 0 : b->slen[y.s]);
	return (x.s > y.s) - (x.s < y.s);
}

/* texts looked at over and over (a COUNTIF for each of a column's rows): what's found out about one is kept */
static void known(Book *b)
{
	if (b->nfold == b->cs)
		return;
	if (!(b->fold = realloc(b->fold, b->cs * sizeof *b->fold)) || !(b->read = realloc(b->read, b->cs * sizeof *b->read)))
		abort();
	for (; b->nfold < b->cs; b->nfold++)
		b->fold[b->nfold] = 0, b->read[b->nfold] = INFINITY;
}

static uint32_t folded(Book *b, uint32_t s)   /* (the same for texts that only their capitals tell apart) */
{
	if (s < b->nfold && b->fold[s])
		return b->fold[s];
	const char *t = b->str[s], *end = t + b->slen[s];
	char *o = malloc((size_t)b->slen[s] * 4 + 4);   /* (a byte that's no letter is made one: up to four) */
	size_t n = 0;
	int c;
	if (!o)
		abort();
	while (t < end)
		t += letter_at(t, end, &c), n += (size_t)utf8_put(c < 128 ? (uint32_t)tolower(c) : (uint32_t)towlower((wint_t)c), o + n);
	uint32_t f = book_intern(b, o, n) + 1;
	free(o), known(b);
	return b->fold[s] = b->fold[f - 1] = f;
}

static double read_as(Book *b, uint32_t s)   /* (the number a text would be, typed: NAN when it's none) */
{
	known(b);
	if (isinf(b->read[s])) {
		char f[80];
		Val v;
		b->read[s] = parse_typed(b, b->str[s], &v, f, sizeof f) && v.t == T_NUM ? v.d : NAN;
	}
	return b->read[s];
}

static double plus(double a, double b)   /* (0.3 - 0.1 - 0.2 is nothing, not a hair) */
{
	double s = a + b;
	return s != 0 && (a < 0) != (b < 0) && fabs(s) < fabs(a) * 3.6e-15 ? 0 : s;
}

static double rounded(double x, int digits)   /* (2.675 is a hair under in binary: it's rounded as it's read) */
{
	if (digits > 20 || digits < -300)
		return digits > 0 ? x : 0;
	double p = pow(10, abs(digits)), t = digits >= 0 ? x * p : x / p, f = fabs(t);
	if (f >= 4503599627370496.0)
		return x;
	double r = floor(f), d = f - r;
	r += d > 0.5 || fabs(d - 0.5) < 3.6e-15 * (f > 1 ? f : 1);
	r = t < 0 ? -r : r;
	return digits >= 0 ? r / p : r * p;
}

static double cut(double x, int digits, int up)
{
	if (digits > 20 || digits < -300)
		return digits > 0 ? x : 0;
	double p = pow(10, abs(digits)), t = digits >= 0 ? x * p : x / p, f = fabs(t), n = round(f);
	f = fabs(f - n) < 3.6e-15 * (f > 1 ? f : 1) ? n : up ? ceil(f) : floor(f);
	f = t < 0 ? -f : f;
	return digits >= 0 ? f / p : f * p;
}

/* ---------- what's asked of cells ---------- */

/* what a cell has; when it isn't worked out yet, it's asked for (need 1), or it's what's waiting for us (need 2) */
static Val fetch(const Ctx *x, int r, int gc)
{
	const Block *b = block_at(x->b, r, gc);
	if (!b)
		return (Val){0};
	int i = r & 255;
	if (b->dirty[i >> 6] >> (i & 63) & 1) {
		if (b->wait[i >> 6] >> (i & 63) & 1)
			*x->need = 2, x->b->circle = (uint64_t)gc << 32 | (uint32_t)r;
		else {
			book_need(x->b, r, gc);
			if (*x->need < 2)
				*x->need = 1;
		}
		return (Val){0};
	}
	return (Val){b->t[i], b->s ? b->s[i] : 0, b->v[i]};
}

static void ready(const Ctx *x, const Item *q)
{
	const Tab *t = x->b->tab[q->slot];
	for (int c = q->c1 < t->ncol ? q->c1 : t->ncol - 1; c >= q->c0; c--) {
		int last = t->col[c].nb * BLOCK - 1, r1 = q->r1 < last ? q->r1 : last;
		for (int w = r1 >> 6; w >= q->r0 >> 6 && r1 >= q->r0; w--) {   /* (the lowest first: the top one's then worked out first) */
			const Block *b = t->col[c].b[w >> 2];
			uint64_t m;
			if (!b || !(m = b->dirty[w & 3]))
				continue;
			if (w == q->r0 >> 6)
				m &= ~0ull << (q->r0 & 63);
			if (w == r1 >> 6)
				m &= ~0ull >> (63 - (r1 & 63));
			if (m & b->wait[w & 3]) {
				*x->need = 2, x->b->circle = (uint64_t)GC(q->slot, c) << 32 | (uint32_t)(w * 64 + __builtin_ctzll(m & b->wait[w & 3]));
				return;
			}
			for (; m; m &= ~(1ull << (63 - __builtin_clzll(m)))) {
				book_need(x->b, w * 64 + 63 - __builtin_clzll(m), GC(q->slot, c));
				*x->need = 1;
			}
		}
	}
}

static Item range_of(const Ctx *x, int slot, int r0, int c0, int r1, int c1)
{
	Item q = {.k = K_RANGE, .slot = slot, .r0 = r0 < r1 ? r0 : r1, .c0 = c0 < c1 ? c0 : c1, .r1 = r0 < r1 ? r1 : r0, .c1 = c0 < c1 ? c1 : c0};
	if (q.r0 < 0 || q.c0 < 0 || q.r1 >= ROWS || q.c1 >= COLS || slot >= x->b->nslot || !x->b->tab[slot])
		return ERR(E_REF);
	return q;
}

static Item cell_of(const Ctx *x, int slot, int r, int c)
{
	Item q = range_of(x, slot, r, c, r, c);
	if (q.k == K_RANGE)
		q.k = K_REF, q.v = fetch(x, r, GC(slot, c));
	return q;
}

/* a range where one value's wanted: the one across from the formula, or below it */
static Val single(const Ctx *x, const Item *q)
{
	if (q->k < K_RANGE)
		return q->v;
	if (q->k == K_ARR || (q->r0 == q->r1 && q->c0 == q->c1))
		return at(x->b, q, 0, 0);
	if (q->c0 == q->c1 && x->r >= q->r0 && x->r <= q->r1)
		return book_val(x->b, GC(q->slot, q->c0), x->r);
	if (q->r0 == q->r1 && COL(x->gc) >= q->c0 && COL(x->gc) <= q->c1)
		return book_val(x->b, GC(q->slot, COL(x->gc)), q->r0);
	return val_err(E_VALUE);
}

/* ---------- sums and their like ---------- */

static double sum_of(const double *v, int n)
{
	__m128d a = _mm_setzero_pd(), b = a, c = a, d = a;
	int i = 0;
	for (; i + 8 <= n; i += 8)
		a = _mm_add_pd(a, _mm_loadu_pd(v + i)), b = _mm_add_pd(b, _mm_loadu_pd(v + i + 2)),
		c = _mm_add_pd(c, _mm_loadu_pd(v + i + 4)), d = _mm_add_pd(d, _mm_loadu_pd(v + i + 6));
	a = _mm_add_pd(_mm_add_pd(a, b), _mm_add_pd(c, d));
	double r[2];
	_mm_storeu_pd(r, a);
	double t = r[0] + r[1];
	for (; i < n; i++)
		t += v[i];
	return t;
}

typedef struct { double sum, lo, hi, prod, sq; long n, all; Val e; } Agg;

int formula_subtotals(const Formula *f)
{
	for (int j = 0; j < f->n && !f->opaque; j++)
		if (f->code[j].op == O_CALL && f->code[j].fl != NOFN && functions[f->code[j].fl].id == F_SUBTOTAL)
			return 1;
	return 0;
}

static int is_subtotal(const Book *b, const Block *k, int i)
{
	return k->f && k->f[i] && formula_subtotals(&b->f[k->f[i] - 1]);
}

static int unseen;   /* (SUBTOTAL being worked out: the rows it leaves out, HID_...) */

static void one_more(Agg *g, double d)
{
	g->n++, g->sum += d, g->prod *= d, g->sq += d * d;
	g->lo = d < g->lo ? d : g->lo, g->hi = d > g->hi ? d : g->hi;
}

static void agg(const Book *b, const Item *q, Agg *g, int what, int nested)
{
	const Tab *t = b->tab[q->slot];
	for (int c = q->c0; c <= q->c1 && c < t->ncol; c++)
		for (int i = q->r0 >> 8; i <= q->r1 >> 8 && i < t->col[c].nb; i++) {
			const Block *k = t->col[c].b[i];
			if (!k)
				continue;
			int a = i == q->r0 >> 8 ? q->r0 & 255 : 0, z = i == q->r1 >> 8 ? q->r1 & 255 : 255;
			if (k->nerr && what != F_COUNT && what != F_COUNTA)
				for (int j = a; j <= z; j++)
					if (k->t[j] == T_ERR && g->e.t != T_ERR && !(nested && row_hidden(t, i << 8 | j) & unseen))
						g->e = val_err(k->s[j]);
			if (!nested && (what == F_SUM || what == F_AVERAGE || what == F_COUNT)) {
				if (what != F_COUNT)
					g->sum += sum_of(k->v + a, z - a + 1);
				if (a == 0 && z == 255)
					g->n += k->nnum;
				else
					for (int j = a; j <= z; j++)
						g->n += k->t[j] == T_NUM;
				continue;
			}
			for (int j = a; j <= z; j++) {
				if (nested && (row_hidden(t, i << 8 | j) & unseen || is_subtotal(b, k, j)))
					continue;
				g->all += k->t[j] != T_EMPTY;
				if (k->t[j] == T_NUM)
					one_more(g, k->v[j]);
			}
		}
}

static Val aggregate(Book *b, int f, const Item *q, int n, int nested)
{
	Agg g = {0, INFINITY, -INFINITY, 1, 0, 0, 0, {0}};
	for (int i = 0; i < n; i++) {
		double d;
		Item one = q[i];
		if (one.k == K_REF)   /* (a cell alone counts as one in a range does: its text isn't a number) */
			one.k = K_RANGE;
		if (one.k == K_RANGE)
			agg(b, &one, &g, f, nested);
		else if (one.k == K_ARR)
			for (int k = 0; k < high(&one) * wide(&one); k++) {
				Val v = one.a[k];
				g.all += v.t != T_EMPTY;
				if (v.t == T_NUM)
					one_more(&g, v.d);
				else if (v.t == T_ERR && g.e.t != T_ERR)
					g.e = v;
			}
		else if (f == F_COUNTA)
			g.all++;
		else if (f == F_COUNT)
			g.n += to_num(b, one.v, &d, &g.e), g.e.t = 0;
		else {
			Val e;
			if (to_num(b, one.v, &d, &e))
				one_more(&g, d);
			else if (g.e.t != T_ERR)
				g.e = e;
		}
	}
	if (f == F_COUNT)
		return val_num((double)g.n);
	if (f == F_COUNTA)
		return val_num((double)g.all);
	if (g.e.t == T_ERR)
		return g.e;
	switch (f) {
	case F_SUM: return val_num(g.sum);
	case F_AVERAGE: return g.n ? val_num(g.sum / (double)g.n) : val_err(E_DIV0);
	case F_MIN: return val_num(g.n ? g.lo : 0);
	case F_MAX: return val_num(g.n ? g.hi : 0);
	case F_PRODUCT: return val_num(g.n ? g.prod : 0);
	default: return val_num(g.sq);
	}
}

/* the numbers in all of these, one after another */
typedef struct { double *v; int n, cap; Val e; } Nums;
static void more(Nums *o, double d)
{
	if (o->n == o->cap && !(o->v = realloc(o->v, (size_t)(o->cap = o->cap ? o->cap * 2 : 256) * sizeof *o->v)))
		abort();
	o->v[o->n++] = d;
}

static Nums numbers(Book *b, const Item *q, int n)
{
	Nums o = {0};
	for (int i = 0; i < n; i++) {
		int h, w;
		used(b, &q[i], &h, &w);
		const Tab *t = unseen && (q[i].k == K_RANGE || q[i].k == K_REF) ? b->tab[q[i].slot] : NULL;   /* (SUBTOTAL's: other SUBTOTALs aren't counted in it) */
		for (int r = 0; r < h; r++)
			for (int c = 0; c < w && !(t && row_hidden(t, q[i].r0 + r) & unseen); c++) {
				const Block *k = t ? block_at(b, q[i].r0 + r, GC(q[i].slot, q[i].c0 + c)) : NULL;
				if (k && is_subtotal(b, k, (q[i].r0 + r) & 255))
					continue;
				Val v = at(b, &q[i], r, c), e;
				double d;
				if (v.t == T_NUM)
					more(&o, v.d);
				else if (v.t == T_ERR && o.e.t != T_ERR)
					o.e = v;
				else if (q[i].k == K_VAL && v.t) {
					if (to_num(b, v, &d, &e))
						more(&o, d);
					else if (o.e.t != T_ERR)
						o.e = e;
				}
			}
	}
	return o;
}

static int by_size(const void *a, const void *b) { return (*(const double *)a > *(const double *)b) - (*(const double *)a < *(const double *)b); }

static Val statistic(Book *b, int f, const Item *q, int n)
{
	double k = 0, r = 0;
	Val e = {0};
	int two = f == F_LARGE || f == F_SMALL || f == F_PERCENTILE || f == F_QUARTILE;
	if (two && !to_num(b, q[1].v, &k, &e))
		return e;
	Nums o = numbers(b, q, two ? 1 : n);
	e = o.e;
	if (e.t == T_ERR)
		;
	else if (f == F_STDEV || f == F_STDEVP || f == F_VAR || f == F_VARP) {
		int s = f == F_STDEV || f == F_VAR;
		double m = 0, d = 0;
		for (int i = 0; i < o.n; i++)
			m += o.v[i];
		m /= o.n;
		for (int i = 0; i < o.n; i++)
			d += (o.v[i] - m) * (o.v[i] - m);
		if (o.n - s <= 0)
			e = val_err(E_DIV0);
		else
			r = d / (o.n - s), r = f == F_STDEV || f == F_STDEVP ? sqrt(r) : r;
	} else if (!o.n)
		e = val_err(f == F_MODE ? E_NA : E_NUM);
	else if (f == F_GEOMEAN) {
		for (int i = 0; i < o.n; i++)
			if (o.v[i] <= 0)
				e = val_err(E_NUM);
			else
				r += log(o.v[i]);
		r = exp(r / o.n);
	} else if (f == F_MODE) {   /* (the most frequent: of those as frequent, the first there) */
		double *s = malloc((size_t)o.n * sizeof *s);
		int best = 1;
		memcpy(s, o.v, (size_t)o.n * sizeof *s), qsort(s, (size_t)o.n, sizeof *s, by_size);
		for (int i = 0, j; i < o.n; i = j) {
			for (j = i; j < o.n && s[j] == s[i]; j++)
				;
			int first = j - i > 1 && j - i == best;
			for (int z = 0; first && z < o.n && o.v[z] != r; z++)
				if (o.v[z] == s[i])
					r = s[i], first = 0;
			if (j - i > best)
				best = j - i, r = s[i];
		}
		free(s);
		if (best == 1)
			e = val_err(E_NA);
	} else {
		qsort(o.v, (size_t)o.n, sizeof *o.v, by_size);
		if (f == F_LARGE || f == F_SMALL) {
			k = ceil(k);
			if (k < 1 || k > o.n)
				e = val_err(E_NUM);
			else
				r = o.v[f == F_LARGE ? o.n - (int)k : (int)k - 1];
		} else {
			k = f == F_MEDIAN ? 0.5 : f == F_QUARTILE ? trunc(k) / 4 : k;
			if (k < 0 || k > 1)
				e = val_err(E_NUM);
			else {
				double p = k * (o.n - 1), lo = floor(p);
				int i = (int)lo;
				r = o.v[i] + (i + 1 < o.n ? (p - lo) * (o.v[i + 1] - o.v[i]) : 0);
			}
		}
	}
	free(o.v);
	return e.t == T_ERR ? e : val_num(r);
}

/* two rows of numbers, pair by pair */
static Val pairs(Book *b, int f, const Item *q)
{
	int h = high(&q[0]), w = wide(&q[0]), n = 0, hh, ww;
	double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
	if (!many(&q[0]) || !many(&q[1]) || h * w != high(&q[1]) * wide(&q[1]))
		return val_err(E_NA);
	used(b, &q[0], &hh, &ww);
	for (int pass = 0; pass < 2; pass++)   /* (their means, then how far from them) */
		for (int i = 0, k = n; i < hh * w; i++) {
			Val y = at(b, &q[0], i / w, i % w), x = at(b, &q[1], i / wide(&q[1]), i % wide(&q[1]));
			if (x.t == T_ERR || y.t == T_ERR)
				return x.t == T_ERR ? x : y;
			if (x.t != T_NUM || y.t != T_NUM)
				continue;
			if (!pass)
				n++, sx += x.d, sy += y.d;
			else {
				double dx = x.d - sx / k, dy = y.d - sy / k;
				sxx += dx * dx, syy += dy * dy, sxy += dx * dy;
			}
		}
	if (!n || sxx == 0 || (f == F_CORREL && syy == 0))
		return val_err(E_DIV0);
	return val_num(f == F_CORREL ? sxy / sqrt(sxx * syy) : f == F_SLOPE ? sxy / sxx : sy / n - sxy / sxx * sx / n);
}

/* ---------- looking for things ---------- */

/* * any, ? one, ~ before one as it is */
static int wild(const char *p, const char *pe, const char *s, const char *se)
{
	const char *star = NULL, *back = NULL;
	while (s < se) {
		int a = 0, c, l = 0, n = letter_at(s, se, &c), esc = 0;
		if (p < pe) {
			l = letter_at(p, pe, &a);
			if (a == '~' && p + 1 < pe && strchr("*?~", p[1]))
				esc = 1, l = 2, a = p[1];
			if (!esc && a == '*') {
				star = p += l, back = s;
				continue;
			}
			if ((!esc && a == '?') || a == c || towlower((wint_t)a) == towlower((wint_t)c)) {
				p += l, s += n;
				continue;
			}
		}
		if (!star)
			return 0;
		p = star, s = back += letter_at(back, se, &c);
	}
	while (p < pe && *p == '*')
		p++;
	return p == pe;
}

static int has_wild(const Book *b, Val v) { return v.t == T_STR && strpbrk(b->str[v.s], "*?~"); }
static int wild_is(const Book *b, Val p, Val v)
{
	return v.t == T_STR && wild(b->str[p.s], b->str[p.s] + b->slen[p.s], b->str[v.s], b->str[v.s] + b->slen[v.s]);
}

/* the row of a column with this in it, looked for from the top; -1 */
static int find_down(Book *s, Val k, int gc, int r0, int r1)
{
	const Tab *t = s->tab[SLOT(gc)];
	int c = COL(gc);
	uint32_t want = k.t == T_STR ? folded(s, k.s) : 0;
	for (int i = r0 >> 8; c < t->ncol && i <= r1 >> 8 && i < t->col[c].nb; i++) {
		const Block *b = t->col[c].b[i];
		if (!b)
			continue;
		int a = i == r0 >> 8 ? r0 & 255 : 0, z = i == r1 >> 8 ? r1 & 255 : 255;
		if (k.t == T_NUM) {
			__m128d w = _mm_set1_pd(k.d);
			for (; a <= z && (a & 7); a++)
				if (b->v[a] == k.d && b->t[a] == T_NUM)
					return i * BLOCK + a;
			for (; a <= z; a += 8) {   /* (up to the block's end: what's past z is left out below) */
				__m128d e = _mm_or_pd(_mm_or_pd(_mm_cmpeq_pd(_mm_loadu_pd(b->v + a), w), _mm_cmpeq_pd(_mm_loadu_pd(b->v + a + 2), w)),
				                      _mm_or_pd(_mm_cmpeq_pd(_mm_loadu_pd(b->v + a + 4), w), _mm_cmpeq_pd(_mm_loadu_pd(b->v + a + 6), w)));
				if (_mm_movemask_pd(e))
					for (int j = a; j < a + 8 && j <= z; j++)
						if (b->v[j] == k.d && b->t[j] == T_NUM)
							return i * BLOCK + j;
			}
		} else
			for (; a <= z; a++)
				if (b->t[a] == k.t && b->s && (want ? folded(s, b->s[a]) == want : b->s[a] == k.s))
					return i * BLOCK + a;
	}
	return -1;
}

/* where in a row or column k is: mode 0 the same, 1 the last no more than it (in order), -1 the last no less (in order the
   other way); -1 when it isn't. rev: from the end. plain: * and ? are only themselves */
static int look(Book *b, Val k, const Item *q, int down, int mode, int rev, int plain)
{
	int n = down ? high(q) : wide(q), h, w, got = -1;
	used(b, q, &h, &w);
	int u = down ? h : w;
	u = u < n ? u : n;
	if (k.t == T_EMPTY)
		k = val_num(0);
	if (!mode) {
		int wc = !plain && has_wild(b, k);
		if (!wc && !rev && down && q->k == K_RANGE) {
			got = find_down(b, k, GC(q->slot, q->c0), q->r0, q->r1);
			if (got >= 0)
				return got - q->r0;
			if (k.t != T_NUM || k.d == trunc(k.d))
				return -1;
		}
		for (int i = 0; i < u; i++) {
			int at_i = rev ? u - 1 - i : i;
			Val v = down ? at(b, q, at_i, 0) : at(b, q, 0, at_i);
			if (wc ? wild_is(b, k, v) : v.t == k.t && !compare(b, v, k))
				return at_i;
		}
		return -1;
	}
	for (int lo = 0, hi = u - 1; lo <= hi;) {
		int m = (lo + hi) / 2, p = m;
		Val v = down ? at(b, q, p, 0) : at(b, q, 0, p);
		while (v.t != k.t && p > lo)   /* (others' kinds passed over) */
			p--, v = down ? at(b, q, p, 0) : at(b, q, 0, p);
		if (v.t != k.t) {
			lo = m + 1;
			continue;
		}
		int c = compare(b, v, k);
		if (mode > 0 ? c <= 0 : c >= 0)
			got = p, lo = m + 1;
		else
			hi = p - 1;
	}
	return got;
}

/* SUMIF's and COUNTIF's: ">5", "<>x", "text*" */
typedef struct { int op, wc; Val v; uint32_t fold; } Crit;   /* (fold: a text to be the same as) */
static Crit criterion(Book *b, Val v)
{
	Crit k = {O_EQ, 0, v, 0};
	if (v.t == T_EMPTY)
		k.v = val_num(0);
	if (v.t != T_STR)
		return k;
	const char *p = b->str[v.s];
	int was = 0;
	if (*p == '<' && p[1] == '>') k.op = O_NE, p += 2;
	else if (*p == '<' && p[1] == '=') k.op = O_LE, p += 2;
	else if (*p == '>' && p[1] == '=') k.op = O_GE, p += 2;
	else if (*p == '<') k.op = O_LT, p++;
	else if (*p == '>') k.op = O_GT, p++;
	else if (*p == '=') p++, was = 1;
	char f[80];
	if (!*p)
		k.v = (Val){0}, k.wc = was || k.op == O_NE ? 0 : 2;   /* ("=": nothing in it; "": that, or an empty text) */
	else if (!parse_typed(b, p, &k.v, f, sizeof f)) {
		k.v = val_str(b, p, strlen(p));
		k.wc = (k.op == O_EQ || k.op == O_NE) && has_wild(b, k.v);
		if (!k.wc && (k.op == O_EQ || k.op == O_NE))
			k.fold = folded(b, k.v.s);
	}
	return k;
}

static int meets(Book *b, const Crit *k, Val v)
{
	if (k->v.t == T_EMPTY)
		return k->op == O_NE ? v.t != T_EMPTY : v.t == T_EMPTY || (k->wc == 2 && v.t == T_STR && !b->slen[v.s]);
	if (k->wc)
		return wild_is(b, k->v, v) == (k->op == O_EQ);
	if (k->fold)
		return (v.t == T_STR && folded(b, v.s) == k->fold) == (k->op == O_EQ);
	if (v.t == T_STR && k->v.t == T_NUM && (k->op == O_EQ || k->op == O_NE)) {   /* (007 kept as a text is found by 7, and by itself) */
		double d = read_as(b, v.s);
		return (!isnan(d) && near_same(d, k->v.d)) == (k->op == O_EQ);
	}
	if (v.t != k->v.t)
		return k->op == O_NE;
	int c = compare(b, v, k->v);
	return k->op == O_EQ ? !c : k->op == O_NE ? c != 0 : k->op == O_LT ? c < 0 : k->op == O_LE ? c <= 0 : k->op == O_GT ? c > 0 : c >= 0;
}

int val_compare(const Book *b, Val x, Val y) { return compare(b, x, y); }
uint32_t val_folded(Book *b, uint32_t s) { return folded(b, s); }

int val_meets(Book *b, Val v, const char *want)
{
	Crit k = criterion(b, val_str(b, want, strlen(want)));
	return meets(b, &k, v);
}

/* the cells of `of` (NULL: only how many) where each of the n pairs of range and criterion is met */
static Val conditional(Book *b, int f, const Item *of, const Item *q, int n)
{
	Crit k[127];
	int h = high(&q[0]), w = wide(&q[0]), uh = 1, uw = 1;
	for (int i = 0; i < n; i++) {
		int a, z;
		if (q[i * 2].k == K_VAL)
			return val_err(E_VALUE);
		if (high(&q[i * 2]) != h || wide(&q[i * 2]) != w)
			return val_err(E_VALUE);
		k[i] = criterion(b, single(&(Ctx){.b = b, .r = -1, .gc = -1}, &q[i * 2 + 1]));
		used(b, &q[i * 2], &a, &z);
		uh = a > uh ? a : uh, uw = z > uw ? z : uw;
	}
	if (of && f != F_SUMIF && f != F_AVERAGEIF && (high(of) != h || wide(of) != w))
		return val_err(E_VALUE);
	if (of) {
		int a, z;
		Item t = *of;   /* (SUMIF's: only where it starts matters) */
		t.k = t.k == K_REF ? K_RANGE : t.k, t.r1 = t.r0 + h - 1, t.c1 = t.c0 + w - 1;
		used(b, &t, &a, &z);
		uh = a > uh ? a : uh, uw = z > uw ? z : uw;
	}
	uh = uh > h ? h : uh, uw = uw > w ? w : uw;
	double sum = 0, lo = INFINITY, hi = -INFINITY;
	int64_t cnt = 0, num = 0;
	int quick = !of && n == 1 && k[0].fold && k[0].op == O_EQ && q[0].k == K_RANGE;   /* (how many are this text: a column straight down) */
	for (int c = 0; quick && c < uw; c++)
		for (int r = q[0].r0; r < q[0].r0 + uh;) {
			const Block *a = block_at(b, r, GC(q[0].slot, q[0].c0 + c));
			int end = (r | 255) + 1 < q[0].r0 + uh ? (r | 255) + 1 : q[0].r0 + uh;
			for (; a && a->s && r < end; r++)
				cnt += a->t[r & 255] == T_STR && folded(b, a->s[r & 255]) == k[0].fold;
			r = end;
		}
	if (quick)
		return val_num((double)cnt);
	for (int c = 0; c < uw; c++)
		for (int r = 0; r < uh; r++) {
			int i = 0;
			while (i < n && meets(b, &k[i], at(b, &q[i * 2], r, c)))
				i++;
			if (i < n)
				continue;
			cnt++;
			if (of) {
				Val v = of->k == K_ARR ? at(b, of, r, c) : of->r0 + r < ROWS && of->c0 + c < COLS ? book_val(b, GC(of->slot, of->c0 + c), of->r0 + r) : (Val){0};
				if (v.t == T_ERR)
					return v;
				if (v.t == T_NUM)
					num++, sum += v.d, lo = v.d < lo ? v.d : lo, hi = v.d > hi ? v.d : hi;
			}
		}
	if (!of) {   /* (and what's past where anything is, if nothing will do) */
		int i = 0;
		while (i < n && meets(b, &k[i], (Val){0}))
			i++;
		if (i == n)
			cnt += (int64_t)h * w - (int64_t)uh * uw;
		return val_num((double)cnt);
	}
	switch (f) {
	case F_AVERAGEIF: case F_AVERAGEIFS: return num ? val_num(sum / (double)num) : val_err(E_DIV0);
	case F_MAXIFS: return val_num(num ? hi : 0);
	case F_MINIFS: return val_num(num ? lo : 0);
	default: return val_num(sum);
	}
}

/* ---------- texts being made ---------- */

static struct { char *p; size_t n, cap; } made;
static void grow_by(const char *s, size_t n)
{
	if (made.n + n + 1 > made.cap && !(made.p = realloc(made.p, made.cap = (made.n + n + 1) * 2)))
		abort();
	memcpy(made.p + made.n, s, n), made.n += n;
}
static Val made_text(Book *b) { return made.n > 32767 * 4 ? val_err(E_VALUE) : val_str(b, made.p ? made.p : "", made.n); }

static size_t chars_to(const char *t, size_t l, double n)   /* (the bytes of its first n characters) */
{
	size_t i = 0;
	while (i < l && n >= 1) {
		int c;
		i += (size_t)letter_at(t + i, t + l, &c), n--;
	}
	return i;
}

static long chars(const char *t, size_t l)
{
	long n = 0;
	for (size_t i = 0; i < l; i++)
		n += ((unsigned char)t[i] & 0xc0) != 0x80;
	return n;
}

static Val texts(Book *b, int f, const Item *q, int n)
{
	char o[4][40], u[8];
	const char *t[4] = {"", "", "", ""};
	size_t l[4] = {0};
	Val e;
	double x = 1, y = 0;
	int c, d;
	for (int i = 0; i < n; i++) {
		if (q[i].v.t == T_ERR)
			return q[i].v;
		if (i < 4)
			t[i] = to_text(b, q[i].v, o[i], &l[i]);
	}
	made.n = 0;
	switch (f) {
	case F_LEN: return val_num((double)chars(t[0], l[0]));
	case F_LEFT: case F_RIGHT:
		if ((n > 1 && !to_num(b, q[1].v, &x, &e)) || (x < 0 && (e = val_err(E_VALUE), 1)))
			return e;
		if (f == F_LEFT)
			return val_str(b, t[0], chars_to(t[0], l[0], x));
		y = (double)chars(t[0], l[0]) - floor(x);
		x = y > 0 ? (double)chars_to(t[0], l[0], y) : 0;
		return val_str(b, t[0] + (size_t)x, l[0] - (size_t)x);
	case F_MID: case F_REPLACE: {
		if (!to_num(b, q[1].v, &x, &e) || !to_num(b, q[2].v, &y, &e))
			return e;
		if (x < 1 || y < 0)
			return val_err(E_VALUE);
		size_t a = chars_to(t[0], l[0], floor(x) - 1), z = a + chars_to(t[0] + a, l[0] - a, y);
		if (f == F_MID)
			return val_str(b, t[0] + a, z - a);
		grow_by(t[0], a), grow_by(t[3], l[3]), grow_by(t[0] + z, l[0] - z);
		return made_text(b);
	}
	case F_CONCATENATE:
		for (int i = 0; i < n; i++) {
			const char *s = to_text(b, q[i].v, o[0], &l[0]);
			grow_by(s, l[0]);
		}
		return made_text(b);
	case F_UPPER: case F_LOWER: case F_PROPER: {
		int in = 0;
		for (size_t i = 0; i < l[0];) {
			i += (size_t)letter_at(t[0] + i, t[0] + l[0], &c);
			d = f == F_UPPER || (f == F_PROPER && !in) ? (int)towupper((wint_t)c) : (int)towlower((wint_t)c);
			in = iswalpha((wint_t)c) != 0;
			grow_by(u, (size_t)utf8_put(d, u));
		}
		return made_text(b);
	}
	case F_TRIM:
		for (size_t i = 0; i < l[0]; i++)
			if (t[0][i] != ' ' || (made.n && made.p[made.n - 1] != ' '))
				grow_by(t[0] + i, 1);
		made.n -= made.n && made.p[made.n - 1] == ' ';
		return made_text(b);
	case F_CLEAN:
		for (size_t i = 0; i < l[0]; i++)
			if ((unsigned char)t[0][i] >= 32)
				grow_by(t[0] + i, 1);
		return made_text(b);
	case F_FIND: case F_SEARCH: {
		if (n > 2 && !to_num(b, q[2].v, &x, &e))
			return e;
		if (x < 1 || x > (double)chars(t[1], l[1]) + 1)
			return val_err(E_VALUE);
		size_t i = chars_to(t[1], l[1], x - 1);
		int wc = f == F_SEARCH && strpbrk(t[0], "*?~") != NULL;
		if (wc)
			grow_by(t[0], l[0]), grow_by("*", 1);
		for (; i <= l[1]; i++) {
			if (i < l[1] && ((unsigned char)t[1][i] & 0xc0) == 0x80)
				continue;
			if (wc ? wild(made.p, made.p + made.n, t[1] + i, t[1] + l[1]) : l[0] <= l[1] - i &&
			    (f == F_FIND ? !memcmp(t[1] + i, t[0], l[0]) : !text_cmp(t[1] + i, l[0], t[0], l[0])))
				return val_num((double)chars(t[1], i) + 1);
		}
		return val_err(E_VALUE);
	}
	case F_SUBSTITUTE: {
		if (n > 3 && (!to_num(b, q[3].v, &y, &e) || (y < 1 && (e = val_err(E_VALUE), 1))))
			return e;
		int k = 0;
		for (size_t i = 0; i < l[0];)
			if (l[1] && l[1] <= l[0] - i && !memcmp(t[0] + i, t[1], l[1])) {
				int this = ++k == (int)y || n < 4;
				grow_by(this ? t[2] : t[1], this ? l[2] : l[1]), i += l[1];
			} else
				grow_by(t[0] + i++, 1);
		return made_text(b);
	}
	case F_REPT:
		if (!to_num(b, q[1].v, &x, &e))
			return e;
		if (x < 0 || floor(x) * (double)l[0] > 131068)
			return val_err(E_VALUE);
		for (int i = 0; i < (int)x; i++)
			grow_by(t[0], l[0]);
		return made_text(b);
	case F_EXACT: return val_bool(l[0] == l[1] && !memcmp(t[0], t[1], l[0]));
	case F_CHAR: case F_UNICHAR:
		if (!to_num(b, q[0].v, &x, &e))
			return e;
		if (x < 1 || x >= (f == F_CHAR ? 256 : 0x110000) || (x >= 0xd800 && x < 0xe000))
			return val_err(E_VALUE);
		return val_str(b, u, (size_t)utf8_put(f == F_CHAR ? cp1252_in((unsigned)x) : (uint32_t)x, u));
	case F_CODE: case F_UNICODE:
		if (!l[0])
			return val_err(E_VALUE);
		letter_at(t[0], t[0] + l[0], &c);
		if (f == F_CODE && c > 255)
			c = cp1252_out((unsigned)c), c = c < 0 ? '?' : c;
		return val_num(c);
	case F_VALUE:
		return to_num(b, q[0].v, &x, &e) ? val_num(x) : e;
	case F_DATEVALUE: case F_TIMEVALUE:
		if (q[0].v.t != T_STR || !to_num(b, q[0].v, &x, &e))
			return val_err(E_VALUE);
		return val_num(f == F_DATEVALUE ? floor(x) : x - floor(x));
	case F_TEXT: {
		char fm[256], big[1024];
		size_t k = 0;
		Val v = q[0].v;
		if (v.t == T_STR && to_num(b, v, &x, &e))
			v = val_num(x);
		if (v.t == T_EMPTY)
			v = val_num(0);
		int quoted = 0;
		for (size_t i = 0; i < l[1] && k + 2 < sizeof fm; i++) {   /* (written the user's way: dd/mm/aaaa, 0,00) */
			char ch = t[1][i];
			quoted ^= ch == '"';
			if (!quoted && loc_pt() && (ch == 'a' || ch == 'A') && ((i + 1 < l[1] && (t[1][i + 1] | 32) == 'a') || (k && fm[k - 1] == 'y')))
				ch = 'y';
			else if (!quoted && loc_dec() == ',')
				ch = ch == ',' ? '.' : ch == '.' && i + 1 < l[1] && strchr("#0?", t[1][i + 1]) ? ',' : ch;
			fm[k++] = ch;
		}
		fm[k] = 0;
		if (!k)
			return val_str(b, "", 0);
		return val_str(b, big, (size_t)fmt_value(b, v, !strcasecmp(fm, "General") || !strcasecmp(fm, "Geral") ? "" : fm, big, sizeof big, NULL));
	}
	default: return q[0].v.t == T_STR ? q[0].v : val_str(b, "", 0);   /* (T) */
	}
}

/* ---------- days and money ---------- */

static int leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static int days_in(int y, int m) { return m == 2 ? 28 + leap(y) : m == 4 || m == 6 || m == 9 || m == 11 ? 30 : 31; }

double months_on(double day, double n, int end)
{
	int y, m, d, t;
	date_parts(day, &y, &m, &d, &t, &t, &t);
	double k = y * 12.0 + m - 1 + trunc(n);
	y = (int)floor(k / 12), m = (int)(k - y * 12.0) + 1;
	return date_make(y, m, end || d > days_in(y, m) ? days_in(y, m) : d);
}

static int iso_week(double day)
{
	int y, m, d, t, wd = (int)fmod(fmod(day + 5, 7) + 7, 7);   /* (Monday 0) */
	double th = day - wd + 3;
	date_parts(th, &y, &m, &d, &t, &t, &t);
	return (int)((th - date_make(y, 1, 1)) / 7) + 1;
}

static Val dates(Book *b, int f, const double *a, int n)
{
	int y, m, d, hh, mm, ss;
	double off = b->date1904, v = n ? a[0] : 0;
	time_t now = time(NULL);
	struct tm t;
	switch (f) {
	case F_TODAY: case F_NOW:
		localtime_r(&now, &t);
		return val_num(date_make(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday) - off + (f == F_NOW ? (t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec) / 86400.0 : 0));
	case F_DATE:
		if (fabs(a[0]) > 9999 || fabs(a[1]) > 1e5 || fabs(a[2]) > 1e7)
			return val_err(E_NUM);
		v = date_make((int)a[0] + (a[0] < 1900 ? 1900 : 0), (int)floor(a[1]), 1) + floor(a[2]) - 1 - off;
		return v < 0 ? val_err(E_NUM) : val_num(v);
	case F_TIME:
		v = (floor(a[0]) * 3600 + floor(a[1]) * 60 + floor(a[2])) / 86400;
		return v < 0 ? val_err(E_NUM) : val_num(v - floor(v));
	default: break;
	}
	v += off;
	if (v < 0 || v > 2958466)
		return val_err(E_NUM);
	date_parts(v, &y, &m, &d, &hh, &mm, &ss);
	int wd = (int)fmod(floor(v) + 6, 7);   /* (Sunday 0) */
	switch (f) {
	case F_YEAR: return val_num(y);
	case F_MONTH: return val_num(m);
	case F_DAY: return val_num(d);
	case F_HOUR: return val_num(hh);
	case F_MINUTE: return val_num(mm);
	case F_SECOND: return val_num(ss);
	case F_WEEKDAY: {
		int k = n > 1 ? (int)a[1] : 1;
		if (k == 3)
			return val_num((wd + 6) % 7);
		int first = k == 1 ? 0 : k == 2 ? 1 : k >= 11 && k <= 17 ? (k - 10) % 7 : -1;
		return first < 0 ? val_err(E_NUM) : val_num((wd - first + 7) % 7 + 1);
	}
	case F_WEEKNUM: {
		int k = n > 1 ? (int)a[1] : 1, first = k == 1 ? 0 : k == 2 ? 1 : k >= 11 && k <= 17 ? (k - 10) % 7 : -1;
		if (k == 21)
			return val_num(iso_week(floor(v)));
		if (first < 0)
			return val_err(E_NUM);
		double jan = date_make(y, 1, 1);
		int jw = ((int)fmod(jan + 6, 7) - first + 7) % 7;
		return val_num(floor((floor(v) - jan + jw) / 7) + 1);
	}
	case F_ISOWEEKNUM: return val_num(iso_week(floor(v)));
	case F_EDATE: case F_EOMONTH:
		if (fabs(a[1]) > 120000)
			return val_err(E_NUM);
		v = months_on(floor(v), a[1], f == F_EOMONTH) - off;
		return v < 0 ? val_err(E_NUM) : val_num(v);
	case F_DAYS: return val_num(floor(a[0]) - floor(a[1]));
	case F_DAYS360: {
		int y2, m2, d2, x;
		date_parts(floor(a[1] + off), &y2, &m2, &d2, &x, &x, &x);
		int two = n > 2 && a[2] != 0;   /* (Europe's way: both ends the same) */
		d = d > 30 || (!two && m == 2 && d == days_in(y, m)) ? 30 : d;
		if (d2 == 31)
			two || d == 30 ? (d2 = 30) : (d2 = 1, m2++);
		return val_num((y2 - y) * 360 + (m2 - m) * 30 + d2 - d);
	}
	default: return val_err(E_VALUE);
	}
}

static Val between(Book *b, double from, double to, const char *u)   /* (DATEDIF) */
{
	int y, m, d, y2, m2, d2, t;
	if (from > to || from < 0)
		return val_err(E_NUM);
	date_parts(floor(from + b->date1904), &y, &m, &d, &t, &t, &t), date_parts(floor(to + b->date1904), &y2, &m2, &d2, &t, &t, &t);
	int months = (y2 - y) * 12 + m2 - m - (d2 < d);
	if (!strcasecmp(u, "d")) return val_num(floor(to) - floor(from));
	if (!strcasecmp(u, "m")) return val_num(months);
	if (!strcasecmp(u, "y") || !strcasecmp(u, "a")) return val_num(months / 12);
	if (!strcasecmp(u, "ym")) return val_num(months % 12);
	if (!strcasecmp(u, "md")) return val_num(d2 >= d ? d2 - d : date_make(y2, m2, d2) - months_on(date_make(y, m, d), months, 0));
	if (!strcasecmp(u, "yd")) return val_num(date_make(y2, m2, d2) - date_make(y2 - (m2 < m || (m2 == m && d2 < d)), m, d));
	return val_err(E_NUM);
}

static Val workdays(Book *b, int f, const Item *q, int n)
{
	double from, to;
	Val e;
	if (!to_num(b, q[0].v, &from, &e) || !to_num(b, q[1].v, &to, &e))
		return e;
	from = floor(from);
	Nums hol = n > 2 ? numbers(b, &q[2], 1) : (Nums){0};
	if (hol.e.t == T_ERR || from < 0 || from > 3e6 || fabs(to) > 3e6) {
		free(hol.v);
		return hol.e.t == T_ERR ? hol.e : val_err(E_NUM);
	}
	double off = b->date1904, r = 0;
	int step = f == F_NETWORKDAYS ? (floor(to) >= from ? 1 : -1) : to < 0 ? -1 : 1;
	double left = f == F_NETWORKDAYS ? fabs(floor(to) - from) + 1 : fabs(trunc(to)), day = f == F_NETWORKDAYS ? from - step : from;
	while (left > 0) {
		day += step;
		int wd = (int)fmod(day + off + 6, 7), work = wd != 0 && wd != 6;
		for (int i = 0; work && i < hol.n; i++)
			work = floor(hol.v[i]) != day;
		r += work ? step : 0;
		left -= f == F_NETWORKDAYS || work;
		if (day < 0)
			break;
	}
	free(hol.v);
	return day < 0 && f == F_WORKDAY ? val_err(E_NUM) : val_num(f == F_NETWORKDAYS ? r : day);
}

static double pmt(double r, double n, double pv, double fv, int due)
{
	if (r == 0)
		return -(pv + fv) / n;
	double g = pow(1 + r, n);
	return -(pv * g + fv) * r / ((g - 1) * (due ? 1 + r : 1));
}
static double worth(double r, double n, double p, double pv, int due)   /* (FV) */
{
	double more = r > -1 ? expm1(n * log1p(r)) : pow(1 + r, n) - 1;   /* (what's gained: a hair of a rate isn't lost in it) */
	return r == 0 ? -(pv + p * n) : -(pv * (1 + more) + p * (due ? 1 + r : 1) * more / r);
}

static Val money(int f, const double *a, int n)
{
	double r = a[0], x = n > 3 ? a[3] : 0, v;
	int due = n > 4 && a[4] != 0;
	switch (f) {
	case F_PMT: return a[1] == 0 ? val_err(E_NUM) : val_num(pmt(r, a[1], a[2], x, due));
	case F_FV: return val_num(worth(r, a[1], a[2], x, due));
	case F_PV: {
		double g = pow(1 + r, a[1]);
		return val_num(r == 0 ? -(x + a[2] * a[1]) : -(x + a[2] * (due ? 1 + r : 1) * (g - 1) / r) / g);
	}
	case F_NPER: {
		double p = a[1] * (due ? 1 + r : 1);
		if (r == 0)
			return a[1] == 0 ? val_err(E_DIV0) : val_num(-(a[2] + x) / a[1]);
		v = (p - x * r) / (p + a[2] * r);
		return v <= 0 ? val_err(E_NUM) : val_num(log(v) / log(1 + r));
	}
	case F_IPMT: case F_PPMT: {
		double fv = n > 4 ? a[4] : 0, per = a[1], nper = a[2], pv = a[3];
		due = n > 5 && a[5] != 0;
		if (per < 1 || per > nper)
			return val_err(E_NUM);
		double p = pmt(r, nper, pv, fv, due), i = due && per == 1 ? 0 : worth(r, per - 1, p, pv, due) * r;
		if (due && per > 1)
			i = (worth(r, per - 2, p, pv, 1) - p) * r;
		return val_num(f == F_IPMT ? i : p - i);
	}
	case F_RATE: {
		double nper = a[0], p = a[1], pv = a[2], g = n > 5 ? a[5] : 0.1;
		if (nper <= 0)
			return val_err(E_NUM);
		for (int k = 0; k < 100; k++) {
			double h = fabs(g) * 1e-6 + 1e-9, y = -worth(g, nper, p, pv, due) + x, y2 = -worth(g + h, nper, p, pv, due) + x, s = (y2 - y) / h;
			if (s == 0 || !isfinite(s))
				break;
			double next = g - y / s;
			next = next <= -1 ? (g - 1) / 2 : next;
			if (fabs(next - g) < 1e-12)
				return val_num(fabs(next) < 1e-12 ? 0 : next);
			g = next;
		}
		return val_err(E_NUM);
	}
	case F_SLN: return a[2] == 0 ? val_err(E_DIV0) : val_num((a[0] - a[1]) / a[2]);
	case F_EFFECT: return r <= 0 || a[1] < 1 ? val_err(E_NUM) : val_num(pow(1 + r / floor(a[1]), floor(a[1])) - 1);
	default: return r <= 0 || a[1] < 1 ? val_err(E_NUM) : val_num((pow(1 + r, 1 / floor(a[1])) - 1) * floor(a[1]));
	}
}

static double worth_now(const Nums *o, double r)
{
	double s = 0, g = 1;
	for (int i = 0; i < o->n; i++, g *= 1 + r)
		s += o->v[i] / g;
	return s;
}

static Val irr(const Nums *o, double g)
{
	int up = 0, down = 0;
	for (int i = 0; i < o->n; i++)
		up |= o->v[i] > 0, down |= o->v[i] < 0;
	if (!up || !down)
		return val_err(E_NUM);
	for (int k = 0; k < 60; k++) {
		double h = 1e-7, y = worth_now(o, g), s = (worth_now(o, g + h) - y) / h, next = g - y / s;
		if (!isfinite(next) || next <= -1)
			break;
		if (fabs(next - g) < 1e-12)
			return val_num(next);
		g = next;
	}
	double lo = -0.9999, hi = 1;   /* (halved between where it's one side of nothing and the other) */
	while (hi < 1e6 && (worth_now(o, lo) > 0) == (worth_now(o, hi) > 0))
		hi *= 2;
	if (hi >= 1e6)
		return val_err(E_NUM);
	for (int k = 0; k < 200; k++) {
		double m = (lo + hi) / 2;
		if ((worth_now(o, m) > 0) == (worth_now(o, lo) > 0))
			lo = m;
		else
			hi = m;
	}
	return val_num(lo);
}

/* ---------- the rest: numbers in, a number out ---------- */

static double gcd(double a, double b)
{
	while (b >= 1) {
		double t = fmod(a, b);
		a = b, b = t;
	}
	return a;
}

static double chance(Book *b)
{
	static int sown;
	if (!sown)
		sown = 1, b->seed ^= (uint64_t)time(NULL) * 2654435761u;
	b->seed ^= b->seed << 13, b->seed ^= b->seed >> 7, b->seed ^= b->seed << 17;
	return (double)(b->seed >> 11) / 9007199254740992.0;
}

static Val sums(Book *b, int f, const double *a, int n)
{
	double x = n ? a[0] : 0, y = n > 1 ? a[1] : 0, r;
	switch (f) {
	case F_PI: return val_num(M_PI);
	case F_RAND: return val_num(chance(b));
	case F_RANDBETWEEN: x = ceil(x), y = floor(y); return x > y ? val_err(E_NUM) : val_num(x + floor(chance(b) * (y - x + 1)));
	case F_ROUND: return val_num(rounded(x, y > 400 ? 400 : y < -400 ? -400 : (int)y));
	case F_ROUNDUP: return val_num(cut(x, y > 400 ? 400 : y < -400 ? -400 : (int)y, 1));
	case F_ROUNDDOWN: case F_TRUNC: return val_num(cut(x, y > 400 ? 400 : y < -400 ? -400 : (int)y, 0));
	case F_INT: r = round(x); return val_num(near_same(x, r) ? r : floor(x));
	case F_ABS: return val_num(fabs(x));
	case F_SQRT: return x < 0 ? val_err(E_NUM) : val_num(sqrt(x));
	case F_MOD:
		if (y == 0)
			return val_err(E_DIV0);
		r = x - y * floor(x / y);
		return val_num(fabs(r) < fabs(x) * 1e-15 || near_same(r, y) ? 0 : r);
	case F_QUOTIENT: return y == 0 ? val_err(E_DIV0) : val_num(trunc(x / y));
	case F_POWER: return x == 0 && y == 0 ? val_err(E_NUM) : x == 0 && y < 0 ? val_err(E_DIV0) : val_num(pow(x, y));
	case F_EXP: return val_num(exp(x));
	case F_LN: return x <= 0 ? val_err(E_NUM) : val_num(log(x));
	case F_LOG10: return x <= 0 ? val_err(E_NUM) : val_num(log10(x));
	case F_LOG:
		y = n > 1 ? y : 10;
		return x <= 0 || y <= 0 ? val_err(E_NUM) : y == 1 ? val_err(E_DIV0) : val_num(y == 10 ? log10(x) : y == 2 ? log2(x) : log(x) / log(y));
	case F_SIN: return val_num(sin(x));
	case F_COS: return val_num(cos(x));
	case F_TAN: return val_num(tan(x));
	case F_ASIN: return fabs(x) > 1 ? val_err(E_NUM) : val_num(asin(x));
	case F_ACOS: return fabs(x) > 1 ? val_err(E_NUM) : val_num(acos(x));
	case F_ATAN: return val_num(atan(x));
	case F_ATAN2: return x == 0 && y == 0 ? val_err(E_DIV0) : val_num(atan2(y, x));
	case F_SINH: return val_num(sinh(x));
	case F_COSH: return val_num(cosh(x));
	case F_TANH: return val_num(tanh(x));
	case F_DEGREES: return val_num(x * 180 / M_PI);
	case F_RADIANS: return val_num(x * M_PI / 180);
	case F_SIGN: return val_num((x > 0) - (x < 0));
	case F_CEILING: case F_FLOOR:
		if (y == 0)
			return f == F_FLOOR && x != 0 ? val_err(E_DIV0) : val_num(0);
		if (x > 0 && y < 0)
			return val_err(E_NUM);
		r = x / y;
		if (near_same(r, round(r)))
			return val_num(round(r) * y);
		return val_num((f == F_CEILING ? ceil(r) : floor(r)) * y);
	case F_MROUND: return y == 0 ? val_num(0) : x * y < 0 ? val_err(E_NUM) : val_num(rounded(x / y, 0) * y);
	case F_EVEN: r = ceil(fabs(x) / 2) * 2; return val_num(x < 0 ? -r : r);
	case F_ODD: r = ceil((fabs(x) + 1) / 2) * 2 - 1; return val_num(x < 0 ? -r : r);
	case F_FACT:
		if (x < 0 || x >= 171)
			return val_err(E_NUM);
		for (r = 1; x >= 2; x--)
			r *= floor(x);
		return val_num(r);
	case F_COMBIN:
		x = floor(x), y = floor(y);
		if (x < 0 || y < 0 || y > x)
			return val_err(E_NUM);
		y = y > x - y ? x - y : y, r = 1;
		for (int i = 1; i <= y && isfinite(r); i++)
			r = round(r * (x - y + i) / i);
		return val_num(r);
	case F_ISEVEN: case F_ISODD: return val_bool((fmod(trunc(fabs(x)), 2) == 0) == (f == F_ISEVEN));
	default: return val_err(E_NAME);
	}
}

/* functions of single values */
static Val scalar(const Ctx *x, int f, const Item *q, int n)
{
	Book *b = x->b;
	double a[8] = {0};
	Val v = n ? q[0].v : (Val){0}, e;
	switch (f) {
	case F_TRUE: case F_FALSE: return val_bool(f == F_TRUE);
	case F_NA: return val_err(E_NA);
	case F_IFERROR: return v.t == T_ERR ? q[1].v : v;
	case F_IFNA: return v.t == T_ERR && v.s == E_NA ? q[1].v : v;
	case F_ISBLANK: return val_bool(v.t == T_EMPTY);
	case F_ISNUMBER: return val_bool(v.t == T_NUM);
	case F_ISTEXT: return val_bool(v.t == T_STR);
	case F_ISNONTEXT: return val_bool(v.t != T_STR);
	case F_ISLOGICAL: return val_bool(v.t == T_BOOL);
	case F_ISERROR: return val_bool(v.t == T_ERR);
	case F_ISERR: return val_bool(v.t == T_ERR && v.s != E_NA);
	case F_ISNA: return val_bool(v.t == T_ERR && v.s == E_NA);
	case F_N: return v.t == T_NUM || v.t == T_ERR ? v : val_num(v.t == T_BOOL ? v.s : 0);
	case F_HYPERLINK: return q[n - 1].v;
	case F_IFS:
		for (int i = 0; i + 1 < n; i += 2) {
			if (!to_num(b, q[i].v, &a[0], &e))
				return e;
			if (a[0] != 0)
				return q[i + 1].v;
		}
		return val_err(E_NA);
	case F_SWITCH:
		if (v.t == T_ERR)
			return v;
		for (int i = 1; i + 1 < n; i += 2)
			if (q[i].v.t != T_ERR && (v.t == q[i].v.t || v.t == T_EMPTY || q[i].v.t == T_EMPTY) && !compare(b, v, q[i].v))
				return q[i + 1].v;
		return n % 2 ? val_err(E_NA) : q[n - 1].v;
	case F_IF:   /* (for each of a range: elsewhere it's jumps) */
		if (!to_num(b, v, &a[0], &e))
			return e;
		return a[0] != 0 ? q[1].v : n > 2 ? q[2].v : val_bool(0);
	case F_DATEDIF: {
		char o[40];
		size_t l;
		if (!to_num(b, v, &a[0], &e) || !to_num(b, q[1].v, &a[1], &e))
			return e;
		return between(b, a[0], a[1], to_text(b, q[2].v, o, &l));
	}
	case F_ADDRESS: {
		char o[64], c[16], *z;
		for (int i = 0; i < (n > 3 ? 3 : n); i++)
			if (!to_num(b, q[i].v, &a[i], &e))
				return e;
		int k = n > 2 && q[2].v.t ? (int)a[2] : 1;
		if (a[0] < 1 || a[1] < 1 || a[0] > ROWS || a[1] > COLS || k < 1 || k > 4)
			return val_err(E_VALUE);
		cell_name(c, sizeof c, 0, (int)a[1] - 1);
		z = c + strlen(c) - 1, *z = 0;
		snprintf(o, sizeof o, "%s%s%s%d", k == 1 || k == 3 ? "$" : "", c, k < 3 ? "$" : "", (int)a[0]);
		if (n > 4 && q[4].v.t == T_STR) {
			char *nm = sheet_written(b->str[q[4].v.s]);
			made.n = 0, grow_by(nm, strlen(nm)), grow_by("!", 1), grow_by(o, strlen(o)), free(nm);
			return made_text(b);
		}
		return val_str(b, o, strlen(o));
	}
	default: break;
	}
	if ((f >= F_LEN && f <= F_T) || f == F_DATEVALUE || f == F_TIMEVALUE)
		return texts(b, f, q, n);
	for (int i = 0; i < n && i < 8; i++)
		if (!to_num(b, q[i].v, &a[i], &e))
			return e;
	if (f == F_NOT)
		return val_bool(a[0] == 0);
	if (f >= F_TODAY && f <= F_DAYS360)
		return dates(b, f, a, n);
	if (f >= F_PMT && f <= F_NOMINAL)
		return money(f, a, n);
	return sums(b, f, a, n);
}

/* ---------- functions of ranges, each its own ---------- */

static Item subtotal(Book *b, const Item *q, int n)
{
	double a = 0;
	Val e = {0};
	static const int as[12] = {0, F_AVERAGE, F_COUNT, F_COUNTA, F_MAX, F_MIN, F_PRODUCT, F_STDEV, F_STDEVP, F_SUM, F_VAR, F_VARP};
	if (!to_num(b, q[0].v, &a, &e))
		return value(e);
	int k = (int)a > 100 ? (int)a - 100 : (int)a;
	if (k < 1 || k > 11)
		return ERR(E_VALUE);
	unseen = (int)a > 100 ? HID_FILTER | HID_HAND : HID_FILTER;
	Val o = as[k] == F_STDEV || as[k] == F_STDEVP || as[k] >= F_VAR ? statistic(b, as[k], q + 1, n - 1) : aggregate(b, as[k], q + 1, n - 1, 1);
	unseen = 0;
	return value(o);
}

static Item rank(Book *b, const Item *q, int n)
{
	double a = 0, c = 0;
	Val e = {0};
	if (!to_num(b, q[0].v, &a, &e) || (n > 2 && !to_num(b, q[2].v, &c, &e)))
		return value(e);
	Nums o = numbers(b, &q[1], 1);
	int k = 1, there = 0;
	for (int i = 0; i < o.n; i++)
		there |= o.v[i] == a, k += c != 0 ? o.v[i] < a : o.v[i] > a;
	free(o.v);
	return o.e.t == T_ERR ? value(o.e) : there ? NUM(k) : ERR(E_NA);
}

static Item count_blank(const Book *b, const Item *q)
{
	int h, w;
	int64_t k = 0;
	used(b, &q[0], &h, &w);
	for (int i = 0; i < h; i++)
		for (int j = 0; j < w; j++) {
			Val v = at(b, &q[0], i, j);
			k += v.t == T_EMPTY || (v.t == T_STR && !b->slen[v.s]);
		}
	return NUM((double)(k + (int64_t)high(&q[0]) * wide(&q[0]) - (int64_t)h * w));
}

static Item sum_product(const Book *b, const Item *q, int n)
{
	double d = 0;
	int h = 1, w = 1;
	for (int i = 0; i < n; i++) {
		int u, z;
		if (i && (full_h(&q[i]) != full_h(&q[0]) || full_w(&q[i]) != full_w(&q[0])))
			return ERR(E_VALUE);
		used(b, &q[i], &u, &z);
		h = u > h ? u : h, w = z > w ? z : w;
	}
	for (int i = 0; i < h; i++)
		for (int j = 0; j < w; j++) {
			double p = 1;
			for (int k = 0; k < n; k++) {
				Val v = at(b, &q[k], i, j);
				if (v.t == T_ERR)
					return value(v);
				p *= v.t == T_NUM ? v.d : 0;
			}
			d += p;
		}
	return NUM(d);
}

/* AND, OR and XOR */
static Item all_or_any(Book *b, int f, const Item *q, int n)
{
	double a = 0;
	Val e = {0};
	int r = f == F_AND, any = 0;
	for (int i = 0; i < n; i++) {
		int h, w;
		used(b, &q[i], &h, &w);
		for (int k = 0; k < h; k++)
			for (int j = 0; j < w; j++) {
				Val v = at(b, &q[i], k, j);
				if (q[i].k != K_VAL && (v.t == T_EMPTY || v.t == T_STR))
					continue;
				if (!to_num(b, v, &a, &e))
					return value(e);
				any = 1, r = f == F_AND ? r && a != 0 : f == F_OR ? r || a != 0 : r ^ (a != 0);
			}
	}
	return any ? value(val_bool(r)) : ERR(E_VALUE);
}

/* GCD and LCM */
static Item divisors(Book *b, int f, const Item *q, int n)
{
	Val e = {0};
	Nums o = numbers(b, q, n);
	double r = f == F_LCM;
	e = o.e;
	for (int i = 0; i < o.n; i++) {
		double v = floor(o.v[i]);
		if (v < 0)
			e = val_err(E_NUM);
		r = f == F_GCD ? gcd(r, v) : v == 0 ? 0 : r * v / gcd(r, v);
	}
	free(o.v);
	return e.t == T_ERR ? value(e) : NUM(r);
}

static Item texts_joined(Book *b, int f, const Item *q, int n)
{
	double a = 0;
	Val e = {0};
	char o[40], s[40];
	size_t l, sl = 0;
	const char *sp = "";
	int from = 0, some = 0;
	if (f == F_TEXTJOIN) {
		sp = to_text(b, q[0].v, s, &sl), from = 2;
		if (!to_num(b, q[1].v, &a, &e))
			return value(e);
	}
	made.n = 0;
	for (int i = from; i < n; i++) {
		int h, w;
		used(b, &q[i], &h, &w);
		for (int k = 0; k < h; k++)
			for (int j = 0; j < w; j++) {
				Val v = at(b, &q[i], k, j);
				if (v.t == T_ERR)
					return value(v);
				const char *t = to_text(b, v, o, &l);
				if (!l && a != 0)
					continue;
				if (some++)
					grow_by(sp, sl);
				grow_by(t, l);
			}
	}
	return value(made_text(b));
}

/* VLOOKUP and HLOOKUP */
static Item table_lookup(Book *b, int f, const Item *q, int n)
{
	double a = 0, c = 0;
	Val e = {0};
	int down = f == F_VLOOKUP;
	if (q[0].v.t == T_ERR)
		return value(q[0].v);
	if (q[1].k == K_VAL)
		return ERR(E_NA);
	c = 1;
	if (!to_num(b, q[2].v, &a, &e) || (n > 3 && !to_num(b, q[3].v, &c, &e)))
		return value(e);
	if (a < 1)
		return ERR(E_VALUE);
	if (trunc(a) > (down ? wide(&q[1]) : high(&q[1])))
		return ERR(E_REF);
	int i = look(b, q[0].v, &q[1], down, c != 0, 0, 0);
	return i < 0 ? ERR(E_NA) : value(down ? at(b, &q[1], i, (int)a - 1) : at(b, &q[1], (int)a - 1, i));
}

static Item lookup(Book *b, const Item *q, int n)
{
	if (q[0].v.t == T_ERR)
		return value(q[0].v);
	int down = high(&q[1]) >= wide(&q[1]), i = look(b, q[0].v, &q[1], down, 1, 0, 0);
	if (i < 0)
		return ERR(E_NA);
	if (n < 3)
		return value(down ? at(b, &q[1], i, wide(&q[1]) - 1) : at(b, &q[1], high(&q[1]) - 1, i));
	return value(high(&q[2]) >= wide(&q[2]) ? at(b, &q[2], i, 0) : at(b, &q[2], 0, i));
}

static Item xlookup(const Ctx *x, const Item *q, int n)
{
	Book *b = x->b;
	double c = 0, d = 0;
	Val e = {0};
	if (q[0].v.t == T_ERR)
		return value(q[0].v);
	c = 0, d = 1;
	if ((n > 4 && q[4].v.t && !to_num(b, q[4].v, &c, &e)) || (n > 5 && !to_num(b, q[5].v, &d, &e)))
		return value(e);
	int down = high(&q[1]) >= wide(&q[1]), i = -1, h, w, u;
	if (c == 0 || c == 2)
		i = look(b, q[0].v, &q[1], down, 0, d < 0, c == 0);
	else {   /* (the same, or the next smaller or larger, in no order) */
		Val best = {0};
		used(b, &q[1], &h, &w), u = down ? h : w;
		for (int k = 0; k < u; k++) {
			Val v = down ? at(b, &q[1], k, 0) : at(b, &q[1], 0, k);
			int s = v.t != q[0].v.t ? 2 : compare(b, v, q[0].v);
			if (!s) {
				i = k;
				break;
			}
			if (s != 2 && (c < 0 ? s < 0 : s > 0) && (i < 0 || (c < 0 ? compare(b, v, best) > 0 : compare(b, v, best) < 0)))
				i = k, best = v;
		}
	}
	if (i < 0)
		return n > 3 && q[3].v.t ? value(q[3].v) : ERR(E_NA);
	if (q[2].k == K_RANGE)   /* (all of its row, when there's more than one) */
		return down ? range_of(x, q[2].slot, q[2].r0 + i, q[2].c0, q[2].r0 + i, q[2].c1) : range_of(x, q[2].slot, q[2].r0, q[2].c0 + i, q[2].r1, q[2].c0 + i);
	return value(down ? at(b, &q[2], i, 0) : at(b, &q[2], 0, i));
}

static Item index_of(const Ctx *x, const Item *q, int n)
{
	Book *b = x->b;
	double a = 0, c = 0;
	Val e = {0};
	if (!to_num(b, q[1].v, &a, &e) || (n > 2 && !to_num(b, q[2].v, &c, &e)))
		return value(e);
	if (q[0].v.t == T_ERR && q[0].k < K_RANGE)
		return value(q[0].v);
	int h = high(&q[0]), w = wide(&q[0]), i = (int)a, j = (int)c;
	if (n < 3 && h == 1)
		j = i, i = w > 1 || i == 0 ? 1 : i;
	else if (n < 3)
		j = w == 1 ? 1 : 0;
	if (i < 0 || j < 0)
		return ERR(E_VALUE);
	if (i > h || j > w)
		return ERR(E_REF);
	if (q[0].k == K_ARR || q[0].k == K_VAL)
		return value(at(b, &q[0], i ? i - 1 : 0, j ? j - 1 : 0));
	if (i && j)
		return cell_of(x, q[0].slot, q[0].r0 + i - 1, q[0].c0 + j - 1);
	return range_of(x, q[0].slot, i ? q[0].r0 + i - 1 : q[0].r0, j ? q[0].c0 + j - 1 : q[0].c0, i ? q[0].r0 + i - 1 : q[0].r1, j ? q[0].c0 + j - 1 : q[0].c1);
}

static Item match(Book *b, const Item *q, int n)
{
	double c = 0;
	Val e = {0};
	c = 1;
	if (q[0].v.t == T_ERR)
		return value(q[0].v);
	if (n > 2 && !to_num(b, q[2].v, &c, &e))
		return value(e);
	if (high(&q[1]) > 1 && wide(&q[1]) > 1)
		return ERR(E_NA);
	int i = look(b, q[0].v, &q[1], high(&q[1]) > 1, c > 0 ? 1 : c < 0 ? -1 : 0, 0, 0);
	return i < 0 ? ERR(E_NA) : NUM(i + 1);
}

static Item row_or_column(const Ctx *x, int f, const Item *q, int n)
{
	int row = f == F_ROW;
	if (!n || q[0].v.t == T_EMPTY)
		if (!n || q[0].k == K_VAL)
			return NUM(row ? x->r + 1 : COL(x->gc) + 1);
	if (q[0].k == K_VAL || q[0].k == K_ARR)
		return ERR(E_VALUE);
	int k = row ? high(&q[0]) : wide(&q[0]);
	if (k > 1 && k < ROWS) {   /* (each of them, where each is wanted) */
		Item o = {.k = K_ARR, .r1 = row ? k - 1 : 0, .c1 = row ? 0 : k - 1};
		if (!(o.a = hold((size_t)k)))
			return ERR(E_VALUE);
		for (int i = 0; i < k; i++)
			o.a[i] = val_num((row ? q[0].r0 : q[0].c0) + i + 1);
		return o;
	}
	return NUM(row ? q[0].r0 + 1 : q[0].c0 + 1);
}

static Item offset(const Ctx *x, const Item *q, int n)
{
	Book *b = x->b;
	double a = 0, c = 0;
	Val e = {0};
	double h = high(&q[0]), w = wide(&q[0]);
	if (q[0].k != K_REF && q[0].k != K_RANGE)
		return ERR(E_VALUE);
	if (!to_num(b, q[1].v, &a, &e) || !to_num(b, q[2].v, &c, &e) || (n > 3 && q[3].v.t && !to_num(b, q[3].v, &h, &e)) || (n > 4 && q[4].v.t && !to_num(b, q[4].v, &w, &e)))
		return value(e);
	double r0 = q[0].r0 + trunc(a), c0 = q[0].c0 + trunc(c);
	h = trunc(h), w = trunc(w);
	if (h == 0 || w == 0 || r0 < 0 || c0 < 0 || r0 >= ROWS || c0 >= COLS || fabs(h) > ROWS || fabs(w) > COLS)
		return ERR(E_REF);
	if (h == 1 && w == 1)
		return cell_of(x, q[0].slot, (int)r0, (int)c0);
	Item o = range_of(x, q[0].slot, (int)r0, (int)c0, (int)(r0 + h + (h < 0 ? 1 : -1)), (int)(c0 + w + (w < 0 ? 1 : -1)));
	if (o.k == K_RANGE)
		ready(x, &o);
	return o;
}

static Item indirect(const Ctx *x, const Item *q)
{
	Book *b = x->b;
	if (q[0].v.t != T_STR)
		return q[0].v.t == T_ERR ? value(q[0].v) : ERR(E_REF);
	int64_t k = formula_compile(b, b->str[q[0].v.s], x->r, x->gc, D_LOCAL);
	const Formula *g = k < 0 ? NULL : &b->f[k];
	if (!g || (g->n != 1 && g->n != 2) || (g->code[0].op != O_REF && g->code[0].op != O_RANGE) || g->code[0].fl & DEAD)
		return ERR(E_REF);
	const Op *o = g->code, *z = &g->code[g->n - 1];
	int slot = o->n ? o->n - 1 : SLOT(x->gc), r0 = o->a + (o->fl & ABS_R ? 0 : x->r), c0 = o->b + (o->fl & ABS_C ? 0 : COL(x->gc));
	if (g->n == 1)
		return cell_of(x, slot, r0, c0);
	Item t = range_of(x, slot, r0, c0, z->a + (z->fl & ABS_R ? 0 : x->r), z->b + (z->fl & ABS_C ? 0 : COL(x->gc)));
	if (t.k == K_RANGE)
		ready(x, &t);
	return t;
}

/* NPV */
static Item net_worth(Book *b, const Item *q, int n)
{
	double a = 0, d = 0;
	Val e = {0};
	if (!to_num(b, q[0].v, &a, &e))
		return value(e);
	Nums o = numbers(b, q + 1, n - 1);
	d = a == -1 ? NAN : worth_now(&o, a) / (1 + a);
	free(o.v);
	return o.e.t == T_ERR ? value(o.e) : isnan(d) ? ERR(E_DIV0) : NUM(d);
}

/* IRR */
static Item rate_of_return(Book *b, const Item *q, int n)
{
	double a = 0;
	Val e = {0};
	a = 0.1;
	if (n > 1 && !to_num(b, q[1].v, &a, &e))
		return value(e);
	Nums o = numbers(b, q, 1);
	Val v = o.e.t == T_ERR ? o.e : irr(&o, a);
	free(o.v);
	return value(v);
}

/* SUMIF and AVERAGEIF: only where the cells to be added begin matters. They go as far as those looked at */
static Item sum_where(const Ctx *x, int f, const Item *q, int n)
{
	const Item *of = n > 2 && q[2].k != K_VAL ? &q[2] : &q[0];
	if (of->k == K_REF || of->k == K_RANGE) {
		Item t = {.k = K_RANGE, .slot = of->slot, .r0 = of->r0, .c0 = of->c0, .r1 = of->r0 + high(&q[0]) - 1, .c1 = of->c0 + wide(&q[0]) - 1};
		ready(x, &t);
	}
	return *x->need ? value((Val){0}) : value(conditional(x->b, f, of, q, 1));
}

/* functions of ranges */
static Item whole(const Ctx *x, int f, Item *q, int n)
{
	Book *b = x->b;
	double a = 0;
	Val e = {0};
	switch (f) {
	case F_SUM: case F_AVERAGE: case F_MIN: case F_MAX: case F_COUNT: case F_COUNTA: case F_PRODUCT: case F_SUMSQ:
		return value(aggregate(b, f, q, n, 0));
	case F_STDEV: case F_STDEVP: case F_VAR: case F_VARP: case F_MEDIAN: case F_MODE: case F_LARGE: case F_SMALL: case F_PERCENTILE:
	case F_QUARTILE: case F_GEOMEAN:
		return value(statistic(b, f, q, n));
	case F_CORREL: case F_SLOPE: case F_INTERCEPT: return value(pairs(b, f, q));
	case F_SUBTOTAL: return subtotal(b, q, n);
	case F_RANK: return rank(b, q, n);
	case F_COUNTBLANK: return count_blank(b, q);
	case F_SUMPRODUCT: return sum_product(b, q, n);
	case F_SUMIF: case F_AVERAGEIF: return sum_where(x, f, q, n);
	case F_COUNTIF: return value(conditional(b, f, NULL, q, 1));
	case F_COUNTIFS: return n % 2 ? ERR(E_VALUE) : value(conditional(b, f, NULL, q, n / 2));
	case F_SUMIFS: case F_AVERAGEIFS: case F_MAXIFS: case F_MINIFS:
		return n % 2 == 0 || q[0].k == K_VAL ? ERR(E_VALUE) : value(conditional(b, f, &q[0], q + 1, n / 2));
	case F_AND: case F_OR: case F_XOR: return all_or_any(b, f, q, n);
	case F_CHOOSE:
		if (!to_num(b, q[0].v, &a, &e))
			return value(e);
		return a < 1 || a >= n ? ERR(E_VALUE) : q[(int)a];
	case F_GCD: case F_LCM: return divisors(b, f, q, n);
	case F_CONCAT: case F_TEXTJOIN: return texts_joined(b, f, q, n);
	case F_NETWORKDAYS: case F_WORKDAY: return value(workdays(b, f, q, n));
	case F_VLOOKUP: case F_HLOOKUP: return table_lookup(b, f, q, n);
	case F_LOOKUP: return lookup(b, q, n);
	case F_XLOOKUP: return xlookup(x, q, n);
	case F_INDEX: return index_of(x, q, n);
	case F_MATCH: return match(b, q, n);
	case F_ROW: case F_COLUMN: return row_or_column(x, f, q, n);
	case F_ROWS: return NUM(high(&q[0]));
	case F_COLUMNS: return NUM(wide(&q[0]));
	case F_OFFSET: return offset(x, q, n);
	case F_INDIRECT: return indirect(x, q);
	case F_NPV: return net_worth(b, q, n);
	case F_IRR: return rate_of_return(b, q, n);
	default: return value(scalar(x, f, q, n));
	}
}

static int wants(const char *sig, int i)   /* (%: a range and a value, in turn) */
{
	size_t l = strlen(sig);
	const char *p = strchr(sig, '%');
	if (p && i >= p - sig)
		return (i - (int)(p - sig)) % 2 ? 's' : 'r';
	return sig[i < (int)l ? i : (int)l - 1];
}

static Val binary(const Ctx *x, int op, Val a, Val b)
{
	double p, q;
	Val e;
	Book *k = x->b;
	if (a.t == T_ERR)
		return a;
	if (b.t == T_ERR)
		return b;
	if (op == O_CAT) {
		char o[2][40];
		size_t l[2];
		const char *s = to_text(k, a, o[0], &l[0]), *t = to_text(k, b, o[1], &l[1]);
		made.n = 0;
		grow_by(s, l[0]), grow_by(t, l[1]);
		return made_text(k);
	}
	if (op >= O_EQ && op <= O_GE) {
		int c = compare(k, a, b);
		return val_bool(op == O_EQ ? !c : op == O_NE ? c != 0 : op == O_LT ? c < 0 : op == O_LE ? c <= 0 : op == O_GT ? c > 0 : c >= 0);
	}
	if (!to_num(k, a, &p, &e) || !to_num(k, b, &q, &e))
		return e;
	switch (op) {
	case O_ADD: return val_num(plus(p, q));
	case O_SUB: return val_num(plus(p, -q));
	case O_MUL: return val_num(p * q);
	case O_DIV: return q == 0 ? val_err(E_DIV0) : val_num(p / q);
	default: return p == 0 && q == 0 ? val_err(E_NUM) : p == 0 && q < 0 ? val_err(E_DIV0) : val_num(pow(p, q));
	}
}

/* a step done for each cell of the ranges in it (op: an operator; -1: the function f) */
static Item each(const Ctx *x, int op, int f, const char *sig, const Item *q, int n)
{
	int h = 1, w = 1, hh = 1, ww = 1;
	for (int i = 0; i < n; i++)
		if (many(&q[i]) && (op >= 0 || wants(sig, i) == 's' || f == F_IF)) {
			int a, z;
			h = full_h(&q[i]) > h ? full_h(&q[i]) : h, w = full_w(&q[i]) > w ? full_w(&q[i]) : w;
			used(x->b, &q[i], &a, &z);
			hh = a > hh ? a : hh, ww = z > ww ? z : ww;
		}
	int all = (h == ROWS) | (w == COLS) << 1;
	h = h == ROWS ? hh : h, w = w == COLS ? ww : w;
	Item o = {.k = K_ARR, .r1 = h - 1, .c1 = w - 1, .all = all};
	if (!(o.a = hold((size_t)h * (size_t)w)))
		return ERR(E_VALUE);
	Item *t = calloc((size_t)n, sizeof *t);
	for (int i = 0; t && i < h; i++)
		for (int j = 0; j < w; j++) {
			for (int k = 0; k < n; k++)
				t[k] = op < 0 && wants(sig, k) != 's' && f != F_IF ? q[k] : value(at(x->b, &q[k], i, j));
			Item r = op < 0 ? whole(x, f, t, n) : (Item){0};   /* (one that comes to a cell, or several, as XLOOKUP's does: this one's of them) */
			Val v = op == O_NEG ? binary(x, O_SUB, val_num(0), t[0].v) : op == O_PCT ? binary(x, O_DIV, t[0].v, val_num(100))
			        : op >= 0 ? binary(x, op, t[0].v, t[1].v) : at(x->b, &r, i, j);
			o.a[(size_t)i * (size_t)w + (size_t)j] = v;
		}
	free(t);
	return o;
}

static Item function(const Ctx *x, const Op *o, Item *q)
{
	int n = o->n;
	if (o->fl == NOFN)
		return ERR(E_NAME);
	const Fn *f = &functions[o->fl];
	int spread = 0;
	for (int i = 0; i < n; i++) {
		int w = wants(f->sig, i);
		if (w == 'r' && q[i].k == K_VAL)
			return q[i].v.t == T_ERR ? q[i] : ERR(E_VALUE);
		if ((w == 's' || (f->id == F_IF && o->a)) && many(&q[i])) {
			if (o->a)
				spread = 1;
			else
				q[i] = value(single(x, &q[i]));
		}
	}
	return spread ? each(x, -1, f->id, f->sig, q, n) : whole(x, f->id, q, n);
}

/* (each range once, however many read it: often it's the same column for all) */
uint64_t formula_reads(Book *b, const Formula *f, int r, int gc)
{
	static struct { const Book *b; long when; int slot, r0, c0, r1, c1; uint64_t h; } last[8];
	static int next;
	Ctx x = {b, r, gc, NULL};
	uint64_t h = 1469598103934665603ull;
	for (int i = 0; i < f->n; i++) {
		const Op *o = &f->code[i], *p = o;
		if (o->op != O_REF && o->op != O_RANGE)
			continue;
		if (o->op == O_RANGE)
			p = &f->code[++i];
		Item q = o->fl & DEAD ? ERR(E_REF) : range_of(&x, o->n ? o->n - 1 : SLOT(gc), o->a + (o->fl & ABS_R ? 0 : r), o->b + (o->fl & ABS_C ? 0 : COL(gc)),
		                                              p->a + (p->fl & ABS_R ? 0 : r), p->b + (p->fl & ABS_C ? 0 : COL(gc)));
		uint64_t k = 0;
		int at = -1;
		for (int j = 0; j < 8 && q.k == K_RANGE; j++)
			if (last[j].b == b && last[j].when == b->reading && last[j].slot == q.slot && last[j].r0 == q.r0 && last[j].c0 == q.c0 && last[j].r1 == q.r1 && last[j].c1 == q.c1)
				at = j, k = last[j].h;
		if (at < 0 && q.k == K_RANGE) {
			const Tab *t = b->tab[q.slot];
			for (int c = q.c0; c <= q.c1 && c < t->ncol; c++) {
				k = (k ^ 0x9e3779b97f4a7c15ull) * 1099511628211ull;
				for (int n = q.r0 >> 8; n <= q.r1 >> 8 && n < t->col[c].nb; n++) {
					const Block *z = t->col[c].b[n];
					int e = n == q.r1 >> 8 ? q.r1 & 255 : 255;
					for (int j = n == q.r0 >> 8 ? q.r0 & 255 : 0; z && j <= e; j++)
						if (z->t[j]) {   /* (an empty one put in between changes nothing) */
							uint64_t d;
							memcpy(&d, &z->v[j], 8);
							k = (k ^ d ^ (uint64_t)z->t[j] << 56) * 1099511628211ull, k ^= k >> 29;
							k = (k ^ (z->s ? z->s[j] : 0)) * 1099511628211ull;
						}
				}
			}
			last[next].b = b, last[next].when = b->reading, last[next].slot = q.slot, last[next].r0 = q.r0, last[next].c0 = q.c0;
			last[next].r1 = q.r1, last[next].c1 = q.c1, last[next].h = k, next = (next + 1) & 7;
		}
		h = (h ^ (k + (q.k != K_RANGE))) * 1099511628211ull, h ^= h >> 31;
	}
	return h;
}

Val formula_eval(Book *b, const Formula *fp, int r, int gc, int *need)
{
	Ctx x = {b, r, gc, need};
	static Item st[600];
	const Op *code = fp->code;   /* (INDIRECT compiles: the list of formulas may move, not their code) */
	int n = 0, len = fp->n;
	Val e;
	for (int i = 0; i < len && n < 590; i++) {
		const Op *o = &code[i];
		Item *a = st + n - 1;
		switch (o->op) {
		case O_NUM: st[n++] = value((Val){T_NUM, 0, o->d}); break;
		case O_STR: st[n++] = value((Val){T_STR, (uint32_t)o->a, 0}); break;
		case O_BOOL: st[n++] = value(val_bool(o->a)); break;
		case O_ERR: st[n++] = ERR((uint32_t)o->a); break;
		case O_MISSING: st[n++] = value((Val){0}); break;
		case O_REF:
			if (o->fl & DEAD)
				st[n++] = ERR(E_REF);
			else
				st[n++] = cell_of(&x, o->n ? o->n - 1 : SLOT(gc), o->a + (o->fl & ABS_R ? 0 : r), o->b + (o->fl & ABS_C ? 0 : COL(gc)));
			break;
		case O_RANGE: {
			const Op *p = &code[++i];
			if (o->fl & DEAD) {
				st[n++] = ERR(E_REF);
				break;
			}
			Item q = range_of(&x, o->n ? o->n - 1 : SLOT(gc), o->a + (o->fl & ABS_R ? 0 : r), o->b + (o->fl & ABS_C ? 0 : COL(gc)),
			                  p->a + (p->fl & ABS_R ? 0 : r), p->b + (p->fl & ABS_C ? 0 : COL(gc)));
			if (q.k == K_RANGE)
				ready(&x, &q);
			st[n++] = q;
			break;
		}
		case O_JFALSE: {
			double d;
			Val v = single(&x, a);
			n--;
			if (!to_num(b, v, &d, &e)) {   /* (an error: it's what the IF is) */
				st[n++] = value(e);
				i = code[o->a - 1].a - 1;
			} else if (d == 0)
				i = o->a - 1;
			break;
		}
		case O_JMP: i = o->a - 1; break;
		case O_POS: break;
		case O_CALL: n -= o->n, st[n] = function(&x, o, st + n), n++; break;
		case O_NEG: case O_PCT:
			if (o->a && many(a))
				*a = each(&x, o->op, 0, "", a, 1);
			else
				*a = value(o->op == O_NEG ? binary(&x, O_SUB, val_num(0), single(&x, a)) : binary(&x, O_DIV, single(&x, a), val_num(100)));
			break;
		default:
			a--, n--;
			if (o->a && (many(a) || many(a + 1)))
				*a = each(&x, o->op, 0, "", a, 2);
			else
				*a = value(binary(&x, o->op, single(&x, a), single(&x, a + 1)));
		}
		if (*need) {
			let_go();
			return (Val){0};
		}
	}
	Val v = n == 1 ? single(&x, &st[0]) : val_err(E_VALUE);
	let_go();
	return v.t == T_EMPTY ? val_num(0) : v;
}
