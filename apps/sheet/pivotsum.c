/* Pivot tables worked out: their items' branches, what each pair of them comes to, and their lines (pivotjob.h). */
#include "pivotjob.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

const FnWord fns[FNS] = {{"sum", "sum", N_("Sum")}, {"count", "countA", N_("Count")}, {"average", "avg", N_("Average")}, {"max", "max", N_("Maximum")}, {"min", "min", N_("Minimum")},
	{"product", "product", "Product"}, {"countNums", "count", N_("Count")}, {"stdDev", "stdDev", "StdDev"}, {"stdDevp", "stdDevP", "StdDevp"}, {"var", "var", "Var"}, {"varp", "varP", "Varp"}};

/* ---------- worked out ---------- */

static int branch(Job *j, Tree *t, int up, int x, int make)
{
	if (!t->n) {
		MORE(&j->h, t->v, 0);
		t->v[t->n++] = (Branch){.up = -1, .x = -1, .h = 1};
	}
	if (up < 0)
		return 0;
	if ((uint32_t)t->n * 2 >= t->nslot) {
		t->nslot = t->nslot ? t->nslot * 2 : 64, t->slot = take(&j->h, t->nslot * sizeof *t->slot);
		for (int i = 1; i < t->n; i++) {
			uint32_t k = (uint32_t)t->v[i].h & (t->nslot - 1);
			while (t->slot[k])
				k = (k + 1) & (t->nslot - 1);
			t->slot[k] = i;
		}
	}
	uint64_t h = mix(t->v[up].h, (uint64_t)x);
	uint32_t k = (uint32_t)h & (t->nslot - 1);
	for (; t->slot[k]; k = (k + 1) & (t->nslot - 1))
		if (t->v[t->slot[k]].up == up && t->v[t->slot[k]].x == x)
			return t->slot[k];
	if (!make)
		return -1;
	MORE(&j->h, t->v, t->n);
	t->v[t->n] = (Branch){.up = up, .x = x, .lv = t->v[up].lv + 1, .h = h}, t->v[up].n++;
	return t->slot[k] = t->n++;
}

static Tally *pair(Job *j, Sums *s, int row, int col, int make)   /* (what a row's and a column's branches have in common; NULL: nothing) */
{
	uint64_t key = (uint64_t)row << 32 | (uint32_t)col;
	if (make && (uint32_t)s->n * 2 >= s->nslot) {
		s->nslot = s->nslot ? s->nslot * 2 : 256, s->slot = take(&j->h, s->nslot * sizeof *s->slot);
		for (int i = 0; i < s->n; i++) {
			uint32_t k = (uint32_t)mix(7, s->key[i]) & (s->nslot - 1);
			while (s->slot[k])
				k = (k + 1) & (s->nslot - 1);
			s->slot[k] = i + 1;
		}
	}
	if (!s->nslot)
		return NULL;
	uint32_t k = (uint32_t)mix(7, key) & (s->nslot - 1);
	for (; s->slot[k]; k = (k + 1) & (s->nslot - 1))
		if (s->key[s->slot[k] - 1] == key)
			return &s->v[(size_t)(s->slot[k] - 1) * (size_t)s->nd];
	if (!make)
		return NULL;
	MORE(&j->h, s->key, s->n), s->v = more(&j->h, s->v, (size_t)s->n, sizeof *s->v * (size_t)s->nd);
	s->key[s->n] = key, s->slot[k] = ++s->n;
	return &s->v[(size_t)(s->n - 1) * (size_t)s->nd];
}

static void tally(const Sums *s, Tally *a, Val v)
{
	if (!v.t)
		return;
	a->all++;
	if (v.t == T_ERR)
		a->err = a->err ? a->err : v.s;
	if (v.t != T_NUM)
		return;
	if (s->spread && a->n) {
		long double d = v.d - a->sum / a->n;
		a->m2 += d * d * a->n / (a->n + 1.0L);
	}
	if (s->prod)
		a->prod = a->n ? a->prod * v.d : v.d;
	a->lo = !a->n || v.d < a->lo ? v.d : a->lo, a->hi = !a->n || v.d > a->hi ? v.d : a->hi;
	a->sum += v.d, a->n++;
}

static void tally_join(const Sums *s, Tally *a, const Tally *b)   /* (what comes of all of both's values: never of their averages) */
{
	a->all += b->all, a->err = a->err ? a->err : b->err;
	if (!b->n)
		return;
	if (s->spread && a->n) {
		long double d = b->sum / b->n - a->sum / a->n;
		a->m2 += b->m2 + d * d * a->n * b->n / ((long double)a->n + b->n);
	} else
		a->m2 = b->m2;
	if (s->prod)
		a->prod = a->n ? a->prod * b->prod : b->prod;
	a->lo = !a->n || b->lo < a->lo ? b->lo : a->lo, a->hi = !a->n || b->hi > a->hi ? b->hi : a->hi;
	a->sum += b->sum, a->n += b->n;
}

static Val answer(const Tally *a, int fn)   /* (empty when there's nothing at all) */
{
	if (!a || !a->all)
		return (Val){0};
	if (fn == FN_COUNT || fn == FN_NUMS)
		return val_num(fn == FN_COUNT ? a->all : a->n);
	if (a->err)
		return val_err(a->err);
	long double d = 0, n = a->n;
	switch (fn) {
	case FN_SUM: d = a->sum; break;
	case FN_AVG: d = a->n ? a->sum / n : 0; break;
	case FN_MAX: d = a->hi; break;
	case FN_MIN: d = a->lo; break;
	case FN_PROD: d = a->prod; break;
	default: {
		int of = a->n - (fn == FN_SD || fn == FN_VAR);
		if (!a->n || of < 1)
			return val_err(E_DIV0);
		d = a->m2 / of, d = fn == FN_SD || fn == FN_SDP ? sqrtl(d) : d;
	}
	}
	double r = (double)d;
	return fn == FN_AVG && !a->n ? val_err(E_DIV0) : isfinite(r) ? val_num(r) : val_err(E_NUM);
}

/* all of a table's, from the file's copy of the source (old) or the source as it is */
int work_out(Job *j, Shown *t, Sums *s, int old)
{
	int n = old ? j->nwas : j->nnow, nout = 0, *of[2 * DEEP], lv[2] = {0, 0};
	struct { const int *at; const uint8_t *out; } *f = take(&j->h, (size_t)(j->nf + 1) * sizeof *f);
	*s = (Sums){.nd = t->nd};
	for (int i = 0; i < t->nd; i++)
		s->spread |= t->data[i].fn >= FN_SD, s->prod |= t->data[i].fn == FN_PROD;
	for (int a = 0; a < 2; a++) {
		for (int l = 0; l < t->ax[a].n; l++)
			if (t->ax[a].fld[l] != VALUES) {
				const Field *g = &t->f[t->ax[a].fld[l]];
				for (int k = 0; k < g->nfn; k++)
					s->spread |= g->fn[k] >= FN_SD && g->fn[k] < FNS, s->prod |= g->fn[k] == FN_PROD;
				of[a * DEEP + lv[a]++] = old ? j->f[t->ax[a].fld[l]].was : j->f[t->ax[a].fld[l]].now;
			}
		branch(j, &s->t[a], -1, 0, 1);
	}
	for (int i = 0; i < j->nf; i++) {   /* (what's left out: hidden items, and all but those a page field shows) */
		const Field *g = &t->f[i];
		int only = -1;
		for (int k = 0; k < t->npage; k++)
			only = t->page[k].fld == i && t->page[k].x >= 0 ? t->page[k].x : only;
		if (only < 0 && !g->some_hid)
			continue;
		uint8_t *out = take(&j->h, (size_t)j->f[i].nv + 1);
		for (int k = 0; k < j->f[i].nv; k++)
			out[k] = only >= 0 ? k != only : k < g->nplace && g->place[k] >= 0 && g->it[g->place[k]].hid;
		f[nout].at = old ? j->f[i].was : j->f[i].now, f[nout++].out = out;
	}
	int last[2] = {-1, -1};
	Tally *a = NULL;
	for (int r = 0; r < n; r++) {
		int out = 0, at[2] = {0, 0};
		for (int i = 0; i < nout && !out; i++)
			out = f[i].out[f[i].at[r]];
		if (out)
			continue;
		for (int k = 0; k < 2; k++)
			for (int l = 0; l < lv[k]; l++)
				at[k] = branch(j, &s->t[k], at[k], of[k * DEEP + l][r], 1);
		if (at[0] != last[0] || at[1] != last[1])
			a = pair(j, s, last[0] = at[0], last[1] = at[1], 1);
		for (int d = 0; d < t->nd; d++) {
			const CacheField *c = &j->f[t->data[d].fld];
			Val v = old ? c->was_v[r] : c->now_v[r];
			if (v.t == T_BOOL && t->data[d].fn != FN_COUNT && t->data[d].fn != FN_NUMS)
				return no(j, N_("There's a TRUE or a FALSE among the values of \"%s\"."), c->name);
			tally(s, &a[d], v);
		}
		if (s->t[0].n > ROWS || s->t[1].n > ROWS)
			return no(j, TOO_BIG, NULL);
	}
	int leaves = s->n;
	if ((double)leaves * (lv[0] + 1) * (lv[1] + 1) * t->nd > 2e7)
		return no(j, TOO_BIG, NULL);
	for (int i = 0; i < leaves; i++)   /* (and so all the totals) */
		for (int r = (int)(s->key[i] >> 32), r0 = r; r >= 0; r = s->t[0].v[r].up)
			for (int c = (int)(uint32_t)s->key[i], c0 = c; c >= 0; c = s->t[1].v[c].up)
				if (r != r0 || c != c0) {
					Tally *all = pair(j, s, r, c, 1);
					for (int d = 0; d < t->nd; d++)
						tally_join(s, &all[d], &s->v[(size_t)i * (size_t)t->nd + (size_t)d]);
				}
	return 1;
}

/* ---------- its lines ---------- */

static struct { const Field *f; const Tree *t; Val *total; } by;   /* (what's being put in order) */
static int by_place(const void *a, const void *b)
{
	const Branch *x = &by.t->v[*(const int *)a], *y = &by.t->v[*(const int *)b];
	if (by.total) {
		Val p = by.total[*(const int *)a], q = by.total[*(const int *)b];
		if (p.t != T_NUM || q.t != T_NUM) {   /* (those without a value last) */
			if ((p.t == T_NUM) != (q.t == T_NUM))
				return p.t == T_NUM ? -1 : 1;
		} else if (p.d != q.d)
			return (p.d < q.d) == (by.f->sort == 1) ? -1 : 1;
	}
	return by.f->place[x->x] - by.f->place[y->x];
}

static void in_order(Job *j, const Shown *t, Sums *s, int a)
{
	Tree *k = &s->t[a];
	int lv[DEEP], n = 0, at = 0;
	for (int l = 0; l < t->ax[a].n; l++)
		if (t->ax[a].fld[l] != VALUES)
			lv[n++] = t->ax[a].fld[l];
	k->kid = take(&j->h, (size_t)k->n * sizeof *k->kid);
	for (int i = 0; i < k->n; i++)
		k->v[i].first = at, at += k->v[i].n, k->v[i].n = 0;
	for (int i = 1; i < k->n; i++)
		k->kid[k->v[k->v[i].up].first + k->v[k->v[i].up].n++] = i;
	Val *total = NULL;
	for (int l = 0; l < n; l++)
		if (t->f[lv[l]].by >= 0) {
			total = total ? total : take(&j->h, (size_t)k->n * sizeof *total);
			for (int i = 0; i < k->n; i++)
				if (k->v[i].lv == l + 1) {
					const Tally *v = a ? pair(j, s, 0, i, 0) : pair(j, s, i, 0, 0);
					total[i] = answer(v ? &v[t->f[lv[l]].by] : NULL, t->data[t->f[lv[l]].by].fn);
				}
		}
	for (int i = 0; i < k->n; i++)
		if (k->v[i].n > 1) {
			by.f = &t->f[lv[k->v[i].lv]], by.t = k, by.total = by.f->by >= 0 ? total : NULL;
			qsort(k->kid + k->v[i].first, (size_t)k->v[i].n, sizeof *k->kid, by_place);
		}
}

static uint64_t line_key(const Tree *t, const Line *l)
{
	return l->t == L_BLANK ? 3 : mix(mix(t->v[l->b].h, (uint64_t)l->t << 16 | (uint64_t)l->fn << 8 | l->dep), (uint64_t)(l->d + 1));
}

/* what a line's in, from the outermost: items, and where the values are which of them */
void path_of(const Axis *x, const Tree *t, const Line *l, int *out)
{
	int b = l->b;
	for (int i = l->dep - 1; i >= 0; i--)
		if (i == x->p)
			out[i] = l->d;
		else
			out[i] = t->v[b].x, b = t->v[b].up;
}

typedef struct { Job *j; const Shown *t; int a; const Tree *k; Lines *to; int cur[DEEP], was[DEEP], nwas; } Laying;

static int line(Laying *g, Line l)
{
	int from = 0;
	if (l.t == L_ITEM)
		while (from < l.dep - 1 && from < g->nwas && g->cur[from] == g->was[from])
			from++;
	l.from = (uint8_t)(l.t == L_ITEM ? from : l.dep ? l.dep - 1 : 0);
	if (l.t == L_ITEM || l.t == L_SUB)
		memcpy(g->was, g->cur, (size_t)l.dep * sizeof *g->was), g->nwas = l.dep;
	l.key = line_key(g->k, &l);
	if (g->to->n >= (g->a ? COLS : ROWS))
		return no(g->j, N_("There's no room for it on the sheet."), NULL);
	MORE(&g->j->h, g->to->v, g->to->n);
	g->to->v[g->to->n++] = l;
	return 1;
}

static int level(Laying *g, int l, int b, int d)
{
	const Shown *t = g->t;
	const Axis *x = &t->ax[g->a];
	int here = x->fld[l] == VALUES, n = here ? t->nd : g->k->v[b].n, deeper = 0;
	const Field *f = here ? NULL : &t->f[x->fld[l]];
	for (int i = l + 1; i < x->n; i++)
		deeper |= x->fld[i] != VALUES;
	int inner = x->p > l, outline = !g->a && !t->flat && (here ? get_on(t->n, "outlineData", 0) : f->outline);
	int subs = here || !deeper ? 0 : f->nfn, top = !here && outline && f->top && subs == 1 && f->fn[0] == FN_OWN && !inner;   /* (another function's have lines of their own. Where a file hasn't those, it doesn't pass for the same) */
	for (int i = 0; i < n; i++) {
		int b2 = here ? b : g->k->kid[g->k->v[b].first + i], d2 = here ? i : d;
		g->cur[l] = here ? i : g->k->v[b2].x;
		int shut = !here && l < x->n - 1 && f->it[f->place[g->k->v[b2].x]].shut;
		if (shut && inner)
			return no(g->j, ODDLY, NULL);
		if (l == x->n - 1 || shut) {
			if (!line(g, (Line){.t = L_ITEM, .fn = FN_OWN, .vals = 1, .dep = (uint8_t)(l + 1), .d = d2, .b = b2}))
				return 0;
		} else {
			if (outline && !line(g, (Line){.t = L_ITEM, .fn = FN_OWN, .vals = (uint8_t)top, .dep = (uint8_t)(l + 1), .d = d2, .b = b2}))
				return 0;
			if (!level(g, l + 1, b2, d2))
				return 0;
			g->cur[l] = here ? i : g->k->v[b2].x;
			for (int k = 0; k < subs && !top; k++)
				for (int v = 0; v < (inner ? t->nd : 1); v++)
					if (!line(g, (Line){.t = L_SUB, .fn = (uint8_t)f->fn[k], .vals = 1, .dep = (uint8_t)(l + 1), .d = inner ? v : d2, .b = b2}))
						return 0;
		}
		if (!g->a && !here && f->gap && l < x->n - 1 && !line(g, (Line){.t = L_BLANK, .dep = (uint8_t)(l + 1), .d = d2, .b = b2}))
			return 0;
	}
	return 1;
}

int lay(Job *j, const Shown *t, Sums *s, int a, Lines *to)
{
	Laying g = {.j = j, .t = t, .a = a, .k = &s->t[a], .to = to};
	const Axis *x = &t->ax[a];
	*to = (Lines){0};
	in_order(j, t, s, a);
	if (!x->n)
		return line(&g, (Line){.t = L_ITEM, .fn = FN_OWN, .vals = 1, .d = -1});
	if (!level(&g, 0, 0, -1))
		return 0;
	if (x->n > (x->p >= 0) && !t->bare[a] && get_on(t->n, a ? "rowGrandTotals" : "colGrandTotals", 1))   /* (its rows' totals are a column) */
		for (int d = 0; d < (x->p >= 0 ? t->nd : 1); d++)
			if (!line(&g, (Line){.t = L_GRAND, .fn = FN_OWN, .vals = 1, .d = x->p >= 0 ? d : -1}))
				return 0;
	return 1;
}

/* its lines as the file says them. -1: it doesn't; 0: they aren't of what's in s (make: put there) */
static int lines_in(Job *j, const Shown *t, Sums *s, int a, Lines *to, int make)
{
	const Node *all = kid(t->n, a ? "colItems" : "rowItems");
	const Axis *x = &t->ax[a];
	int path[DEEP] = {0}, had = 0;
	*to = (Lines){0};
	if (!all)
		return -1;
	branch(j, &s->t[a], -1, 0, 1);
	for (const Node *k = all->kid; k; k = k->next) {
		if (!is(k, "i"))
			continue;
		const char *ty = get(k, "t");
		Line l = {.fn = FN_OWN, .d = -1};
		int n = get_num(k, "r", 0), from = n, i = get_num(k, "i", 0), d = -1;
		l.t = !ty || !strcmp(ty, "data") ? L_ITEM : !strcmp(ty, "grand") ? L_GRAND : !strcmp(ty, "blank") ? L_BLANK : L_SUB;
		if (l.t == L_SUB && strcmp(ty, "default")) {
			for (l.fn = 0; l.fn < FNS && strcmp(fns[l.fn].item, ty); l.fn++)
				;
			if (l.fn == FNS)
				return 0;
		}
		if (n < 0 || n > had || i < 0 || i >= t->nd)
			return 0;
		if (l.t == L_ITEM || l.t == L_SUB) {
			for (const Node *v = k->kid; v; v = v->next)
				if (is(v, "x")) {
					if (n >= x->n)
						return 0;
					path[n++] = get_num(v, "v", 0);
				}
			had = n;
			for (int q = 0; q < n; q++) {
				const Field *f = q == x->p ? NULL : &t->f[x->fld[q]];
				if (path[q] < 0 || path[q] >= (f ? f->nit : t->nd))
					return 0;
				if (!f)
					d = path[q];
				else if ((l.b = branch(j, &s->t[a], l.b, f->it[path[q]].x, make)) < 0)
					return 0;
			}
			l.dep = (uint8_t)n, l.from = (uint8_t)(from < n ? from : n ? n - 1 : 0);
		}
		l.d = d >= 0 ? d : x->p >= 0 && (l.t == L_GRAND || l.t == L_SUB) ? i : -1;
		l.key = line_key(&s->t[a], &l);
		if (to->n >= ROWS)
			return 0;
		MORE(&j->h, to->v, to->n);
		to->v[to->n++] = l;
	}
	return to->n > 0;
}

static int by_key(const void *a, const void *b)
{
	const Key *x = a, *y = b;
	return x->key != y->key ? x->key < y->key ? -1 : 1 : x->at - y->at;
}
Key *keys(Job *j, const Lines *l)
{
	Key *k = take(&j->h, ((size_t)l->n + 1) * sizeof *k);
	for (int i = 0; i < l->n; i++)
		k[i] = (Key){l->v[i].key, i};
	qsort(k, (size_t)l->n, sizeof *k, by_key);
	return k;
}

/* ---------- what it shows now, against what the file's copy of its source gives ---------- */

Val value_at(Job *j, const Shown *t, Sums *s, const Line *r, const Line *c)
{
	if (!r->vals || !c->vals)
		return (Val){0};
	int d = r->d >= 0 ? r->d : c->d >= 0 ? c->d : 0, fn = r->fn != FN_OWN ? r->fn : c->fn != FN_OWN ? c->fn : t->data[d].fn;
	const Tally *v = pair(j, s, r->b, c->b, 0);
	Val a = answer(v ? &v[d] : NULL, fn);
	if (!a.t)
		return t->none;
	return a.t == T_ERR && t->error ? *t->error ? val_str(j->b, t->error, strlen(t->error)) : (Val){0} : a;
}

static int alike(Val shown, Val mine, Val none)
{
	if (shown.t == T_NUM && mine.t == T_NUM)
		return fabs(shown.d - mine.d) <= 1e-9 * (fabs(shown.d) + fabs(mine.d)) + 1e-9;
	if (mine.t == T_ERR)   /* (some write it as text) */
		return shown.t != T_NUM;
	if (shown.t == mine.t && (!shown.t || shown.s == mine.s))
		return 1;
	int empty = !mine.t || (mine.t == none.t && mine.d == none.d && mine.s == none.s) || (mine.t == T_NUM && mine.d == 0);
	return empty && shown.t != T_ERR && (shown.t != T_NUM || shown.d == 0);
}

static int shows(Job *j, Shown *t)
{
	const Tab *in = j->b->tab[t->slot];
	int touched = pivot_still(j->b, t->slot, &in->pivot[t->at]) != 1;   /* (typed over: it can't be told by its cells) */
	for (int r = 0; r < t->was[0].n && !touched; r++)
		for (int c = 0; c < t->was[1].n; c++)
			if (!alike(book_val(j->b, GC(t->slot, t->q.c0 + t->labels + c), t->q.r0 + t->head + r), value_at(j, t, &t->old, &t->was[0].v[r], &t->was[1].v[c]), t->none))
				return 0;
	return 1;
}

static int sized(const Shown *t) { return t->was[0].n == t->q.r1 - t->q.r0 + 1 - t->head && t->was[1].n == t->q.c1 - t->q.c0 + 1 - t->labels; }

int prove(Job *j, Shown *t)
{
	int late = get_on(j->n, "refreshOnLoad", 0), said = 1;
	if (t->fresh || late || !j->proved) {   /* (known already, or there's nothing to tell by: its lines alone, to know what looks like what) */
		for (int a = 0; a < 2; a++)
			said &= lines_in(j, t, &t->old, a, &t->was[a], 1) > 0;
		if (!said || !sized(t)) {
			if (said && !late)
				return no(j, UNPROVED, NULL);
			t->was[0].n = t->was[1].n = 0;
		}
		for (int a = 0; a < 2; a++)   /* (which have values is seen by whether they have) */
			for (int i = 0; i < t->was[a].n; i++)
				for (int k = 0; k < (a ? 1 : t->was[1].n); k++)
					t->was[a].v[i].vals |= a || book_val(j->b, GC(t->slot, t->q.c0 + t->labels + k), t->q.r0 + t->head + i).t != T_EMPTY;
		return 1;
	}
	if (!work_out(j, t, &t->old, 1))
		return 0;
	int loose = !kid(t->n, "rowItems") && !kid(t->n, "colItems"), flat = t->flat;   /* (LibreOffice doesn't write its lines; nor that they aren't outlined, or have no total: whichever comes out as it is) */
	for (int go = 0; go < (loose ? 8 : 1); go++) {
		Lines mine[2], file[2];
		int ok = 1;
		t->flat = flat | (go & 1), t->bare[0] = go >> 1 & 1, t->bare[1] = go >> 2;
		if ((flat && go & 1) || (t->ax[0].n && columns_of(t) != t->labels))
			continue;
		for (int a = 0; a < 2; a++) {
			if (!lay(j, t, &t->old, a, &mine[a]))
				return 0;
			t->was[a] = mine[a];
			int k = lines_in(j, t, &t->old, a, &file[a], 0);
			if (k < 0)
				continue;
			ok &= k && file[a].n == mine[a].n;
			if (!ok)
				break;
			Key *p = keys(j, &mine[a]), *q = keys(j, &file[a]);
			for (int i = 0; i < mine[a].n && ok; i++) {
				ok = p[i].key == q[i].key;
				file[a].v[q[i].at].vals = mine[a].v[p[i].at].vals;
			}
			t->was[a] = file[a];
		}
		if (ok && sized(t) && shows(j, t))
			return 1;
	}
	return no(j, UNPROVED, NULL);
}
