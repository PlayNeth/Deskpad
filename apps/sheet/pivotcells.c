/* The cells a pivot table has once it's worked out again: their words, their order, how they look (pivotjob.h). */
#include "pivotjob.h"

#include <langinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- its words ---------- */

/* how a level's numbers look, or its dates: as they did, else the dates as they do in the source */
static uint16_t own_look(Job *j, const Shown *t, int a, int l, int day)
{
	uint16_t st = t->look[a][l][day];
	if (!day || st)
		return st;
	Style s = {0};
	s.fmt = j->f[t->ax[a].fld[l]].day_fmt;
	s.fmt = s.fmt ? s.fmt : book_fmt(j->b, loc_date());
	return book_style(j->b, &s);
}

static size_t item_text(Job *j, const Shown *t, int a, int l, int x, char *out, size_t n)   /* (an item's name, as it's shown) */
{
	int f = t->ax[a].fld[l];
	if (f == VALUES)
		return (size_t)snprintf(out, n, "%s", t->data[x].name);
	const Item *i = x < t->f[f].nplace && t->f[f].place[x] >= 0 ? &t->f[f].it[t->f[f].place[x]] : NULL;
	const Thing *v = &j->f[f].v[x];
	if (i && i->cap)
		snprintf(out, n, "%s", i->cap);
	else if (v->kind == KD_NONE)
		snprintf(out, n, "%s", t->blank ? t->blank : _("(blank)"));
	else
		fmt_value(j->b, v->v, v->kind == KD_STR ? "" : j->b->fmt[j->b->style[own_look(j, t, a, l, v->kind == KD_DATE)].fmt], out, n, NULL);
	return strlen(out);
}

static int ends(const char *s, size_t n, const char *with, size_t k) { return k && n >= k && !memcmp(s + n - k, with, k); }

/* the words it has now ("Grand Total", "East Total", "(blank)"), whatever language they're in: the new ones say the same */
void learn(Job *j, Shown *t)
{
	Book *b = j->b;
	char s[1024], own[1024];
	for (int a = 0; a < 2; a++) {
		const Axis *x = &t->ax[a];
		uint64_t seen[2] = {0, 0};
		for (int turn = 0; turn < 2; turn++)   /* (the looks of the items first: how a subtotal's is written goes by them) */
			for (int i = 0; i < t->was[a].n; i++) {
				const Line *l = &t->was[a].v[i];
				int path[DEEP];
				if (l->t == L_BLANK || (!l->dep && l->t != L_GRAND) || (l->t == L_ITEM) == turn)
					continue;
				path_of(x, &t->old.t[a], l, path);
				for (int k = l->t == L_ITEM ? l->from : l->dep ? l->dep - 1 : 0; k < (l->dep ? l->dep : 1); k++) {
					Cell c = a ? book_get(b, GC(t->slot, t->q.c0 + t->labels + i), t->q.r0 + t->head - x->n + k) : book_get(b, GC(t->slot, t->q.c0 + x->col[k]), t->q.r0 + t->head + i);
					if (!turn) {
						int f = x->fld[k];
						const Thing *v = f == VALUES ? NULL : &j->f[f].v[path[k]];
						int day = v && v->kind == KD_DATE;
						if (v && (v->kind == KD_NUM || day) && !(seen[day] >> k & 1))
							t->look[a][k][day] = c.st, seen[day] |= 1ull << k;
						const Item *it = v ? &t->f[f].it[t->f[f].place[path[k]]] : NULL;
						if (v && !it->cap && v->kind == KD_NONE && c.v.t == T_STR && b->slen[c.v.s] && !t->blank)
							t->blank = kept_text(&j->h, b->str[c.v.s], b->slen[c.v.s]);
						t->typed |= v && !it->cap && (v->kind == KD_NUM || v->kind == KD_DATE) && c.v.t == T_STR;
						continue;
					}
					if (c.v.t != T_STR)
						continue;
					const char *w = b->str[c.v.s];
					size_t n = b->slen[c.v.s], m = l->d >= 0 && x->p >= l->dep ? strlen(t->data[l->d].name) : 0;
					if (l->t == L_GRAND) {
						if (!t->total[x->p >= 0] && (x->p < 0 || ends(w, n, t->data[l->d].name, strlen(t->data[l->d].name))))
							t->total[x->p >= 0] = kept_text(&j->h, w, x->p < 0 ? n : n - strlen(t->data[l->d].name));
						continue;
					}
					if (m && !ends(w, n, t->data[l->d].name, m))
						continue;
					n -= m;
					size_t o = item_text(j, t, a, k, path[k], own, sizeof own);
					snprintf(s, sizeof s, "%.*s", (int)(n < sizeof s ? n : 0), w);
					char **as = t->sub[l->fn][m > 0];
					const char *in = o && !as[0] ? strstr(s, own) : NULL;
					if (in && (in == s || !in[o]))
						as[0] = kept_text(&j->h, s, (size_t)(in - s)), as[1] = kept_text(&j->h, in + o, strlen(in + o));
				}
			}
	}
}

/* (a number's look isn't one for a date, nor the other way round, when the line it's like has the other) */
static uint16_t label_look(Job *j, const Shown *t, const Tree *k, int a, const Line *l, int at, uint16_t st)
{
	int path[DEEP], f = l->t == L_ITEM ? t->ax[a].fld[at] : VALUES;
	if (f == VALUES)
		return st;
	path_of(&t->ax[a], k, l, path);
	int kind = j->f[f].v[path[at]].kind;
	return (kind != KD_NUM && kind != KD_DATE) || (fmt_is_date(j->b->fmt[j->b->style[st].fmt]) != 0) == (kind == KD_DATE) ? st : own_look(j, t, a, at, kind == KD_DATE);
}

static Val label(Job *j, const Shown *t, const Tree *k, int a, const Line *l, int at)   /* (at: which level's) */
{
	char own[1024], s[2200];
	const Axis *x = &t->ax[a];
	int path[DEEP], multi = l->d >= 0 && x->p >= l->dep;
	const char *data = l->d >= 0 ? t->data[l->d].name : "";
	if (l->t == L_GRAND) {
		const char *cap = get(t->n, "grandTotalCaption"), *w = t->total[x->p >= 0];
		if (x->p >= 0 && !w)
			snprintf(s, sizeof s, _("Total %s"), data);
		else
			snprintf(s, sizeof s, "%.1000s%.1000s", w ? w : cap ? cap : _("Grand Total"), x->p >= 0 ? data : "");
		return val_str(j->b, s, strlen(s));
	}
	path_of(x, k, l, path);
	int f = x->fld[at];
	if (l->t == L_ITEM && f != VALUES) {
		const Thing *v = &j->f[f].v[path[at]];
		if (!t->f[f].it[t->f[f].place[path[at]]].cap && v->kind != KD_NONE && !(t->typed && (v->kind == KD_NUM || v->kind == KD_DATE)))
			return v->v;
	}
	item_text(j, t, a, at, path[at], own, sizeof own);
	if (l->t == L_ITEM)
		return val_str(j->b, own, strlen(own));
	char *const *w = t->sub[l->fn][multi];
	if (w[0])
		snprintf(s, sizeof s, "%.500s%s%.500s%.500s", w[0], own, w[1], multi ? data : "");
	else if (multi)
		snprintf(s, sizeof s, "%s %.1000s", own, data);
	else if (l->fn == FN_OWN)
		snprintf(s, sizeof s, _("%s Total"), own);
	else
		snprintf(s, sizeof s, "%s %s", own, _(fns[l->fn].label));
	return val_str(j->b, s, strlen(s));
}

/* ---------- its items as they are now ---------- */

static struct { Job *j; const CacheField *f; const Field *g; const int *rank; } its;

/* days and months go in their own order, before anything else */
static int day_rank(Book *b, uint32_t folded)
{
	static const char *const en[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug",
		"Sep", "Oct", "Nov", "Dec", "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
	static const nl_item own[] = {ABDAY_1, ABDAY_2, ABDAY_3, ABDAY_4, ABDAY_5, ABDAY_6, ABDAY_7, DAY_1, DAY_2, DAY_3, DAY_4, DAY_5, DAY_6, DAY_7, ABMON_1, ABMON_2, ABMON_3, ABMON_4, ABMON_5, ABMON_6, ABMON_7, ABMON_8,
		ABMON_9, ABMON_10, ABMON_11, ABMON_12, MON_1, MON_2, MON_3, MON_4, MON_5, MON_6, MON_7, MON_8, MON_9, MON_10, MON_11, MON_12};
	enum { WORDS = sizeof en / sizeof *en };
	static uint32_t id[2 * WORDS];
	static long of;
	if (of != b->id)
		for (int i = 0; i < 2 * WORDS; i++) {
			const char *w = i < WORDS ? en[i] : nl_langinfo(own[i - WORDS]);
			id[i] = val_folded(b, book_intern(b, w, strlen(w)));
		}
	of = b->id;
	for (int i = 0; i < 2 * WORDS; i++)
		if (id[i] == folded)
			return i + 1;
	return 0;
}

static int by_label(const void *a, const void *b)
{
	const Item *p = a, *q = b;
	const Thing *x = &its.f->v[p->x], *y = &its.f->v[q->x];
	static const int kinds[] = {[KD_NUM] = 0, [KD_DATE] = 0, [KD_STR] = 1, [KD_BOOL] = 2, [KD_ERR] = 3, [KD_NONE] = 4};
	int kx = p->cap ? 1 : kinds[x->kind], ky = q->cap ? 1 : kinds[y->kind], c;
	if (kx == 4 || ky == 4)   /* (the empty one's last, either way) */
		return kx != ky ? kx - ky : p->x - q->x;
	if (kx != ky)
		c = kx - ky;
	else if (!kx)
		c = (x->v.d > y->v.d) - (x->v.d < y->v.d);
	else if (kx == 1) {
		int rx = p->cap ? 0 : its.rank[p->x], ry = q->cap ? 0 : its.rank[q->x];
		const Book *k = its.j->b;
		c = rx || ry ? !rx ? 1 : !ry ? -1 : rx - ry : i18n_collate(p->cap ? p->cap : k->str[x->v.s], q->cap ? q->cap : k->str[y->v.s]);
	} else
		c = (int)x->v.s - (int)y->v.s;
	return c ? its.g->sort == 2 ? -c : c : p->x - q->x;
}

void items_now(Job *j, Shown *t, int i)
{
	Field *f = &t->f[i];
	const CacheField *c = &j->f[i];
	if (!f->nit && !f->axis)
		return;
	for (int x = c->nold; x < c->nv; x++) {
		Node *n = node(&j->h, NULL, "item");
		int hid = f->some_hid && !f->new_shown;   /* (some are hidden: those that are new are too, as Excel has it) */
		if (hid)
			set(&j->h, n, "h", "1");
		set_num(&j->h, n, "x", x);
		MORE(&j->h, f->it, f->nit);
		f->it[f->nit++] = (Item){x, hid, 0, NULL, n};
	}
	if (f->sort && f->nit > 1) {
		int *rank = take(&j->h, ((size_t)c->nv + 1) * sizeof *rank);
		for (int x = 0; get_on(t->n, "customListSort", 1) && x < c->nv; x++)
			rank[x] = c->v[x].kind == KD_STR ? day_rank(j->b, val_folded(j->b, c->v[x].v.s)) : 0;
		its.j = j, its.f = c, its.g = f, its.rank = rank;
		qsort(f->it, (size_t)f->nit, sizeof *f->it, by_label);
	}
	int *old = f->place, nold = f->nplace;
	f->place = take(&j->h, ((size_t)c->nv + 1) * sizeof *f->place), f->nplace = c->nv;
	for (int x = 0; x < c->nv; x++)
		f->place[x] = -1;
	for (int k = 0; k < f->nit; k++) {
		f->place[f->it[k].x] = k;
		set(&j->h, f->it[k].n, "m", c->here[f->it[k].x] ? NULL : "1");
	}
	/* (what else says an item by its place: the looks of parts of it, first) */
	int *to = take(&j->h, ((size_t)nold + 1) * sizeof *to);
	for (int x = 0; x < nold; x++)
		if (old[x] >= 0 && old[x] < nold)
			to[old[x]] = f->place[x] + 1;
	Node *stack[DEEP], *n = t->n;
	int depth = 0;
	for (; n;) {
		if (is(n, "reference") && get_num(n, "field", -1) == i)
			for (Node *k = n->kid; k; k = k->next) {
				int v = is(k, "x") ? get_num(k, "v", 0) : -1;
				if (v >= 0 && v < nold && to[v])
					set_num(&j->h, k, "v", to[v] - 1);
			}
		if (n->kid && !is(n, "items") && !is(n, "rowItems") && !is(n, "colItems") && depth < DEEP)
			stack[depth++] = n, n = n->kid;
		else {
			while (n && !n->next)
				n = depth ? stack[--depth] : NULL;
			n = n ? n->next : NULL;
		}
	}
	for (int k = 0; k < t->npage; k++)
		if (t->page[k].fld == i && t->page[k].x >= 0)
			set_num(&j->h, t->page[k].n, "item", f->place[t->page[k].x]);
}

int ready(Job *j, Shown *t)
{
	for (int k = 0; k < t->npage; k++)
		if (t->page[k].x >= 0 && !j->f[t->page[k].fld].here[t->page[k].x])
			return no(j, N_("What its filter shows isn't in the source any more: \"%s\"."), j->f[t->page[k].fld].name);
	for (int i = 0; i < j->nf; i++)
		if (t->f[i].axis == AX_ROW || t->f[i].axis == AX_COL)
			for (int x = 0; t->f[i].every && x < j->f[i].nv; x++)
				if (!j->f[i].here[x])
					return no(j, N_("It shows items that have no data."), NULL);
	return 1;
}

int every_shown(Job *j, const Shown *t, const Sums *s)
{
	for (int a = 0; a < 2; a++) {
		int lv = 0;
		for (int l = 0; l < t->ax[a].n; l++) {
			const Field *f = t->ax[a].fld[l] == VALUES ? NULL : &t->f[t->ax[a].fld[l]];
			if (!f)
				continue;
			int n = 0;
			for (int k = 0; f->every && k < f->nit; k++)
				n += !f->it[k].hid;
			for (int i = 0; f->every && i < s->t[a].n; i++)
				if (s->t[a].v[i].lv == lv && s->t[a].v[i].n != n)
					return no(j, N_("It shows items that have no data."), NULL);
			lv++;
		}
	}
	return 1;
}

/* ---------- its cells ---------- */

/* for each new line, the old one it's to look like: the same one, else one that's the same sort of thing */
static void likened(Job *j, Shown *t, int a)
{
	const Lines *was = &t->was[a], *now = &t->now[a];
	Key *k = keys(j, was);
	int *kinds = take(&j->h, ((size_t)was->n + 1) * sizeof *kinds), n = 0, last = -1;
	t->like[a] = take(&j->h, (size_t)now->n * sizeof *t->like[a]);
#define SORT(p, q) ((p)->t == (q)->t && (p)->fn == (q)->fn && (p)->dep == (q)->dep && (p)->d == (q)->d && (p)->vals == (q)->vals)
	for (int i = 0; i < was->n; i++) {
		int m = 0;
		while (m < n && !SORT(&was->v[kinds[m]], &was->v[i]))
			m++;
		if (m == n && n < 500)
			kinds[n++] = i;
	}
	for (int i = 0; i < now->n; i++) {
		const Line *l = &now->v[i];
		int lo = 0, hi = was->n, at = -1;
		while (lo < hi) {
			int m = (lo + hi) / 2;
			k[m].key < l->key ? (lo = m + 1) : (hi = m);
		}
		if (lo < was->n && k[lo].key == l->key && l->t != L_BLANK)
			at = k[lo].at;
		else if (last >= 0 && SORT(&was->v[last], l))
			at = last;
		for (int m = 0; m < n && at < 0; m++)
			at = SORT(&was->v[kinds[m]], l) ? kinds[m] : -1;
		for (int m = 0; m < n && at < 0; m++)   /* (nothing like it: any with values, or a label) */
			at = was->v[kinds[m]].t == L_ITEM && was->v[kinds[m]].d == l->d ? kinds[m] : -1;
		t->like[a][i] = last = at < 0 && was->n ? 0 : at;
	}
}

static uint16_t look_of(const Shown *t, const Book *b, int r, int c)   /* (r, c: in the new one) */
{
	int from_r = r < t->head ? r : t->like[0][r - t->head], from_c = c < t->labels ? c : t->like[1][c - t->labels];
	if (from_r < 0 || from_c < 0)
		return book_get(b, GC(t->slot, t->q.c0 + c), t->q.r0 + r).st;
	from_r += r < t->head ? 0 : t->head, from_c += c < t->labels ? 0 : t->labels;
	return book_get(b, GC(t->slot, t->q.c0 + from_c), t->q.r0 + from_r).st;
}

int cells_of(Job *j, Shown *t)
{
	const Axis *R = &t->ax[0], *C = &t->ax[1];
	int h = t->head + t->now[0].n, w = t->labels + t->now[1].n, h0 = t->head - C->n;
	if (t->q.r0 + h > ROWS || t->q.c0 + w > COLS)
		return no(j, N_("There's no room for it on the sheet."), NULL);
	if ((double)h * w > 3e7)
		return no(j, TOO_BIG, NULL);
	t->to = (Rect){t->q.r0, t->q.c0, t->q.r0 + h - 1, t->q.c0 + w - 1};
	size_t all = (size_t)h * (size_t)w;
	t->cell = take(&j->h, all * sizeof *t->cell), t->st = take(&j->h, all * sizeof *t->st), t->mine = take(&j->h, all);
	likened(j, t, 0), likened(j, t, 1);
	for (int r = 0; r < h; r++)
		for (int c = 0; c < w; c++)
			if (r >= t->head || (C->n && r >= h0 && c >= t->labels) || c > t->q.c1 - t->q.c0)
				t->mine[(size_t)r * (size_t)w + (size_t)c] = 1, t->st[(size_t)r * (size_t)w + (size_t)c] = look_of(t, j->b, r, c);
	if (!R->n && t->labels)   /* (one row alone: the data field's name beside it stays) */
		t->mine[(size_t)t->head * (size_t)w] = 0;
	for (int i = 0; i < t->now[0].n; i++) {
		const Line *l = &t->now[0].v[i];
		Val *row = &t->cell[(size_t)(t->head + i) * (size_t)w];
		uint16_t *look = &t->st[(size_t)(t->head + i) * (size_t)w];
		if (l->t != L_BLANK && R->n) {
			Line up = *l;
			up.t = L_ITEM;
			for (int k = 0; k < l->from && l->t != L_GRAND; k++)   /* (the outer ones again on each row, for fields that ask for it) */
				if (R->fld[k] != VALUES && t->f[R->fld[k]].fill && R->col[k] < R->col[l->from])
					row[R->col[k]] = label(j, t, &t->sums.t[0], 0, &up, k), look[R->col[k]] = label_look(j, t, &t->sums.t[0], 0, &up, k, look[R->col[k]]);
			for (int k = l->from; k < (l->dep ? l->dep : 1); k++)
				row[R->col[k]] = label(j, t, &t->sums.t[0], 0, l, k), look[R->col[k]] = label_look(j, t, &t->sums.t[0], 0, l, k, look[R->col[k]]);
		}
		if (l->t != L_BLANK)
			for (int c = 0; c < t->now[1].n; c++)
				row[t->labels + c] = value_at(j, t, &t->sums, l, &t->now[1].v[c]);
	}
	for (int i = 0; C->n && i < t->now[1].n; i++) {
		const Line *l = &t->now[1].v[i];
		for (int k = l->from; k < (l->dep ? l->dep : 1); k++) {
			size_t at = (size_t)(h0 + k) * (size_t)w + (size_t)(t->labels + i);
			t->cell[at] = label(j, t, &t->sums.t[1], 1, l, k), t->st[at] = label_look(j, t, &t->sums.t[1], 1, l, k, t->st[at]);
		}
	}
	return 1;
}

int meet(Rect a, Rect b) { return a.r0 <= b.r1 && b.r0 <= a.r1 && a.c0 <= b.c1 && b.c0 <= a.c1; }
int within(Rect a, int r, int c) { return r >= a.r0 && r <= a.r1 && c >= a.c0 && c <= a.c1; }

/* what's where it'd go */
int fits(Job *j, Shown *t)
{
	const Tab *in = j->b->tab[t->slot];
	int other = j->slot == t->slot && meet(j->src, t->to);
	for (int i = 0; i < in->ntable; i++)
		other |= meet(in->table[i].q, t->to);
	for (int i = 0; i < in->npivot; i++) {
		Rect q = in->pivot[i].q;
		for (int k = 0; k < j->nt; k++)
			q = j->t[k].slot == t->slot && j->t[k].at == i ? j->t[k].to : q;
		other |= i != t->at && !in->pivot[i].source && q.r1 >= q.r0 && q.c1 >= q.c0 && meet(q, t->to);
	}
	if (other)
		return no(j, N_("It would grow over its source, or over another table."), NULL);
	for (int i = 0; i < in->nmerge; i++)
		if (meet(in->merge[i], t->to) || meet(in->merge[i], t->q))
			return no(j, N_("There are merged cells in its way."), NULL);
	for (int c = t->to.c0; c <= t->to.c1 && !t->over; c++)
		for (int r = t->to.r0; r <= t->to.r1 && r <= in->maxrow; r++) {
			int own = 0;   /* (its own now, or those of another that goes with it: they're left) */
			while (own < j->nt && !(j->t[own].slot == t->slot && within(j->t[own].q, r, c)))
				own++;
			if (own < j->nt) {
				r = j->t[own].q.r1;
				continue;
			}
			if (!block_at(j->b, r, GC(t->slot, c))) {
				r |= 255;
				continue;
			}
			Cell k = book_get(j->b, GC(t->slot, c), r);
			if (k.v.t || k.f) {
				t->over = 1;
				break;
			}
		}
	return 1;
}
