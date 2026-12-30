/* Pivot tables' parts of the file written again (pivotjob.h). */
#include "pivotjob.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char xml_head[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

/* ---------- its parts, written ---------- */

static void lines_out(Job *j, Shown *t, int a)
{
	const Lines *l = &t->now[a];
	const Axis *x = &t->ax[a];
	Text o = {0};
	int path[DEEP];
	for (int i = 0; i < l->n; i++) {
		const Line *k = &l->v[i];
		int from = k->from, dep = k->dep ? k->dep : k->t == L_GRAND;
		add(&o, "<i");
		if (k->t)
			add(&o, " t=\""), add(&o, k->t == L_GRAND ? "grand" : k->t == L_BLANK ? "blank" : k->fn == FN_OWN ? "default" : fns[k->fn].item), add(&o, "\"");
		if (from)
			add(&o, " r=\""), add_num(&o, (unsigned)from), add(&o, "\"");
		if (k->d > 0)
			add(&o, " i=\""), add_num(&o, (unsigned)k->d), add(&o, "\"");
		add(&o, dep ? ">" : "/>");
		if (!dep)
			continue;
		if (k->dep)
			path_of(x, &t->sums.t[a], k, path);
		else
			path[0] = 0;
		for (int n = from; n < dep; n++) {
			int v = !k->dep || n == x->p ? path[n] : t->f[x->fld[n]].place[path[n]];
			if (v)
				add(&o, "<x v=\""), add_num(&o, (unsigned)v), add(&o, "\"/>");
			else
				add(&o, "<x/>");
		}
		add(&o, "</i>");
	}
	const char *name = a ? "colItems" : "rowItems";
	Node *n = kid(t->n, name);
	if (!n) {   /* (where it has to be: after the axis' fields, or what's before those) */
		static const char *const after[] = {"location", "pivotFields", "rowFields", "rowItems", "colFields"};
		Node *at = NULL;
		for (int i = 0; i < (a ? 5 : 3); i++) {
			Node *k = kid(t->n, after[i]);
			at = k ? k : at;
		}
		n = node(&j->h, NULL, name), n->next = at->next, at->next = n;
		t->n->last = t->n->last == at ? n : t->n->last;
	}
	n->text = kept_text(&j->h, text_of(&o), o.n), n->ntext = o.n, n->kid = NULL;
	set_num(&j->h, n, "count", l->n);
	free(o.p);
}

static void refs_moved(Job *j, Node *n, int depth)   /* (fields said by their places, when columns have been put in or taken out) */
{
	const char *k = field_said(n);
	for (int i = 0; i < 2; i++, k = is(n, "dataField") ? "baseField" : NULL) {
		int f = k && get(n, k) ? get_num(n, k, -1) : -1;
		if (f >= 0 && f < j->nto && j->to[f] >= 0)
			set_num(&j->h, n, k, j->to[f]);
	}
	for (Node *q = n->kid; q && depth < DEEP; q = q->next)
		if (q->name)
			refs_moved(j, q, depth + 1);
}

static void in_columns(Job *j, Node *in, Node **k, int n)   /* (each in its column's place; those of columns that are gone: gone) */
{
	in->kid = in->last = NULL;
	int count = 0;
	for (int c = 0; c <= j->src.c1 - j->src.c0; c++)
		for (int i = 0; i < n; i++)
			if (j->f[i].col == c) {
				k[i]->next = NULL, in->last = in->kid ? (in->last->next = k[i]) : (in->kid = k[i]), count++;
				break;
			}
	set_num(&j->h, in, "count", count);
}

void table_out(Job *j, Shown *t, int nf)
{
	char a[24], z[24], ref[52];
	cell_name(a, sizeof a, t->to.r0, t->to.c0), cell_name(z, sizeof z, t->to.r1, t->to.c1);
	snprintf(ref, sizeof ref, "%s:%s", a, z);
	set(&j->h, kid(t->n, "location"), "ref", strcmp(a, z) ? ref : a);
	for (int i = 0; i < nf; i++) {
		Field *f = &t->f[i];
		Node *all = kid(f->n, "items"), *rest = NULL;
		if (t->flat && f->axis == AX_ROW)   /* (what it is: so it's the same when Excel refreshes it) */
			set(&j->h, f->n, "outline", "0");
		if (!all || !f->nit)
			continue;
		int n = f->nit;
		Node *next;
		for (Node *k = all->kid; k; k = next) {   /* (its subtotals stay at the end) */
			next = k->next, k->next = NULL;
			const char *ty = is(k, "item") ? get(k, "t") : NULL;
			if (ty && strcmp(ty, "data"))
				k->next = rest, rest = k, n++;
		}
		all->kid = all->last = NULL;
		for (int k = 0; k < f->nit; k++)
			f->it[k].n->next = NULL, all->last = all->kid ? (all->last->next = f->it[k].n) : (all->kid = f->it[k].n);
		Node *back = NULL;
		for (; rest; rest = next)
			next = rest->next, rest->next = back, back = rest;
		if (back) {
			all->last->next = back;
			while (all->last->next)
				all->last = all->last->next;
		}
		set_num(&j->h, all, "count", n);
	}
	for (int a = 0; a < 2; a++)
		if (t->bare[a])
			set(&j->h, t->n, a ? "rowGrandTotals" : "colGrandTotals", "0");
	if (t->flat && t->ax[0].p >= 0)
		set(&j->h, t->n, "compactData", "0"), set(&j->h, t->n, "outlineData", "0");
	lines_out(j, t, 0), lines_out(j, t, 1);
	if (j->moved || j->nf > nf) {
		refs_moved(j, t->n, 0);
		Node **k = take(&j->h, (size_t)j->nf * sizeof *k);
		for (int i = 0; i < j->nf; i++)
			if (i < nf)
				k[i] = t->f[i].n;
			else {
				k[i] = node(&j->h, NULL, "pivotField");
				if (!get_on(t->n, "compact", 1))
					set(&j->h, k[i], "compact", "0");
				if (!get_on(t->n, "outline", 0))
					set(&j->h, k[i], "outline", "0");
				set(&j->h, k[i], "showAll", "0");
			}
		in_columns(j, kid(t->n, "pivotFields"), k, j->nf);
	}
	add(&t->out, xml_head), put_node(&t->out, t->n);
}

/* what kinds of value a field has: Excel takes a cache that says it wrong for a broken one */
static void kinds_out(Job *j, CacheField *f, Node *n, Days *days)
{
	int has[KD_ERR + 1] = {0}, whole = 1, lng = 0;
	double lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
	for (int i = 0; i < (f->listed ? f->nv : j->nnow); i++) {
		Thing t = f->listed ? f->v[i] : thing_at(j, days, f->col, i);
		has[t.kind] = 1;
		lng |= t.kind == KD_STR && j->b->slen[t.v.s] > 255;
		if (t.kind == KD_NUM || t.kind == KD_DATE) {
			int d = t.kind == KD_DATE;
			lo[d] = t.v.d < lo[d] ? t.v.d : lo[d], hi[d] = t.v.d > hi[d] ? t.v.d : hi[d];
			whole &= d || t.v.d == floor(t.v.d);
		}
	}
	int text = has[KD_STR] | has[KD_BOOL] | has[KD_ERR], num = has[KD_NUM], day = has[KD_DATE];
	static const char *const all[] = {"containsSemiMixedTypes", "containsNonDate", "containsDate", "containsString", "containsBlank", "containsMixedTypes", "containsNumber", "containsInteger", "minValue", "maxValue", "minDate", "maxDate",
		"count", "longText"};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		set(&j->h, n, all[i], NULL);
	char s[40];
	if (!text && !has[KD_NONE])
		set(&j->h, n, "containsSemiMixedTypes", "0");
	if (!text && !num)
		set(&j->h, n, "containsNonDate", "0");
	if (day)
		set(&j->h, n, "containsDate", "1");
	if (!text)
		set(&j->h, n, "containsString", "0");
	if (has[KD_NONE])
		set(&j->h, n, "containsBlank", "1");
	if (text + num + day > 1)
		set(&j->h, n, "containsMixedTypes", "1");
	if (num) {
		set(&j->h, n, "containsNumber", "1");
		if (whole)
			set(&j->h, n, "containsInteger", "1");
		set(&j->h, n, "minValue", num_text(lo[0], s, sizeof s)), set(&j->h, n, "maxValue", num_text(hi[0], s, sizeof s));
	}
	if (day)
		day_out(j->b, lo[1], s, sizeof s), set(&j->h, n, "minDate", s), day_out(j->b, hi[1], s, sizeof s), set(&j->h, n, "maxDate", s);
	if (f->listed)
		set_num(&j->h, n, "count", f->nv);
	if (lng)
		set(&j->h, n, "longText", "1");
}

void cache_out(Job *j)
{
	Days days = {0};
	Heap *h = &j->h;
	int recs = j->b->keep[j->part - 1].need[1];
	for (int i = 0; i < j->nf; i++) {
		CacheField *f = &j->f[i];
		Node *n = kid(f->n, "sharedItems");
		if (f->col < 0)
			continue;
		if (!n) {
			n = node(h, NULL, "sharedItems"), n->next = f->n->kid, f->n->kid = n;
			f->n->last = f->n->last ? f->n->last : n;
		}
		kinds_out(j, f, n, &days);
		Text o = {0};
		for (int k = 0; f->listed && k < f->nv; k++)
			thing_out(j->b, &o, &f->v[k]);
		n->kid = n->last = NULL, n->text = o.n ? kept_text(h, o.p, o.n) : NULL, n->ntext = o.n;
		free(o.p);
	}
	Node **k = take(h, (size_t)j->nf * sizeof *k);
	for (int i = 0; i < j->nf; i++)
		k[i] = j->f[i].n;
	in_columns(j, kid(j->n, "cacheFields"), k, j->nf);
	time_t now = time(NULL);
	struct tm tm;
	char s[40];
	localtime_r(&now, &tm);
	set(h, j->n, "refreshedDate", num_text(date_make(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday) + (tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec) / 86400.0, s, sizeof s));
	if (recs || get(j->n, "recordCount"))
		set_num(h, j->n, "recordCount", j->nnow);
	add(&j->def, xml_head), put_node(&j->def, j->n);
	if (!recs)
		return;
	/* (as it was, but for its rows) */
	const Keep *r = &j->b->keep[recs - 1];
	Text *o = &j->recs;
	Node *root = NULL;
	XmlMem m = {(const char *)r->data, r->n};
	Xml x;
	int e, depth = 0, done = 0;
	const CacheField **in = take(h, (size_t)(j->src.c1 - j->src.c0 + 1) * sizeof *in);
	for (int i = 0; i < j->nf; i++)
		if (j->f[i].col >= 0)
			in[j->f[i].col] = &j->f[i];
	add(o, xml_head);
	xml_open(&x, xml_from_mem, &m);
	while (!done && (e = xml_next(&x)) > 0)
		if (e == XML_START && !depth++) {   /* (what's said of it all: the rest of it is Excel's and changes with it) */
			root = node(h, NULL, kept_text(h, x.name, strlen(x.name)));
			for (int i = 0; i < x.nat; i++)
				set(h, root, kept_text(h, x.at[i].k, strlen(x.at[i].k)), x.at[i].v);
			done = 1;
		}
	xml_close(&x);
	set_num(h, root, "count", j->nnow);
	root->text = "", root->ntext = 0;
	put_node(o, root);
	o->n -= strlen(root->name) + 3;   /* (its end tag: again when all's in it) */
	for (int row = 0; row < j->nnow; row++) {
		add(o, "<r>");
		for (int c = 0; c <= j->src.c1 - j->src.c0; c++)
			if (in[c]->listed)
				add(o, "<x v=\""), add_num(o, (unsigned)in[c]->now[row]), add(o, "\"/>");
			else {
				Thing t = thing_at(j, &days, c, row);
				thing_out(j->b, o, &t);
			}
		add(o, "</r>");
	}
	add(o, "</"), add(o, root->name), add(o, ">");
}
